/*
 * Scraper tool UI for NextUI.
 *
 * A small Neo-styled front end for the headless ScreenScraper backend. It lists
 * the ROM folders on the card and runs `scraper.elf` as a child process so the
 * network work never blocks input or rendering. The child's output is streamed
 * into the progress screen.
 */

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <msettings.h>

#include "defines.h"
#include "api.h"
#include "utils.h"
#include "config.h"
#include "neo.h"
#include "sc_builtin.h"

#define SCRAPER_PATH SYSTEM_PATH "/bin/scraper.elf"
#define SCRAPER_CREDENTIALS SHARED_USERDATA_PATH "/screenscraper.txt"
#define CREDENTIALS_HELP "Request dev keys at screenscraper.fr"
#define MAX_TARGETS 40
#define VISIBLE_GAMES 5

typedef struct {
	char label[160];
	char filter[64];
	int roms;
} ScrapeTarget;

typedef struct {
	char label[200];
	int state; // 0 = upcoming, 1 = active, 2 = done
	int progress;
} ScrapeGame;

typedef enum {
	UI_MAIN,
	UI_CONFIRM,
	UI_SETUP,
	UI_RUNNING,
	UI_DONE,
} UiState;

static SDL_Surface* screen;
static ScrapeTarget targets[MAX_TARGETS];
static int target_count;
static int selected;
static int scroll;
static NEO_Shake list_shake;
static UiState state = UI_MAIN;

static char notice[256];
static int notice_ok;
static char last_target_label[200];
static char line_buffer[2048];
static int line_length;

static ScrapeGame* games;
static int game_count;
static int game_capacity;
static int active_game;
static int has_active;
static int done_games;
static int result_matched;
static int result_not_found;
static int result_skipped;
static int result_errors;
static int have_summary;
static int summary_scanned;
static int summary_matched;
static int summary_not_found;
static int summary_skipped;
static int summary_images;
static int summary_errors;

static pid_t child_pid = -1;
static int child_fd = -1;
static int child_canceled;
static int child_exit_code;
static int child_reaped;

static void set_notice(const char* text) {
	notice_ok = 0;
	snprintf(notice, sizeof(notice), "%s", text ? text : "");
}

static void set_notice_ok(const char* text) {
	notice_ok = 1;
	snprintf(notice, sizeof(notice), "%s", text ? text : "");
}

typedef enum {
	CREDENTIALS_MISSING,
	CREDENTIALS_INCOMPLETE,
	CREDENTIALS_BUILTIN,
	CREDENTIALS_OK,
} CredentialsState;

static CredentialsState credentials_status = CREDENTIALS_MISSING;

static int has_value(const char* text) {
	while (text && *text) {
		if (!isspace((unsigned char)*text)) return 1;
		text++;
	}
	return 0;
}

static CredentialsState credentials_state(void) {
	FILE* file = fopen(SCRAPER_CREDENTIALS, "r");
	if (!file) {
#if SC_HAS_BUILTIN_CREDENTIALS
		return CREDENTIALS_BUILTIN;
#else
		return CREDENTIALS_MISSING;
#endif
	}

	char devid[256] = "";
	char devpassword[256] = "";
	char line[512];
	while (fgets(line, sizeof(line), file)) {
		char* text = line;
		if (text[0] && text[1] && text[2] &&
				(unsigned char)text[0] == 0xEF &&
				(unsigned char)text[1] == 0xBB &&
				(unsigned char)text[2] == 0xBF) {
			text += 3;
		}
		while (*text == ' ' || *text == '\t') text++;
		if (!*text || *text == '#' || *text == '\r' || *text == '\n') continue;

		char* equals = strchr(text, '=');
		if (!equals) continue;
		*equals = '\0';
		char* key = text;
		char* value = equals + 1;
		char* end = key + strlen(key);
		while (end > key && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
		while (*value == ' ' || *value == '\t') value++;
		end = value + strlen(value);
		while (end > value && (end[-1] == ' ' || end[-1] == '\t' ||
				end[-1] == '\r' || end[-1] == '\n')) {
			*--end = '\0';
		}
		size_t length = strlen(value);
		if (length >= 2 && ((value[0] == '"' && value[length - 1] == '"') ||
				(value[0] == '\'' && value[length - 1] == '\''))) {
			value[length - 1] = '\0';
			value++;
		}
		if (!strcasecmp(key, "devid")) snprintf(devid, sizeof(devid), "%s", value);
		else if (!strcasecmp(key, "devpassword")) snprintf(devpassword, sizeof(devpassword), "%s", value);
	}
	fclose(file);

	if (has_value(devid) && has_value(devpassword)) return CREDENTIALS_OK;
#if SC_HAS_BUILTIN_CREDENTIALS
	return CREDENTIALS_BUILTIN;
#else
	return CREDENTIALS_INCOMPLETE;
#endif
}

// Create the editable credentials file if it is missing. Release builds may
// compile in app credentials; the template still lets users add their account
// or override the developer pair.
static void ensure_credentials_template(void) {
	if (exists(SCRAPER_CREDENTIALS)) return;

	mkdir(SDCARD_PATH "/.userdata", 0755);
	mkdir(SHARED_USERDATA_PATH, 0755);

	FILE* file = fopen(SCRAPER_CREDENTIALS, "w");
	if (!file) return;
	if (SC_HAS_BUILTIN_CREDENTIALS) {
		fputs(
			"# NBUI includes app developer credentials; no keys are required.\n"
			"# Optional: add your own ScreenScraper account for a higher limit.\n"
			"ssid=\n"
			"sspassword=\n"
			"\n"
			"# Optional: override the built-in developer credentials.\n"
			"devid=\n"
			"devpassword=\n"
			"softname=NBUI-Scraper\n",
			file);
	}
	else {
		fputs(
			"# ScreenScraper credentials for the Scraper tool.\n"
			"# These are YOUR OWN developer credentials; they are not included with NBUI.\n"
			"# Request developer access in the ScreenScraper forum:\n"
			"# https://www.screenscraper.fr/forumsujets.php?frub=12\n"
			"devid=\n"
			"devpassword=\n"
			"softname=NBUI-Scraper\n"
			"\n"
			"# Optional: your own ScreenScraper account raises the request limit.\n"
			"ssid=\n"
			"sspassword=\n",
			file);
	}
	fclose(file);
}

static void fit_text(TTF_Font* font, const char* in, char* out, int maxw) {
	if (!in) {
		out[0] = '\0';
		return;
	}
	if (NEO_text_width(font, in) <= maxw) {
		snprintf(out, 256, "%s", in);
		return;
	}
	char tmp[256];
	snprintf(tmp, sizeof(tmp), "%s", in);
	int ell = NEO_text_width(font, "...");
	int len = (int)strlen(tmp);
	while (len > 0) {
		tmp[len] = '\0';
		if (NEO_text_width(font, tmp) + ell <= maxw) break;
		len--;
	}
	strncat(tmp, "...", sizeof(tmp) - strlen(tmp) - 1);
	snprintf(out, 256, "%s", tmp);
}

static int is_hidden(const char* name) {
	return !name || !name[0] || name[0] == '.';
}

static const char* name_extension(const char* name) {
	const char* dot = strrchr(name, '.');
	return dot && dot[1] ? dot + 1 : "";
}

static int extension_in(const char* ext, const char* const* list) {
	for (int i = 0; list[i]; i++) {
		if (!strcasecmp(ext, list[i])) return 1;
	}
	return 0;
}

static int same_base_ext_exists(const char* directory, const char* filename, const char* wanted) {
	char copy[1024];
	snprintf(copy, sizeof(copy), "%s", filename);
	char* dot = strrchr(copy, '.');
	if (dot) *dot = '\0';
	char path[1024];
	snprintf(path, sizeof(path), "%s/%s.%s", directory, copy, wanted);
	return exists(path);
}

static int directory_has_extension(const char* directory, const char* const* list) {
	DIR* dir = opendir(directory);
	if (!dir) return 0;
	int found = 0;
	struct dirent* entry;
	while ((entry = readdir(dir)) != NULL) {
		if (is_hidden(entry->d_name)) continue;
		const char* ext = name_extension(entry->d_name);
		if (extension_in(ext, list)) {
			found = 1;
			break;
		}
	}
	closedir(dir);
	return found;
}

static int count_candidate(const char* directory, const char* name,
		int dir_has_m3u, int dir_has_descriptor) {
	const char* ext = name_extension(name);
	if (!ext[0]) return 0;

	static const char* ignored[] = {
		"sav", "srm", "rtc", "state", "st0", "st1", "st2", "st3",
		"st4", "st5", "st6", "st7", "st8", "st9", "txt", "json",
		"png", "jpg", "jpeg", "bmp", "gif", "cht", "xml", "db", "log",
		"cfg", "ini", "keep", "bak", "tmp", "part", NULL
	};
	static const char* cartridge[] = {
		"gba", "gbc", "gb", "sfc", "smc", "fig", "mgd", "swc", "nes",
		"fds", "md", "gen", "smd", "sms", "gg", "32x", "pce", "sgx",
		"vb", "n64", "z64", "v64", "ngp", "ngc", "ws", "wsc", "a26",
		"a52", "a78", "lnx", "col", "rom", "c64", "prg", "d64", "t64",
		"adf", "dsk", "min", "p8", "nds", NULL
	};
	static const char* disc[] = {
		"m3u", "cue", "gdi", "chd", "iso", "pbp", "ccd", "img",
		"cdi", "cso", "mdf", "mds", "nrg", "zip", "7z", NULL
	};

	if (extension_in(ext, ignored)) return 0;
	if (dir_has_m3u) return !strcasecmp(ext, "m3u");
	if (!strcasecmp(ext, "m3u")) return 1;
	if (!strcasecmp(ext, "gdi")) return 1;
	if (!strcasecmp(ext, "cue")) return !same_base_ext_exists(directory, name, "gdi");
	if (!strcasecmp(ext, "bin")) {
		if (same_base_ext_exists(directory, name, "cue")) return 0;
		if (same_base_ext_exists(directory, name, "gdi")) return 0;
		return !dir_has_descriptor;
	}
	if (extension_in(ext, disc)) return 1;
	return extension_in(ext, cartridge);
}

static int count_roms(const char* directory) {
	DIR* dir = opendir(directory);
	if (!dir) return 0;

	static const char* playlist_exts[] = { "m3u", NULL };
	static const char* descriptor_exts[] = { "cue", "gdi", "ccd", "mds", NULL };
	int has_m3u = directory_has_extension(directory, playlist_exts);
	int has_descriptor = directory_has_extension(directory, descriptor_exts);

	int count = 0;
	struct dirent* entry;
	while ((entry = readdir(dir)) != NULL) {
		if (is_hidden(entry->d_name) || !strcmp(entry->d_name, ".media")) continue;
		char path[1024];
		snprintf(path, sizeof(path), "%s/%s", directory, entry->d_name);
		struct stat st;
		if (stat(path, &st) != 0) continue;
		if (S_ISDIR(st.st_mode)) {
			count += count_roms(path);
			continue;
		}
		if (S_ISREG(st.st_mode) && count_candidate(directory, entry->d_name,
				has_m3u, has_descriptor)) {
			count++;
		}
	}
	closedir(dir);
	return count;
}

static void extract_filter(const char* folder, char* out, size_t out_size) {
	const char* open = strrchr(folder, '(');
	const char* close = open ? strrchr(open, ')') : NULL;
	if (open && close && close > open + 1) {
		size_t len = (size_t)(close - open - 1);
		if (len >= out_size) len = out_size - 1;
		memcpy(out, open + 1, len);
		out[len] = '\0';
	}
	else {
		snprintf(out, out_size, "%s", folder);
	}
}

static int compare_targets(const void* a, const void* b) {
	const ScrapeTarget* ta = a;
	const ScrapeTarget* tb = b;
	return strcasecmp(ta->label, tb->label);
}

static void load_targets(void) {
	target_count = 0;
	ScrapeTarget all;
	snprintf(all.label, sizeof(all.label), "All systems");
	all.filter[0] = '\0';
	all.roms = 0;
	targets[target_count++] = all;
	targets[0].roms = 0;

	DIR* dir = opendir(ROMS_PATH);
	if (dir) {
		struct dirent* entry;
		while ((entry = readdir(dir)) != NULL && target_count < MAX_TARGETS) {
			if (is_hidden(entry->d_name) || !strcmp(entry->d_name, ".media")) continue;
			char folder[1024];
			snprintf(folder, sizeof(folder), "%s/%s", ROMS_PATH, entry->d_name);
			struct stat st;
			if (stat(folder, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
			int roms = count_roms(folder);
			if (roms <= 0) continue;
			ScrapeTarget* target = &targets[target_count++];
			snprintf(target->label, sizeof(target->label), "%s", entry->d_name);
			extract_filter(entry->d_name, target->filter, sizeof(target->filter));
			target->roms = roms;
			targets[0].roms += roms;
		}
		closedir(dir);
	}
	if (target_count > 1) qsort(&targets[1], (size_t)target_count - 1, sizeof(ScrapeTarget), compare_targets);
}

static int cache_clear_failed = 0;

static int remove_cache_tree(const char* path) {
	struct stat st;
	if (lstat(path, &st) != 0 || !S_ISDIR(st.st_mode)) return 0;
	DIR* dir = opendir(path);
	if (!dir) return -1;
	int failed = 0;
	struct dirent* entry;
	while ((entry = readdir(dir)) != NULL) {
		if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
		char child[1024];
		snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
		struct stat child_st;
		if (lstat(child, &child_st) != 0) continue;
		if (S_ISDIR(child_st.st_mode)) {
			if (remove_cache_tree(child) != 0) failed = 1;
		}
		else if (unlink(child) != 0) {
			failed = 1;
		}
	}
	closedir(dir);
	if (rmdir(path) != 0) failed = 1;
	return failed ? -1 : 0;
}

static int clear_cache_in(const char* directory) {
	DIR* dir = opendir(directory);
	if (!dir) return 0;
	int removed = 0;
	struct dirent* entry;
	while ((entry = readdir(dir)) != NULL) {
		if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
		char path[1024];
		snprintf(path, sizeof(path), "%s/%s", directory, entry->d_name);
		struct stat st;
		if (lstat(path, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
		if (!strcmp(entry->d_name, ".media")) {
			if (remove_cache_tree(path) == 0) removed++;
			else cache_clear_failed = 1;
		}
		else {
			removed += clear_cache_in(path);
		}
	}
	closedir(dir);
	return removed;
}

static void clear_scraper_cache(void) {
	cache_clear_failed = 0;
	int removed = clear_cache_in(ROMS_PATH);
	if (cache_clear_failed) {
		set_notice("Could not clear all scraper cache folders.");
	}
	else if (removed > 0) {
		char msg[128];
		snprintf(msg, sizeof(msg), "Scraper cache cleared (%d %s).",
			removed, removed == 1 ? "folder" : "folders");
		set_notice_ok(msg);
	}
	else {
		set_notice_ok("Scraper cache was already empty.");
	}
	load_targets();
	if (selected >= target_count) selected = target_count > 0 ? target_count - 1 : 0;
	if (selected < 0) selected = 0;
	scroll = 0;
}

static void reset_scrape_state(void) {
	free(games);
	games = NULL;
	game_count = 0;
	game_capacity = 0;
	active_game = 0;
	has_active = 0;
	done_games = 0;
	result_matched = 0;
	result_not_found = 0;
	result_skipped = 0;
	result_errors = 0;
	have_summary = 0;
	summary_scanned = 0;
	summary_matched = 0;
	summary_not_found = 0;
	summary_skipped = 0;
	summary_images = 0;
	summary_errors = 0;
	line_length = 0;
	line_buffer[0] = '\0';
}

static void reserve_games(int capacity) {
	if (capacity <= game_capacity) return;
	int next = game_capacity ? game_capacity : 32;
	while (next < capacity) next *= 2;
	ScrapeGame* grown = realloc(games, sizeof(ScrapeGame) * (size_t)next);
	if (!grown) return;
	games = grown;
	game_capacity = next;
}

static void game_display_name(const char* path, char* out, size_t size) {
	const char* base = baseName(path ? path : "");
	char copy[256];
	snprintf(copy, sizeof(copy), "%s", base);
	char* dot = strrchr(copy, '.');
	if (dot && dot != copy && dot[1]) *dot = '\0';
	char* name = copy;
	trimSortingMeta(&name);
	snprintf(out, size, "%s", name[0] ? name : base);
}

static void append_game(const char* path) {
	reserve_games(game_count + 1);
	if (game_count >= game_capacity) return;
	ScrapeGame* game = &games[game_count];
	memset(game, 0, sizeof(*game));
	game_display_name(path, game->label, sizeof(game->label));
	game_count++;
}

static const char* skip_spaces(const char* text) {
	while (*text == ' ' || *text == '\t') text++;
	return text;
}

static void handle_event_line(const char* line) {
	if (!line || !line[0]) return;
	if (!strncmp(line, "@@plan ", 7)) {
		reserve_games(atoi(skip_spaces(line + 7)));
		return;
	}
	if (!strncmp(line, "@@item ", 7)) {
		const char* p = skip_spaces(line + 7);
		char* end = NULL;
		long index = strtol(p, &end, 10);
		if (end == p) return;
		p = skip_spaces(end);
		if (!*p) return;
		if (index >= 1 && index <= game_count) {
			game_display_name(p, games[index - 1].label, sizeof(games[index - 1].label));
		}
		else {
			append_game(p);
		}
		return;
	}
	if (!strncmp(line, "@@progress ", 11)) {
		const char* p = skip_spaces(line + 11);
		char* end = NULL;
		long index = strtol(p, &end, 10);
		if (end == p) return;
		p = skip_spaces(end);
		long percent = strtol(p, &end, 10);
		if (end == p) return;
		int slot = (int)index - 1;
		if (slot < 0 || slot >= game_count) return;
		ScrapeGame* game = &games[slot];
		game->state = 1;
		if (percent < 0) percent = 0;
		if (percent > 100) percent = 100;
		game->progress = (int)percent;
		active_game = slot;
		has_active = 1;
		return;
	}
	if (!strncmp(line, "@@done ", 7)) {
		const char* p = skip_spaces(line + 7);
		char* end = NULL;
		long index = strtol(p, &end, 10);
		if (end == p) return;
		p = skip_spaces(end);
		char result[32];
		snprintf(result, sizeof(result), "%s", p);
		int slot = (int)index - 1;
		if (slot < 0 || slot >= game_count) return;
		ScrapeGame* game = &games[slot];
		if (game->state != 2) {
			game->state = 2;
			done_games++;
			if (!strcmp(result, "matched")) result_matched++;
			else if (!strcmp(result, "not_found")) result_not_found++;
			else if (!strcmp(result, "skipped")) result_skipped++;
			else if (!strcmp(result, "error")) result_errors++;
		}
		game->progress = 100;
		if (has_active && active_game == slot && slot + 1 < game_count)
			active_game = slot + 1;
		return;
	}
	if (!strncmp(line, "@@summary ", 10)) {
		int scanned = 0, matched = 0, not_found = 0, skipped = 0, images = 0, errors = 0;
		if (sscanf(line + 10, "%d %d %d %d %d %d",
				&scanned, &matched, &not_found, &skipped, &images, &errors) == 6) {
			have_summary = 1;
			summary_scanned = scanned;
			summary_matched = matched;
			summary_not_found = not_found;
			summary_skipped = skipped;
			summary_images = images;
			summary_errors = errors;
		}
		return;
	}
	if (!strncmp(line, "@@error ", 8)) {
		set_notice(skip_spaces(line + 8));
	}
}

static void feed_output(const char* data, size_t length) {
	for (size_t i = 0; i < length; i++) {
		char c = data[i];
		if (c == '\n' || c == '\r') {
			if (line_length > 0) {
				line_buffer[line_length] = '\0';
				handle_event_line(line_buffer);
				line_length = 0;
			}
		}
		else if (line_length + 1 < (int)sizeof(line_buffer)) {
			line_buffer[line_length++] = c;
		}
	}
}

static void drain_child_output(void) {
	if (child_fd < 0) return;
	char buffer[512];
	for (;;) {
		ssize_t count = read(child_fd, buffer, sizeof(buffer));
		if (count > 0) feed_output(buffer, (size_t)count);
		else if (count == 0) {
			close(child_fd);
			child_fd = -1;
			break;
		}
		else {
			if (errno == EAGAIN || errno == EWOULDBLOCK) break;
			close(child_fd);
			child_fd = -1;
			break;
		}
	}
}

static void finish_child(void) {
	if (child_fd >= 0) {
		drain_child_output();
		close(child_fd);
		child_fd = -1;
	}
	if (!child_reaped && child_pid > 0) {
		int status = 0;
		pid_t result = waitpid(child_pid, &status, WNOHANG);
		if (result == child_pid || result < 0) {
			child_reaped = 1;
			child_exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
		}
	}
	if (child_reaped) {
		if (line_length > 0) {
			line_buffer[line_length] = '\0';
			handle_event_line(line_buffer);
			line_length = 0;
		}
		if (!child_canceled && !have_summary && !notice[0] && child_exit_code != 0)
			set_notice("Scraper exited unexpectedly.");
		state = UI_DONE;
		child_pid = -1;
	}
}

static void start_scrape(const ScrapeTarget* target) {
	reset_scrape_state();
	set_notice("");
	snprintf(last_target_label, sizeof(last_target_label), "%s", target->label);
	child_canceled = 0;
	child_exit_code = 0;
	child_reaped = 0;

	int pipe_fds[2];
	if (pipe(pipe_fds) != 0) {
		set_notice("Could not start scraper");
		state = UI_DONE;
		return;
	}

	pid_t pid = fork();
	if (pid < 0) {
		close(pipe_fds[0]);
		close(pipe_fds[1]);
		set_notice("Could not start scraper");
		state = UI_DONE;
		return;
	}
	if (pid == 0) {
		setpgid(0, 0);
		dup2(pipe_fds[1], STDOUT_FILENO);
		dup2(pipe_fds[1], STDERR_FILENO);
		close(pipe_fds[0]);
		close(pipe_fds[1]);
		if (target->filter[0]) {
			execl(SCRAPER_PATH, "scraper.elf", "--system", target->filter, "--events", NULL);
		}
		else {
			execl(SCRAPER_PATH, "scraper.elf", "--events", NULL);
		}
		_exit(127);
	}

	close(pipe_fds[1]);
	child_pid = pid;
	child_fd = pipe_fds[0];
	int flags = fcntl(child_fd, F_GETFL, 0);
	if (flags >= 0) fcntl(child_fd, F_SETFL, flags | O_NONBLOCK);
	state = UI_RUNNING;
}

static void stop_child(void) {
	if (child_pid > 0) {
		child_canceled = 1;
		kill(-child_pid, SIGTERM);
		kill(child_pid, SIGTERM);
	}
}

static void cleanup_child(void) {
	if (child_pid > 0) {
		kill(-child_pid, SIGKILL);
		kill(child_pid, SIGKILL);
		waitpid(child_pid, NULL, 0);
		child_pid = -1;
	}
	if (child_fd >= 0) {
		close(child_fd);
		child_fd = -1;
	}
}

static void draw_status_tags(int x, int y) {
	int h = SCALE1(12);
	int gap = SCALE1(3);
	int strength = PLAT_connectionStrength();
	int online = strength > SIGNAL_STRENGTH_OFF;
	x += NEO_tag(screen, font.label, online ? "WI-FI ON" : "NO WI-FI", x, y, h,
		NEO_color(online ? NEO_GREEN : NEO_RED)) + gap;

	const char* cred = "CREDENTIALS OK";
	uint32_t fill = NEO_color(NEO_GREEN);
	if (credentials_status == CREDENTIALS_MISSING) {
		cred = "CREDENTIALS MISSING";
		fill = NEO_color(NEO_RED);
	}
	else if (credentials_status == CREDENTIALS_INCOMPLETE) {
		cred = "CREDENTIALS INCOMPLETE";
		fill = NEO_color(NEO_YELLOW);
	}
	else if (credentials_status == CREDENTIALS_BUILTIN) {
		cred = "CREDENTIALS BUILT-IN";
		fill = NEO_color(NEO_GREEN);
	}
	NEO_tag(screen, font.label, cred, x, y, h, fill);
}

static void draw_target_row(int index, int y, int is_selected) {
	int pad = SCALE1(PADDING);
	SDL_Rect row = {pad, y, screen->w - pad * 2, NEO_ROW_H};
	TTF_Font* row_font = is_selected ? font.neoBold : font.neo;
	uint32_t text_color = NEO_color(is_selected ? NEO_ACCENT_INK : NEO_INK);

	char count[32];
	snprintf(count, sizeof(count), "%d", targets[index].roms);
	int count_w = NEO_text_width(font.label, count);
	int text_w = row.w - SCALE1(8) * 2 - count_w - SCALE1(6);
	char fitted[256];
	fit_text(row_font, targets[index].label, fitted, text_w);
	if (is_selected)
		NEO_card(screen, row, NEO_color(NEO_ROLE_SELECT),
			NEO_border_width(), NEO_shadow_offset());
	NEO_text(screen, row_font, fitted, row.x + SCALE1(8),
		row.y + (row.h - TTF_FontHeight(row_font)) / 2,
		0, text_color, -1);
	NEO_text(screen, font.label, count, row.x + row.w - SCALE1(8),
		row.y + (row.h - TTF_FontHeight(font.label)) / 2,
		0, NEO_color(is_selected ? NEO_ACCENT_INK : NEO_INK_SOFT), 1);
}

static void draw_main(int show_hints) {
	NEO_fill(screen, (SDL_Rect){0, 0, screen->w, screen->h}, NEO_color(NEO_BG));
	int pad = SCALE1(PADDING);
	int hardware_w = NEO_blitHardwareGroup(screen, 0);
	NEO_header(screen, "TOOL", "SCRAPER", screen->w - pad - hardware_w - SCALE1(12));

	int tag_h = SCALE1(12);
	int tag_y = pad + NEO_HEADER_H + SCALE1(4);
	draw_status_tags(pad, tag_y);

	int list_top = tag_y + tag_h + SCALE1(4);
	int content_bottom = screen->h - pad - NEO_HINT_H - SCALE1(6);
	int notice_h = TTF_FontHeight(font.label);
	int notice_y = content_bottom - notice_h;
	int online = PLAT_connectionStrength() > SIGNAL_STRENGTH_OFF;
	const char* warning = notice[0] ? notice : (!online ? "No Wi-Fi. Connect in Quick Menu." : NULL);
	int list_bottom = warning ? notice_y - SCALE1(2) : content_bottom;

	int rows = (list_bottom - list_top) / NEO_ROW_H;
	if (rows < 1) rows = 1;
	if (rows > 10) rows = 10;
	if (selected >= target_count) selected = target_count > 0 ? target_count - 1 : 0;
	if (selected < 0) selected = 0;
	scroll = NEO_list_scroll_start(selected, scroll, target_count, rows);

	int shake = NEO_shake_offset(&list_shake);
	for (int i = 0; i < rows; i++) {
		int index = scroll + i;
		if (index >= target_count) break;
		if (index == selected) continue;
		draw_target_row(index, list_top + i * NEO_ROW_H, 0);
	}
	if (selected >= scroll && selected < scroll + rows && selected < target_count)
		draw_target_row(selected, list_top + (selected - scroll) * NEO_ROW_H + shake, 1);

	if (warning) {
		char fitted[256];
		fit_text(font.label, warning, fitted, screen->w - pad * 2);
		uint32_t color = notice[0] && notice_ok ? NEO_color(NEO_GREEN) : NEO_color(NEO_RED);
		NEO_text(screen, font.label, fitted, pad, notice_y, 0, color, -1);
	}
	if (show_hints) {
		NEO_blitButtonGroup((char*[]){ "X","CLEAR CACHE", NULL }, 0, screen, 0);
		NEO_blitButtonGroup((char*[]){ "B","BACK", "Y","SETUP", "A","SCRAPE", NULL }, 1, screen, 1);
	}
}

static void draw_clear_confirm(void) {
	draw_main(0);
	NEO_fill_alpha(screen, (SDL_Rect){0, 0, screen->w, screen->h}, 0x00000088);
	int pad = SCALE1(PADDING);
	int inner = SCALE1(5);
	int card_w = MIN(screen->w - pad * 2, SCALE1(190));
	int tag_h = SCALE1(11);
	int title_h = TTF_FontHeight(font.neoBold);
	int body_h = TTF_FontHeight(font.label);
	int line_gap = SCALE1(2);
	const char* lines[] = {
		"Removes every .media folder under Roms:",
		"all scraped metadata and support artwork.",
		"Your ROMs and credentials are kept.",
		"Scrape again to rebuild from scratch."
	};
	int line_count = 4;
	int content_h = tag_h + SCALE1(3) + title_h + SCALE1(3) +
		line_count * body_h + (line_count - 1) * line_gap;
	int card_h = content_h + inner * 2;
	SDL_Rect card = {(screen->w - card_w) / 2, (screen->h - card_h) / 2, card_w, card_h};
	NEO_card(screen, card, NEO_color(NEO_PAPER), NEO_border_width(), NEO_shadow_offset());
	int x = card.x + inner;
	int y = card.y + inner;
	int inner_w = card.w - inner * 2;
	NEO_tag(screen, font.label, "CLEAR CACHE", x, y, tag_h, NEO_color(NEO_ORANGE));
	y += tag_h + SCALE1(3);
	char fitted[256];
	fit_text(font.neoBold, "Remove all scraped data?", fitted, inner_w);
	NEO_text(screen, font.neoBold, fitted, x, y, 0, NEO_color(NEO_INK), -1);
	y += title_h + SCALE1(3);
	for (int i = 0; i < line_count; i++) {
		fit_text(font.label, lines[i], fitted, inner_w);
		uint32_t color = i < 2 ? NEO_color(NEO_INK) : NEO_color(NEO_INK_SOFT);
		NEO_text(screen, font.label, fitted, x, y, 0, color, -1);
		y += body_h + line_gap;
	}
	NEO_blitButtonGroup((char*[]){ "B","CANCEL", "A","CLEAR", NULL }, 1, screen, 1);
}

#if SC_HAS_BUILTIN_CREDENTIALS
static void draw_setup(void) {
	NEO_fill(screen, (SDL_Rect){0, 0, screen->w, screen->h}, NEO_color(NEO_BG));
	int pad = SCALE1(PADDING);
	int hardware_w = NEO_blitHardwareGroup(screen, 0);
	NEO_header(screen, "TOOL", "SETUP", screen->w - pad - hardware_w - SCALE1(12));

	TTF_Font* body = font.label;
	TTF_Font* section = font.neoSmall;
	int body_h = TTF_FontHeight(body);
	int section_h = TTF_FontHeight(section);
	int tag_y = pad + NEO_HEADER_H + SCALE1(4);
	draw_status_tags(pad, tag_y);
	int y = tag_y + SCALE1(12) + SCALE1(4);

	int body_w = screen->w - pad * 2;
	int inset = pad + SCALE1(10);

	NEO_text(screen, font.neoBold,
		credentials_status == CREDENTIALS_OK ? "Your developer credentials are set." : "App credentials are built in.",
		pad, y, body_w, NEO_color(NEO_INK), -1);
	y += TTF_FontHeight(font.neoBold) + SCALE1(4);
	NEO_text(screen, body,
		credentials_status == CREDENTIALS_OK ? "Built-in app credentials remain as a fallback." : "No developer keys are needed.",
		pad, y, body_w, NEO_color(NEO_INK_SOFT), -1);
	y += body_h + SCALE1(8);

	NEO_text(screen, section, "OPTIONAL: FASTER SCRAPING", pad, y, body_w, NEO_color(NEO_YELLOW), -1);
	y += section_h + SCALE1(2);
	NEO_text(screen, body, "Add your own ScreenScraper account in:", pad, y, body_w, NEO_color(NEO_INK), -1);
	y += body_h + SCALE1(2);
	NEO_text(screen, body, "/.userdata/shared/screenscraper.txt", inset, y, body_w - SCALE1(10), NEO_color(NEO_INK), -1);
	y += body_h + SCALE1(2);
	NEO_text(screen, body, "Hidden folder; enable hidden files.", inset, y, body_w - SCALE1(10), NEO_color(NEO_INK_SOFT), -1);
	y += body_h + SCALE1(8);

	NEO_text(screen, section, "ADD", pad, y, body_w, NEO_color(NEO_YELLOW), -1);
	y += section_h + SCALE1(2);
	NEO_text(screen, body, "ssid=...", inset, y, body_w - SCALE1(10), NEO_color(NEO_INK), -1);
	y += body_h + SCALE1(2);
	NEO_text(screen, body, "sspassword=...", inset, y, body_w - SCALE1(10), NEO_color(NEO_INK), -1);
	y += body_h + SCALE1(8);
	NEO_text(screen, body, "devid/devpassword are optional overrides.", pad, y, body_w, NEO_color(NEO_INK_SOFT), -1);

	NEO_blitButtonGroup((char*[]){ "B","BACK", "A","RETRY", NULL }, 1, screen, 1);
}
#else
static void draw_setup(void) {
	NEO_fill(screen, (SDL_Rect){0, 0, screen->w, screen->h}, NEO_color(NEO_BG));
	int pad = SCALE1(PADDING);
	int hardware_w = NEO_blitHardwareGroup(screen, 0);
	NEO_header(screen, "TOOL", "SETUP", screen->w - pad - hardware_w - SCALE1(12));

	TTF_Font* body = font.label;
	TTF_Font* section = font.neoSmall;
	int body_h = TTF_FontHeight(body);
	int section_h = TTF_FontHeight(section);
	int tag_y = pad + NEO_HEADER_H + SCALE1(4);
	draw_status_tags(pad, tag_y);
	int y = tag_y + SCALE1(12) + SCALE1(4);

	int body_w = screen->w - pad * 2;
	int inset = pad + SCALE1(10);

	NEO_text(screen, font.neoBold, "Developer credentials are not included.", pad, y, body_w, NEO_color(NEO_INK), -1);
	y += TTF_FontHeight(font.neoBold) + SCALE1(4);

	NEO_text(screen, section, "1. REQUEST ACCESS", pad, y, body_w, NEO_color(NEO_YELLOW), -1);
	y += section_h + SCALE1(2);
	NEO_text(screen, body, "https://www.screenscraper.fr/forumsujets.php?frub=12", inset, y, body_w - SCALE1(10), NEO_color(NEO_INK), -1);
	y += body_h + SCALE1(4);

	NEO_text(screen, section, "2. OPEN THE FILE", pad, y, body_w, NEO_color(NEO_YELLOW), -1);
	y += section_h + SCALE1(2);
	NEO_text(screen, body, "/.userdata/shared/screenscraper.txt", inset, y, body_w - SCALE1(10), NEO_color(NEO_INK), -1);
	y += body_h + SCALE1(2);
	NEO_text(screen, body, "Hidden folder; enable hidden files.", inset, y, body_w - SCALE1(10), NEO_color(NEO_INK_SOFT), -1);
	y += body_h + SCALE1(4);

	NEO_text(screen, section, "3. FILL IN", pad, y, body_w, NEO_color(NEO_YELLOW), -1);
	y += section_h + SCALE1(2);
	NEO_text(screen, body, "devid=...", inset, y, body_w - SCALE1(10), NEO_color(NEO_INK), -1);
	y += body_h + SCALE1(2);
	NEO_text(screen, body, "devpassword=...", inset, y, body_w - SCALE1(10), NEO_color(NEO_INK), -1);
	y += body_h + SCALE1(2);
	NEO_text(screen, body, "softname=NBUI", inset, y, body_w - SCALE1(10), NEO_color(NEO_INK), -1);
	y += body_h + SCALE1(4);

	NEO_text(screen, body, "Optional: ssid=... / sspassword=... for a higher limit", pad, y, body_w, NEO_color(NEO_INK_SOFT), -1);

	NEO_blitButtonGroup((char*[]){ "B","BACK", "A","RETRY", NULL }, 1, screen, 1);
}
#endif

static void draw_running(void) {
	NEO_fill(screen, (SDL_Rect){0, 0, screen->w, screen->h}, NEO_color(NEO_BG));
	int pad = SCALE1(PADDING);
	int hardware_w = NEO_blitHardwareGroup(screen, 0);
	const char* title = last_target_label[0] ? last_target_label : "SCRAPING";
	NEO_header(screen, "TOOL", title, screen->w - pad - hardware_w - SCALE1(12));

	int content_x = pad;
	int content_w = screen->w - pad * 2;
	int content_top = pad + NEO_HEADER_H + SCALE1(6);
	int content_bottom = screen->h - pad - NEO_HINT_H - SCALE1(6);
	int row_h = NEO_ROW_H;
	int card_h = SCALE1(36);
	int gap = SCALE1(4);
	int visible = VISIBLE_GAMES;
	int available = content_bottom - card_h - gap - content_top;
	if (available < row_h) available = row_h;
	if (visible * row_h > available) {
		visible = available / row_h;
		if (visible < 1) visible = 1;
	}
	int list_top = content_top;
	int list_h = visible * row_h;
	int card_y = content_bottom - card_h;

	int start = 0;
	if (has_active && game_count > 0) {
		start = active_game - visible / 2;
		if (start < 0) start = 0;
		if (start + visible > game_count) start = game_count - visible;
		if (start < 0) start = 0;
	}

	uint32_t dim_color = NEO_color_mix(NEO_color(NEO_INK), NEO_color(NEO_BG), 0.55f);
	for (int i = 0; i < visible; i++) {
		int index = start + i;
		if (index >= game_count) break;
		int y = list_top + i * row_h;
		SDL_Rect row = {content_x, y, content_w, row_h};
		ScrapeGame* game = &games[index];
		int is_active = has_active && index == active_game;
		TTF_Font* row_font = is_active ? font.neoBold : font.neo;
		uint32_t color;
		if (is_active) color = NEO_color(NEO_ACCENT_INK);
		else if (game->state == 2 || index < active_game) color = NEO_color(NEO_INK);
		else color = dim_color;
		if (is_active)
			NEO_card(screen, row, NEO_color(NEO_ROLE_SELECT),
				NEO_border_width(), NEO_shadow_offset());
		int text_x = row.x + SCALE1(8);
		int text_w = row.w - SCALE1(8) * 2 - (is_active ? SCALE1(10) : 0);
		char fitted[256];
		fit_text(row_font, game->label, fitted, text_w);
		NEO_text(screen, row_font, fitted, text_x,
			row.y + (row.h - TTF_FontHeight(row_font)) / 2,
			0, color, -1);
	}
	if (game_count == 0) {
		const char* waiting = notice[0] ? notice : "Preparing game list...";
		NEO_text(screen, font.neo, waiting, content_x,
			list_top + (list_h - TTF_FontHeight(font.neo)) / 2,
			content_w, NEO_color(NEO_INK_SOFT), 0);
	}

	SDL_Rect card = {content_x, card_y, content_w, card_h};
	NEO_card(screen, card, NEO_color(NEO_PAPER), NEO_border_width(), NEO_shadow_offset());
	int inner = SCALE1(4);
	int col_gap = SCALE1(6);
	int col_w = (card.w - inner * 2 - col_gap) / 2;
	int label_h = TTF_FontHeight(font.label);
	int bar_h = SCALE1(10);
	int label_gap = SCALE1(2);
	int block_h = label_h + label_gap + bar_h;
	int block_y = card.y + (card.h - block_h) / 2;
	int col1_x = card.x + inner;
	int col2_x = col1_x + col_w + col_gap;

	int current_percent = 0;
	if (has_active && active_game >= 0 && active_game < game_count)
		current_percent = games[active_game].progress;
	if (current_percent < 0) current_percent = 0;
	if (current_percent > 100) current_percent = 100;
	char pct_text[16];
	snprintf(pct_text, sizeof(pct_text), "%d%%", current_percent);
	NEO_text(screen, font.label, "CURRENT GAME", col1_x, block_y, 0, NEO_color(NEO_INK_SOFT), -1);
	NEO_text(screen, font.label, pct_text, col1_x + col_w, block_y, 0, NEO_color(NEO_INK), 1);
	NEO_progress(screen, (SDL_Rect){col1_x, block_y + label_h + label_gap, col_w, bar_h},
		current_percent, NEO_color(NEO_YELLOW));

	int total = game_count;
	int done = done_games;
	if (done > total) done = total;
	int overall_percent = total > 0 ? done * 100 / total : 0;
	char overall_text[48];
	snprintf(overall_text, sizeof(overall_text), "%d of %d done", done, total);
	NEO_text(screen, font.label, "OVERALL", col2_x, block_y, 0, NEO_color(NEO_INK_SOFT), -1);
	NEO_text(screen, font.label, overall_text, col2_x + col_w, block_y, 0, NEO_color(NEO_INK), 1);
	NEO_progress(screen, (SDL_Rect){col2_x, block_y + label_h + label_gap, col_w, bar_h},
		overall_percent, NEO_color(NEO_GREEN));

	NEO_blitButtonGroup((char*[]){ "B","STOP", NULL }, 1, screen, 1);
}

static void draw_done(void) {
	NEO_fill(screen, (SDL_Rect){0, 0, screen->w, screen->h}, NEO_color(NEO_BG));
	int pad = SCALE1(PADDING);
	int hardware_w = NEO_blitHardwareGroup(screen, 0);
	NEO_header(screen, "TOOL", child_canceled ? "STOPPED" : "FINISHED",
		screen->w - pad - hardware_w - SCALE1(12));

	int content_x = pad;
	int content_w = screen->w - pad * 2;
	int content_top = pad + NEO_HEADER_H + SCALE1(6);
	int content_bottom = screen->h - pad - NEO_HINT_H - SCALE1(6);
	int gap = SCALE1(5);
	int stat_h = SCALE1(50);
	int stat_w = (content_w - gap * 3) / 4;

	int matched = have_summary ? summary_matched : result_matched;
	int not_found = have_summary ? summary_not_found : result_not_found;
	int skipped = have_summary ? summary_skipped : result_skipped;
	int errors = have_summary ? summary_errors : result_errors;
	int images = have_summary ? summary_images : 0;
	int scanned = have_summary ? summary_scanned : game_count;

	SDL_Rect cards[4];
	for (int i = 0; i < 4; i++) {
		cards[i].x = content_x + i * (stat_w + gap);
		cards[i].y = content_top;
		cards[i].w = stat_w;
		cards[i].h = stat_h;
	}
	cards[3].w = content_x + content_w - cards[3].x;

	char value[32];
	char caption[64];
	snprintf(value, sizeof(value), "%d", matched);
	if (images == 1) snprintf(caption, sizeof(caption), "1 image");
	else snprintf(caption, sizeof(caption), "%d images", images);
	NEO_StatCard matched_card = {
		.label = "MATCHED", .value = value, .caption = caption,
		.accent = NEO_color(NEO_GREEN), .progress = -1, .progress_fill = 0,
	};
	NEO_stat_card(screen, cards[0], &matched_card);

	snprintf(value, sizeof(value), "%d", not_found);
	NEO_StatCard not_found_card = {
		.label = "NOT FOUND", .value = value, .caption = "no match",
		.accent = NEO_color(NEO_ORANGE), .progress = -1, .progress_fill = 0,
	};
	NEO_stat_card(screen, cards[1], &not_found_card);

	snprintf(value, sizeof(value), "%d", skipped);
	NEO_StatCard skipped_card = {
		.label = "SKIPPED", .value = value, .caption = "already scraped",
		.accent = NEO_color(NEO_LILAC), .progress = -1, .progress_fill = 0,
	};
	NEO_stat_card(screen, cards[2], &skipped_card);

	snprintf(value, sizeof(value), "%d", errors);
	NEO_StatCard errors_card = {
		.label = "ERRORS", .value = value, .caption = errors ? "check connection" : "none",
		.accent = NEO_color(NEO_RED), .progress = -1, .progress_fill = 0,
	};
	NEO_stat_card(screen, cards[3], &errors_card);

	int card_y = content_top + stat_h + gap;
	int card_h = content_bottom - card_y;
	SDL_Rect summary_card = {content_x, card_y, content_w, card_h};
	NEO_card(screen, summary_card, NEO_color(NEO_PAPER), NEO_border_width(), NEO_shadow_offset());
	int inner = SCALE1(5);
	int x = summary_card.x + inner;
	int y = summary_card.y + inner;
	int inner_w = summary_card.w - inner * 2;

	const char* kicker = child_canceled ? "SCRAPE STOPPED" :
		(errors ? "SCRAPE FINISHED WITH ERRORS" : "SCRAPE COMPLETE");
	NEO_text(screen, font.label, kicker, x, y, 0, NEO_color(NEO_INK_SOFT), -1);
	y += TTF_FontHeight(font.label) + SCALE1(1);
	char title_buf[256];
	fit_text(font.neoBold, last_target_label[0] ? last_target_label : "SCRAPER", title_buf, inner_w);
	NEO_text(screen, font.neoBold, title_buf, x, y, 0, NEO_color(NEO_INK), -1);
	y += TTF_FontHeight(font.neoBold) + SCALE1(4);

	char body[256];
	if (child_canceled) {
		snprintf(body, sizeof(body), "Stopped after %d of %d games.", done_games, game_count);
	}
	else if (errors > 0) {
		snprintf(body, sizeof(body), "%d of %d games needed attention. Check Wi-Fi and try again.", errors, scanned);
	}
	else {
		snprintf(body, sizeof(body), "All %d games have been processed.", scanned);
	}
	char fitted[256];
	fit_text(font.neoSmall, body, fitted, inner_w);
	NEO_text(screen, font.neoSmall, fitted, x, y, 0, NEO_color(NEO_INK_SOFT), -1);
	y += TTF_FontHeight(font.neoSmall) + SCALE1(4);

	if (notice[0]) {
		fit_text(font.label, notice, fitted, inner_w);
		NEO_text(screen, font.label, fitted, x, y, 0, NEO_color(NEO_RED), -1);
	}

	int label_h = TTF_FontHeight(font.label);
	int bar_h = SCALE1(10);
	int label_gap = SCALE1(2);
	int bar_y = summary_card.y + summary_card.h - inner - bar_h;
	int label_y = bar_y - label_gap - label_h;
	int done = done_games;
	if (done > game_count) done = game_count;
	int total = game_count;
	int percent = total > 0 ? done * 100 / total : 0;
	char overall[48];
	snprintf(overall, sizeof(overall), "%d of %d done", done, total);
	NEO_text(screen, font.label, "GAMES DONE", x, label_y, 0, NEO_color(NEO_INK_SOFT), -1);
	NEO_text(screen, font.label, overall, x + inner_w, label_y, 0, NEO_color(NEO_INK), 1);
	NEO_progress(screen, (SDL_Rect){x, bar_y, inner_w, bar_h}, percent, NEO_color(NEO_GREEN));

	NEO_blitButtonGroup((char*[]){ "A","OK", NULL }, 1, screen, 1);
}

int main(int argc, char** argv) {
	(void)argc;
	(void)argv;
	PWR_setCPUSpeed(CPU_SPEED_AUTO);
	InitSettings();
	ensure_credentials_template();
	credentials_status = credentials_state();
	if (credentials_status == CREDENTIALS_INCOMPLETE) set_notice(CREDENTIALS_HELP);
	GFX_UI_NEO = 1;
	screen = GFX_init(MODE_MENU);
	PAD_init();
	PWR_init();

	load_targets();
	selected = 0;
	scroll = 0;

	int quit = 0;
	while (!quit) {
		GFX_startFrame();
		PAD_poll();
		if (PAD_shouldQuit()) break;
		if (state == UI_RUNNING) {
			drain_child_output();
			if (child_pid > 0) {
				int status = 0;
				pid_t result = waitpid(child_pid, &status, WNOHANG);
				if (result == child_pid) {
					child_reaped = 1;
					child_exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
				}
				else if (result < 0) {
					child_reaped = 1;
					child_exit_code = -1;
				}
			}
			if (child_reaped) finish_child();
		}

		if (state == UI_MAIN) {
			if (PAD_justRepeated(BTN_UP) && target_count > 0) {
				int previous = selected;
				selected = selected > 0 ? selected - 1 : target_count - 1;
				if (selected != previous)
					NEO_shake_start(&list_shake, -1, CFG_getMenuAnimations());
			}
			else if (PAD_justRepeated(BTN_DOWN) && target_count > 0) {
				int previous = selected;
				selected = selected + 1 < target_count ? selected + 1 : 0;
				if (selected != previous)
					NEO_shake_start(&list_shake, 1, CFG_getMenuAnimations());
			}
			else if (PAD_justPressed(BTN_A)) {
				if (!exists(SCRAPER_PATH)) {
					set_notice("scraper.elf is missing from .system");
				}
				else {
					ensure_credentials_template();
					credentials_status = credentials_state();
					if (credentials_status == CREDENTIALS_MISSING) {
						set_notice("Could not create .userdata/shared/screenscraper.txt");
					}
					else if (credentials_status == CREDENTIALS_INCOMPLETE) {
						set_notice("");
						state = UI_SETUP;
					}
					else {
						start_scrape(&targets[selected]);
					}
				}
			}
			else if (PAD_justPressed(BTN_Y)) {
				ensure_credentials_template();
				credentials_status = credentials_state();
				set_notice("");
				state = UI_SETUP;
			}
			else if (PAD_justPressed(BTN_X)) {
				set_notice("");
				state = UI_CONFIRM;
			}
			else if (PAD_justPressed(BTN_B)) {
				quit = 1;
			}
			if (state == UI_MAIN) draw_main(1);
			else if (state == UI_CONFIRM) draw_clear_confirm();
		}
		else if (state == UI_CONFIRM) {
			if (PAD_justPressed(BTN_A)) {
				clear_scraper_cache();
				state = UI_MAIN;
			}
			else if (PAD_justPressed(BTN_B)) {
				set_notice("");
				state = UI_MAIN;
			}
			if (state == UI_CONFIRM) draw_clear_confirm();
			else draw_main(1);
		}
		else if (state == UI_SETUP) {
			if (PAD_justPressed(BTN_A)) {
				ensure_credentials_template();
				credentials_status = credentials_state();
				if (credentials_status == CREDENTIALS_OK || credentials_status == CREDENTIALS_BUILTIN) {
					set_notice("");
					state = UI_MAIN;
				}
				else if (credentials_status == CREDENTIALS_MISSING) {
					set_notice("Could not create .userdata/shared/screenscraper.txt");
				}
				else {
					set_notice(CREDENTIALS_HELP);
				}
			}
			else if (PAD_justPressed(BTN_B)) {
				if (credentials_status == CREDENTIALS_INCOMPLETE) set_notice(CREDENTIALS_HELP);
				else set_notice("");
				state = UI_MAIN;
			}
			draw_setup();
		}
		else if (state == UI_RUNNING) {
			if (PAD_justPressed(BTN_B)) {
				stop_child();
				finish_child();
			}
			draw_running();
		}
		else {
			if (PAD_justPressed(BTN_A) || PAD_justPressed(BTN_B)) {
				state = UI_MAIN;
				set_notice("");
				reset_scrape_state();
			}
			if (state == UI_DONE) draw_done();
		}

		GFX_flip(screen);
		GFX_delay();
	}

	cleanup_child();
	reset_scrape_state();
	GFX_quit();
	PAD_quit();
	PWR_quit();
	QuitSettings();
	return 0;
}
