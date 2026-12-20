/*
 * Files - Neo two-pane file manager for NextUI.
 *
 * Two 2/3-width panes share a spring-panned strip: the focused pane is fully
 * visible while the other peeks in by one third. L1/R1 move focus between the
 * panes, L2/R2 also sync the destination pane to the source directory, A
 * enters folders, B goes up, X opens the item actions menu and MENU opens
 * the close/new-folder menu.
 */

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <msettings.h>

#include "defines.h"
#include "api.h"
#include "utils.h"
#include "config.h"
#include "neo.h"

#define FILE_PATH_MAX 1024
#define FILE_NAME_MAX 256
#define MAX_MENU_OPTIONS 6
#define MENU_POP_MS 220
#define COPY_BUFFER_SIZE 65536
#define START_OTHER_PATH ROMS_PATH

typedef struct {
	char name[FILE_NAME_MAX];
	int is_dir;
	int is_symlink;
	long long size;
} FileEntry;

typedef struct {
	char path[FILE_PATH_MAX];
	FileEntry* entries;
	int count;
	int capacity;
	int selected;
	int scroll;
	NEO_Shake shake;
} Pane;

typedef enum {
	UI_BROWSE,
	UI_OVERLAY,
	UI_KEYBOARD,
	UI_CONTROLS,
	UI_IMAGE,
} UiMode;

typedef enum {
	OVERLAY_NONE,
	OVERLAY_SYSTEM,
	OVERLAY_CONTEXT,
	OVERLAY_CONFIRM_DELETE,
	OVERLAY_ERROR,
} OverlayKind;

typedef struct {
	OverlayKind kind;
	char tag[32];
	char heading[512];
	char options[MAX_MENU_OPTIONS][64];
	int option_count;
	int selected;
	uint32_t accent;
	Uint32 start;
	int pop_active;
	int card_dirty;
	NEO_Shake shake;
	int last_shake;
	SDL_Surface* surface;
	int surf_w;
	int surf_h;
	SDL_Rect target;
} OverlayState;

typedef enum {
	KB_NONE,
	KB_RENAME,
	KB_MKDIR,
} KeyboardKind;

typedef struct {
	KeyboardKind kind;
	int pane;
	char text[FILE_NAME_MAX];
	char error[160];
	int row;
	int col;
	int layout;
	Uint32 start;
	int pop_active;
	int card_dirty;
	SDL_Surface* surface;
	int surf_w;
	int surf_h;
	SDL_Rect target;
} KeyboardState;

typedef struct {
	SDL_Surface* source;
	char name[FILE_NAME_MAX];
	int pane;
	int index;
	int width;
	int height;
} ImageViewerState;

typedef struct {
	const char* keys;
	const char* title;
	const char* description;
	int accent_role;
} ControlHint;

static const ControlHint control_hints[] = {
	{ "L1 / R1", "SWITCH PANES", "Move focus between panes with the spring pan.", NEO_LILAC },
	{ "L2 / R2", "SYNC + SWITCH", "Sync the other pane to this folder. L2 left, R2 right.", NEO_CYAN },
	{ "X", "ITEM ACTIONS", "Copy or move to the other pane, rename, or delete.", NEO_BLUE },
	{ "MENU", "FILES MENU", "New Folder, Full Controls, or Close Files.", NEO_ORANGE },
	{ "A / B", "OPEN / UP", "Open folders or view images; B goes up.", NEO_GREEN },
	{ "D-PAD", "MOVE SELECTION", "Move up/down; left/right switch panes.", NEO_YELLOW },
};

static SDL_Surface* screen = NULL;
static Pane panes[2];
static int active_pane = 0;
static UiMode ui_mode = UI_BROWSE;
static OverlayState overlay;
static KeyboardState kb;
static ImageViewerState viewer;
static int quit_requested = 0;
static int show_setting = 0;

static int layout_pane_w = 0;
static int layout_pan_max = 0;
static int layout_content_top = 0;
static int layout_content_bottom = 0;
static int layout_content_h = 0;
static int layout_path_h = 0;
static int layout_list_top = 0;
static int layout_rows = 1;
static SDL_Surface* pane_surf[2] = { NULL, NULL };
static int pane_dirty[2] = { 1, 1 };

static float camera_x = 0.0f;
static int camera_from = 0;
static int camera_to = 0;
static int camera_active = 0;
static Uint32 camera_start = 0;
static int camera_duration = 0;

static const char* const kb_lower[4][10] = {
	{ "q", "w", "e", "r", "t", "y", "u", "i", "o", "p" },
	{ "a", "s", "d", "f", "g", "h", "j", "k", "l", "-" },
	{ "z", "x", "c", "v", "b", "n", "m", ".", "_", "/" },
	{ "1", "2", "3", "4", "5", "6", "7", "8", "9", "0" },
};

static const char* const kb_upper[4][10] = {
	{ "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P" },
	{ "A", "S", "D", "F", "G", "H", "J", "K", "L", "-" },
	{ "Z", "X", "C", "V", "B", "N", "M", ".", "_", "/" },
	{ "1", "2", "3", "4", "5", "6", "7", "8", "9", "0" },
};

static const char* const kb_sym[4][10] = {
	{ "!", "@", "#", "$", "%", "^", "&", "*", "(", ")" },
	{ "[", "]", "{", "}", ";", ":", "'", "\"", ",", "?" },
	{ "+", "=", "~", "\\", "|", "<", ">", "`", "_", "-" },
	{ "1", "2", "3", "4", "5", "6", "7", "8", "9", "0" },
};

static void sig_handler(int sig) {
	(void)sig;
	quit_requested = 1;
}

///////////////////////////////////////
// Paths, formatting and directory listings

static void normalize_path(const char* path, char* out, size_t out_size) {
	if (!path || !*path) {
		snprintf(out, out_size, "/");
		return;
	}
	snprintf(out, out_size, "%s", path);
	size_t len = strlen(out);
	while (len > 1 && out[len - 1] == '/') {
		out[--len] = '\0';
	}
}

static int path_join(const char* dir, const char* name, char* out, size_t out_size) {
	int n;
	if (!strcmp(dir, "/")) n = snprintf(out, out_size, "/%s", name);
	else n = snprintf(out, out_size, "%s/%s", dir, name);
	return n > 0 && (size_t)n < out_size;
}

static void path_parent(const char* path, char* out, size_t out_size) {
	if (!path || !*path || !strcmp(path, "/")) {
		snprintf(out, out_size, "/");
		return;
	}
	char tmp[FILE_PATH_MAX];
	snprintf(tmp, sizeof(tmp), "%s", path);
	char* slash = strrchr(tmp, '/');
	if (!slash || slash == tmp) {
		snprintf(out, out_size, "/");
		return;
	}
	*slash = '\0';
	snprintf(out, out_size, "%s", tmp);
}

static const char* path_basename(const char* path) {
	if (!path) return "";
	const char* slash = strrchr(path, '/');
	return slash ? slash + 1 : path;
}

static int path_is_within(const char* child, const char* parent) {
	if (!child || !parent || !*parent) return 0;
	size_t len = strlen(parent);
	if (strncmp(child, parent, len) != 0) return 0;
	if (parent[len - 1] == '/') return 1;
	return child[len] == '\0' || child[len] == '/';
}

static int path_prefix_replace(const char* path, const char* old_prefix,
		const char* new_prefix, char* out, size_t out_size) {
	if (!path_is_within(path, old_prefix)) return 0;
	size_t old_len = strlen(old_prefix);
	int n = snprintf(out, out_size, "%s%s", new_prefix, path + old_len);
	return n > 0 && (size_t)n < out_size;
}

static void format_size(long long bytes, char* out, size_t out_size) {
	if (bytes < 0) bytes = 0;
	if (bytes < 1024) snprintf(out, out_size, "%lld B", bytes);
	else if (bytes < 1024LL * 1024) snprintf(out, out_size, "%.1f KB", (double)bytes / 1024.0);
	else if (bytes < 1024LL * 1024 * 1024) snprintf(out, out_size, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
	else snprintf(out, out_size, "%.1f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
}

static void entry_meta(const FileEntry* entry, char* out, size_t out_size) {
	if (!entry) {
		out[0] = '\0';
		return;
	}
	if (entry->is_dir) snprintf(out, out_size, "DIR");
	else format_size(entry->size, out, out_size);
}

static int entry_compare(const void* a, const void* b) {
	const FileEntry* ea = (const FileEntry*)a;
	const FileEntry* eb = (const FileEntry*)b;
	if (ea->is_dir != eb->is_dir) return eb->is_dir - ea->is_dir;
	return strcasecmp(ea->name, eb->name);
}

static void pane_free_entries(Pane* pane) {
	free(pane->entries);
	pane->entries = NULL;
	pane->count = 0;
	pane->capacity = 0;
}

static int pane_load(Pane* pane, const char* path, int fallback_index, const char* select_name) {
	char normalized[FILE_PATH_MAX];
	normalize_path(path, normalized, sizeof(normalized));
	DIR* dir = opendir(normalized);
	if (!dir) return 0;

	pane_free_entries(pane);
	snprintf(pane->path, sizeof(pane->path), "%s", normalized);

	struct dirent* de;
	while ((de = readdir(dir)) != NULL) {
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
		char full[FILE_PATH_MAX];
		if (!path_join(pane->path, de->d_name, full, sizeof(full))) continue;
		struct stat lst;
		if (lstat(full, &lst) != 0) continue;
		struct stat st;
		if (stat(full, &st) != 0) st = lst;
		if (pane->count == pane->capacity) {
			int next = pane->capacity ? pane->capacity * 2 : 64;
			FileEntry* grown = (FileEntry*)realloc(pane->entries, sizeof(FileEntry) * (size_t)next);
			if (!grown) break;
			pane->entries = grown;
			pane->capacity = next;
		}
		FileEntry* entry = &pane->entries[pane->count++];
		memset(entry, 0, sizeof(*entry));
		snprintf(entry->name, sizeof(entry->name), "%s", de->d_name);
		entry->is_symlink = S_ISLNK(lst.st_mode) ? 1 : 0;
		entry->is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
		entry->size = S_ISREG(st.st_mode) ? (long long)st.st_size : 0;
	}
	closedir(dir);

	if (pane->count > 1) {
		qsort(pane->entries, (size_t)pane->count, sizeof(FileEntry), entry_compare);
	}

	int selected = fallback_index;
	if (select_name && *select_name) {
		for (int i = 0; i < pane->count; i++) {
			if (!strcmp(pane->entries[i].name, select_name)) {
				selected = i;
				break;
			}
		}
	}
	if (selected < 0) selected = 0;
	if (selected >= pane->count) selected = pane->count > 0 ? pane->count - 1 : 0;
	pane->selected = selected;
	return 1;
}

static void pane_adjust_scroll(Pane* pane) {
	int rows = layout_rows > 0 ? layout_rows : 1;
	int total = pane->count;
	if (total <= rows) {
		pane->scroll = 0;
		return;
	}
	int start = pane->scroll;
	if (pane->selected <= start) start = pane->selected - 1;
	else if (pane->selected >= start + rows - 1) start = pane->selected - rows + 2;
	if (start < 0) start = 0;
	if (start > total - rows) start = total - rows;
	if (start < 0) start = 0;
	pane->scroll = start;
}

static int pane_open(Pane* pane, const char* path, const char* select_name) {
	if (!pane_load(pane, path, 0, select_name)) return 0;
	pane->scroll = 0;
	pane->shake.active = 0;
	pane_adjust_scroll(pane);
	return 1;
}

static int pane_reload(Pane* pane, int fallback_index, const char* select_name) {
	char path[FILE_PATH_MAX];
	snprintf(path, sizeof(path), "%s", pane->path);
	char wanted[FILE_NAME_MAX] = "";
	if (select_name && *select_name) snprintf(wanted, sizeof(wanted), "%s", select_name);
	int index = fallback_index;
	for (int guard = 0; guard < 64; guard++) {
		if (pane_load(pane, path, index, wanted[0] ? wanted : NULL)) {
			pane->shake.active = 0;
			pane_adjust_scroll(pane);
			return 1;
		}
		char parent[FILE_PATH_MAX];
		path_parent(path, parent, sizeof(parent));
		if (!strcmp(parent, path)) break;
		snprintf(path, sizeof(path), "%s", parent);
		index = 0;
		wanted[0] = '\0';
	}
	return 0;
}

static int pane_go_parent(Pane* pane) {
	if (!strcmp(pane->path, "/")) return 0;
	char parent[FILE_PATH_MAX];
	path_parent(pane->path, parent, sizeof(parent));
	char child[FILE_NAME_MAX];
	snprintf(child, sizeof(child), "%s", path_basename(pane->path));
	if (!pane_open(pane, parent, child[0] ? child : NULL)) return 0;
	pane->shake.active = 0;
	return 1;
}

///////////////////////////////////////
// File operations

static void fs_error(char* err, size_t err_size, const char* action, const char* path) {
	if (!err || err_size == 0) return;
	int saved = errno;
	snprintf(err, err_size, "%s %s: %s", action, path_basename(path), strerror(saved));
}

static int remove_path_recursive(const char* path, char* err, size_t err_size) {
	struct stat st;
	if (lstat(path, &st) != 0) {
		fs_error(err, err_size, "Cannot access", path);
		return 0;
	}
	if (S_ISDIR(st.st_mode)) {
		DIR* dir = opendir(path);
		if (!dir) {
			fs_error(err, err_size, "Cannot open", path);
			return 0;
		}
		struct dirent* de;
		int ok = 1;
		while ((de = readdir(dir)) != NULL) {
			if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
			char child[FILE_PATH_MAX];
			if (!path_join(path, de->d_name, child, sizeof(child))) {
				snprintf(err, err_size, "Path too long");
				ok = 0;
				break;
			}
			if (!remove_path_recursive(child, err, err_size)) {
				ok = 0;
				break;
			}
		}
		closedir(dir);
		if (!ok) return 0;
		if (rmdir(path) != 0) {
			fs_error(err, err_size, "Cannot remove", path);
			return 0;
		}
		return 1;
	}
	if (unlink(path) != 0) {
		fs_error(err, err_size, "Cannot remove", path);
		return 0;
	}
	return 1;
}

static int copy_path_recursive(const char* src, const char* dst, char* err, size_t err_size) {
	struct stat st;
	if (lstat(src, &st) != 0) {
		fs_error(err, err_size, "Cannot access", src);
		return 0;
	}
	if (S_ISLNK(st.st_mode)) {
		char target[FILE_PATH_MAX];
		ssize_t len = readlink(src, target, sizeof(target) - 1);
		if (len < 0) {
			fs_error(err, err_size, "Cannot read link", src);
			return 0;
		}
		target[len] = '\0';
		if (symlink(target, dst) != 0) {
			fs_error(err, err_size, "Cannot create link", dst);
			return 0;
		}
		return 1;
	}
	if (S_ISDIR(st.st_mode)) {
		mode_t mode = (st.st_mode & 0777) | S_IRWXU;
		if (mkdir(dst, mode) != 0) {
			fs_error(err, err_size, "Cannot create folder", dst);
			return 0;
		}
		DIR* dir = opendir(src);
		if (!dir) {
			fs_error(err, err_size, "Cannot open", src);
			return 0;
		}
		struct dirent* de;
		int ok = 1;
		while ((de = readdir(dir)) != NULL) {
			if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
			char child_src[FILE_PATH_MAX];
			char child_dst[FILE_PATH_MAX];
			if (!path_join(src, de->d_name, child_src, sizeof(child_src)) ||
					!path_join(dst, de->d_name, child_dst, sizeof(child_dst))) {
				snprintf(err, err_size, "Path too long");
				ok = 0;
				break;
			}
			if (!copy_path_recursive(child_src, child_dst, err, err_size)) {
				ok = 0;
				break;
			}
		}
		closedir(dir);
		return ok;
	}
	if (S_ISREG(st.st_mode)) {
		int in_fd = open(src, O_RDONLY);
		if (in_fd < 0) {
			fs_error(err, err_size, "Cannot open", src);
			return 0;
		}
		int out_fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0600);
		if (out_fd < 0) {
			int saved = errno;
			close(in_fd);
			errno = saved;
			fs_error(err, err_size, "Cannot create", dst);
			return 0;
		}
		char* buffer = (char*)malloc(COPY_BUFFER_SIZE);
		if (!buffer) {
			close(in_fd);
			close(out_fd);
			unlink(dst);
			snprintf(err, err_size, "Out of memory");
			return 0;
		}
		int ok = 1;
		for (;;) {
			ssize_t n = read(in_fd, buffer, COPY_BUFFER_SIZE);
			if (n < 0) {
				if (errno == EINTR) continue;
				fs_error(err, err_size, "Cannot read", src);
				ok = 0;
				break;
			}
			if (n == 0) break;
			ssize_t written = 0;
			while (written < n) {
				ssize_t w = write(out_fd, buffer + written, (size_t)(n - written));
				if (w < 0) {
					if (errno == EINTR) continue;
					fs_error(err, err_size, "Cannot write", dst);
					ok = 0;
					break;
				}
				written += w;
			}
			if (!ok) break;
		}
		free(buffer);
		if (ok) fchmod(out_fd, st.st_mode & 0777);
		if (close(in_fd) != 0 && ok) {
			fs_error(err, err_size, "Cannot close", src);
			ok = 0;
		}
		if (close(out_fd) != 0 && ok) {
			fs_error(err, err_size, "Cannot close", dst);
			ok = 0;
		}
		if (!ok) unlink(dst);
		return ok;
	}
	snprintf(err, err_size, "Unsupported file type: %s", path_basename(src));
	return 0;
}

static int move_path(const char* src, const char* dst, char* err, size_t err_size) {
	if (rename(src, dst) == 0) return 1;
	if (errno != EXDEV) {
		fs_error(err, err_size, "Cannot move", src);
		return 0;
	}
	if (!copy_path_recursive(src, dst, err, err_size)) {
		char cleanup_err[256];
		remove_path_recursive(dst, cleanup_err, sizeof(cleanup_err));
		return 0;
	}
	if (!remove_path_recursive(src, err, err_size)) return 0;
	return 1;
}

///////////////////////////////////////
// Image viewer

static int is_image_filename(const char* name) {
	if (!name) return 0;
	const char* dot = strrchr(name, '.');
	if (!dot || !dot[1]) return 0;
	const char* ext = dot + 1;
	return !strcasecmp(ext, "png") || !strcasecmp(ext, "jpg") ||
		!strcasecmp(ext, "jpeg") || !strcasecmp(ext, "bmp") ||
		!strcasecmp(ext, "gif") || !strcasecmp(ext, "webp") ||
		!strcasecmp(ext, "tif") || !strcasecmp(ext, "tiff") ||
		!strcasecmp(ext, "ico") || !strcasecmp(ext, "xcf") ||
		!strcasecmp(ext, "tga") || !strcasecmp(ext, "pcx");
}

static int image_load_entry(int pane_index, int entry_index) {
	Pane* pane = &panes[pane_index];
	if (!pane || entry_index < 0 || entry_index >= pane->count) return 0;
	FileEntry* entry = &pane->entries[entry_index];
	if (entry->is_dir || !is_image_filename(entry->name)) return 0;
	char path[FILE_PATH_MAX];
	if (!path_join(pane->path, entry->name, path, sizeof(path))) return 0;
	SDL_Surface* loaded = IMG_Load(path);
	if (!loaded) return 0;
	if (screen && (loaded->format->format != screen->format->format ||
			loaded->w == 0 || loaded->h == 0)) {
		SDL_Surface* converted = SDL_ConvertSurfaceFormat(loaded,
			screen->format->format, 0);
		if (converted) {
			SDL_FreeSurface(loaded);
			loaded = converted;
		}
	}
	if (loaded->w <= 0 || loaded->h <= 0) {
		SDL_FreeSurface(loaded);
		return 0;
	}
	if (viewer.source) SDL_FreeSurface(viewer.source);
	viewer.source = loaded;
	viewer.width = loaded->w;
	viewer.height = loaded->h;
	snprintf(viewer.name, sizeof(viewer.name), "%s", entry->name);
	viewer.pane = pane_index;
	viewer.index = entry_index;
	SDL_SetSurfaceBlendMode(viewer.source, SDL_BLENDMODE_BLEND);
	return 1;
}

static int open_image_selected(Pane* pane, int pane_index) {
	if (!pane || pane->selected < 0 || pane->selected >= pane->count) return 0;
	FileEntry* entry = &pane->entries[pane->selected];
	if (entry->is_dir || !is_image_filename(entry->name)) return 0;
	if (!image_load_entry(pane_index, pane->selected)) return 0;
	ui_mode = UI_IMAGE;
	return 1;
}

static void image_close(void) {
	if (viewer.source) {
		SDL_FreeSurface(viewer.source);
		viewer.source = NULL;
	}
	viewer.name[0] = '\0';
	viewer.pane = 0;
	viewer.index = 0;
	viewer.width = 0;
	viewer.height = 0;
	ui_mode = UI_BROWSE;
}

static void image_step(int direction) {
	if (!viewer.source) return;
	Pane* pane = &panes[viewer.pane];
	if (pane->count < 2) return;
	int start = viewer.index;
	if (start < 0 || start >= pane->count) start = pane->selected;
	for (int step = 1; step <= pane->count; step++) {
		int index = (start + direction * step) % pane->count;
		if (index < 0) index += pane->count;
		if (index == start) break;
		FileEntry* entry = &pane->entries[index];
		if (entry->is_dir || !is_image_filename(entry->name)) continue;
		if (image_load_entry(viewer.pane, index)) {
			pane->selected = index;
			pane_adjust_scroll(pane);
			pane_dirty[viewer.pane] = 1;
			return;
		}
	}
}

///////////////////////////////////////
// Shared drawing helpers local to Files

static void get_selected_name(const Pane* pane, char* out, size_t out_size) {
	out[0] = '\0';
	if (!pane || pane->selected < 0 || pane->selected >= pane->count) return;
	snprintf(out, out_size, "%s", pane->entries[pane->selected].name);
}

static int utf8_step_local(const char* s, int remaining) {
	if (!s || remaining <= 0) return 0;
	unsigned char c = (unsigned char)s[0];
	int n = 1;
	if ((c & 0xE0) == 0xC0) n = 2;
	else if ((c & 0xF0) == 0xE0) n = 3;
	else if ((c & 0xF8) == 0xF0) n = 4;
	if (n > remaining) return 1;
	for (int i = 1; i < n; i++) {
		if (((unsigned char)s[i] & 0xC0) != 0x80) return 1;
	}
	return n;
}

static void fit_path_tail(TTF_Font* font, const char* path, char* out,
		size_t out_size, int max_w) {
	if (!path || !*path) {
		out[0] = '\0';
		return;
	}
	if (NEO_text_width(font, path) <= max_w) {
		snprintf(out, out_size, "%s", path);
		return;
	}
	for (const char* s = path; *s; s++) {
		if (*s == '/' && s[1]) {
			char candidate[FILE_PATH_MAX + 8];
			snprintf(candidate, sizeof(candidate), "...%s", s);
			if (NEO_text_width(font, candidate) <= max_w) {
				snprintf(out, out_size, "%s", candidate);
				return;
			}
		}
	}
	NEO_fit_text(font, path, out, out_size, max_w);
}

static void fit_tail_text(TTF_Font* font, const char* in, char* out,
		size_t out_size, int max_w) {
	if (!in || !*in) {
		out[0] = '\0';
		return;
	}
	if (NEO_text_width(font, in) <= max_w) {
		snprintf(out, out_size, "%s", in);
		return;
	}
	int len = (int)strlen(in);
	int i = 0;
	while (i < len) {
		i += utf8_step_local(in + i, len - i);
		if (i >= len) break;
		char candidate[FILE_NAME_MAX + 8];
		snprintf(candidate, sizeof(candidate), "...%s", in + i);
		if (NEO_text_width(font, candidate) <= max_w) {
			snprintf(out, out_size, "%s", candidate);
			return;
		}
	}
	NEO_fit_text(font, in, out, out_size, max_w);
}

///////////////////////////////////////
// Overlay menus, confirmations and errors

static void free_surface(SDL_Surface** surface) {
	if (*surface) {
		SDL_FreeSurface(*surface);
		*surface = NULL;
	}
}

static void render_overlay_surface(int shake_offset) {
	int pad = SCALE1(PADDING);
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	int inner = SCALE1(5);
	int tag_h = SCALE1(11);
	int gap = SCALE1(3);
	int max_body_w = screen->w - pad * 2 - shadow - SCALE1(2);
	if (max_body_w < SCALE1(120)) max_body_w = SCALE1(120);
	int card_w = MIN(max_body_w, SCALE1(300));
	int inner_w = card_w - inner * 2;
	if (inner_w < SCALE1(40)) inner_w = SCALE1(40);

	int hint_top = screen->h - pad - NEO_HINT_H;
	int avail_top = pad;
	int avail_bottom = hint_top - SCALE1(8);
	if (avail_bottom <= avail_top) avail_bottom = screen->h;
	int max_body_h = avail_bottom - avail_top - shadow - SCALE1(8);
	if (max_body_h < SCALE1(100)) max_body_h = SCALE1(100);

	TTF_Font* heading_fonts[4] = { font.neoBold, font.neo, font.neoSmall, font.label };
	TTF_Font* heading_font = heading_fonts[0];
	char wrapped[2048];
	wrapped[0] = '\0';
	int line_gap = SCALE1(2);
	int heading_h = 0;
	int card_h = 0;
	for (int i = 0; i < 4; i++) {
		heading_font = heading_fonts[i];
		NEO_wrap_text(heading_font, overlay.heading, wrapped, sizeof(wrapped), inner_w);
		heading_h = NEO_wrapped_text_height(heading_font, wrapped, line_gap);
		card_h = inner + tag_h + gap + heading_h + gap +
			overlay.option_count * NEO_ROW_H + inner;
		if (card_h <= max_body_h || i == 3) break;
	}
	if (card_h > max_body_h) {
		line_gap = 0;
		heading_h = NEO_wrapped_text_height(heading_font, wrapped, line_gap);
		card_h = inner + tag_h + gap + heading_h + gap +
			overlay.option_count * NEO_ROW_H + inner;
	}

	int surf_w = card_w + shadow;
	int surf_h = card_h + shadow;
	free_surface(&overlay.surface);
	SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, surf_w, surf_h,
		32, SDL_PIXELFORMAT_ARGB8888);
	if (!surface) return;
	SDL_FillRect(surface, NULL, SDL_MapRGBA(surface->format, 0, 0, 0, 0));
	NEO_card(surface, (SDL_Rect){ 0, 0, card_w, card_h },
		NEO_color(NEO_PAPER), border, shadow);

	int x = inner;
	int y = inner;
	if (overlay.tag[0]) {
		NEO_tag(surface, font.label, overlay.tag, x, y, tag_h, overlay.accent);
	}
	y += tag_h + gap;
	y += NEO_text_wrapped(surface, heading_font, wrapped, x, y, inner_w,
		NEO_color(NEO_INK), -1, line_gap);
	y += gap;

	for (int i = 0; i < overlay.option_count; i++) {
		if (i == overlay.selected) continue;
		SDL_Rect row = { x, y + i * NEO_ROW_H, inner_w, NEO_ROW_H };
		NEO_list_row(surface, row, overlay.options[i], NULL, NEO_ROW_NORMAL);
	}
	if (overlay.selected >= 0 && overlay.selected < overlay.option_count) {
		SDL_Rect row = { x, y + overlay.selected * NEO_ROW_H + shake_offset,
			inner_w, NEO_ROW_H };
		NEO_list_row(surface, row, overlay.options[overlay.selected], NULL,
			NEO_ROW_SELECTED);
	}

	overlay.surface = surface;
	overlay.surf_w = surf_w;
	overlay.surf_h = surf_h;
	overlay.target.x = (screen->w - surf_w) / 2;
	overlay.target.y = avail_top + (avail_bottom - avail_top - surf_h) / 2;
	overlay.target.w = surf_w;
	overlay.target.h = surf_h;
	overlay.card_dirty = 0;
}

static void overlay_close(void) {
	free_surface(&overlay.surface);
	overlay.kind = OVERLAY_NONE;
	overlay.pop_active = 0;
	overlay.shake.active = 0;
	overlay.card_dirty = 1;
	ui_mode = UI_BROWSE;
}

static void overlay_open(OverlayKind kind, const char* tag, uint32_t accent,
		const char* heading, const char* const* options, int option_count) {
	free_surface(&overlay.surface);
	memset(&overlay, 0, sizeof(overlay));
	overlay.kind = kind;
	snprintf(overlay.tag, sizeof(overlay.tag), "%s", tag ? tag : "");
	snprintf(overlay.heading, sizeof(overlay.heading), "%s", heading ? heading : "");
	overlay.accent = accent;
	overlay.option_count = option_count;
	if (overlay.option_count > MAX_MENU_OPTIONS) overlay.option_count = MAX_MENU_OPTIONS;
	if (overlay.option_count < 1) overlay.option_count = 1;
	for (int i = 0; i < overlay.option_count; i++) {
		snprintf(overlay.options[i], sizeof(overlay.options[i]), "%s",
			options && options[i] ? options[i] : "OK");
	}
	overlay.selected = 0;
	overlay.start = SDL_GetTicks();
	overlay.pop_active = CFG_getMenuAnimations() ? 1 : 0;
	overlay.card_dirty = 1;
	overlay.last_shake = 0;
	ui_mode = UI_OVERLAY;
}

static void show_error_overlay(const char* fmt, ...) {
	char message[512];
	va_list args;
	va_start(args, fmt);
	vsnprintf(message, sizeof(message), fmt, args);
	va_end(args);
	const char* options[] = { "OK" };
	overlay_open(OVERLAY_ERROR, "ERROR", NEO_color(NEO_RED), message, options, 1);
}

static void draw_overlay(Uint32 now) {
	if (ui_mode != UI_OVERLAY || overlay.kind == OVERLAY_NONE) return;
	float progress = 1.0f;
	if (overlay.pop_active) {
		progress = (float)(now - overlay.start) / (float)MENU_POP_MS;
		if (progress < 0.0f) progress = 0.0f;
		if (progress >= 1.0f) {
			progress = 1.0f;
			overlay.pop_active = 0;
		}
	}
	int shake_offset = NEO_shake_offset(&overlay.shake);
	if (!overlay.surface || overlay.card_dirty || shake_offset != overlay.last_shake) {
		render_overlay_surface(shake_offset);
		overlay.last_shake = shake_offset;
	}
	float fade_t = progress * 1.8f;
	if (fade_t > 1.0f) fade_t = 1.0f;
	float fade = 0.25f + 0.75f * NEO_ease_out_cubic(fade_t);
	uint32_t scrim = (uint32_t)(0x88 * fade) & 0xffu;
	NEO_fill_alpha(screen, (SDL_Rect){ 0, 0, screen->w, screen->h }, scrim);
	if (overlay.surface) {
		NEO_pop_blit(screen, overlay.surface, overlay.target, progress);
	}
	if (overlay.kind == OVERLAY_ERROR) {
		NEO_blitButtonGroup((char*[]){ "A", "OK", NULL }, 1, screen, 1);
	}
	else {
		NEO_blitButtonGroup((char*[]){ "B", "CLOSE", "A", "SELECT", NULL }, 1, screen, 1);
	}
}

static void overlay_move_selection(int delta, int just_pressed) {
	if (overlay.option_count < 2) return;
	int prev = overlay.selected;
	if (delta < 0) {
		if (overlay.selected > 0) overlay.selected--;
		else if (just_pressed) overlay.selected = overlay.option_count - 1;
	}
	else {
		if (overlay.selected < overlay.option_count - 1) overlay.selected++;
		else if (just_pressed) overlay.selected = 0;
	}
	if (overlay.selected != prev) {
		NEO_shake_start(&overlay.shake, delta < 0 ? -1 : 1, CFG_getMenuAnimations());
		overlay.card_dirty = 1;
	}
}

///////////////////////////////////////
// Keyboard text entry

static void keyboard_close(void) {
	free_surface(&kb.surface);
	kb.kind = KB_NONE;
	kb.pop_active = 0;
	kb.card_dirty = 1;
	ui_mode = UI_BROWSE;
}

static void open_keyboard(KeyboardKind kind) {
	Pane* pane = &panes[active_pane];
	memset(&kb, 0, sizeof(kb));
	kb.kind = kind;
	kb.pane = active_pane;
	kb.row = 0;
	kb.col = 0;
	kb.layout = 0;
	if (kind == KB_RENAME) {
		get_selected_name(pane, kb.text, sizeof(kb.text));
	}
	kb.start = SDL_GetTicks();
	kb.pop_active = CFG_getMenuAnimations() ? 1 : 0;
	kb.card_dirty = 1;
	ui_mode = UI_KEYBOARD;
}

static const char* kb_action_label(int layout, int action) {
	switch (action) {
	case 0:
		if (layout == 2) return "ABC";
		return layout == 0 ? "SHIFT" : "abc";
	case 1: return "SYM";
	case 2: return "SPACE";
	case 3: return "DEL";
	default: return "OK";
	}
}

static const char* kb_key_label(int layout, int row, int col) {
	if (row == 4) return kb_action_label(layout, col / 2);
	const char* const (*grid)[10] = layout == 0 ? kb_lower : (layout == 1 ? kb_upper : kb_sym);
	return grid[row][col];
}

static void kb_set_error(const char* message) {
	snprintf(kb.error, sizeof(kb.error), "%s", message);
	kb.card_dirty = 1;
}

static void kb_clear_error(void) {
	if (kb.error[0]) {
		kb.error[0] = '\0';
		kb.card_dirty = 1;
	}
}

static void kb_append(const char* text) {
	if (!text || !*text) return;
	size_t current = strlen(kb.text);
	size_t add = strlen(text);
	if (current + add >= sizeof(kb.text)) {
		kb_set_error("Name is too long");
		return;
	}
	memcpy(kb.text + current, text, add + 1);
	kb_clear_error();
	kb.card_dirty = 1;
}

static void kb_backspace(void) {
	size_t len = strlen(kb.text);
	if (len == 0) return;
	size_t i = len - 1;
	while (i > 0 && ((unsigned char)kb.text[i] & 0xC0) == 0x80) i--;
	kb.text[i] = '\0';
	kb_clear_error();
	kb.card_dirty = 1;
}

static void kb_move_row(int delta) {
	int row = kb.row;
	if (delta < 0) row = row > 0 ? row - 1 : 4;
	else row = row < 4 ? row + 1 : 0;
	if (row == 4) {
		if (kb.col > 8) kb.col = 8;
		kb.col -= kb.col % 2;
	}
	kb.row = row;
	kb.card_dirty = 1;
}

static void kb_move_col(int delta) {
	if (kb.row == 4) {
		int action = kb.col / 2;
		action = (action + (delta < 0 ? -1 : 1) + 5) % 5;
		kb.col = action * 2;
	}
	else {
		kb.col = (kb.col + (delta < 0 ? -1 : 1) + 10) % 10;
	}
	kb.card_dirty = 1;
}

static void render_keyboard_surface(void) {
	int pad = SCALE1(PADDING);
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	int inner = SCALE1(5);
	int tag_h = SCALE1(11);
	int gap = SCALE1(3);
	int small_gap = SCALE1(2);
	int max_body_w = screen->w - pad * 2 - shadow - SCALE1(2);
	if (max_body_w < SCALE1(160)) max_body_w = SCALE1(160);
	int card_w = MIN(max_body_w, SCALE1(330));
	int inner_w = card_w - inner * 2;
	int input_h = SCALE1(20);
	int key_gap = SCALE1(2);
	int key_w = (inner_w - key_gap * 9) / 10;
	int key_h = SCALE1(16);
	int font_h = TTF_FontHeight(font.neo);
	if (key_h < font_h + SCALE1(2)) key_h = font_h + SCALE1(2);
	int err_h = kb.error[0] ? TTF_FontHeight(font.label) : 0;
	int keys_h = key_h * 5 + key_gap * 4;
	int card_h = inner + tag_h + gap + input_h +
		(kb.error[0] ? small_gap + err_h : 0) + gap + keys_h + inner;
	int surf_w = card_w + shadow;
	int surf_h = card_h + shadow;

	free_surface(&kb.surface);
	SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, surf_w, surf_h,
		32, SDL_PIXELFORMAT_ARGB8888);
	if (!surface) return;
	SDL_FillRect(surface, NULL, SDL_MapRGBA(surface->format, 0, 0, 0, 0));
	NEO_card(surface, (SDL_Rect){ 0, 0, card_w, card_h },
		NEO_color(NEO_PAPER), border, shadow);

	int x = inner;
	int y = inner;
	NEO_tag(surface, font.label, kb.kind == KB_RENAME ? "RENAME" : "NEW FOLDER",
		x, y, tag_h, kb.kind == KB_RENAME ? NEO_color(NEO_CYAN) : NEO_color(NEO_LILAC));
	y += tag_h + gap;

	SDL_Rect input = { x, y, inner_w, input_h };
	NEO_round_card_flat(surface, input, NEO_color(NEO_BG), border, NEO_RADIUS_SM);
	int input_pad = SCALE1(4);
	int text_w = input.w - input_pad * 2;
	if (kb.text[0]) {
		char shown[FILE_NAME_MAX + 8];
		fit_tail_text(font.neoBold, kb.text, shown, sizeof(shown), text_w);
		int th = TTF_FontHeight(font.neoBold);
		int ty = input.y + (input.h - th) / 2;
		NEO_text(surface, font.neoBold, shown, input.x + input_pad, ty,
			text_w, NEO_color(NEO_INK), -1);
		int shown_w = NEO_text_width(font.neoBold, shown);
		int cx = input.x + input_pad + shown_w + SCALE1(1);
		int max_cx = input.x + input.w - input_pad - SCALE1(2);
		if (cx > max_cx) cx = max_cx;
		if (cx < input.x + input_pad) cx = input.x + input_pad;
		NEO_fill(surface, (SDL_Rect){ cx, ty, MAX(2, SCALE1(1)), th },
			NEO_color(NEO_ORANGE));
	}
	else {
		int th = TTF_FontHeight(font.neo);
		NEO_text(surface, font.neo, "Type a name...", input.x + input_pad,
			input.y + (input.h - th) / 2, text_w, NEO_color(NEO_INK_SOFT), -1);
	}
	y += input_h;
	if (kb.error[0]) {
		y += small_gap;
		char fitted[160];
		NEO_fit_text(font.label, kb.error, fitted, sizeof(fitted), inner_w);
		NEO_text(surface, font.label, fitted, x, y, inner_w, NEO_color(NEO_RED), -1);
		y += err_h;
	}
	y += gap;

	int grid_x = x;
	int grid_y = y;
	// Draw the unselected keys first so the selected key's shadow sits on top.
	for (int row = 0; row < 5; row++) {
		int count = row == 4 ? 5 : 10;
		for (int idx = 0; idx < count; idx++) {
			int col = row == 4 ? idx * 2 : idx;
			if (row == kb.row && col == kb.col) continue;
			int span = row == 4 ? 2 : 1;
			SDL_Rect r = {
				grid_x + (row == 4 ? (col / 2) * (2 * key_w + key_gap)
					: col * (key_w + key_gap)),
				grid_y + row * (key_h + key_gap),
				span * key_w + (span - 1) * key_gap,
				key_h,
			};
			NEO_round_card_flat(surface, r, NEO_color(NEO_PAPER), border, NEO_RADIUS_SM);
			const char* label = kb_key_label(kb.layout, row, col);
			TTF_Font* key_font = row == 4 ? font.neoSmall : font.neo;
			int th = TTF_FontHeight(key_font);
			NEO_text(surface, key_font, label, r.x, r.y + (r.h - th) / 2, r.w,
				NEO_color(NEO_INK), 0);
		}
	}
	if (kb.row >= 0 && kb.row <= 4 && kb.col >= 0 && kb.col <= 9) {
		int row = kb.row;
		int span = row == 4 ? 2 : 1;
		SDL_Rect r = {
			grid_x + (row == 4 ? (kb.col / 2) * (2 * key_w + key_gap)
				: kb.col * (key_w + key_gap)),
			grid_y + row * (key_h + key_gap),
			span * key_w + (span - 1) * key_gap,
			key_h,
		};
		NEO_card(surface, r, NEO_color(NEO_ROLE_SELECT), border, shadow);
		const char* label = kb_key_label(kb.layout, row, kb.col);
		TTF_Font* key_font = row == 4 ? font.neoSmall : font.neoBold;
		int th = TTF_FontHeight(key_font);
		NEO_text(surface, key_font, label, r.x, r.y + (r.h - th) / 2, r.w,
			NEO_color(NEO_ACCENT_INK), 0);
	}

	kb.surface = surface;
	kb.surf_w = surf_w;
	kb.surf_h = surf_h;
	int hint_top = screen->h - pad - NEO_HINT_H;
	int avail_top = pad;
	int avail_bottom = hint_top - SCALE1(8);
	if (avail_bottom <= avail_top) avail_bottom = screen->h;
	kb.target.x = (screen->w - surf_w) / 2;
	kb.target.y = avail_top + (avail_bottom - avail_top - surf_h) / 2;
	kb.target.w = surf_w;
	kb.target.h = surf_h;
	kb.card_dirty = 0;
}

static void draw_keyboard(Uint32 now) {
	if (ui_mode != UI_KEYBOARD || kb.kind == KB_NONE) return;
	float progress = 1.0f;
	if (kb.pop_active) {
		progress = (float)(now - kb.start) / (float)MENU_POP_MS;
		if (progress < 0.0f) progress = 0.0f;
		if (progress >= 1.0f) {
			progress = 1.0f;
			kb.pop_active = 0;
		}
	}
	if (!kb.surface || kb.card_dirty) render_keyboard_surface();
	float fade_t = progress * 1.8f;
	if (fade_t > 1.0f) fade_t = 1.0f;
	float fade = 0.25f + 0.75f * NEO_ease_out_cubic(fade_t);
	uint32_t scrim = (uint32_t)(0x88 * fade) & 0xffu;
	NEO_fill_alpha(screen, (SDL_Rect){ 0, 0, screen->w, screen->h }, scrim);
	if (kb.surface) NEO_pop_blit(screen, kb.surface, kb.target, progress);
	NEO_blitButtonGroup((char*[]){ "A", "TYPE", "Y", "CANCEL", NULL }, 0, screen, 0);
	NEO_blitButtonGroup((char*[]){ "B", "DEL", "X", "SAVE", NULL }, 1, screen, 1);
}

static void refresh_after_change(Pane* source, int source_index, const char* source_select,
		Pane* other, int other_index, const char* other_select) {
	if (source) pane_reload(source, source_index, source_select);
	if (other) pane_reload(other, other_index, other_select);
	pane_dirty[0] = 1;
	pane_dirty[1] = 1;
}

static void keyboard_commit(void) {
	const char* name = kb.text;
	if (!name[0]) {
		kb_set_error("Name cannot be empty");
		return;
	}
	if (strchr(name, '/')) {
		kb_set_error("Name cannot contain /");
		return;
	}
	if (!strcmp(name, ".") || !strcmp(name, "..")) {
		kb_set_error("That name is reserved");
		return;
	}
	if (strlen(name) >= FILE_NAME_MAX) {
		kb_set_error("Name is too long");
		return;
	}
	Pane* pane = &panes[kb.pane];
	Pane* other = &panes[1 - kb.pane];
	char destination[FILE_PATH_MAX];
	if (!path_join(pane->path, name, destination, sizeof(destination))) {
		kb_set_error("Name is too long");
		return;
	}
	struct stat existing;
	if (lstat(destination, &existing) == 0) {
		if (kb.kind == KB_RENAME) {
			char old_name[FILE_NAME_MAX];
			get_selected_name(pane, old_name, sizeof(old_name));
			if (!strcmp(old_name, name)) {
				keyboard_close();
				return;
			}
		}
		kb_set_error("Name already exists");
		return;
	}

	if (kb.kind == KB_MKDIR) {
		if (mkdir(destination, 0755) != 0) {
			char err[256];
			fs_error(err, sizeof(err), "Cannot create folder", destination);
			keyboard_close();
			show_error_overlay("New folder failed. %s", err);
			return;
		}
		int selected = pane->selected;
		keyboard_close();
		refresh_after_change(pane, selected, name, other, other->selected, NULL);
		return;
	}

	char old_name[FILE_NAME_MAX];
	get_selected_name(pane, old_name, sizeof(old_name));
	if (!old_name[0]) {
		keyboard_close();
		return;
	}
	if (!strcmp(old_name, name)) {
		keyboard_close();
		return;
	}
	char source_path[FILE_PATH_MAX];
	if (!path_join(pane->path, old_name, source_path, sizeof(source_path))) {
		kb_set_error("Path is too long");
		return;
	}

	int selected = pane->selected;
	int other_selected = other->selected;
	char other_name[FILE_NAME_MAX];
	get_selected_name(other, other_name, sizeof(other_name));
	int same_dir = !strcmp(pane->path, other->path);
	struct stat source_stat;
	int source_is_dir = lstat(source_path, &source_stat) == 0 && S_ISDIR(source_stat.st_mode);
	char rewritten_other[FILE_PATH_MAX];
	int rewrite_other = 0;
	if (source_is_dir) {
		rewrite_other = path_prefix_replace(other->path, source_path, destination,
			rewritten_other, sizeof(rewritten_other));
	}

	char err[256] = "";
	if (!move_path(source_path, destination, err, sizeof(err))) {
		keyboard_close();
		show_error_overlay("Rename failed. %s", err[0] ? err : "Unknown error");
		return;
	}
	keyboard_close();
	if (rewrite_other) {
		pane_open(other, rewritten_other, other_name[0] ? other_name : NULL);
	}
	else if (same_dir) {
		pane_reload(other, other_selected, name);
	}
	else {
		pane_reload(other, other_selected, other_name[0] ? other_name : NULL);
	}
	pane_reload(pane, selected, name);
	pane_dirty[0] = 1;
	pane_dirty[1] = 1;
}

static void kb_activate_key(void) {
	if (kb.row < 4) {
		const char* label = kb_key_label(kb.layout, kb.row, kb.col);
		kb_append(label);
		return;
	}
	switch (kb.col / 2) {
	case 0: // shift / abc
		if (kb.layout == 2) kb.layout = 0;
		else kb.layout = kb.layout == 0 ? 1 : 0;
		kb.card_dirty = 1;
		break;
	case 1: // symbols
		kb.layout = kb.layout == 2 ? 0 : 2;
		kb.card_dirty = 1;
		break;
	case 2:
		kb_append(" ");
		break;
	case 3:
		kb_backspace();
		break;
	default:
		keyboard_commit();
		break;
	}
}

///////////////////////////////////////
// Actions from the overlay menus

static void execute_delete(void) {
	Pane* source = &panes[active_pane];
	Pane* other = &panes[1 - active_pane];
	if (source->selected < 0 || source->selected >= source->count) return;
	FileEntry entry = source->entries[source->selected];
	int source_index = source->selected;
	int other_index = other->selected;
	char other_name[FILE_NAME_MAX];
	get_selected_name(other, other_name, sizeof(other_name));
	char path[FILE_PATH_MAX];
	if (!path_join(source->path, entry.name, path, sizeof(path))) {
		show_error_overlay("Path is too long");
		return;
	}
	char err[256] = "";
	if (!remove_path_recursive(path, err, sizeof(err))) {
		show_error_overlay("Delete failed. %s", err[0] ? err : "Unknown error");
		return;
	}
	refresh_after_change(source, source_index, NULL, other, other_index,
		other_name[0] ? other_name : NULL);
}

static void execute_copy_move(int move) {
	Pane* source = &panes[active_pane];
	Pane* other = &panes[1 - active_pane];
	if (source->selected < 0 || source->selected >= source->count) return;
	FileEntry entry = source->entries[source->selected];
	if (!strcmp(source->path, other->path)) {
		show_error_overlay("The other pane is already in this folder.");
		return;
	}
	char source_path[FILE_PATH_MAX];
	char destination[FILE_PATH_MAX];
	if (!path_join(source->path, entry.name, source_path, sizeof(source_path)) ||
			!path_join(other->path, entry.name, destination, sizeof(destination))) {
		show_error_overlay("Path is too long");
		return;
	}
	if (entry.is_dir && path_is_within(destination, source_path)) {
		show_error_overlay("Cannot %s a folder into itself.", move ? "move" : "copy");
		return;
	}
	struct stat existing;
	if (lstat(destination, &existing) == 0) {
		show_error_overlay("Already exists in the other pane: %s", entry.name);
		return;
	}
	char err[256] = "";
	int ok = move ? move_path(source_path, destination, err, sizeof(err))
		: copy_path_recursive(source_path, destination, err, sizeof(err));
	if (!ok) {
		show_error_overlay("%s failed. %s", move ? "Move" : "Copy",
			err[0] ? err : "Unknown error");
		return;
	}
	int source_index = source->selected;
	int other_index = other->selected;
	refresh_after_change(source, source_index, move ? NULL : entry.name,
		other, other_index, entry.name);
}

static void open_context_overlay(void) {
	Pane* pane = &panes[active_pane];
	if (pane->selected < 0 || pane->selected >= pane->count) return;
	FileEntry* entry = &pane->entries[pane->selected];
	const char* options[] = {
		"COPY TO OTHER PANE",
		"MOVE TO OTHER PANE",
		"RENAME",
		"DELETE",
	};
	overlay_open(OVERLAY_CONTEXT, entry->is_dir ? "FOLDER" : "FILE",
		entry->is_dir ? NEO_color(NEO_LILAC) : NEO_color(NEO_CYAN),
		entry->name, options, 4);
}

static void open_delete_confirm(void) {
	Pane* pane = &panes[active_pane];
	if (pane->selected < 0 || pane->selected >= pane->count) return;
	FileEntry* entry = &pane->entries[pane->selected];
	const char* options[] = { "CANCEL", "DELETE" };
	overlay_open(OVERLAY_CONFIRM_DELETE, "DELETE", NEO_color(NEO_RED),
		entry->name, options, 2);
}

static void open_system_overlay(void) {
	const char* options[] = { "NEW FOLDER", "FULL CONTROLS", "CLOSE FILES" };
	overlay_open(OVERLAY_SYSTEM, "MENU", NEO_color(NEO_ORANGE),
		"FILES", options, 3);
}

static void overlay_activate(void) {
	switch (overlay.kind) {
	case OVERLAY_SYSTEM:
		if (overlay.selected == 0) {
			overlay_close();
			open_keyboard(KB_MKDIR);
		}
		else if (overlay.selected == 1) {
			overlay_close();
			ui_mode = UI_CONTROLS;
		}
		else {
			overlay_close();
			quit_requested = 1;
		}
		break;
	case OVERLAY_CONTEXT:
		if (overlay.selected == 0) {
			overlay_close();
			execute_copy_move(0);
		}
		else if (overlay.selected == 1) {
			overlay_close();
			execute_copy_move(1);
		}
		else if (overlay.selected == 2) {
			overlay_close();
			open_keyboard(KB_RENAME);
		}
		else if (overlay.selected == 3) {
			overlay_close();
			open_delete_confirm();
		}
		break;
	case OVERLAY_CONFIRM_DELETE:
		if (overlay.selected == 1) {
			overlay_close();
			execute_delete();
		}
		else {
			overlay_close();
		}
		break;
	case OVERLAY_ERROR:
		overlay_close();
		break;
	default:
		overlay_close();
		break;
	}
}

///////////////////////////////////////
// Pane rendering and focus switching

static uint32_t pane_accent(int index) {
	return NEO_color(index == 0 ? NEO_LILAC : NEO_CYAN);
}

static void render_pane(SDL_Surface* dst, int index) {
	Pane* pane = &panes[index];
	NEO_fill(dst, (SDL_Rect){ 0, 0, dst->w, dst->h }, NEO_color(NEO_BG));
	int pad = SCALE1(PADDING);
	SDL_Rect bar = { pad, 0, dst->w - pad * 2, layout_path_h };
	NEO_card(dst, bar, NEO_color(NEO_PAPER), NEO_border_width(), NEO_shadow_offset());
	int inner = SCALE1(4);
	int tag_h = SCALE1(11);
	const char* label = index == 0 ? "LEFT" : "RIGHT";
	int tag_w = NEO_tag(dst, font.label, label, bar.x + inner,
		bar.y + (bar.h - tag_h) / 2, tag_h, pane_accent(index));

	char meta[32] = "";
	if (pane->selected >= 0 && pane->selected < pane->count)
		entry_meta(&pane->entries[pane->selected], meta, sizeof(meta));
	int meta_w = meta[0] ? NEO_text_width(font.label, meta) : 0;
	int path_x = bar.x + inner + tag_w + SCALE1(4);
	int right = bar.x + bar.w - inner;
	int path_w = right - path_x - (meta_w ? meta_w + SCALE1(4) : 0);
	if (path_w < SCALE1(20)) path_w = SCALE1(20);
	TTF_Font* path_font = index == active_pane ? font.neoBold : font.neo;
	char path_fit[FILE_PATH_MAX + 8];
	fit_path_tail(path_font, pane->path, path_fit, sizeof(path_fit), path_w);
	NEO_text(dst, path_font, path_fit, path_x,
		bar.y + (bar.h - TTF_FontHeight(path_font)) / 2, path_w,
		NEO_color(NEO_INK), -1);
	if (meta_w > 0) {
		NEO_text(dst, font.label, meta, right - meta_w,
			bar.y + (bar.h - TTF_FontHeight(font.label)) / 2, meta_w,
			NEO_color(NEO_INK_SOFT), 1);
	}

	if (pane->count == 0) {
		SDL_Rect area = { pad, layout_list_top, dst->w - pad * 2,
			dst->h - layout_list_top };
		NEO_message(dst, "Empty folder", area);
		return;
	}
	pane_adjust_scroll(pane);
	int shake_y = index == active_pane ? NEO_shake_offset(&pane->shake) : 0;
	int selected_row = pane->selected - pane->scroll;
	for (int j = 0; j < layout_rows; j++) {
		int entry_index = pane->scroll + j;
		if (entry_index >= pane->count) break;
		if (j == selected_row) continue;
		SDL_Rect row = { pad, layout_list_top + j * NEO_ROW_H,
			dst->w - pad * 2, NEO_ROW_H };
		char row_meta[32];
		entry_meta(&pane->entries[entry_index], row_meta, sizeof(row_meta));
		NEO_list_row(dst, row, pane->entries[entry_index].name, row_meta,
			NEO_ROW_NORMAL);
	}
	if (selected_row >= 0 && selected_row < layout_rows) {
		SDL_Rect row = { pad,
			layout_list_top + selected_row * NEO_ROW_H +
				(index == active_pane ? shake_y : 0),
			dst->w - pad * 2, NEO_ROW_H };
		char row_meta[32];
		entry_meta(&pane->entries[pane->selected], row_meta, sizeof(row_meta));
		int state = index == active_pane ? NEO_ROW_SELECTED : NEO_ROW_INACTIVE;
		NEO_list_row(dst, row, pane->entries[pane->selected].name, row_meta,
			state);
	}
}

static void compute_layout(void) {
	int pad = SCALE1(PADDING);
	layout_pane_w = screen->w * 2 / 3;
	layout_pan_max = layout_pane_w * 2 - screen->w;
	if (layout_pan_max < 0) layout_pan_max = 0;
	layout_content_top = pad + NEO_HEADER_H + SCALE1(6);
	layout_content_bottom = screen->h - pad - NEO_HINT_H - SCALE1(6);
	layout_content_h = layout_content_bottom - layout_content_top;
	if (layout_content_h < SCALE1(40)) layout_content_h = SCALE1(40);
	layout_path_h = SCALE1(18);
	layout_list_top = layout_path_h + SCALE1(3);
	layout_rows = (layout_content_h - layout_list_top) / NEO_ROW_H;
	if (layout_rows < 1) layout_rows = 1;

	for (int i = 0; i < 2; i++) {
		free_surface(&pane_surf[i]);
		pane_surf[i] = SDL_CreateRGBSurfaceWithFormat(0, layout_pane_w,
			layout_content_h, screen->format->BitsPerPixel, screen->format->format);
		pane_dirty[i] = 1;
	}
}

static void switch_pane(int target, int sync_directory) {
	if (target < 0 || target > 1 || target == active_pane) return;
	Pane* source = &panes[active_pane];
	Pane* destination = &panes[target];
	if (sync_directory) {
		char selected[FILE_NAME_MAX];
		get_selected_name(source, selected, sizeof(selected));
		if (!pane_open(destination, source->path, selected[0] ? selected : NULL)) {
			show_error_overlay("Cannot open %s", source->path);
			return;
		}
		destination->scroll = source->scroll;
		pane_adjust_scroll(destination);
		pane_dirty[target] = 1;
	}
	panes[active_pane].shake.active = 0;
	active_pane = target;
	pane_dirty[0] = 1;
	pane_dirty[1] = 1;

	int target_camera = target == 0 ? 0 : layout_pan_max;
	if (!CFG_getMenuTransitions() || camera_duration <= 0) {
		camera_x = (float)target_camera;
		camera_active = 0;
		return;
	}
	int from = (int)(camera_x >= 0 ? camera_x + 0.5f : camera_x - 0.5f);
	if (from == target_camera) {
		camera_x = (float)target_camera;
		camera_active = 0;
		return;
	}
	camera_from = from;
	camera_to = target_camera;
	camera_start = SDL_GetTicks();
	camera_duration = CFG_getMenuTransitionDuration();
	if (camera_duration < 1) camera_duration = 1;
	camera_active = 1;
}

///////////////////////////////////////
// Main rendering and input

static void draw_base(Uint32 now) {
	NEO_fill(screen, (SDL_Rect){ 0, 0, screen->w, screen->h }, NEO_color(NEO_BG));

	if (camera_active) {
		float t = (float)(now - camera_start) / (float)camera_duration;
		if (t >= 1.0f) {
			camera_x = (float)camera_to;
			camera_active = 0;
		}
		else {
			if (t < 0.0f) t = 0.0f;
			float e = NEO_spring_ease(t);
			camera_x = (float)camera_from +
				((float)camera_to - (float)camera_from) * e;
		}
	}

	for (int i = 0; i < 2; i++) {
		int shake_active = i == active_pane && NEO_shake_active(&panes[i].shake);
		if (pane_dirty[i] || shake_active) {
			if (pane_surf[i]) render_pane(pane_surf[i], i);
			pane_dirty[i] = 0;
		}
	}
	int cam = (int)(camera_x >= 0 ? camera_x + 0.5f : camera_x - 0.5f);
	for (int i = 0; i < 2; i++) {
		if (!pane_surf[i]) continue;
		SDL_Rect dst = {
			i * layout_pane_w - cam,
			layout_content_top,
			pane_surf[i]->w,
			pane_surf[i]->h,
		};
		SDL_BlitSurface(pane_surf[i], NULL, screen, &dst);
	}

	int pad = SCALE1(PADDING);
	int hardware_w = NEO_blitHardwareGroup(screen, show_setting);
	NEO_header(screen, "TOOL", "FILES",
		screen->w - pad - hardware_w - SCALE1(12));
	if (ui_mode == UI_BROWSE) {
		if (show_setting && !GetHDMI()) {
			NEO_blitHardwareHints(screen, show_setting);
		}
		else {
			NEO_blitButtonGroup((char*[]){ "MENU", "MORE", "X", "ACTIONS",
				NULL }, 0, screen, 0);
		}
		NEO_blitButtonGroup((char*[]){ "B", "UP", "A", "OPEN", NULL },
			1, screen, 1);
	}
}

static void draw_controls(void) {
	int pad = SCALE1(PADDING);
	NEO_fill(screen, (SDL_Rect){ 0, 0, screen->w, screen->h }, NEO_color(NEO_BG));
	int hardware_w = NEO_blitHardwareGroup(screen, show_setting);
	NEO_header(screen, "TOOL", "CONTROLS",
		screen->w - pad - hardware_w - SCALE1(12));

	int content_top = layout_content_top;
	int content_bottom = layout_content_bottom;
	int count = (int)(sizeof(control_hints) / sizeof(control_hints[0]));
	int gap = SCALE1(2);
	int available_h = content_bottom - content_top;
	if (available_h < 1) available_h = 1;
	int row_h = (available_h - gap * (count - 1)) / count;
	if (row_h > SCALE1(28)) row_h = SCALE1(28);
	if (row_h < SCALE1(12)) row_h = SCALE1(12);
	int total_h = row_h * count + gap * (count - 1);
	int y = content_top + (available_h - total_h) / 2;
	if (y < content_top) y = content_top;

	int inner = SCALE1(4);
	int tag_h = SCALE1(11);
	int tag_gap = SCALE1(4);
	int text_gap = SCALE1(1);
	int margin = SCALE1(1);
	TTF_Font* title_font = font.neo;
	TTF_Font* desc_font = font.label;
	int title_h = TTF_FontHeight(title_font);
	int desc_h = TTF_FontHeight(desc_font);
	if (title_h + text_gap + desc_h + margin * 2 > row_h) {
		title_font = font.neoSmall;
		title_h = TTF_FontHeight(title_font);
	}
	if (title_h + text_gap + desc_h + margin * 2 > row_h && desc_h > 0) {
		text_gap = 0;
	}
	int block_h = title_h + text_gap + desc_h;

	for (int i = 0; i < count; i++) {
		const ControlHint* hint = &control_hints[i];
		SDL_Rect row = { pad, y + i * (row_h + gap), screen->w - pad * 2, row_h };
		NEO_card(screen, row, NEO_color(NEO_PAPER),
			NEO_border_width(), NEO_shadow_offset());
		int tag_w = NEO_tag(screen, font.label, hint->keys,
			row.x + inner, row.y + (row.h - tag_h) / 2, tag_h,
			NEO_color(hint->accent_role));
		int text_x = row.x + inner + tag_w + tag_gap;
		int text_w = row.x + row.w - inner - text_x;
		if (text_w < SCALE1(20)) text_w = SCALE1(20);
		int ty = row.y + (row.h - block_h) / 2;
		if (ty < row.y + SCALE1(1)) ty = row.y + SCALE1(1);
		char fitted[160];
		NEO_fit_text(title_font, hint->title, fitted, sizeof(fitted), text_w);
		NEO_text(screen, title_font, fitted, text_x, ty, text_w,
			NEO_color(NEO_INK), -1);
		NEO_fit_text(desc_font, hint->description, fitted, sizeof(fitted), text_w);
		NEO_text(screen, desc_font, fitted, text_x, ty + title_h + text_gap,
			text_w, NEO_color(NEO_INK_SOFT), -1);
	}

	if (show_setting && !GetHDMI()) {
		NEO_blitHardwareHints(screen, show_setting);
	}
	NEO_blitButtonGroup((char*[]){ "B", "BACK", NULL }, 1, screen, 1);
}

static void draw_image(void) {
	int pad = SCALE1(PADDING);
	NEO_fill(screen, (SDL_Rect){ 0, 0, screen->w, screen->h }, NEO_color(NEO_BG));
	int hardware_w = NEO_blitHardwareGroup(screen, show_setting);
	int header_right = screen->w - pad - hardware_w - SCALE1(12);
	int capped_right = pad + SCALE1(240);
	if (header_right > capped_right) header_right = capped_right;
	NEO_header(screen, "TOOL", viewer.name[0] ? viewer.name : "IMAGE",
		header_right);

	SDL_Rect view = {
		pad,
		layout_content_top,
		screen->w - pad * 2,
		layout_content_bottom - layout_content_top,
	};
	NEO_card(screen, view, NEO_color(NEO_PAPER),
		NEO_border_width(), NEO_shadow_offset());
	if (viewer.source && viewer.source->w > 0 && viewer.source->h > 0) {
		int inner = SCALE1(4);
		int avail_w = view.w - inner * 2;
		int avail_h = view.h - inner * 2;
		if (avail_w < 1) avail_w = 1;
		if (avail_h < 1) avail_h = 1;
		double scale = 1.0;
		if (viewer.source->w > avail_w || viewer.source->h > avail_h) {
			double sx = (double)avail_w / (double)viewer.source->w;
			double sy = (double)avail_h / (double)viewer.source->h;
			scale = sx < sy ? sx : sy;
		}
		int draw_w = (int)((double)viewer.source->w * scale + 0.5);
		int draw_h = (int)((double)viewer.source->h * scale + 0.5);
		if (draw_w < 1) draw_w = 1;
		if (draw_h < 1) draw_h = 1;
		if (draw_w > avail_w) draw_w = avail_w;
		if (draw_h > avail_h) draw_h = avail_h;
		SDL_Rect dst = {
			view.x + (view.w - draw_w) / 2,
			view.y + (view.h - draw_h) / 2,
			draw_w,
			draw_h,
		};
		if (draw_w == viewer.source->w && draw_h == viewer.source->h) {
			SDL_BlitSurface(viewer.source, NULL, screen, &dst);
		}
		else {
			SDL_BlitScaled(viewer.source, NULL, screen, &dst);
		}
	}

	if (show_setting && !GetHDMI()) {
		NEO_blitHardwareHints(screen, show_setting);
	}
	else {
		NEO_blitButtonGroup((char*[]){ "L1/R1", "PREV/NEXT", NULL },
			0, screen, 0);
	}
	NEO_blitButtonGroup((char*[]){ "B", "CLOSE", NULL }, 1, screen, 1);
}

static void draw_app(Uint32 now) {
	if (ui_mode == UI_CONTROLS) {
		draw_controls();
		return;
	}
	if (ui_mode == UI_IMAGE) {
		draw_image();
		return;
	}
	draw_base(now);
	if (ui_mode == UI_OVERLAY) draw_overlay(now);
	else if (ui_mode == UI_KEYBOARD) draw_keyboard(now);
}

static int any_animation_active(void) {
	if (camera_active) return 1;
	if (NEO_shake_active(&panes[0].shake) ||
			NEO_shake_active(&panes[1].shake)) return 1;
	if (ui_mode == UI_OVERLAY) {
		if (overlay.pop_active || NEO_shake_active(&overlay.shake)) return 1;
	}
	if (ui_mode == UI_KEYBOARD) {
		if (kb.pop_active) return 1;
	}
	return 0;
}

static void handle_browse(Uint32 now, int* dirty) {
	Pane* pane = &panes[active_pane];
	if (PAD_tappedMenu(now)) {
		open_system_overlay();
		*dirty = 1;
		return;
	}
	if (PAD_justPressed(BTN_L1) || PAD_justPressed(BTN_DPAD_LEFT)) {
		switch_pane(0, 0);
		*dirty = 1;
		return;
	}
	if (PAD_justPressed(BTN_R1) || PAD_justPressed(BTN_DPAD_RIGHT)) {
		switch_pane(1, 0);
		*dirty = 1;
		return;
	}
	if (PAD_justPressed(BTN_L2)) {
		switch_pane(0, 1);
		*dirty = 1;
		return;
	}
	if (PAD_justPressed(BTN_R2)) {
		switch_pane(1, 1);
		*dirty = 1;
		return;
	}
	if (pane->count > 0) {
		if (PAD_justRepeated(BTN_UP)) {
			int previous = pane->selected;
			if (pane->selected > 0) pane->selected--;
			else if (PAD_justPressed(BTN_UP)) pane->selected = pane->count - 1;
			if (pane->selected != previous) {
				pane_adjust_scroll(pane);
				NEO_shake_start(&pane->shake, pane->selected > previous ? 1 : -1,
					CFG_getMenuAnimations());
				pane_dirty[active_pane] = 1;
				*dirty = 1;
			}
		}
		else if (PAD_justRepeated(BTN_DOWN)) {
			int previous = pane->selected;
			if (pane->selected < pane->count - 1) pane->selected++;
			else if (PAD_justPressed(BTN_DOWN)) pane->selected = 0;
			if (pane->selected != previous) {
				pane_adjust_scroll(pane);
				NEO_shake_start(&pane->shake, pane->selected > previous ? 1 : -1,
					CFG_getMenuAnimations());
				pane_dirty[active_pane] = 1;
				*dirty = 1;
			}
		}
		else if (PAD_justPressed(BTN_A)) {
			FileEntry entry = pane->entries[pane->selected];
			if (entry.is_dir) {
				char child[FILE_PATH_MAX];
				if (!path_join(pane->path, entry.name, child, sizeof(child))) {
					show_error_overlay("Path is too long");
				}
				else if (pane_open(pane, child, NULL)) {
					pane_dirty[active_pane] = 1;
				}
				else {
					show_error_overlay("Cannot open folder: %s", entry.name);
				}
				*dirty = 1;
			}
			else if (is_image_filename(entry.name)) {
				if (!open_image_selected(pane, active_pane)) {
					show_error_overlay("Cannot open image: %s", entry.name);
				}
				*dirty = 1;
			}
		}
		else if (PAD_justPressed(BTN_X)) {
			open_context_overlay();
			*dirty = 1;
		}
	}
	if (PAD_justPressed(BTN_B)) {
		if (pane_go_parent(pane)) {
			pane_dirty[active_pane] = 1;
			*dirty = 1;
		}
	}
}

static void handle_overlay(Uint32 now, int* dirty) {
	(void)now;
	if (overlay.kind == OVERLAY_NONE) {
		ui_mode = UI_BROWSE;
		return;
	}
	if (overlay.option_count > 1) {
		if (PAD_justRepeated(BTN_UP)) {
			overlay_move_selection(-1, PAD_justPressed(BTN_UP) ? 1 : 0);
			*dirty = 1;
		}
		else if (PAD_justRepeated(BTN_DOWN)) {
			overlay_move_selection(1, PAD_justPressed(BTN_DOWN) ? 1 : 0);
			*dirty = 1;
		}
	}
	if (PAD_justPressed(BTN_A)) {
		overlay_activate();
		*dirty = 1;
	}
	else if (PAD_justPressed(BTN_B)) {
		overlay_close();
		*dirty = 1;
	}
}

static void handle_controls(Uint32 now, int* dirty) {
	(void)now;
	if (PAD_justPressed(BTN_B) || PAD_tappedMenu(now)) {
		ui_mode = UI_BROWSE;
		*dirty = 1;
	}
}

static void handle_image(Uint32 now, int* dirty) {
	(void)now;
	if (PAD_justPressed(BTN_B)) {
		image_close();
		*dirty = 1;
		return;
	}
	if (PAD_justPressed(BTN_LEFT) || PAD_justPressed(BTN_L1)) {
		image_step(-1);
		*dirty = 1;
	}
	else if (PAD_justPressed(BTN_RIGHT) || PAD_justPressed(BTN_R1)) {
		image_step(1);
		*dirty = 1;
	}
}

static void handle_keyboard(Uint32 now, int* dirty) {
	(void)now;
	if (kb.kind == KB_NONE) {
		ui_mode = UI_BROWSE;
		return;
	}
	if (PAD_justRepeated(BTN_UP)) {
		kb_move_row(-1);
		*dirty = 1;
	}
	else if (PAD_justRepeated(BTN_DOWN)) {
		kb_move_row(1);
		*dirty = 1;
	}
	else if (PAD_justRepeated(BTN_LEFT)) {
		kb_move_col(-1);
		*dirty = 1;
	}
	else if (PAD_justRepeated(BTN_RIGHT)) {
		kb_move_col(1);
		*dirty = 1;
	}
	else if (PAD_justPressed(BTN_A)) {
		kb_activate_key();
		*dirty = 1;
	}
	else if (PAD_justRepeated(BTN_B)) {
		if (kb.text[0]) {
			kb_backspace();
			*dirty = 1;
		}
	}
	else if (PAD_justPressed(BTN_X)) {
		keyboard_commit();
		*dirty = 1;
	}
	else if (PAD_justPressed(BTN_Y)) {
		keyboard_close();
		*dirty = 1;
	}
	else if (PAD_justPressed(BTN_SELECT)) {
		kb.layout = (kb.layout + 1) % 3;
		kb.card_dirty = 1;
		*dirty = 1;
	}
}

int main(int argc, char** argv) {
	(void)argc;
	(void)argv;
	PWR_setCPUSpeed(CPU_SPEED_AUTO);
	InitSettings();

	GFX_UI_NEO = 1;
	screen = GFX_init(MODE_MAIN);
	GFX_setClearColor(NEO_color(NEO_BG));
	PAD_init();
	PWR_init();

	signal(SIGINT, sig_handler);
	signal(SIGTERM, sig_handler);

	compute_layout();

	char start_path[FILE_PATH_MAX];
	snprintf(start_path, sizeof(start_path), "%s", SDCARD_PATH);
	if (!pane_open(&panes[0], start_path, NULL)) pane_open(&panes[0], "/", NULL);
	if (access(START_OTHER_PATH, R_OK) == 0)
		snprintf(start_path, sizeof(start_path), "%s", START_OTHER_PATH);
	if (!pane_open(&panes[1], start_path, NULL)) pane_open(&panes[1], "/", NULL);
	active_pane = 0;
	camera_x = 0.0f;
	camera_active = 0;
	camera_duration = CFG_getMenuTransitionDuration();
	pane_dirty[0] = pane_dirty[1] = 1;

	int dirty = 1;
	uint32_t next_status_check = 0;
	int was_online = PWR_isOnline();
	int had_charging = PWR_isCharging();
	int had_battery = PWR_getBattery();
	int had_bt = PLAT_btIsConnected();
	int had_audio = GetAudioSink();
	ConnectionStrength had_strength = PLAT_connectionStrength();

	while (!quit_requested) {
		GFX_startFrame();
		PAD_poll();
		if (PAD_shouldQuit()) break;
		uint32_t now = SDL_GetTicks();

		if (ui_mode == UI_BROWSE) handle_browse(now, &dirty);
		else if (ui_mode == UI_OVERLAY) handle_overlay(now, &dirty);
		else if (ui_mode == UI_KEYBOARD) handle_keyboard(now, &dirty);
		else if (ui_mode == UI_CONTROLS) handle_controls(now, &dirty);
		else if (ui_mode == UI_IMAGE) handle_image(now, &dirty);

		PWR_update(&dirty, &show_setting, NULL, NULL);

		if (now >= next_status_check) {
			next_status_check = now + 1000;
			int online = PWR_isOnline();
			int charging = PWR_isCharging();
			int battery = PWR_getBattery();
			int bt = PLAT_btIsConnected();
			int audio = GetAudioSink();
			ConnectionStrength strength = PLAT_connectionStrength();
			if (online != was_online || charging != had_charging ||
					battery != had_battery || bt != had_bt ||
					audio != had_audio || strength != had_strength) {
				was_online = online;
				had_charging = charging;
				had_battery = battery;
				had_bt = bt;
				had_audio = audio;
				had_strength = strength;
				dirty = 1;
			}
		}

		if (GFX_hdmiChanged()) quit_requested = 1;

		if (dirty || any_animation_active()) {
			uint32_t draw_now = SDL_GetTicks();
			draw_app(draw_now);
			GFX_flip(screen);
			dirty = any_animation_active() ? 1 : 0;
		}
		else {
			GFX_sync();
		}
	}

	free_surface(&overlay.surface);
	free_surface(&kb.surface);
	if (viewer.source) SDL_FreeSurface(viewer.source);
	free_surface(&pane_surf[0]);
	free_surface(&pane_surf[1]);
	pane_free_entries(&panes[0]);
	pane_free_entries(&panes[1]);
	QuitSettings();
	PWR_quit();
	PAD_quit();
	GFX_quit();
	return EXIT_SUCCESS;
}
