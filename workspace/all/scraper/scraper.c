/*
 * ScreenScraper downloader for NextUI.
 *
 * This first pass is deliberately headless: it walks the ROM library, looks
 * each game up through the ScreenScraper API, downloads the 2D cartridge/disc
 * scans (support-2D) and stores a normalized metadata sidecar beside the ROM.
 * Nothing is rendered yet; the UI can consume these files later.
 */

#include "screenscraper.h"
#include "defines.h"
#include "utils.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <openssl/evp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>

#define SC_PATH_MAX 1024
#define SC_HASH_LIMIT (128ULL * 1024ULL * 1024ULL)
#define SC_CREDENTIALS_FILE SHARED_USERDATA_PATH "/screenscraper.txt"

typedef struct {
	const char* suffix;
	int system_id;
} SystemSuffix;

// NextUI folder suffixes and the matching ScreenScraper system id.
// Keep this table focused on systems NextUI actually ships or commonly sees;
// unknown folders are reported and skipped rather than guessed.
static const SystemSuffix system_suffixes[] = {
	{ "GBA", 12 }, { "MGBA", 12 }, { "GB", 9 }, { "GBC", 10 }, { "SGB", 127 },
	{ "NDS", 15 }, { "SFC", 4 }, { "SUPA", 4 }, { "SNES", 4 }, { "FC", 3 }, { "NES", 3 },
	{ "FDS", 106 }, { "MD", 1 }, { "GEN", 1 }, { "SMS", 2 }, { "GG", 21 },
	{ "32X", 19 }, { "SEGACD", 20 }, { "SG1000", 109 },
	{ "SAT", 22 }, { "SATURN", 22 }, { "DC", 23 },
	{ "PS", 57 }, { "PSX", 57 }, { "PSP", 61 },
	{ "PCE", 31 }, { "TG16", 31 }, { "VB", 11 }, { "N64", 14 },
	{ "NGP", 25 }, { "NGPC", 82 }, { "WS", 45 }, { "WSC", 46 },
	{ "A2600", 26 }, { "A5200", 40 }, { "A7800", 41 }, { "LYNX", 28 },
	{ "COLECO", 48 }, { "C64", 66 }, { "PET", 240 }, { "PLUS4", 99 },
	{ "VIC", 73 }, { "PUAE", 64 }, { "CPC", 65 }, { "MSX", 113 },
	{ "PKM", 211 }, { "P8", 234 },
	{ "FBN", 75 }, { "FBA", 75 }, { "MAME", 75 }, { "ARCADE", 75 },
	{ NULL, -1 }
};

static const struct {
	const char* text;
	int system_id;
} system_hints[] = {
	{ "game boy advance", 12 }, { "game boy color", 10 }, { "game boy", 9 },
	{ "super nintendo", 4 }, { "nintendo entertainment system", 3 },
	{ "famicom disk system", 106 }, { "sega genesis", 1 }, { "mega drive", 1 },
	{ "master system", 2 }, { "game gear", 21 }, { "sega cd", 20 },
	{ "sega 32x", 19 }, { "playstation portable", 61 }, { "playstation", 57 },
	{ "nintendo ds", 15 }, { "dreamcast", 23 }, { "saturn", 22 },
	{ "turbografx", 31 }, { "pc engine", 31 }, { "virtual boy", 11 },
	{ "nintendo 64", 14 }, { "neo geo pocket color", 82 }, { "neo geo pocket", 25 },
	{ "wonderswan color", 46 }, { "wonderswan", 45 },
	{ "atari 2600", 26 }, { "atari 5200", 40 }, { "atari 7800", 41 },
	{ "atari lynx", 28 }, { "colecovision", 48 }, { "commodore 64", 66 },
	{ "commodore pet", 240 }, { "plus/4", 99 }, { "vic-20", 73 },
	{ "amiga", 64 }, { "amstrad cpc", 65 }, { "msx", 113 },
	{ "pokemon mini", 211 },
	{ "finalburn", 75 }, { "fbneo", 75 }, { "arcade", 75 }, { "mame", 75 },
	{ NULL, -1 }
};

typedef struct {
	int force;
	int no_media;
	int dry_run;
	int verbose;
	int limit;
	const char* system_filter;
	const char* credentials_path;
} Options;

typedef struct {
	int scanned;
	int matched;
	int not_found;
	int skipped;
	int errors;
	int images;
} Stats;

typedef struct {
	char folder[SC_PATH_MAX];
	int system_id;
	SC_Credentials credentials;
	Options options;
	Stats stats;
} ScrapeContext;

static void lowercase(char* text) {
	for (char* p = text; p && *p; p++) *p = (char)tolower((unsigned char)*p);
}

static const char* extension_of(const char* name) {
	const char* dot = strrchr(name, '.');
	return dot && dot[1] ? dot + 1 : "";
}

static int extension_is(const char* ext, const char* wanted) {
	return ext && wanted && !strcasecmp(ext, wanted);
}

static void trim_string(char* text) {
	if (!text) return;
	char* start = text;
	while (*start && isspace((unsigned char)*start)) start++;
	char* end = start + strlen(start);
	while (end > start && isspace((unsigned char)end[-1])) end--;
	memmove(text, start, end - start);
	text[end - start] = '\0';
}

static void make_base_name(const char* filename, char* out, size_t out_size) {
	char* without = removeExtension(filename);
	if (!without) {
		snprintf(out, out_size, "%s", filename);
		return;
	}
	snprintf(out, out_size, "%s", without);
	free(without);
}

static int ensure_media_dir(const char* directory, char* media_path, size_t media_size) {
	snprintf(media_path, media_size, "%s/.media", directory);
	if (mkdir(media_path, 0755) != 0 && errno != EEXIST) return -1;
	struct stat st;
	if (stat(media_path, &st) != 0 || !S_ISDIR(st.st_mode)) return -1;
	return 0;
}

static int file_exists(const char* path) {
	struct stat st;
	return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static int directory_has_m3u(const char* directory) {
	DIR* dir = opendir(directory);
	if (!dir) return 0;
	int found = 0;
	struct dirent* entry;
	while ((entry = readdir(dir)) != NULL) {
		if (entry->d_name[0] == '.') continue;
		const char* ext = extension_of(entry->d_name);
		if (extension_is(ext, "m3u")) {
			found = 1;
			break;
		}
	}
	closedir(dir);
	return found;
}

static int same_base_has_cue(const char* directory, const char* filename) {
	char base[SC_PATH_MAX];
	make_base_name(filename, base, sizeof(base));
	char cue_path[SC_PATH_MAX];
	snprintf(cue_path, sizeof(cue_path), "%s/%s.cue", directory, base);
	return file_exists(cue_path);
}

static int same_base_has_gdi(const char* directory, const char* filename) {
	char base[SC_PATH_MAX];
	make_base_name(filename, base, sizeof(base));
	char gdi_path[SC_PATH_MAX];
	snprintf(gdi_path, sizeof(gdi_path), "%s/%s.gdi", directory, base);
	return file_exists(gdi_path);
}

static int directory_has_descriptor(const char* directory) {
	DIR* dir = opendir(directory);
	if (!dir) return 0;
	int found = 0;
	struct dirent* entry;
	while ((entry = readdir(dir)) != NULL) {
		if (entry->d_name[0] == '.') continue;
		const char* ext = extension_of(entry->d_name);
		if (extension_is(ext, "cue") || extension_is(ext, "gdi") ||
				extension_is(ext, "ccd") || extension_is(ext, "mds")) {
			found = 1;
			break;
		}
	}
	closedir(dir);
	return found;
}

static int is_ignored_extension(const char* ext) {
	static const char* ignored[] = {
		"sav", "srm", "rtc", "state", "st0", "st1", "st2", "st3",
		"st4", "st5", "st6", "st7", "st8", "st9", "txt", "json",
		"png", "jpg", "jpeg", "bmp", "gif", "cht", "xml", "db", "log",
		"cfg", "ini", "keep", "bak", "tmp", "part",
		NULL
	};
	for (int i = 0; ignored[i]; i++) {
		if (extension_is(ext, ignored[i])) return 1;
	}
	return 0;
}

static int is_cartridge_extension(const char* ext) {
	static const char* cartridge[] = {
		"gba", "gbc", "gb", "sfc", "smc", "fig", "mgd", "swc", "nes",
		"fds", "md", "gen", "smd", "sms", "gg", "32x", "pce", "sgx",
		"vb", "n64", "z64", "v64", "ngp", "ngc", "ws", "wsc", "a26",
		"a52", "a78", "lnx", "col", "rom", "c64", "prg", "d64", "t64",
		"adf", "dsk", "min", "p8", "nds", NULL
	};
	for (int i = 0; cartridge[i]; i++) {
		if (extension_is(ext, cartridge[i])) return 1;
	}
	return 0;
}

static int is_rom_candidate(const char* directory, const char* filename, int dir_has_m3u) {
	if (!filename || filename[0] == '.') return 0;
	const char* ext = extension_of(filename);
	if (!ext[0] || is_ignored_extension(ext)) return 0;

	if (dir_has_m3u) {
		// A directory with one or more playlists is treated as disc images;
		// scrape the playlist rather than every track beside it.
		return extension_is(ext, "m3u");
	}
	if (extension_is(ext, "m3u")) return 1;
	if (extension_is(ext, "gdi")) return 1;
	if (extension_is(ext, "cue")) return !same_base_has_gdi(directory, filename);
	if (extension_is(ext, "bin")) {
		// Track dumps are represented by their cue/gdi/ccd/mds descriptor.
		if (same_base_has_cue(directory, filename)) return 0;
		if (same_base_has_gdi(directory, filename)) return 0;
		return !directory_has_descriptor(directory);
	}
	if (extension_is(ext, "chd") || extension_is(ext, "iso") ||
			extension_is(ext, "pbp") || extension_is(ext, "ccd") ||
			extension_is(ext, "img") || extension_is(ext, "cdi") ||
			extension_is(ext, "cso") || extension_is(ext, "mdf") ||
			extension_is(ext, "mds") || extension_is(ext, "nrg")) return 1;
	if (extension_is(ext, "zip") || extension_is(ext, "7z")) return 1;
	return is_cartridge_extension(ext);
}

static void extract_suffix(const char* folder, char* suffix, size_t suffix_size) {
	suffix[0] = '\0';
	const char* open = strrchr(folder, '(');
	if (!open) return;
	const char* close = strrchr(open, ')');
	if (!close || close <= open + 1) return;
	size_t len = (size_t)(close - open - 1);
	if (len >= suffix_size) len = suffix_size - 1;
	memcpy(suffix, open + 1, len);
	suffix[len] = '\0';
	trim_string(suffix);
}

static int system_id_for_folder(const char* folder) {
	char suffix[32];
	extract_suffix(folder, suffix, sizeof(suffix));
	if (suffix[0]) {
		for (int i = 0; system_suffixes[i].suffix; i++) {
			if (!strcasecmp(suffix, system_suffixes[i].suffix)) return system_suffixes[i].system_id;
		}
	}

	char lowered[SC_PATH_MAX];
	snprintf(lowered, sizeof(lowered), "%s", folder);
	lowercase(lowered);
	for (int i = 0; system_hints[i].text; i++) {
		if (strstr(lowered, system_hints[i].text)) return system_hints[i].system_id;
	}
	return -1;
}

static int matches_filter(const char* folder, const char* filter) {
	if (!filter || !filter[0]) return 1;
	if (!strcasecmp(folder, filter)) return 1;
	char suffix[32];
	extract_suffix(folder, suffix, sizeof(suffix));
	if (suffix[0] && !strcasecmp(suffix, filter)) return 1;
	char lowered_folder[SC_PATH_MAX];
	char lowered_filter[256];
	snprintf(lowered_folder, sizeof(lowered_folder), "%s", folder);
	snprintf(lowered_filter, sizeof(lowered_filter), "%s", filter);
	lowercase(lowered_folder);
	lowercase(lowered_filter);
	return strstr(lowered_folder, lowered_filter) != NULL;
}

static int should_hash(const char* ext) {
	if (extension_is(ext, "cue") || extension_is(ext, "m3u") ||
			extension_is(ext, "gdi") || extension_is(ext, "chd") ||
			extension_is(ext, "pbp") || extension_is(ext, "iso") ||
			extension_is(ext, "ccd") || extension_is(ext, "img") ||
			extension_is(ext, "cdi") || extension_is(ext, "cso") ||
			extension_is(ext, "mdf") || extension_is(ext, "mds") ||
			extension_is(ext, "nrg") || extension_is(ext, "zip") ||
			extension_is(ext, "7z")) return 0;
	return is_cartridge_extension(ext) || extension_is(ext, "bin");
}

static void digest_hex(const unsigned char* digest, int length, char* out) {
	for (int i = 0; i < length; i++) sprintf(out + i * 2, "%02x", digest[i]);
	out[length * 2] = '\0';
}

static int hash_file(const char* path, char* crc_out, char* md5_out, char* sha1_out) {
	FILE* file = fopen(path, "rb");
	if (!file) return -1;

	EVP_MD_CTX* md5 = EVP_MD_CTX_new();
	EVP_MD_CTX* sha1 = EVP_MD_CTX_new();
	if (!md5 || !sha1 || EVP_DigestInit_ex(md5, EVP_md5(), NULL) != 1 ||
			EVP_DigestInit_ex(sha1, EVP_sha1(), NULL) != 1) {
		if (md5) EVP_MD_CTX_free(md5);
		if (sha1) EVP_MD_CTX_free(sha1);
		fclose(file);
		return -1;
	}

	unsigned long crc = crc32(0L, Z_NULL, 0);
	unsigned char buffer[64 * 1024];
	size_t read;
	while ((read = fread(buffer, 1, sizeof(buffer), file)) > 0) {
		crc = crc32(crc, buffer, (uInt)read);
		EVP_DigestUpdate(md5, buffer, read);
		EVP_DigestUpdate(sha1, buffer, read);
	}
	int failed = ferror(file);
	fclose(file);

	unsigned char md5_digest[EVP_MAX_MD_SIZE];
	unsigned char sha1_digest[EVP_MAX_MD_SIZE];
	unsigned int md5_len = 0;
	unsigned int sha1_len = 0;
	EVP_DigestFinal_ex(md5, md5_digest, &md5_len);
	EVP_DigestFinal_ex(sha1, sha1_digest, &sha1_len);
	EVP_MD_CTX_free(md5);
	EVP_MD_CTX_free(sha1);

	if (failed) return -1;
	sprintf(crc_out, "%08lx", crc);
	digest_hex(md5_digest, (int)md5_len, md5_out);
	digest_hex(sha1_digest, (int)sha1_len, sha1_out);
	return 0;
}

static void iso8601_now(char* out, size_t out_size) {
	time_t now = time(NULL);
	struct tm utc;
	gmtime_r(&now, &utc);
	strftime(out, out_size, "%Y-%m-%dT%H:%M:%SZ", &utc);
}

static void json_write_string(FILE* file, const char* text) {
	fputc('"', file);
	if (text) {
		for (const unsigned char* p = (const unsigned char*)text; *p; p++) {
			switch (*p) {
				case '"': fputs("\\\"", file); break;
				case '\\': fputs("\\\\", file); break;
				case '\b': fputs("\\b", file); break;
				case '\f': fputs("\\f", file); break;
				case '\n': fputs("\\n", file); break;
				case '\r': fputs("\\r", file); break;
				case '\t': fputs("\\t", file); break;
				default:
					if (*p < 0x20) fprintf(file, "\\u%04x", *p);
					else fputc(*p, file);
					break;
			}
		}
	}
	fputc('"', file);
}

static void json_indent(FILE* file, int depth) {
	for (int i = 0; i < depth; i++) fputs("  ", file);
}

static int write_metadata(const char* media_dir, const char* base,
		const ScrapeContext* context, const char* rom_path, uint64_t rom_size,
		const char* crc, const char* md5, const char* sha1,
		const SC_Game* game, const char* const* media_files, int media_count,
		const char* status) {
	char metadata_path[SC_PATH_MAX];
	snprintf(metadata_path, sizeof(metadata_path), "%s/%s.json", media_dir, base);
	char temp_path[SC_PATH_MAX];
	snprintf(temp_path, sizeof(temp_path), "%s.tmp", metadata_path);
	FILE* file = fopen(temp_path, "w");
	if (!file) return -1;

	char timestamp[32];
	iso8601_now(timestamp, sizeof(timestamp));
	const char* filename = baseName(rom_path);

	fputs("{\n", file);
	json_indent(file, 1); fputs("\"schemaVersion\": 1,\n", file);
	json_indent(file, 1); fputs("\"source\": \"screenscraper\",\n", file);
	json_indent(file, 1); fputs("\"scrapedAt\": ", file); json_write_string(file, timestamp); fputs(",\n", file);
	json_indent(file, 1); fputs("\"cacheKey\": ", file);
	char cache_key[SC_PATH_MAX + 32];
	snprintf(cache_key, sizeof(cache_key), "%s/%s", context->folder, filename);
	json_write_string(file, cache_key); fputs(",\n", file);

	json_indent(file, 1); fputs("\"system\": {\n", file);
	json_indent(file, 2); fputs("\"id\": ", file); fprintf(file, "%d", context->system_id); fputs(",\n", file);
	json_indent(file, 2); fputs("\"folder\": ", file); json_write_string(file, context->folder); fputs("\n", file);
	json_indent(file, 1); fputs("},\n", file);

	json_indent(file, 1); fputs("\"rom\": {\n", file);
	json_indent(file, 2); fputs("\"file\": ", file); json_write_string(file, filename); fputs(",\n", file);
	json_indent(file, 2); fprintf(file, "\"size\": %llu,\n", (unsigned long long)rom_size);
	json_indent(file, 2); fputs("\"crc32\": ", file); json_write_string(file, crc); fputs(",\n", file);
	json_indent(file, 2); fputs("\"md5\": ", file); json_write_string(file, md5); fputs(",\n", file);
	json_indent(file, 2); fputs("\"sha1\": ", file); json_write_string(file, sha1); fputs("\n", file);
	json_indent(file, 1); fputs("},\n", file);

	json_indent(file, 1); fputs("\"match\": {\n", file);
	json_indent(file, 2); fputs("\"status\": ", file); json_write_string(file, status); fputs(",\n", file);
	if (game && !strcmp(status, "matched")) {
		json_indent(file, 2); fprintf(file, "\"gameId\": %d,\n", game->game_id);
		json_indent(file, 2); fprintf(file, "\"romId\": %d,\n", game->rom_id);
		json_indent(file, 2); fputs("\"matchedBy\": ", file); json_write_string(file, game->matched_by); fputs("\n", file);
	}
	else {
		json_indent(file, 2); fputs("\"gameId\": null,\n", file);
		json_indent(file, 2); fputs("\"romId\": null,\n", file);
		json_indent(file, 2); fputs("\"matchedBy\": null\n", file);
	}
	json_indent(file, 1); fputs("},\n", file);

	if (game && !strcmp(status, "matched")) {
		json_indent(file, 1); fputs("\"game\": {\n", file);
		json_indent(file, 2); fputs("\"title\": ", file); json_write_string(file, game->title); fputs(",\n", file);
		json_indent(file, 2); fputs("\"titleRegion\": ", file); json_write_string(file, game->title_region); fputs(",\n", file);
		json_indent(file, 2); fputs("\"releaseDate\": ", file); json_write_string(file, game->release_date); fputs(",\n", file);
		json_indent(file, 2); fputs("\"releaseRegion\": ", file); json_write_string(file, game->release_region); fputs(",\n", file);
		json_indent(file, 2); fputs("\"developer\": ", file); json_write_string(file, game->developer); fputs(",\n", file);
		json_indent(file, 2); fputs("\"publisher\": ", file); json_write_string(file, game->publisher); fputs(",\n", file);
		json_indent(file, 2); fputs("\"players\": ", file); json_write_string(file, game->players); fputs(",\n", file);
		json_indent(file, 2); fputs("\"rating\": ", file); json_write_string(file, game->rating); fputs(",\n", file);
		json_indent(file, 2); fputs("\"genres\": [", file);
		for (int i = 0; i < game->genre_count; i++) {
			if (i) fputs(", ", file);
			json_write_string(file, game->genres[i]);
		}
		fputs("],\n", file);
		json_indent(file, 2); fputs("\"synopsis\": ", file); json_write_string(file, game->synopsis); fputs(",\n", file);
		json_indent(file, 2); fputs("\"synopsisLanguage\": ", file); json_write_string(file, game->synopsis_language); fputs("\n", file);
		json_indent(file, 1); fputs("},\n", file);

		json_indent(file, 1); fputs("\"media\": [", file);
		for (int i = 0; i < media_count; i++) {
			const SC_Media* media = &game->media[i];
			if (i) fputc(',', file);
			fputs("\n", file);
			json_indent(file, 2); fputs("{ \"type\": \"support-2D\", \"region\": ", file);
			json_write_string(file, media->region);
			fprintf(file, ", \"disc\": %d, \"format\": ", media->index);
			json_write_string(file, media->format[0] ? media->format : "png");
			fputs(", \"file\": ", file);
			json_write_string(file, media_files[i] ? media_files[i] : "");
			fputs(", \"crc32\": ", file);
			json_write_string(file, media->crc32);
			fputs(", \"md5\": ", file);
			json_write_string(file, media->md5);
			fputs(", \"sha1\": ", file);
			json_write_string(file, media->sha1);
			fputs(" }", file);
		}
		if (media_count) {
			fputs("\n", file);
			json_indent(file, 1);
		}
		fputs("]\n", file);
	}
	else {
		json_indent(file, 1); fputs("\"game\": null\n", file);
	}
	fputs("}\n", file);

	if (fclose(file) != 0) {
		unlink(temp_path);
		return -1;
	}
	if (rename(temp_path, metadata_path) != 0) {
		unlink(temp_path);
		return -1;
	}
	return 0;
}

static int metadata_is_not_found(const char* path) {
	FILE* file = fopen(path, "r");
	if (!file) return 0;
	char buffer[4096];
	size_t read = fread(buffer, 1, sizeof(buffer) - 1, file);
	fclose(file);
	buffer[read] = '\0';
	return strstr(buffer, "\"status\": \"not_found\"") != NULL;
}

static int has_support_image(const char* media_dir, const char* base) {
	DIR* dir = opendir(media_dir);
	if (!dir) return 0;
	char prefix[SC_PATH_MAX];
	snprintf(prefix, sizeof(prefix), "%s.support", base);
	int found = 0;
	struct dirent* entry;
	while ((entry = readdir(dir)) != NULL) {
		if (strncmp(entry->d_name, prefix, strlen(prefix)) == 0 &&
				extension_is(extension_of(entry->d_name), "png")) {
			found = 1;
			break;
		}
	}
	closedir(dir);
	return found;
}

static int png_file_valid(const char* path) {
	FILE* file = fopen(path, "rb");
	if (!file) return 0;
	unsigned char header[8];
	size_t read = fread(header, 1, sizeof(header), file);
	fclose(file);
	static const unsigned char signature[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
	return read == sizeof(header) && memcmp(header, signature, sizeof(signature)) == 0;
}

static int download_support_images(ScrapeContext* context, const char* directory,
		const char* base, const SC_Game* game, char** media_files, int max_files) {
	int downloaded = 0;
	int single = game->media_count == 1;
	for (int i = 0; i < game->media_count && i < max_files; i++) {
		const SC_Media* media = &game->media[i];
		if (media->format[0] && strcasecmp(media->format, "png") != 0) {
			if (context->options.verbose) {
				printf("  support %d: skipped %s format\n", i + 1, media->format);
			}
			continue;
		}
		char filename[SC_PATH_MAX];
		if (single) {
			snprintf(filename, sizeof(filename), "%s.support.png", base);
		}
		else {
			int index = media->index > 0 ? media->index : i + 1;
			snprintf(filename, sizeof(filename), "%s.support-%d.png", base, index);
		}
		char destination[SC_PATH_MAX];
		snprintf(destination, sizeof(destination), "%s/%s", directory, filename);
		char error[256];
		if (SC_download(media->url, destination, error, sizeof(error)) != 0) {
			printf("  support %d: %s\n", i + 1, error);
			context->stats.errors++;
			continue;
		}
		if (!png_file_valid(destination)) {
			unlink(destination);
			printf("  support %d: downloaded file was not a PNG\n", i + 1);
			context->stats.errors++;
			continue;
		}
		media_files[i] = strdup(filename);
		downloaded++;
		context->stats.images++;
		if (context->options.verbose) printf("  support %d -> %s\n", i + 1, filename);
	}
	return downloaded;
}

static void report_not_found(const ScrapeContext* context, const char* path) {
	printf("  not found: %s\n", baseName(path));
}

static void scrape_file(ScrapeContext* context, const char* path) {
	if (context->options.limit > 0 && context->stats.scanned >= context->options.limit) return;
	context->stats.scanned++;

	char directory[SC_PATH_MAX];
	char copy[SC_PATH_MAX];
	snprintf(copy, sizeof(copy), "%s", path);
	char* slash = strrchr(copy, '/');
	if (slash) {
		*slash = '\0';
		snprintf(directory, sizeof(directory), "%s", copy);
	}
	else {
		snprintf(directory, sizeof(directory), "%s", ROMS_PATH);
	}

	const char* filename = baseName(path);
	char base[SC_PATH_MAX];
	make_base_name(filename, base, sizeof(base));
	char media_dir[SC_PATH_MAX];
	if (ensure_media_dir(directory, media_dir, sizeof(media_dir)) != 0) {
		printf("  error: cannot create .media in %s\n", directory);
		context->stats.errors++;
		return;
	}

	char metadata_path[SC_PATH_MAX];
	snprintf(metadata_path, sizeof(metadata_path), "%s/%s.json", media_dir, base);
	if (!context->options.force && file_exists(metadata_path) &&
			(context->options.no_media || metadata_is_not_found(metadata_path) ||
				has_support_image(media_dir, base))) {
		context->stats.skipped++;
		if (context->options.verbose) printf("  skip: %s\n", filename);
		return;
	}

	if (context->options.dry_run) {
		printf("  would scrape: %s\n", filename);
		return;
	}

	struct stat st;
	uint64_t size = 0;
	if (stat(path, &st) == 0) size = (uint64_t)st.st_size;
	const char* ext = extension_of(filename);

	char crc[16] = {0};
	char md5[40] = {0};
	char sha1[48] = {0};
	int hashed = 0;
	if (should_hash(ext) && size > 0 && size <= SC_HASH_LIMIT) {
		if (context->options.verbose) printf("  hashing %s\n", filename);
		if (hash_file(path, crc, md5, sha1) == 0) hashed = 1;
	}

	uint64_t lookup_size = size;
	if (extension_is(ext, "cue") || extension_is(ext, "m3u") ||
			extension_is(ext, "ccd") || extension_is(ext, "gdi") ||
			extension_is(ext, "mds")) lookup_size = 0;

	SC_Game game;
	memset(&game, 0, sizeof(game));
	char error[256];
	printf("scraping %s\n", path);
	int result = SC_lookup(&context->credentials, context->system_id, filename,
		lookup_size, hashed ? crc : NULL, hashed ? md5 : NULL, hashed ? sha1 : NULL,
		&game, error, sizeof(error));

	if (result < 0) {
		printf("  error: %s\n", error);
		context->stats.errors++;
		return;
	}
	if (result == 1) {
		write_metadata(media_dir, base, context, path, size, crc, md5, sha1,
			NULL, NULL, 0, "not_found");
		report_not_found(context, path);
		context->stats.not_found++;
		return;
	}

	if (game.title[0]) printf("  matched: %s (%d)\n", game.title, game.game_id);
	else printf("  matched: game %d\n", game.game_id);

	char* media_files[SC_MAX_MEDIA];
	memset(media_files, 0, sizeof(media_files));
	int downloaded = 0;
	if (!context->options.no_media && game.media_count > 0) {
		downloaded = download_support_images(context, media_dir, base, &game, media_files, SC_MAX_MEDIA);
	}
	else if (game.media_count == 0) {
		printf("  no support-2D media in response\n");
	}

	if (write_metadata(media_dir, base, context, path, size, crc, md5, sha1,
			&game, (const char* const*)media_files, game.media_count, "matched") != 0) {
		printf("  error: could not write metadata\n");
		context->stats.errors++;
	}

	for (int i = 0; i < SC_MAX_MEDIA; i++) free(media_files[i]);
	context->stats.matched++;
	(void)downloaded;
}

static void scan_directory(ScrapeContext* context, const char* directory) {
	DIR* dir = opendir(directory);
	if (!dir) return;

	int has_m3u = directory_has_m3u(directory);
	struct dirent* entry;
	while ((entry = readdir(dir)) != NULL) {
		if (entry->d_name[0] == '.') continue;
		if (!strcmp(entry->d_name, "media")) continue;
		char path[SC_PATH_MAX];
		snprintf(path, sizeof(path), "%s/%s", directory, entry->d_name);
		struct stat st;
		if (stat(path, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			scan_directory(context, path);
			continue;
		}
		if (!S_ISREG(st.st_mode)) continue;
		if (!is_rom_candidate(directory, entry->d_name, has_m3u)) continue;
		if (context->options.limit > 0 && context->stats.scanned >= context->options.limit) {
			closedir(dir);
			return;
		}
		scrape_file(context, path);
	}
	closedir(dir);
}

static void print_usage(const char* program) {
	printf("Usage: %s [options]\n", program);
	printf("  --system <folder|suffix>  only scrape one system\n");
	printf("  --force                   re-scrape existing metadata\n");
	printf("  --no-media                metadata only, no images\n");
	printf("  --dry-run                 list matching ROMs without network calls\n");
	printf("  --limit <n>               stop after n ROMs\n");
	printf("  --credentials <path>      ScreenScraper credentials file\n");
	printf("  --verbose                 show hashes and image names\n");
	printf("\nCredentials file: devid=... devpassword=... [ssid=... sspassword=...]\n");
	printf("Default path: %s\n", SC_CREDENTIALS_FILE);
}

int main(int argc, char** argv) {
	// The tool UI streams this process through a pipe. Without line buffering,
	// stdio would hold progress lines until the buffer filled or the process
	// exited, making the on-device progress screen look frozen.
	setvbuf(stdout, NULL, _IOLBF, 0);
	Options options;
	memset(&options, 0, sizeof(options));
	options.credentials_path = SC_CREDENTIALS_FILE;

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
			print_usage(argv[0]);
			return 0;
		}
		else if (!strcmp(argv[i], "--force")) options.force = 1;
		else if (!strcmp(argv[i], "--no-media")) options.no_media = 1;
		else if (!strcmp(argv[i], "--dry-run")) options.dry_run = 1;
		else if (!strcmp(argv[i], "--verbose")) options.verbose = 1;
		else if (!strcmp(argv[i], "--system") && i + 1 < argc) options.system_filter = argv[++i];
		else if (!strcmp(argv[i], "--credentials") && i + 1 < argc) options.credentials_path = argv[++i];
		else if (!strcmp(argv[i], "--limit") && i + 1 < argc) options.limit = atoi(argv[++i]);
		else {
			fprintf(stderr, "unknown option: %s\n", argv[i]);
			print_usage(argv[0]);
			return 2;
		}
	}

	ScrapeContext context;
	memset(&context, 0, sizeof(context));
	context.options = options;
	if (SC_load_credentials(options.credentials_path, &context.credentials) != 0) {
		fprintf(stderr, "ScreenScraper credentials not found or incomplete: %s\n", options.credentials_path);
		if (!options.dry_run) return 1;
	}

	DIR* roms = opendir(ROMS_PATH);
	if (!roms) {
		fprintf(stderr, "cannot open %s\n", ROMS_PATH);
		return 1;
	}

	struct dirent* entry;
	while ((entry = readdir(roms)) != NULL) {
		if (entry->d_name[0] == '.') continue;
		char folder_path[SC_PATH_MAX];
		snprintf(folder_path, sizeof(folder_path), "%s/%s", ROMS_PATH, entry->d_name);
		struct stat st;
		if (stat(folder_path, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
		if (!matches_filter(entry->d_name, options.system_filter)) continue;

		int system_id = system_id_for_folder(entry->d_name);
		if (system_id < 0) {
			if (options.verbose) printf("skip system (unmapped): %s\n", entry->d_name);
			continue;
		}

		snprintf(context.folder, sizeof(context.folder), "%s", entry->d_name);
		context.system_id = system_id;
		if (options.verbose) printf("system: %s -> ScreenScraper %d\n", entry->d_name, system_id);
		scan_directory(&context, folder_path);
	}
	closedir(roms);

	printf("\nSummary: scanned %d, matched %d, not found %d, skipped %d, images %d, errors %d\n",
		context.stats.scanned, context.stats.matched, context.stats.not_found,
		context.stats.skipped, context.stats.images, context.stats.errors);
	return context.stats.errors ? 1 : 0;
}
