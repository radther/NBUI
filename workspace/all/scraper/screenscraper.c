#include "screenscraper.h"

#include "http.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define JSMN_HEADER
#include "jsmn.h"

#define SC_API_URL "https://api.screenscraper.fr/api2/jeuInfos.php"

///////////////////////////////
// Small string helpers

static void copy_text(char* dst, size_t dst_size, const char* src) {
	if (!dst || dst_size == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	strncpy(dst, src, dst_size - 1);
	dst[dst_size - 1] = '\0';
}

static void trim(char* text) {
	if (!text) return;
	char* start = text;
	while (*start && isspace((unsigned char)*start)) start++;
	char* end = start + strlen(start);
	while (end > start && isspace((unsigned char)end[-1])) end--;
	memmove(text, start, end - start);
	text[end - start] = '\0';
}

static int hex_value(char c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static int hex4(const char* text) {
	int value = 0;
	for (int i = 0; i < 4; i++) {
		int digit = hex_value(text[i]);
		if (digit < 0) return -1;
		value = value * 16 + digit;
	}
	return value;
}

static int utf8_write(char* dst, size_t dst_size, size_t* used, unsigned codepoint) {
	unsigned char bytes[4];
	int count;
	if (codepoint <= 0x7f) {
		bytes[0] = (unsigned char)codepoint;
		count = 1;
	}
	else if (codepoint <= 0x7ff) {
		bytes[0] = 0xc0 | (codepoint >> 6);
		bytes[1] = 0x80 | (codepoint & 0x3f);
		count = 2;
	}
	else if (codepoint <= 0xffff) {
		bytes[0] = 0xe0 | (codepoint >> 12);
		bytes[1] = 0x80 | ((codepoint >> 6) & 0x3f);
		bytes[2] = 0x80 | (codepoint & 0x3f);
		count = 3;
	}
	else if (codepoint <= 0x10ffff) {
		bytes[0] = 0xf0 | (codepoint >> 18);
		bytes[1] = 0x80 | ((codepoint >> 12) & 0x3f);
		bytes[2] = 0x80 | ((codepoint >> 6) & 0x3f);
		bytes[3] = 0x80 | (codepoint & 0x3f);
		count = 4;
	}
	else {
		return -1;
	}
	if (*used + count >= dst_size) return -1;
	memcpy(dst + *used, bytes, count);
	*used += count;
	return 0;
}

// Copy a JSON string token and resolve the escapes ScreenScraper uses.
static void token_text(const char* json, const jsmntok_t* token, char* dst, size_t dst_size) {
	if (!dst || dst_size == 0) return;
	dst[0] = '\0';
	if (!json || !token || token->type != JSMN_STRING) return;

	size_t used = 0;
	const char* p = json + token->start;
	const char* end = json + token->end;
	while (p < end) {
		unsigned char c = (unsigned char)*p++;
		if (c != '\\') {
			if (used + 1 < dst_size) dst[used++] = (char)c;
			continue;
		}
		if (p >= end) break;
		char escape = *p++;
		switch (escape) {
			case '"': c = '"'; break;
			case '\\': c = '\\'; break;
			case '/': c = '/'; break;
			case 'b': c = '\b'; break;
			case 'f': c = '\f'; break;
			case 'n': c = '\n'; break;
			case 'r': c = '\r'; break;
			case 't': c = '\t'; break;
			case 'u': {
				if (end - p < 4) {
					p = end;
					break;
				}
				int code = hex4(p);
				p += 4;
				if (code < 0) break;
				unsigned codepoint = (unsigned)code;
				if (code >= 0xd800 && code <= 0xdbff && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
					int low = hex4(p + 2);
					if (low >= 0xdc00 && low <= 0xdfff) {
						codepoint = 0x10000 + (((unsigned)code - 0xd800) << 10) + ((unsigned)low - 0xdc00);
						p += 6;
					}
				}
				if (utf8_write(dst, dst_size, &used, codepoint) != 0) p = end;
				continue;
			}
			default:
				break;
		}
		if (used + 1 < dst_size) dst[used++] = (char)c;
	}
	dst[used] = '\0';
}

static int token_eq(const char* json, const jsmntok_t* token, const char* text) {
	if (!json || !token || token->type != JSMN_STRING || !text) return 0;
	size_t len = (size_t)(token->end - token->start);
	return strlen(text) == len && strncmp(json + token->start, text, len) == 0;
}

static int token_int(const char* json, const jsmntok_t* token, int fallback) {
	if (!json || !token) return fallback;
	char buffer[32];
	size_t len = (size_t)(token->end - token->start);
	if (len == 0 || len >= sizeof(buffer)) return fallback;
	memcpy(buffer, json + token->start, len);
	buffer[len] = '\0';
	return atoi(buffer);
}

///////////////////////////////
// jsmn traversal

static int token_skip(const jsmntok_t* tokens, int count, int index) {
	if (!tokens || index < 0 || index >= count) return count;
	int end = index + 1;
	if (tokens[index].type == JSMN_OBJECT) {
		for (int i = 0; i < tokens[index].size; i++) {
			end = token_skip(tokens, count, end);
			end = token_skip(tokens, count, end);
		}
	}
	else if (tokens[index].type == JSMN_ARRAY) {
		for (int i = 0; i < tokens[index].size; i++) {
			end = token_skip(tokens, count, end);
		}
	}
	return end;
}

static int object_get(const char* json, const jsmntok_t* tokens, int count, int object, const char* key) {
	if (!tokens || object < 0 || object >= count || tokens[object].type != JSMN_OBJECT) return -1;
	int index = object + 1;
	for (int i = 0; i < tokens[object].size; i++) {
		int key_index = index;
		int value_index = token_skip(tokens, count, key_index);
		if (value_index >= count) break;
		if (token_eq(json, &tokens[key_index], key)) return value_index;
		index = token_skip(tokens, count, value_index);
	}
	return -1;
}

static int object_get_text(const char* json, const jsmntok_t* tokens, int count, int object,
		const char* key, char* dst, size_t dst_size) {
	int value = object_get(json, tokens, count, object, key);
	if (value < 0) return -1;
	token_text(json, &tokens[value], dst, dst_size);
	return 0;
}

static int array_get(const jsmntok_t* tokens, int count, int array, int index) {
	if (!tokens || array < 0 || array >= count || tokens[array].type != JSMN_ARRAY) return -1;
	if (index < 0 || index >= tokens[array].size) return -1;
	int current = array + 1;
	for (int i = 0; i < index; i++) {
		current = token_skip(tokens, count, current);
	}
	return current < count ? current : -1;
}

static int region_rank(const char* region) {
	if (!region || !region[0]) return 90;
	if (!strcasecmp(region, "us")) return 0;
	if (!strcasecmp(region, "eu")) return 1;
	if (!strcasecmp(region, "wor")) return 2;
	if (!strcasecmp(region, "ss")) return 3;
	if (!strcasecmp(region, "jp")) return 4;
	if (!strcasecmp(region, "uk")) return 5;
	if (!strcasecmp(region, "au")) return 6;
	if (!strcasecmp(region, "fr")) return 7;
	if (!strcasecmp(region, "de")) return 8;
	if (!strcasecmp(region, "es")) return 9;
	if (!strcasecmp(region, "it")) return 10;
	if (!strcasecmp(region, "pt")) return 11;
	if (!strcasecmp(region, "br")) return 12;
	return 80;
}

static int language_rank(const char* language) {
	if (!language || !language[0]) return 90;
	if (!strcasecmp(language, "en")) return 0;
	if (!strcasecmp(language, "fr")) return 1;
	if (!strcasecmp(language, "de")) return 2;
	if (!strcasecmp(language, "es")) return 3;
	if (!strcasecmp(language, "it")) return 4;
	if (!strcasecmp(language, "pt")) return 5;
	return 80;
}

static void choose_regional_text(const char* json, const jsmntok_t* tokens, int count,
		int array, const char* text_key, const char* region_key,
		char* text_out, size_t text_size, char* region_out, size_t region_size) {
	if (text_out && text_size) text_out[0] = '\0';
	if (region_out && region_size) region_out[0] = '\0';
	if (!tokens || array < 0 || array >= count || tokens[array].type != JSMN_ARRAY) return;

	int best_rank = 1000;
	int best_index = -1;
	int first = -1;
	for (int i = 0; i < tokens[array].size; i++) {
		int item = array_get(tokens, count, array, i);
		if (item < 0 || tokens[item].type != JSMN_OBJECT) continue;
		if (first < 0) first = item;
		char region[16] = {0};
		if (region_key) object_get_text(json, tokens, count, item, region_key, region, sizeof(region));
		int rank = region_rank(region);
		if (rank < best_rank) {
			best_rank = rank;
			best_index = item;
		}
	}
	if (best_index < 0) best_index = first;
	if (best_index < 0) return;

	if (text_out) object_get_text(json, tokens, count, best_index, text_key, text_out, text_size);
	if (region_out && region_size) object_get_text(json, tokens, count, best_index, region_key, region_out, region_size);
}

static void parse_titles(const char* json, const jsmntok_t* tokens, int count, int game, SC_Game* out) {
	int names = object_get(json, tokens, count, game, "noms");
	choose_regional_text(json, tokens, count, names, "text", "region",
		out->title, sizeof(out->title), out->title_region, sizeof(out->title_region));
	if (!out->title[0]) {
		object_get_text(json, tokens, count, game, "nom", out->title, sizeof(out->title));
	}
}

static void parse_dates(const char* json, const jsmntok_t* tokens, int count, int game, SC_Game* out) {
	int dates = object_get(json, tokens, count, game, "dates");
	choose_regional_text(json, tokens, count, dates, "text", "region",
		out->release_date, sizeof(out->release_date), out->release_region, sizeof(out->release_region));
}

static void parse_synopsis(const char* json, const jsmntok_t* tokens, int count, int game, SC_Game* out) {
	int synopsis = object_get(json, tokens, count, game, "synopsis");
	if (synopsis < 0 || tokens[synopsis].type != JSMN_ARRAY) return;
	int best_rank = 1000;
	int best_index = -1;
	int first = -1;
	for (int i = 0; i < tokens[synopsis].size; i++) {
		int item = array_get(tokens, count, synopsis, i);
		if (item < 0 || tokens[item].type != JSMN_OBJECT) continue;
		if (first < 0) first = item;
		char language[16] = {0};
		object_get_text(json, tokens, count, item, "langue", language, sizeof(language));
		int rank = language_rank(language);
		if (rank < best_rank) {
			best_rank = rank;
			best_index = item;
		}
	}
	if (best_index < 0) best_index = first;
	if (best_index < 0) return;
	object_get_text(json, tokens, count, best_index, "text", out->synopsis, sizeof(out->synopsis));
	object_get_text(json, tokens, count, best_index, "langue", out->synopsis_language, sizeof(out->synopsis_language));
}

static void add_genre(SC_Game* out, const char* genre) {
	if (!genre || !genre[0] || out->genre_count >= SC_MAX_GENRES) return;
	for (int i = 0; i < out->genre_count; i++) {
		if (!strcmp(out->genres[i], genre)) return;
	}
	copy_text(out->genres[out->genre_count], sizeof(out->genres[out->genre_count]), genre);
	out->genre_count++;
}

static void parse_genres(const char* json, const jsmntok_t* tokens, int count, int game, SC_Game* out) {
	int genres = object_get(json, tokens, count, game, "genres");
	if (genres < 0 || tokens[genres].type != JSMN_ARRAY) return;
	for (int i = 0; i < tokens[genres].size && out->genre_count < SC_MAX_GENRES; i++) {
		int item = array_get(tokens, count, genres, i);
		if (item < 0 || tokens[item].type != JSMN_OBJECT) continue;
		int names = object_get(json, tokens, count, item, "noms");
		char text[96] = {0};
		if (names >= 0 && tokens[names].type == JSMN_ARRAY) {
			int chosen = -1;
			int first = -1;
			for (int j = 0; j < tokens[names].size; j++) {
				int name = array_get(tokens, count, names, j);
				if (name < 0 || tokens[name].type != JSMN_OBJECT) continue;
				if (first < 0) first = name;
				char language[16] = {0};
				object_get_text(json, tokens, count, name, "langue", language, sizeof(language));
				if (!strcasecmp(language, "en")) {
					chosen = name;
					break;
				}
			}
			if (chosen < 0) chosen = first;
			if (chosen >= 0) object_get_text(json, tokens, count, chosen, "text", text, sizeof(text));
		}
		if (!text[0]) object_get_text(json, tokens, count, item, "nomcourt", text, sizeof(text));
		add_genre(out, text);
	}
}

static int media_disc_index(const char* url) {
	const char* media = strstr(url, "media=support-2D");
	if (!media) media = strstr(url, "media=support-2d");
	if (!media) return 0;
	const char* open = strchr(media, '[');
	if (!open) return 0;
	int value = atoi(open + 1);
	return value > 0 ? value : 0;
}

static void parse_media(const char* json, const jsmntok_t* tokens, int count, int game, SC_Game* out) {
	int medias = object_get(json, tokens, count, game, "medias");
	if (medias < 0 || tokens[medias].type != JSMN_ARRAY) return;

	SC_Media found[SC_MAX_MEDIA];
	int found_count = 0;
	int best_rank = 1000;
	memset(found, 0, sizeof(found));

	for (int i = 0; i < tokens[medias].size && found_count < SC_MAX_MEDIA; i++) {
		int item = array_get(tokens, count, medias, i);
		if (item < 0 || tokens[item].type != JSMN_OBJECT) continue;
		char type[32] = {0};
		object_get_text(json, tokens, count, item, "type", type, sizeof(type));
		if (strcasecmp(type, "support-2D") != 0) continue;

		SC_Media media;
		memset(&media, 0, sizeof(media));
		object_get_text(json, tokens, count, item, "region", media.region, sizeof(media.region));
		object_get_text(json, tokens, count, item, "format", media.format, sizeof(media.format));
		object_get_text(json, tokens, count, item, "crc", media.crc32, sizeof(media.crc32));
		object_get_text(json, tokens, count, item, "md5", media.md5, sizeof(media.md5));
		object_get_text(json, tokens, count, item, "sha1", media.sha1, sizeof(media.sha1));
		object_get_text(json, tokens, count, item, "url", media.url, sizeof(media.url));
		if (!media.url[0]) continue;
		media.index = media_disc_index(media.url);

		int rank = region_rank(media.region);
		if (rank < best_rank) best_rank = rank;
		found[found_count++] = media;
	}

	for (int i = 0; i < found_count && out->media_count < SC_MAX_MEDIA; i++) {
		if (region_rank(found[i].region) != best_rank) continue;
		out->media[out->media_count++] = found[i];
	}
}

static void parse_game(const char* json, const jsmntok_t* tokens, int count, int game,
		SC_Game* out, int used_hashes) {
	int game_id = object_get(json, tokens, count, game, "id");
	out->game_id = game_id >= 0 ? token_int(json, &tokens[game_id], -1) : -1;
	int rom = object_get(json, tokens, count, game, "rom");
	if (rom >= 0 && tokens[rom].type == JSMN_OBJECT) {
		int rom_id = object_get(json, tokens, count, rom, "id");
		out->rom_id = rom_id >= 0 ? token_int(json, &tokens[rom_id], -1) : -1;
	}

	parse_titles(json, tokens, count, game, out);
	parse_dates(json, tokens, count, game, out);
	parse_synopsis(json, tokens, count, game, out);
	parse_genres(json, tokens, count, game, out);

	int developer = object_get(json, tokens, count, game, "developpeur");
	if (developer >= 0) object_get_text(json, tokens, count, developer, "text", out->developer, sizeof(out->developer));
	int publisher = object_get(json, tokens, count, game, "editeur");
	if (publisher >= 0) object_get_text(json, tokens, count, publisher, "text", out->publisher, sizeof(out->publisher));
	int players = object_get(json, tokens, count, game, "joueurs");
	if (players >= 0) object_get_text(json, tokens, count, players, "text", out->players, sizeof(out->players));
	int note = object_get(json, tokens, count, game, "note");
	if (note >= 0) object_get_text(json, tokens, count, note, "text", out->rating, sizeof(out->rating));

	parse_media(json, tokens, count, game, out);
	copy_text(out->matched_by, sizeof(out->matched_by), used_hashes ? "hash" : "filename");
}

///////////////////////////////
// Credentials

static int read_env_value(const char* key, char* dst, size_t dst_size) {
	const char* value = getenv(key);
	if (!value || !value[0]) return -1;
	copy_text(dst, dst_size, value);
	return 0;
}

static void unquote(char* text) {
	if (!text || !text[0]) return;
	size_t len = strlen(text);
	if (len >= 2 && ((text[0] == '"' && text[len - 1] == '"') ||
			(text[0] == '\'' && text[len - 1] == '\''))) {
		memmove(text, text + 1, len - 2);
		text[len - 2] = '\0';
	}
}

int SC_load_credentials(const char* path, SC_Credentials* creds) {
	if (!creds) return -1;
	memset(creds, 0, sizeof(*creds));
	copy_text(creds->softname, sizeof(creds->softname), "NBUI");

	if (path && path[0]) {
		FILE* file = fopen(path, "r");
		if (file) {
			char line[512];
			while (fgets(line, sizeof(line), file)) {
				trim(line);
				if (!line[0] || line[0] == '#') continue;
				char* equals = strchr(line, '=');
				if (!equals) continue;
				*equals = '\0';
				char* key = line;
				char* value = equals + 1;
				trim(key);
				trim(value);
				unquote(value);
				if (!strcasecmp(key, "devid")) copy_text(creds->devid, sizeof(creds->devid), value);
				else if (!strcasecmp(key, "devpassword")) copy_text(creds->devpassword, sizeof(creds->devpassword), value);
				else if (!strcasecmp(key, "ssid") || !strcasecmp(key, "userid")) copy_text(creds->ssid, sizeof(creds->ssid), value);
				else if (!strcasecmp(key, "sspassword") || !strcasecmp(key, "userpassword")) copy_text(creds->sspassword, sizeof(creds->sspassword), value);
				else if (!strcasecmp(key, "softname")) copy_text(creds->softname, sizeof(creds->softname), value);
			}
			fclose(file);
		}
	}

	if (!creds->devid[0]) read_env_value("SCREENSCRAPER_DEVID", creds->devid, sizeof(creds->devid));
	if (!creds->devpassword[0]) read_env_value("SCREENSCRAPER_DEVPASSWORD", creds->devpassword, sizeof(creds->devpassword));
	if (!creds->ssid[0]) read_env_value("SCREENSCRAPER_SSID", creds->ssid, sizeof(creds->ssid));
	if (!creds->sspassword[0]) read_env_value("SCREENSCRAPER_SSPASSWORD", creds->sspassword, sizeof(creds->sspassword));
	if (!creds->softname[0]) copy_text(creds->softname, sizeof(creds->softname), "NBUI");

	return (creds->devid[0] && creds->devpassword[0]) ? 0 : -1;
}

///////////////////////////////
// ScreenScraper API

static char* append_query(char* buffer, size_t buffer_size, const char* key, const char* value) {
	if (!buffer || !value || !value[0]) return buffer;
	size_t used = strlen(buffer);
	snprintf(buffer + used, buffer_size - used, "&%s=%s", key, value);
	return buffer;
}

int SC_lookup(const SC_Credentials* creds, int system_id, const char* rom_name,
		uint64_t rom_size, const char* crc32, const char* md5, const char* sha1,
		SC_Game* game, char* error, size_t error_size) {
	if (error && error_size) error[0] = '\0';
	if (!creds || !creds->devid[0] || !creds->devpassword[0]) {
		if (error) snprintf(error, error_size, "missing ScreenScraper developer credentials");
		return -1;
	}
	if (!rom_name || !rom_name[0]) {
		if (error) snprintf(error, error_size, "missing ROM filename");
		return -1;
	}

	char* devid = HTTP_urlEncode(creds->devid);
	char* devpass = HTTP_urlEncode(creds->devpassword);
	char* softname = HTTP_urlEncode(creds->softname[0] ? creds->softname : "NBUI");
	char* romname = HTTP_urlEncode(rom_name);
	if (!devid || !devpass || !softname || !romname) {
		free(devid); free(devpass); free(softname); free(romname);
		if (error) snprintf(error, error_size, "out of memory");
		return -1;
	}

	char url[8192];
	snprintf(url, sizeof(url),
		SC_API_URL "?devid=%s&devpassword=%s&softname=%s&output=json&systemeid=%d&romtype=rom&romnom=%s",
		devid, devpass, softname, system_id, romname);

	if (rom_size > 0) {
		char size_text[32];
		snprintf(size_text, sizeof(size_text), "%llu", (unsigned long long)rom_size);
		append_query(url, sizeof(url), "romtaille", size_text);
	}
	if (crc32 && crc32[0]) append_query(url, sizeof(url), "crc", crc32);
	if (md5 && md5[0]) append_query(url, sizeof(url), "md5", md5);
	if (sha1 && sha1[0]) append_query(url, sizeof(url), "sha1", sha1);
	if (creds->ssid[0] && creds->sspassword[0]) {
		char* user = HTTP_urlEncode(creds->ssid);
		char* pass = HTTP_urlEncode(creds->sspassword);
		if (user && pass) {
			append_query(url, sizeof(url), "ssid", user);
			append_query(url, sizeof(url), "sspassword", pass);
		}
		free(user);
		free(pass);
	}

	free(devid);
	free(devpass);
	free(softname);
	free(romname);

	HTTP_Response* response = HTTP_get(url);
	if (!response) {
		if (error) snprintf(error, error_size, "could not start network request");
		return -1;
	}
	if (response->http_status == 404) {
		HTTP_freeResponse(response);
		return 1;
	}
	if (response->http_status == 429 || response->http_status == 430) {
		if (error) snprintf(error, error_size, "ScreenScraper request limit reached");
		HTTP_freeResponse(response);
		return -1;
	}
	if (response->http_status != 200) {
		if (error) snprintf(error, error_size, "ScreenScraper returned HTTP %d", response->http_status);
		HTTP_freeResponse(response);
		return -1;
	}
	if (!response->data || response->size == 0) {
		if (error) snprintf(error, error_size, "ScreenScraper returned an empty response");
		HTTP_freeResponse(response);
		return -1;
	}

	jsmn_parser parser;
	jsmn_init(&parser);
	int token_count = jsmn_parse(&parser, response->data, response->size, NULL, 0);
	if (token_count <= 0) {
		if (error) snprintf(error, error_size, "invalid JSON response");
		HTTP_freeResponse(response);
		return -1;
	}

	jsmntok_t* tokens = calloc((size_t)token_count, sizeof(jsmntok_t));
	if (!tokens) {
		if (error) snprintf(error, error_size, "out of memory");
		HTTP_freeResponse(response);
		return -1;
	}

	jsmn_init(&parser);
	int parsed = jsmn_parse(&parser, response->data, response->size, tokens, (unsigned int)token_count);
	if (parsed < 0 || tokens[0].type != JSMN_OBJECT) {
		if (error) snprintf(error, error_size, "invalid JSON response");
		free(tokens);
		HTTP_freeResponse(response);
		return -1;
	}

	int root = 0;
	int header = object_get(response->data, tokens, parsed, root, "header");
	if (header >= 0) {
		char success[16] = {0};
		object_get_text(response->data, tokens, parsed, header, "success", success, sizeof(success));
		if (!strcasecmp(success, "false")) {
			free(tokens);
			HTTP_freeResponse(response);
			if (error) snprintf(error, error_size, "ScreenScraper rejected the request");
			return -1;
		}
	}

	int root_response = object_get(response->data, tokens, parsed, root, "response");
	int game_token = -1;
	if (root_response >= 0) {
		game_token = object_get(response->data, tokens, parsed, root_response, "jeu");
	}
	if (game_token < 0 || tokens[game_token].type != JSMN_OBJECT) {
		free(tokens);
		HTTP_freeResponse(response);
		return 1;
	}

	memset(game, 0, sizeof(*game));
	int used_hashes = (crc32 && crc32[0]) || (md5 && md5[0]) || (sha1 && sha1[0]);
	parse_game(response->data, tokens, parsed, game_token, game, used_hashes);

	free(tokens);
	HTTP_freeResponse(response);
	return 0;
}

int SC_download(const char* url, const char* dest, char* error, size_t error_size) {
	if (error && error_size) error[0] = '\0';
	if (!url || !url[0] || !dest || !dest[0]) {
		if (error) snprintf(error, error_size, "invalid download target");
		return -1;
	}

	// curl treats square brackets in a URL as a glob range. Multi-disc
	// ScreenScraper media URLs use them (support-2D(us)[1]); percent-encode
	// the brackets without touching the already-valid query separators.
	char safe_url[8192];
	size_t used = 0;
	for (const char* p = url; *p && used + 4 < sizeof(safe_url); p++) {
		if (*p == '[') {
			memcpy(safe_url + used, "%5B", 3);
			used += 3;
		}
		else if (*p == ']') {
			memcpy(safe_url + used, "%5D", 3);
			used += 3;
		}
		else {
			safe_url[used++] = *p;
		}
	}
	safe_url[used] = '\0';

	HTTP_Response* response = HTTP_get(safe_url);
	if (!response) {
		if (error) snprintf(error, error_size, "could not start download");
		return -1;
	}
	if (response->http_status != 200 || !response->data || response->size == 0) {
		if (error) snprintf(error, error_size, "download returned HTTP %d", response->http_status);
		HTTP_freeResponse(response);
		return -1;
	}

	char temp_path[1024];
	snprintf(temp_path, sizeof(temp_path), "%s.tmp", dest);
	FILE* file = fopen(temp_path, "wb");
	if (!file) {
		if (error) snprintf(error, error_size, "could not create download file");
		HTTP_freeResponse(response);
		return -1;
	}
	size_t expected = response->size;
	size_t written = fwrite(response->data, 1, expected, file);
	int close_result = fclose(file);
	HTTP_freeResponse(response);

	if (written != expected || close_result != 0) {
		unlink(temp_path);
		if (error) snprintf(error, error_size, "could not write download file");
		return -1;
	}
	if (rename(temp_path, dest) != 0) {
		unlink(temp_path);
		if (error) snprintf(error, error_size, "could not finalize download");
		return -1;
	}
	return 0;
}
