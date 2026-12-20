/*
 * Pak Store - Neo community pak browser, installer and updater for NextUI.
 *
 * Fetches the community storefront JSON, tracks installed paks in the same
 * SQLite database layout as the original store, and installs/updates/removes
 * paks on the SD card. The UI is built from the shared Neo components.
 */

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdint.h>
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
#include "storefront.h"
#include "pakdb.h"
#include "pakops.h"

extern char** environ;

#define MAX_LIST_ITEMS 512
#define MAX_BROWSE_CATS 24
#define MAX_DETAIL_BLOCKS 220
#define MAX_INFO_BLOCKS 48
#define MENU_POP_MS 220
#define SCROLL_STEP SCALE1(12)
#define SHOT_STAGE_H SCALE1(86)
#define SHOT_GAP SCALE1(4)

typedef enum {
	SCREEN_LOADING,
	SCREEN_LOAD_ERROR,
	SCREEN_MAIN,
	SCREEN_BROWSE,
	SCREEN_PAKLIST,
	SCREEN_DETAIL,
	SCREEN_UPDATES,
	SCREEN_MANAGE,
	SCREEN_SETTINGS,
	SCREEN_INFO,
	SCREEN_RESULT,
} Screen;

typedef enum {
	DETAIL_FROM_LIST,
	DETAIL_FROM_UPDATES,
	DETAIL_FROM_MANAGE,
} DetailSource;

typedef enum {
	OVERLAY_NONE,
	OVERLAY_CONFIRM_UNINSTALL,
	OVERLAY_CONFIRM_EXPERIMENTAL,
	OVERLAY_CONFIRM_UPDATE_ALL,
	OVERLAY_INFO,
} OverlayKind;

typedef enum {
	RESULT_BACK_TO_DETAIL,
	RESULT_AFTER_UNINSTALL,
	RESULT_AFTER_UPDATE_BATCH,
	RESULT_QUIT,
} ResultRoute;

typedef enum {
	OP_INSTALL,
	OP_UPDATE,
	OP_UPDATE_ALL,
	OP_UNINSTALL,
} OpKind;

typedef struct {
	TTF_Font* font;
	uint32_t color;
	int line_gap;
	int gap_after;
	char* text;
	int height;
} TextBlock;

typedef struct {
	TextBlock blocks[MAX_DETAIL_BLOCKS];
	int count;
	SDL_Surface* surface;
	int width;
	int height;
} TextPanel;

typedef struct {
	char name[64];
	int count;
} BrowseCat;

typedef struct {
	int active;
	int pak_index;
	DetailSource source;
	int scroll;
	int max_scroll;
	int shot_index;
	int shot_count;
	int shot_state[PAKSTORE_MAX_SCREENSHOTS];
	SDL_Surface* shot_surface[PAKSTORE_MAX_SCREENSHOTS];
	pid_t fetch_pid;
	int fetch_slot;
	char fetch_path[256];
	int preview_h;
	TextPanel panel;
} DetailState;

typedef struct {
	OverlayKind kind;
	char tag[32];
	char heading[1024];
	int accent_role;
	char confirm_label[24];
	Uint32 start;
	int pop_active;
	int card_dirty;
	SDL_Surface* surface;
	SDL_Rect target;
	int surf_w;
	int surf_h;
} OverlayState;

typedef struct {
	OverlayKind kind;
	char tag[32];
	char title[96];
	char message[1024];
	int accent_role;
	ResultRoute route;
} ResultState;

typedef struct {
	char stage[64];
	char item[200];
	int percent;
	long long bytes_done;
	long long bytes_total;
	int overall_percent;
	int cancellable;
} ProgressState;

#define MAX_PROGRESS_ITEMS 256

typedef struct {
	int count;
	int active;
	int state[MAX_PROGRESS_ITEMS]; // 0 pending, 1 active, 2 done, 3 failed
	char names[MAX_PROGRESS_ITEMS][160];
} ProgressListState;

static ProgressListState op_list;

static SDL_Surface* screen = NULL;
static volatile sig_atomic_t quit_requested = 0;
static int show_setting = 0;

static Storefront storefront;
static int storefront_ready = 0;
static InstalledList installed = {0};
static PakConfig config;
static int experimental_unlocked = 0;
static int experimental_notice_pending = 0;

static pid_t load_pid = 0;
static int load_active = 0;
static char load_tmp_path[256];
static char load_error[256];

static Screen screen_id = SCREEN_LOADING;
static OverlayState overlay;
static ResultState result_state;
static DetailState detail;
static TextPanel info_panel;
static int info_scroll = 0;
static NEO_Shake list_shake;

static int main_selected = 0;
static int browse_selected = 0;
static int browse_scroll = 0;
static int list_selected = 0;
static int list_scroll = 0;
static int updates_selected = 0;
static int updates_scroll = 0;
static int manage_selected = 0;
static int manage_scroll = 0;
static int settings_selected = 0;

static BrowseCat browse_cats[MAX_BROWSE_CATS];
static int browse_cat_count = 0;
static int list_indices[MAX_LIST_ITEMS];
static int list_count = 0;
static char list_category[64] = "";
static int updates_indices[MAX_LIST_ITEMS];
static int updates_count = 0;
static int manage_indices[MAX_LIST_ITEMS];
static int manage_count = 0;

static int summary_available = 0;
static int summary_installed = 0;
static int summary_updates = 0;

static OpKind op_kind = OP_INSTALL;
static ProgressState op_progress;
static int pakstore_batch_index = 0;
static int pakstore_batch_count = 0;
static void progress_draw(void);

static void sig_handler(int sig) {
	(void)sig;
	quit_requested = 1;
}

///////////////////////////////////////
// Small helpers

static void copy_text(char* dst, size_t dst_size, const char* src) {
	if (!dst || dst_size == 0) return;
	if (!src) {
		dst[0] = '\0';
		return;
	}
	snprintf(dst, dst_size, "%s", src);
}

static const char* pak_display_name(const Pak* pak) {
	if (!pak) return "";
	return pak->storefront_name[0] ? pak->storefront_name : pak->name;
}

static const char* effective_platform(void) {
	// The desktop build emulates a Brick so the real storefront is browsable.
	if (!strcmp(PLATFORM, "desktop")) return "tg5040";
	return PLATFORM;
}

static int pak_is_self(const Pak* pak) {
	if (!pak) return 0;
	return !strcmp(pak->id, PAKSTORE_SELF_ID) || !strcmp(pak->name, "Pak Store");
}

static void format_bytes(long long bytes, char* out, size_t out_size) {
	if (bytes < 0) bytes = 0;
	if (bytes < 1024) snprintf(out, out_size, "%lld B", bytes);
	else if (bytes < 1024LL * 1024) snprintf(out, out_size, "%.1f KB", (double)bytes / 1024.0);
	else if (bytes < 1024LL * 1024 * 1024) snprintf(out, out_size, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
	else snprintf(out, out_size, "%.1f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
}

static void kill_and_reap(pid_t pid) {
	if (pid <= 1) return;
	kill(pid, SIGTERM);
	for (int i = 0; i < 40; i++) {
		int status = 0;
		pid_t r = waitpid(pid, &status, WNOHANG);
		if (r == pid || r < 0) return;
		usleep(10 * 1000);
	}
	kill(pid, SIGKILL);
	for (int i = 0; i < 40; i++) {
		int status = 0;
		pid_t r = waitpid(pid, &status, WNOHANG);
		if (r == pid || r < 0) return;
		usleep(10 * 1000);
	}
}

static void header_draw(const char* title) {
	NEO_fill(screen, (SDL_Rect){ 0, 0, screen->w, screen->h }, NEO_color(NEO_BG));
	int pad = SCALE1(PADDING);
	int hardware_w = NEO_blitHardwareGroup(screen, 0);
	NEO_header(screen, "TOOL", title, screen->w - pad - hardware_w - SCALE1(12));
}

static void content_area(int* top, int* bottom) {
	int pad = SCALE1(PADDING);
	*top = NEO_LIST_TOP;
	*bottom = screen->h - pad - NEO_HINT_H - SCALE1(6);
}

static void scroll_layout(SDL_Rect* card, SDL_Rect* view, SDL_Rect* scrollbar) {
	int pad = SCALE1(PADDING);
	int border = NEO_border_width();
	int tag_h = SCALE1(11);
	int tag_y = pad + NEO_HEADER_H + SCALE1(4);
	int content_top = tag_y + tag_h + SCALE1(5);
	int content_bottom = screen->h - pad - NEO_HINT_H - SCALE1(6);
	SDL_Rect c = { pad, content_top, screen->w - pad * 2, content_bottom - content_top };
	int inner = border + SCALE1(4);
	SDL_Rect v = { c.x + inner, c.y + inner, c.w - inner * 2 - SCALE1(5), c.h - inner * 2 };
	if (v.w < 1) v.w = 1;
	if (v.h < 1) v.h = 1;
	SDL_Rect sb = { c.x + c.w - inner - SCALE1(3), v.y, SCALE1(3), v.h };
	*card = c;
	*view = v;
	*scrollbar = sb;
}

static void start_list_shake(int dir) {
	NEO_shake_start(&list_shake, dir, CFG_getMenuAnimations());
}

static int move_selection(int* selected, int count, int delta, int just_pressed) {
	if (!selected || count <= 0) return 0;
	int previous = *selected;
	if (*selected >= count) *selected = count - 1;
	if (*selected < 0) *selected = 0;
	if (delta < 0) {
		if (*selected > 0) (*selected)--;
		else if (just_pressed) *selected = count - 1;
	}
	else if (delta > 0) {
		if (*selected < count - 1) (*selected)++;
		else if (just_pressed) *selected = 0;
	}
	return *selected != previous;
}

static void clamp_scroll(int selected, int* scroll, int count, int rows) {
	if (!scroll) return;
	if (rows < 1) rows = 1;
	if (count <= rows) {
		*scroll = 0;
		return;
	}
	int start = *scroll;
	if (selected < start) start = selected;
	else if (selected >= start + rows) start = selected - rows + 1;
	if (start < 0) start = 0;
	if (start > count - rows) start = count - rows;
	if (start < 0) start = 0;
	*scroll = start;
}

///////////////////////////////////////
// Text panels (wrapped scrollable content)

static void panel_clear(TextPanel* panel) {
	if (!panel) return;
	for (int i = 0; i < panel->count; i++) {
		free(panel->blocks[i].text);
		panel->blocks[i].text = NULL;
	}
	panel->count = 0;
	if (panel->surface) {
		SDL_FreeSurface(panel->surface);
		panel->surface = NULL;
	}
	panel->width = 0;
	panel->height = 0;
}

static void panel_add(TextPanel* panel, TTF_Font* font, uint32_t color,
		const char* source, int line_gap, int gap_after, int width) {
	if (!panel || panel->count >= MAX_DETAIL_BLOCKS) return;
	if (!source) source = "";
	size_t source_len = strlen(source);
	size_t cap = source_len * 3 + 4096;
	char* wrapped = malloc(cap);
	if (!wrapped) return;
	int lines = NEO_wrap_text_block(font, source, wrapped, cap, width);
	TextBlock* block = &panel->blocks[panel->count];
	memset(block, 0, sizeof(*block));
	block->font = font;
	block->color = color;
	block->line_gap = line_gap;
	block->gap_after = gap_after;
	block->text = wrapped;
	block->height = lines > 0 ? NEO_wrapped_text_height(font, wrapped, line_gap) : 0;
	panel->count++;
}

static void panel_section(TextPanel* panel, const char* title, int width) {
	panel_add(panel, font.label, NEO_color(NEO_INK_SOFT), title, 0, SCALE1(1), width);
}

static void panel_build(TextPanel* panel, int width) {
	if (!panel) return;
	if (panel->surface) {
		SDL_FreeSurface(panel->surface);
		panel->surface = NULL;
	}
	panel->width = width;
	int total = 0;
	for (int i = 0; i < panel->count; i++) {
		total += panel->blocks[i].height;
		if (i + 1 < panel->count) total += panel->blocks[i].gap_after;
	}
	if (total < 1) total = 1;
	panel->height = total;
	SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, width, total,
		screen->format->BitsPerPixel, screen->format->format);
	if (!surface) return;
	NEO_fill(surface, (SDL_Rect){ 0, 0, width, total }, NEO_color(NEO_PAPER));
	int y = 0;
	for (int i = 0; i < panel->count; i++) {
		TextBlock* block = &panel->blocks[i];
		if (block->height > 0 && block->text && block->text[0]) {
			NEO_text_wrapped(surface, block->font, block->text, 0, y, width,
				block->color, -1, block->line_gap);
		}
		y += block->height;
		if (i + 1 < panel->count) y += block->gap_after;
	}
	panel->surface = surface;
}

///////////////////////////////////////
// Storefront data views

static int pak_visible_in_browse(const Pak* pak) {
	if (!pak || pak->disabled) return 0;
	if (pak->experimental && !experimental_unlocked) return 0;
	if (!config.platform_filter_all && !pak_supports_platform(pak, effective_platform()))
		return 0;
	return 1;
}

static int pak_visible_for_updates(const Pak* pak) {
	if (!pak) return 0;
	if (pak->experimental && !experimental_unlocked) return 0;
	if (!config.platform_filter_all && !pak_supports_platform(pak, effective_platform()))
		return 0;
	return 1;
}

static int pak_in_category(const Pak* pak, const char* category) {
	if (!pak || !category) return 0;
	if (pak->experimental) return !strcasecmp(category, "Experimental");
	for (int i = 0; i < pak->category_count; i++) {
		if (!strcasecmp(pak->categories[i], category)) return 1;
	}
	return 0;
}

static const Storefront* sort_storefront = NULL;

static int compare_pak_indices(const void* a, const void* b) {
	int ia = *(const int*)a;
	int ib = *(const int*)b;
	if (!sort_storefront || ia < 0 || ib < 0 ||
			ia >= sort_storefront->count || ib >= sort_storefront->count)
		return 0;
	const Pak* pa = &sort_storefront->paks[ia];
	const Pak* pb = &sort_storefront->paks[ib];
	int result = strcasecmp(pak_display_name(pa), pak_display_name(pb));
	if (result != 0) return result;
	return strcmp(pa->name, pb->name);
}

static int compare_browse_cats(const void* a, const void* b) {
	const BrowseCat* ca = (const BrowseCat*)a;
	const BrowseCat* cb = (const BrowseCat*)b;
	return strcasecmp(ca->name, cb->name);
}

static void sort_pak_indices(int* indices, int count) {
	if (count < 2) return;
	sort_storefront = &storefront;
	qsort(indices, (size_t)count, sizeof(int), compare_pak_indices);
	sort_storefront = NULL;
}

static void refresh_browse(void) {
	browse_cat_count = 0;
	for (int i = 0; i < storefront.count; i++) {
		const Pak* pak = &storefront.paks[i];
		if (!pak_visible_in_browse(pak)) continue;
		if (pak->experimental) {
			int found = -1;
			for (int c = 0; c < browse_cat_count; c++) {
				if (!strcasecmp(browse_cats[c].name, "Experimental")) {
					found = c;
					break;
				}
			}
			if (found < 0 && browse_cat_count < MAX_BROWSE_CATS) {
				found = browse_cat_count++;
				copy_text(browse_cats[found].name, sizeof(browse_cats[found].name), "Experimental");
				browse_cats[found].count = 0;
			}
			if (found >= 0) browse_cats[found].count++;
			continue;
		}
		for (int k = 0; k < pak->category_count; k++) {
			const char* category = pak->categories[k];
			if (!category[0]) continue;
			int found = -1;
			for (int c = 0; c < browse_cat_count; c++) {
				if (!strcasecmp(browse_cats[c].name, category)) {
					found = c;
					break;
				}
			}
			if (found < 0) {
				if (browse_cat_count >= MAX_BROWSE_CATS) continue;
				found = browse_cat_count++;
				copy_text(browse_cats[found].name, sizeof(browse_cats[found].name), category);
				browse_cats[found].count = 0;
			}
			browse_cats[found].count++;
		}
	}
	if (browse_cat_count > 1)
		qsort(browse_cats, (size_t)browse_cat_count, sizeof(BrowseCat), compare_browse_cats);
}

static void refresh_paklist(const char* category) {
	copy_text(list_category, sizeof(list_category), category ? category : "");
	list_count = 0;
	for (int i = 0; i < storefront.count && list_count < MAX_LIST_ITEMS; i++) {
		const Pak* pak = &storefront.paks[i];
		if (!pak_visible_in_browse(pak)) continue;
		if (!pak_in_category(pak, list_category)) continue;
		list_indices[list_count++] = i;
	}
	sort_pak_indices(list_indices, list_count);
}

static void refresh_updates(void) {
	updates_count = 0;
	for (int i = 0; i < storefront.count && updates_count < MAX_LIST_ITEMS; i++) {
		const Pak* pak = &storefront.paks[i];
		if (!pak_visible_for_updates(pak)) continue;
		InstalledPak* inst = pakdb_find_installed(&installed, pak);
		if (inst && pak_has_update(inst->version, pak->version))
			updates_indices[updates_count++] = i;
	}
	sort_pak_indices(updates_indices, updates_count);
}

static int installed_matches(const InstalledPak* inst, const Pak* pak) {
	if (!inst || !pak) return 0;
	if (pak->id[0] && inst->pak_id[0] && !strcmp(pak->id, inst->pak_id)) return 1;
	if (pak->repo_url[0] && inst->repo_url[0] && !strcmp(pak->repo_url, inst->repo_url))
		return 1;
	if (inst->display_name[0] && !strcasecmp(inst->display_name, pak_display_name(pak)))
		return 1;
	return 0;
}

static const Pak* find_storefront_for_installed(const InstalledPak* inst) {
	if (!inst) return NULL;
	for (int i = 0; i < storefront.count; i++) {
		if (installed_matches(inst, &storefront.paks[i])) return &storefront.paks[i];
	}
	return NULL;
}

static void refresh_manage(void) {
	manage_count = 0;
	for (int i = 0; i < installed.count; i++) {
		InstalledPak* inst = &installed.items[i];
		if (!inst->can_uninstall) continue;
		const Pak* pak = find_storefront_for_installed(inst);
		if (!pak) continue;
		int index = (int)(pak - storefront.paks);
		int duplicate = 0;
		for (int k = 0; k < manage_count; k++) {
			if (manage_indices[k] == index) {
				duplicate = 1;
				break;
			}
		}
		if (duplicate || manage_count >= MAX_LIST_ITEMS) continue;
		manage_indices[manage_count++] = index;
	}
	sort_pak_indices(manage_indices, manage_count);
}

static void refresh_summary(void) {
	int installed_count = 0;
	for (int i = 0; i < installed.count; i++) {
		if (installed.items[i].can_uninstall) installed_count++;
	}
	int available = 0;
	int updates = 0;
	for (int i = 0; i < storefront.count; i++) {
		const Pak* pak = &storefront.paks[i];
		if (pak_visible_in_browse(pak) &&
				(pak->experimental || pak->category_count > 0))
			available++;
		if (pak_visible_for_updates(pak)) {
			InstalledPak* inst = pakdb_find_installed(&installed, pak);
			if (inst && pak_has_update(inst->version, pak->version)) updates++;
		}
	}
	summary_available = available;
	summary_installed = installed_count;
	summary_updates = updates;
}

static int main_has_updates(void) { return summary_updates > 0; }
static int main_has_browse(void) { return summary_available > 0; }
static int main_has_manage(void) { return summary_installed > 0; }
static int main_item_count(void) {
	return (main_has_updates() ? 1 : 0) + (main_has_browse() ? 1 : 0) +
		(main_has_manage() ? 1 : 0);
}

static void refresh_all_views(void) {
	refresh_summary();
	refresh_browse();
	refresh_updates();
	refresh_manage();
	if (list_category[0]) refresh_paklist(list_category);
}

///////////////////////////////////////
// Storefront loading

static int spawn_storefront_fetch(const char* url, const char* path, pid_t* out_pid) {
	const char* argv[] = {
		"curl", "-f", "-s", "-k", "-L", "--http1.1",
		"--connect-timeout", "15", "--max-time", "30",
		"-A", "NBUI", "-o", path, url, NULL
	};
	posix_spawn_file_actions_t actions;
	posix_spawnattr_t attr;
	posix_spawn_file_actions_init(&actions);
	posix_spawnattr_init(&attr);
	posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
	sigset_t all, none;
	sigfillset(&all);
	sigemptyset(&none);
	posix_spawnattr_setsigdefault(&attr, &all);
	posix_spawnattr_setsigmask(&attr, &none);
	posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK);
	pid_t pid = 0;
	int rc = posix_spawnp(&pid, "curl", &actions, &attr,
		(char* const*)argv, environ);
	posix_spawn_file_actions_destroy(&actions);
	posix_spawnattr_destroy(&attr);
	if (rc != 0) return 0;
	*out_pid = pid;
	return 1;
}

static void cancel_storefront_fetch(void) {
	if (load_pid > 0) {
		kill_and_reap(load_pid);
		load_pid = 0;
	}
	if (load_tmp_path[0]) {
		unlink(load_tmp_path);
		load_tmp_path[0] = '\0';
	}
	load_active = 0;
}

static int apply_storefront_json(const char* data, size_t size, int* dirty) {
	Storefront parsed;
	memset(&parsed, 0, sizeof(parsed));
	if (!data || size == 0 || !storefront_parse(data, size, &parsed)) {
		storefront_free(&parsed);
		return 0;
	}
	storefront_free(&storefront);
	storefront = parsed;
	storefront_ready = 1;

	pakdb_load_config(&config);
	pakdb_reload(&installed);
	pakdb_migrate_pre_id(&storefront);
	pakdb_sync_metadata(&storefront);
	if (config.discover_existing)
		pakdb_discover_existing(&storefront, &config);
	pakdb_reload(&installed);
	refresh_all_views();
	main_selected = 0;
	list_shake.active = 0;
	screen_id = SCREEN_MAIN;
	if (dirty) *dirty = 1;
	return 1;
}

static int try_cached_storefront(int* dirty) {
	char* data = NULL;
	size_t size = 0;
	if (!storefront_read_cache(&data, &size)) return 0;
	int ok = apply_storefront_json(data, size, dirty);
	free(data);
	return ok;
}

static void start_storefront_load(void) {
	if (!pakdb_init()) {
		copy_text(load_error, sizeof(load_error), "Could not open the installed paks database.");
		screen_id = SCREEN_LOAD_ERROR;
		return;
	}
	pakdb_load_config(&config);
	cancel_storefront_fetch();
	const char* source = storefront_source_url();
	if (storefront_source_is_http(source)) {
		snprintf(load_tmp_path, sizeof(load_tmp_path),
			"/tmp/pakstore-storefront-%d.json", (int)getpid());
		unlink(load_tmp_path);
		pid_t pid = 0;
		if (!spawn_storefront_fetch(source, load_tmp_path, &pid)) {
			load_tmp_path[0] = '\0';
			if (try_cached_storefront(NULL)) return;
			copy_text(load_error, sizeof(load_error), "Could not start the storefront request.");
			screen_id = SCREEN_LOAD_ERROR;
			return;
		}
		load_pid = pid;
		load_active = 1;
		screen_id = SCREEN_LOADING;
		return;
	}
	char* data = NULL;
	size_t size = 0;
	char read_error[256] = "";
	if (!storefront_read_source_file(source, &data, &size,
			read_error, sizeof(read_error))) {
		copy_text(load_error, sizeof(load_error),
			read_error[0] ? read_error : "Could not read storefront file");
		screen_id = SCREEN_LOAD_ERROR;
		return;
	}
	int ok = apply_storefront_json(data, size, NULL);
	free(data);
	if (!ok) {
		copy_text(load_error, sizeof(load_error), "Storefront data could not be read.");
		screen_id = SCREEN_LOAD_ERROR;
		return;
	}
	screen_id = SCREEN_MAIN;
}

static void poll_storefront_load(int* dirty) {
	if (!load_active) return;
	int status = 0;
	pid_t r = waitpid(load_pid, &status, WNOHANG);
	if (r == 0) return;
	int exit_code = -1;
	if (r == load_pid && WIFEXITED(status)) exit_code = WEXITSTATUS(status);
	load_pid = 0;
	load_active = 0;
	char* data = NULL;
	size_t size = 0;
	if (exit_code == 0 && load_tmp_path[0]) {
		char read_error[256] = "";
		storefront_read_source_file(load_tmp_path, &data, &size,
			read_error, sizeof(read_error));
	}
	if (load_tmp_path[0]) {
		unlink(load_tmp_path);
		load_tmp_path[0] = '\0';
	}
	if (data && size > 0) {
		int applied = apply_storefront_json(data, size, dirty);
		if (applied) {
			storefront_write_cache(data, size);
			free(data);
			return;
		}
		free(data);
	}
	if (try_cached_storefront(dirty)) return;
	if (exit_code == 6 || exit_code == 7)
		copy_text(load_error, sizeof(load_error),
			"Could not reach the storefront. Check Wi-Fi.");
	else if (exit_code == 22)
		copy_text(load_error, sizeof(load_error),
			"The storefront server returned an error.");
	else if (exit_code == 28)
		copy_text(load_error, sizeof(load_error),
			"The storefront request timed out.");
	else if (exit_code == 35)
		copy_text(load_error, sizeof(load_error),
			"Could not connect securely to the storefront.");
	else
		copy_text(load_error, sizeof(load_error),
			"Could not load the storefront.");
	screen_id = SCREEN_LOAD_ERROR;
	*dirty = 1;
}

///////////////////////////////////////
// Overlay

static void free_surface(SDL_Surface** surface) {
	if (surface && *surface) {
		SDL_FreeSurface(*surface);
		*surface = NULL;
	}
}

static void overlay_close(void) {
	free_surface(&overlay.surface);
	overlay.kind = OVERLAY_NONE;
	overlay.pop_active = 0;
	overlay.card_dirty = 1;
}

static void overlay_open(OverlayKind kind, const char* tag, const char* heading,
		int accent_role, const char* confirm_label) {
	free_surface(&overlay.surface);
	memset(&overlay, 0, sizeof(overlay));
	overlay.kind = kind;
	copy_text(overlay.tag, sizeof(overlay.tag), tag);
	copy_text(overlay.heading, sizeof(overlay.heading), heading);
	overlay.accent_role = accent_role;
	copy_text(overlay.confirm_label, sizeof(overlay.confirm_label),
		confirm_label ? confirm_label : "OK");
	overlay.start = SDL_GetTicks();
	overlay.pop_active = CFG_getMenuAnimations() ? 1 : 0;
	overlay.card_dirty = 1;
}

static void overlay_render(void) {
	int pad = SCALE1(PADDING);
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	int inner = SCALE1(5);
	int tag_h = SCALE1(11);
	int gap = SCALE1(3);
	int max_w = screen->w - pad * 2 - shadow - SCALE1(2);
	if (max_w < SCALE1(140)) max_w = SCALE1(140);
	int card_w = MIN(max_w, SCALE1(235));
	int inner_w = card_w - inner * 2;
	if (inner_w < SCALE1(40)) inner_w = SCALE1(40);
	char wrapped[2048];
	wrapped[0] = '\0';
	int line_gap = SCALE1(2);
	NEO_wrap_text_block(font.neoBold, overlay.heading, wrapped, sizeof(wrapped), inner_w);
	int heading_h = NEO_wrapped_text_height(font.neoBold, wrapped, line_gap);
	TTF_Font* heading_font = font.neoBold;
	int avail_top = pad;
	int avail_bottom = screen->h - pad - NEO_HINT_H - SCALE1(8);
	int max_card_h = avail_bottom - avail_top - shadow - SCALE1(6);
	if (heading_h + inner * 2 + tag_h + gap > max_card_h) {
		heading_font = font.neo;
		NEO_wrap_text_block(heading_font, overlay.heading, wrapped, sizeof(wrapped), inner_w);
		line_gap = SCALE1(1);
		heading_h = NEO_wrapped_text_height(heading_font, wrapped, line_gap);
	}
	int card_h = inner * 2 + tag_h + gap + heading_h;
	if (card_h > max_card_h) card_h = max_card_h;
	int surf_w = card_w + shadow;
	int surf_h = card_h + shadow;
	free_surface(&overlay.surface);
	SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, surf_w, surf_h,
		32, SDL_PIXELFORMAT_ARGB8888);
	if (!surface) return;
	SDL_FillRect(surface, NULL, SDL_MapRGBA(surface->format, 0, 0, 0, 0));
	NEO_card(surface, (SDL_Rect){ 0, 0, card_w, card_h }, NEO_color(NEO_PAPER),
		border, shadow);
	int x = inner;
	int y = inner;
	if (overlay.tag[0]) {
		NEO_tag(surface, font.label, overlay.tag, x, y, tag_h,
			NEO_color(overlay.accent_role));
	}
	y += tag_h + gap;
	NEO_text_wrapped(surface, heading_font, wrapped, x, y, inner_w,
		NEO_color(NEO_INK), -1, line_gap);
	overlay.surface = surface;
	overlay.surf_w = surf_w;
	overlay.surf_h = surf_h;
	overlay.target.x = (screen->w - surf_w) / 2;
	overlay.target.y = avail_top + (avail_bottom - avail_top - surf_h) / 2;
	overlay.target.w = surf_w;
	overlay.target.h = surf_h;
	overlay.card_dirty = 0;
}

static void overlay_draw(Uint32 now) {
	if (overlay.kind == OVERLAY_NONE) return;
	float progress = 1.0f;
	if (overlay.pop_active) {
		progress = (float)(now - overlay.start) / (float)MENU_POP_MS;
		if (progress < 0.0f) progress = 0.0f;
		if (progress >= 1.0f) {
			progress = 1.0f;
			overlay.pop_active = 0;
		}
	}
	if (!overlay.surface || overlay.card_dirty) overlay_render();
	float fade_t = progress * 1.8f;
	if (fade_t > 1.0f) fade_t = 1.0f;
	float fade = 0.25f + 0.75f * NEO_ease_out_cubic(fade_t);
	uint32_t scrim = (uint32_t)(0x88 * fade) & 0xffu;
	NEO_fill_alpha(screen, (SDL_Rect){ 0, 0, screen->w, screen->h }, scrim);
	if (overlay.surface)
		NEO_pop_blit(screen, overlay.surface, overlay.target, progress);
	int pad = SCALE1(PADDING);
	int strip_y = screen->h - pad - NEO_HINT_H - SCALE1(1);
	if (strip_y > 0) {
		// Keep the whole screen dimmed, but clear the dimmed list hints behind
		// the modal footer so the two hint rows don't overlap.
		float dim = (0x88 * fade) / 255.0f;
		uint32_t dim_bg = NEO_color_mix(NEO_color(NEO_BG), NEO_color(NEO_BLACK), dim);
		NEO_fill(screen, (SDL_Rect){ 0, strip_y, screen->w, screen->h - strip_y },
			dim_bg);
	}
	if (overlay.kind == OVERLAY_INFO) {
		NEO_blitButtonGroup((char*[]){ "A", "OK", NULL }, 1, screen, 1);
	}
	else {
		NEO_blitButtonGroup((char*[]){ "B", "CANCEL", NULL }, 0, screen, 0);
		char labels[2][24];
		copy_text(labels[0], sizeof(labels[0]), overlay.confirm_label);
		char* pairs[] = { "A", labels[0], NULL };
		NEO_blitButtonGroup(pairs, 1, screen, 1);
	}
}

static void overlay_open_info(const char* tag, const char* heading, int accent_role) {
	overlay_open(OVERLAY_INFO, tag, heading, accent_role, "OK");
}

///////////////////////////////////////
// Detail screenshots

static int spawn_shot_fetch(const char* url, const char* path, pid_t* out_pid) {
	const char* argv[] = {
		"curl", "-f", "-s", "-k", "-L", "--http1.1",
		"--connect-timeout", "10", "--max-time", "25",
		"--speed-limit", "512", "--speed-time", "20",
		"-A", "NBUI", "-o", path, url, NULL
	};
	posix_spawn_file_actions_t actions;
	posix_spawnattr_t attr;
	posix_spawn_file_actions_init(&actions);
	posix_spawnattr_init(&attr);
	posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
	sigset_t all, none;
	sigfillset(&all);
	sigemptyset(&none);
	posix_spawnattr_setsigdefault(&attr, &all);
	posix_spawnattr_setsigmask(&attr, &none);
	posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK);
	pid_t pid = 0;
	int rc = posix_spawnp(&pid, "curl", &actions, &attr,
		(char* const*)argv, environ);
	posix_spawn_file_actions_destroy(&actions);
	posix_spawnattr_destroy(&attr);
	if (rc != 0) return 0;
	*out_pid = pid;
	return 1;
}

static void detail_pause_fetch(void) {
	if (detail.fetch_pid > 0) {
		kill_and_reap(detail.fetch_pid);
		detail.fetch_pid = 0;
	}
	if (detail.fetch_slot >= 0 && detail.fetch_slot < PAKSTORE_MAX_SCREENSHOTS) {
		if (detail.shot_state[detail.fetch_slot] == 1)
			detail.shot_state[detail.fetch_slot] = 0;
	}
	if (detail.fetch_path[0]) {
		unlink(detail.fetch_path);
		detail.fetch_path[0] = '\0';
	}
	detail.fetch_slot = -1;
}

static void detail_start_next_fetch(void) {
	if (!detail.active || detail.fetch_pid > 0 || !storefront_ready) return;
	if (detail.pak_index < 0 || detail.pak_index >= storefront.count) return;
	const Pak* pak = &storefront.paks[detail.pak_index];
	for (int i = 0; i < detail.shot_count; i++) {
		if (detail.shot_state[i] != 0) continue;
		char url[1024];
		if (!pak_screenshot_url(pak, i, url, sizeof(url))) {
			detail.shot_state[i] = 3;
			continue;
		}
		char path[256];
		snprintf(path, sizeof(path), "/tmp/pakstore-shot-%d-%d.img", (int)getpid(), i);
		unlink(path);
		pid_t pid = 0;
		if (!spawn_shot_fetch(url, path, &pid)) {
			detail.shot_state[i] = 3;
			continue;
		}
		detail.fetch_pid = pid;
		detail.fetch_slot = i;
		copy_text(detail.fetch_path, sizeof(detail.fetch_path), path);
		detail.shot_state[i] = 1;
		return;
	}
}

static void detail_poll_shots(int* dirty) {
	if (!detail.active || screen_id != SCREEN_DETAIL) return;
	if (detail.fetch_pid > 0) {
		int status = 0;
		pid_t r = waitpid(detail.fetch_pid, &status, WNOHANG);
		if (r == detail.fetch_pid) {
			int slot = detail.fetch_slot;
			detail.fetch_pid = 0;
			detail.fetch_slot = -1;
			int ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
			SDL_Surface* loaded = NULL;
			if (ok && detail.fetch_path[0]) loaded = IMG_Load(detail.fetch_path);
			if (loaded) {
				if (loaded->format->format != screen->format->format) {
					SDL_Surface* converted = SDL_ConvertSurfaceFormat(loaded,
						screen->format->format, 0);
					if (converted) {
						SDL_FreeSurface(loaded);
						loaded = converted;
					}
				}
				SDL_SetSurfaceBlendMode(loaded, SDL_BLENDMODE_BLEND);
				if (slot >= 0 && slot < detail.shot_count) {
					if (detail.shot_surface[slot])
						SDL_FreeSurface(detail.shot_surface[slot]);
					detail.shot_surface[slot] = loaded;
					detail.shot_state[slot] = 2;
				}
				else {
					SDL_FreeSurface(loaded);
				}
			}
			else if (slot >= 0 && slot < detail.shot_count) {
				detail.shot_state[slot] = 3;
			}
			if (detail.fetch_path[0]) {
				unlink(detail.fetch_path);
				detail.fetch_path[0] = '\0';
			}
			*dirty = 1;
		}
		else if (r < 0) {
			detail.fetch_pid = 0;
			if (detail.fetch_slot >= 0 && detail.fetch_slot < detail.shot_count)
				detail.shot_state[detail.fetch_slot] = 3;
			detail.fetch_slot = -1;
			if (detail.fetch_path[0]) {
				unlink(detail.fetch_path);
				detail.fetch_path[0] = '\0';
			}
			*dirty = 1;
		}
	}
	if (detail.fetch_pid == 0) detail_start_next_fetch();
}

static void detail_cleanup(void) {
	detail_pause_fetch();
	panel_clear(&detail.panel);
	for (int i = 0; i < PAKSTORE_MAX_SCREENSHOTS; i++) {
		if (detail.shot_surface[i]) {
			SDL_FreeSurface(detail.shot_surface[i]);
			detail.shot_surface[i] = NULL;
		}
	}
	memset(&detail, 0, sizeof(detail));
	detail.pak_index = -1;
	detail.fetch_slot = -1;
}

///////////////////////////////////////
// Result, progress, loading drivers

static void show_result(const char* tag, const char* title, const char* message,
		int accent_role, ResultRoute route) {
	copy_text(result_state.tag, sizeof(result_state.tag), tag);
	copy_text(result_state.title, sizeof(result_state.title), title);
	copy_text(result_state.message, sizeof(result_state.message), message);
	result_state.accent_role = accent_role;
	result_state.route = route;
	screen_id = SCREEN_RESULT;
}

static void op_begin(OpKind kind, const Pak* pak, int batch_index, int batch_count) {
	op_kind = kind;
	memset(&op_progress, 0, sizeof(op_progress));
	(void)pak;
	(void)batch_index;
	(void)batch_count;
}

static void progress_list_begin_single(const Pak* pak) {
	memset(&op_list, 0, sizeof(op_list));
	op_list.count = 1;
	op_list.active = 0;
	op_list.state[0] = 1;
	copy_text(op_list.names[0], sizeof(op_list.names[0]), pak_display_name(pak));
}

static void progress_list_begin_batch(const int* indices, int count) {
	memset(&op_list, 0, sizeof(op_list));
	if (count > MAX_PROGRESS_ITEMS) count = MAX_PROGRESS_ITEMS;
	op_list.count = count;
	op_list.active = 0;
	for (int i = 0; i < count; i++) {
		int index = indices[i];
		if (index >= 0 && index < storefront.count)
			copy_text(op_list.names[i], sizeof(op_list.names[i]),
				pak_display_name(&storefront.paks[index]));
		op_list.state[i] = 0;
	}
	if (count > 0) op_list.state[0] = 1;
}

static int progress_tick(const PakOpProgress* p, void* userdata) {
	(void)userdata;
	if (p) {
		copy_text(op_progress.stage, sizeof(op_progress.stage), p->stage);
		copy_text(op_progress.item, sizeof(op_progress.item), p->item);
		op_progress.percent = p->percent;
		op_progress.bytes_done = p->bytes_done;
		op_progress.bytes_total = p->bytes_total;
		op_progress.cancellable = p->cancellable;
	}
	int overall = 0;
	if (op_kind == OP_UPDATE_ALL && pakstore_batch_count > 0) {
		overall = (pakstore_batch_index * 100 + op_progress.percent) / pakstore_batch_count;
	}
	else {
		overall = op_progress.percent;
	}
	if (overall < 0) overall = 0;
	if (overall > 100) overall = 100;
	op_progress.overall_percent = overall;
	GFX_startFrame();
	PAD_poll();
	if (PAD_shouldQuit()) return 1;
	int cancel = p && p->cancellable && PAD_justPressed(BTN_B);
	progress_draw();
	GFX_flip(screen);
	GFX_delay();
	return cancel;
}

static void perform_install_from_detail(int is_update);
static void perform_uninstall_from_detail(void);
static void perform_update_all(void);
static void detail_refresh(void);
static void enter_main(void);
static void enter_browse(void);
static void enter_updates(int reset);
static void enter_manage(int reset);
static void enter_settings(void);
static void enter_info(void);
static void detail_resume(void);

static void dismiss_result(void) {
	ResultRoute route = result_state.route;
	if (route == RESULT_QUIT) {
		quit_requested = 1;
		return;
	}
	if (route == RESULT_BACK_TO_DETAIL) {
		screen_id = SCREEN_DETAIL;
		detail_refresh();
		detail_resume();
		return;
	}
	if (route == RESULT_AFTER_UNINSTALL) {
		DetailSource source = detail.source;
		if (source == DETAIL_FROM_MANAGE) {
			detail_cleanup();
			enter_manage(0);
		}
		else if (source == DETAIL_FROM_UPDATES) {
			detail_cleanup();
			enter_updates(0);
		}
		else {
			screen_id = SCREEN_DETAIL;
			detail_refresh();
			detail_resume();
		}
		return;
	}
	if (route == RESULT_AFTER_UPDATE_BATCH) {
		detail_cleanup();
		refresh_summary();
		refresh_updates();
		if (updates_count == 0) enter_main();
		else enter_updates(0);
		return;
	}
}

///////////////////////////////////////
// Drawing utilities

static int rows_for_area(int top, int bottom) {
	int rows = (bottom - top) / NEO_ROW_H;
	if (rows < 1) rows = 1;
	return rows;
}

static void draw_list_message(const char* message) {
	int top, bottom;
	content_area(&top, &bottom);
	SDL_Rect area = { SCALE1(PADDING), top, screen->w - SCALE1(PADDING) * 2, bottom - top };
	NEO_message(screen, message, area);
}

static void draw_main_screen(void) {
	header_draw("PAK STORE");
	int pad = SCALE1(PADDING);
	int top, bottom;
	content_area(&top, &bottom);
	int gap = SCALE1(4);
	int stat_h = SCALE1(46);
	int stat_w = (screen->w - pad * 2 - gap * 2) / 3;
	SDL_Rect cards[3] = {
		{ pad, top, stat_w, stat_h },
		{ pad + stat_w + gap, top, stat_w, stat_h },
		{ pad + (stat_w + gap) * 2, top, screen->w - pad * 2 - (stat_w + gap) * 2, stat_h },
	};
	char value[32];
	snprintf(value, sizeof(value), "%d", summary_available);
	NEO_StatCard available = {
		.label = "AVAILABLE", .value = value, .caption = "community paks",
		.accent = NEO_color(NEO_YELLOW), .progress = -1, .progress_fill = 0,
	};
	NEO_stat_card(screen, cards[0], &available);

	snprintf(value, sizeof(value), "%d", summary_installed);
	NEO_StatCard installed_card = {
		.label = "INSTALLED", .value = value, .caption = "on this card",
		.accent = NEO_color(NEO_GREEN), .progress = -1, .progress_fill = 0,
	};
	NEO_stat_card(screen, cards[1], &installed_card);

	snprintf(value, sizeof(value), "%d", summary_updates);
	NEO_StatCard updates_card = {
		.label = "UPDATES", .value = value,
		.caption = summary_updates ? "ready to install" : "all up to date",
		.accent = NEO_color(summary_updates ? NEO_ORANGE : NEO_LILAC),
		.progress = -1, .progress_fill = 0,
	};
	NEO_stat_card(screen, cards[2], &updates_card);

	int list_top = top + stat_h + SCALE1(5);
	int item_count = main_item_count();
	if (item_count > 0) {
		if (main_selected >= item_count) main_selected = item_count - 1;
		if (main_selected < 0) main_selected = 0;
		for (int pass = 0; pass < 2; pass++) {
			for (int i = 0; i < item_count; i++) {
				if (i == main_selected && pass == 0) continue;
				if (i != main_selected && pass == 1) continue;
				SDL_Rect row = { pad, list_top + i * NEO_ROW_H +
					(i == main_selected ? NEO_shake_offset(&list_shake) : 0),
					screen->w - pad * 2 - SCALE1(2), NEO_ROW_H };
				char meta[32] = "";
				const char* label = "";
				int slot = 0;
				if (main_has_updates()) {
					if (i == slot) {
						label = "Available Updates";
						snprintf(meta, sizeof(meta), "%d", summary_updates);
					}
					slot++;
				}
				if (main_has_browse()) {
					if (i == slot) {
						label = "Browse";
						snprintf(meta, sizeof(meta), "%d PAKS", summary_available);
					}
					slot++;
				}
				if (main_has_manage()) {
					if (i == slot) {
						label = "Manage Installed";
						snprintf(meta, sizeof(meta), "%d", summary_installed);
					}
					slot++;
				}
				NEO_list_row(screen, row, label, meta,
					i == main_selected ? NEO_ROW_SELECTED : NEO_ROW_NORMAL);
			}
		}
	}
	else {
		draw_list_message("No Paks Available");
	}
	NEO_blitButtonGroup((char*[]){ "X", "SETTINGS", NULL }, 0, screen, 0);
	NEO_blitButtonGroup((char*[]){ "B", "EXIT", "A", "OPEN", NULL }, 0, screen, 1);
}

static void draw_browse_screen(void) {
	header_draw("BROWSE");
	int pad = SCALE1(PADDING);
	int top, bottom;
	content_area(&top, &bottom);
	int rows = rows_for_area(top, bottom);
	if (browse_cat_count > 0) {
		if (browse_selected >= browse_cat_count) browse_selected = browse_cat_count - 1;
		clamp_scroll(browse_selected, &browse_scroll, browse_cat_count, rows);
		for (int i = 0; i < rows; i++) {
			int index = browse_scroll + i;
			if (index >= browse_cat_count) break;
			SDL_Rect row = { pad, top + i * NEO_ROW_H +
				(index == browse_selected ? NEO_shake_offset(&list_shake) : 0),
				screen->w - pad * 2 - SCALE1(2), NEO_ROW_H };
			char meta[32];
			snprintf(meta, sizeof(meta), "%d", browse_cats[index].count);
			NEO_list_row(screen, row, browse_cats[index].name, meta,
				index == browse_selected ? NEO_ROW_SELECTED : NEO_ROW_NORMAL);
		}
	}
	else {
		draw_list_message("No categories available");
	}
	NEO_blitButtonGroup((char*[]){ "B", "BACK", "A", "OPEN", NULL }, 0, screen, 1);
}

static const char* pak_version_meta(const Pak* pak, int* has_update, int* is_installed) {
	InstalledPak* inst = pakdb_find_installed(&installed, pak);
	int update = inst && pak_has_update(inst->version, pak->version);
	if (has_update) *has_update = update;
	if (is_installed) *is_installed = inst != NULL;
	if (update) return "UPDATE";
	if (inst) return "INSTALLED";
	return pak->version;
}

static void draw_paklist_screen(void) {
	header_draw(list_category[0] ? list_category : "PAKS");
	int pad = SCALE1(PADDING);
	int top, bottom;
	content_area(&top, &bottom);
	int rows = rows_for_area(top, bottom);
	if (list_count > 0) {
		if (list_selected >= list_count) list_selected = list_count - 1;
		clamp_scroll(list_selected, &list_scroll, list_count, rows);
		for (int i = 0; i < rows; i++) {
			int index = list_scroll + i;
			if (index >= list_count) break;
			const Pak* pak = &storefront.paks[list_indices[index]];
			SDL_Rect row = { pad, top + i * NEO_ROW_H +
				(index == list_selected ? NEO_shake_offset(&list_shake) : 0),
				screen->w - pad * 2 - SCALE1(2), NEO_ROW_H };
			const char* meta = pak_version_meta(pak, NULL, NULL);
			NEO_list_row(screen, row, pak_display_name(pak), meta,
				index == list_selected ? NEO_ROW_SELECTED : NEO_ROW_NORMAL);
		}
	}
	else {
		draw_list_message("No paks in this category");
	}
	NEO_blitButtonGroup((char*[]){ "B", "BACK", "A", "VIEW", NULL }, 0, screen, 1);
}

static void draw_updates_screen(void) {
	header_draw("UPDATES");
	int pad = SCALE1(PADDING);
	int top, bottom;
	content_area(&top, &bottom);
	int rows = rows_for_area(top, bottom);
	int include_all = updates_count > 1;
	int item_count = updates_count + (include_all ? 1 : 0);
	if (item_count > 0) {
		if (updates_selected >= item_count) updates_selected = item_count - 1;
		clamp_scroll(updates_selected, &updates_scroll, item_count, rows);
		for (int i = 0; i < rows; i++) {
			int index = updates_scroll + i;
			if (index >= item_count) break;
			SDL_Rect row = { pad, top + i * NEO_ROW_H +
				(index == updates_selected ? NEO_shake_offset(&list_shake) : 0),
				screen->w - pad * 2 - SCALE1(2), NEO_ROW_H };
			const char* label;
			char meta[32] = "";
			if (include_all && index == 0) {
				label = "Update All";
				snprintf(meta, sizeof(meta), "%d PAKS", updates_count);
			}
			else {
				const Pak* pak = &storefront.paks[updates_indices[index - (include_all ? 1 : 0)]];
				label = pak_display_name(pak);
				InstalledPak* inst = pakdb_find_installed(&installed, pak);
				if (inst) snprintf(meta, sizeof(meta), "%s", pak->version);
				else copy_text(meta, sizeof(meta), pak->version);
			}
			NEO_list_row(screen, row, label, meta,
				index == updates_selected ? NEO_ROW_SELECTED : NEO_ROW_NORMAL);
		}
	}
	else {
		draw_list_message("All paks are up to date");
	}
	(void)rows;
	NEO_blitButtonGroup((char*[]){ "B", "BACK", "A", "OPEN", NULL }, 0, screen, 1);
}

static void draw_manage_screen(void) {
	header_draw("INSTALLED");
	int pad = SCALE1(PADDING);
	int top, bottom;
	content_area(&top, &bottom);
	int rows = rows_for_area(top, bottom);
	if (manage_count > 0) {
		if (manage_selected >= manage_count) manage_selected = manage_count - 1;
		clamp_scroll(manage_selected, &manage_scroll, manage_count, rows);
		for (int i = 0; i < rows; i++) {
			int index = manage_scroll + i;
			if (index >= manage_count) break;
			const Pak* pak = &storefront.paks[manage_indices[index]];
			SDL_Rect row = { pad, top + i * NEO_ROW_H +
				(index == manage_selected ? NEO_shake_offset(&list_shake) : 0),
				screen->w - pad * 2 - SCALE1(2), NEO_ROW_H };
			InstalledPak* inst = pakdb_find_installed(&installed, pak);
			const char* meta = inst ? inst->version : "";
			NEO_list_row(screen, row, pak_display_name(pak), meta,
				index == manage_selected ? NEO_ROW_SELECTED : NEO_ROW_NORMAL);
		}
	}
	else {
		draw_list_message("No installed paks");
	}
	NEO_blitButtonGroup((char*[]){ "B", "BACK", "A", "VIEW", NULL }, 0, screen, 1);
}

typedef struct {
	const char* label;
	const char* meta;
	int action; // 0 filter, 1 experimental, 2 discover, 3 info
} SettingsItem;

static void settings_items(SettingsItem* items) {
	items[0].label = "Platform Filter";
	items[0].meta = config.platform_filter_all ? "ALL" : "MATCH DEVICE";
	items[0].action = 0;
	items[1].label = "Experimental Paks";
	items[1].meta = experimental_unlocked ? "ON" : "OFF";
	items[1].action = 1;
	items[2].label = "Discover Existing Installs";
	items[2].meta = config.discover_existing ? "ON" : "OFF";
	items[2].action = 2;
	items[3].label = "Info";
	items[3].meta = "";
	items[3].action = 3;
}

static void draw_settings_screen(void) {
	header_draw("SETTINGS");
	int pad = SCALE1(PADDING);
	int top, bottom;
	content_area(&top, &bottom);
	SettingsItem items[4];
	settings_items(items);
	int count = 4;
	if (settings_selected >= count) settings_selected = count - 1;
	if (settings_selected < 0) settings_selected = 0;
	for (int i = 0; i < count; i++) {
		int y = top + i * NEO_ROW_H;
		if (y + NEO_ROW_H > bottom) break;
		SDL_Rect row = { pad, y +
			(i == settings_selected ? NEO_shake_offset(&list_shake) : 0),
			screen->w - pad * 2 - SCALE1(2), NEO_ROW_H };
		NEO_list_row(screen, row, items[i].label, items[i].meta,
			i == settings_selected ? NEO_ROW_SELECTED : NEO_ROW_NORMAL);
	}
	NEO_blitButtonGroup((char*[]){ "L/R", "CHANGE", NULL }, 0, screen, 0);
	NEO_blitButtonGroup((char*[]){ "B", "BACK", "A", "SELECT", NULL }, 0, screen, 1);
}

static void draw_tags_for_detail(const Pak* pak) {
	int pad = SCALE1(PADDING);
	int tag_h = SCALE1(11);
	int y = pad + NEO_HEADER_H + SCALE1(4);
	int x = pad;
	int right = screen->w - pad;
	const char* version = pak->version;
	int vw = NEO_text_width(font.neoSmall, version);
	int version_y = y + (tag_h - TTF_FontHeight(font.neoSmall)) / 2;
	NEO_text(screen, font.neoSmall, version, right - vw, version_y, vw,
		NEO_color(NEO_INK_SOFT), 1);
	int limit = right - vw - SCALE1(8);
	InstalledPak* inst = pakdb_find_installed(&installed, pak);
	int has_update = inst && pak_has_update(inst->version, pak->version);
	if (detail.source == DETAIL_FROM_MANAGE) has_update = 0;
	if (has_update) {
		x += NEO_tag(screen, font.label, "UPDATE AVAILABLE", x, y, tag_h,
			NEO_color(NEO_ORANGE));
	}
	else if (inst) {
		x += NEO_tag(screen, font.label, "INSTALLED", x, y, tag_h,
			NEO_color(NEO_GREEN));
	}
	else {
		x += NEO_tag(screen, font.label, "NOT INSTALLED", x, y, tag_h,
			NEO_color(NEO_LILAC));
	}
	x += SCALE1(2);
	if (x < limit) {
		const char* type = pak->is_emu ? "EMU" : "TOOL";
		x += NEO_tag(screen, font.label, type, x, y, tag_h,
			NEO_color(pak->is_emu ? NEO_BLUE : NEO_CYAN));
		x += SCALE1(2);
	}
	if (pak->experimental && x < limit) {
		x += NEO_tag(screen, font.label, "EXPERIMENTAL", x, y, tag_h,
			NEO_color(NEO_RED));
		x += SCALE1(2);
	}
	if (pak->large_pak && x < limit) {
		x += NEO_tag_colored(screen, font.label, "LARGE", x, y, tag_h,
			NEO_color(NEO_MUTED), NEO_color(NEO_INK));
		x += SCALE1(2);
	}
}

static void detail_view_layout(SDL_Rect* card, SDL_Rect* view, SDL_Rect* sb) {
	scroll_layout(card, view, sb);
}

static void detail_rebuild_panel(void) {
	if (!detail.active || detail.pak_index < 0 || detail.pak_index >= storefront.count)
		return;
	const Pak* pak = &storefront.paks[detail.pak_index];
	SDL_Rect card, view, sb;
	detail_view_layout(&card, &view, &sb);
	int width = view.w;
	panel_clear(&detail.panel);
	char temp[1024];
	if (pak->author[0]) {
		snprintf(temp, sizeof(temp), "By %s", pak->author);
		panel_add(&detail.panel, font.neoSmall, NEO_color(NEO_INK_SOFT),
			temp, SCALE1(2), SCALE1(4), width);
	}
	panel_section(&detail.panel, "ABOUT", width);
	panel_add(&detail.panel, font.neoSmall, NEO_color(NEO_INK),
		(pak->description && pak->description[0]) ? pak->description : "No description provided.",
		SCALE1(2), SCALE1(5), width);
	int details = 0;
	InstalledPak* inst = pakdb_find_installed(&installed, pak);
	int has_update = inst && pak_has_update(inst->version, pak->version);
	if (detail.source == DETAIL_FROM_MANAGE) has_update = 0;
	if (has_update) {
		const char* news = pak_changelog_for(pak, pak->version);
		if (news && *news) {
			char heading[128];
			snprintf(heading, sizeof(heading), "WHAT'S NEW IN %s", pak->version);
			panel_section(&detail.panel, heading, width);
			panel_add(&detail.panel, font.neoSmall, NEO_color(NEO_INK), news,
				SCALE1(2), SCALE1(5), width);
		}
	}
	if (pak->changelog_count > 0) {
		int order[64];
		int count = pak->changelog_count < 64 ? pak->changelog_count : 64;
		for (int i = 0; i < count; i++) order[i] = i;
		for (int i = 1; i < count; i++) {
			int key = order[i];
			int j = i - 1;
			while (j >= 0 && compare_versions(pak->changelog[order[j]].version,
					pak->changelog[key].version) < 0) {
				order[j + 1] = order[j];
				j--;
			}
			order[j + 1] = key;
		}
		panel_section(&detail.panel, "CHANGELOG", width);
		for (int i = 0; i < count; i++) {
			const PakChangelogEntry* entry = &pak->changelog[order[i]];
			panel_add(&detail.panel, font.label, NEO_color(NEO_INK_SOFT),
				entry->version, 0, SCALE1(1), width);
			panel_add(&detail.panel, font.neoSmall, NEO_color(NEO_INK_SOFT),
				entry->text ? entry->text : "", SCALE1(2),
				SCALE1(4), width);
			details++;
		}
	}
	if (details == 0) {
		panel_add(&detail.panel, font.label, NEO_color(NEO_INK_SOFT),
			"No changelog entries.", 0, SCALE1(4), width);
	}
	panel_section(&detail.panel, "REPOSITORY", width);
	panel_add(&detail.panel, font.neoSmall, NEO_color(NEO_INK_SOFT),
		pak->repo_url, SCALE1(2), SCALE1(5), width);
	panel_build(&detail.panel, width);
	int content_h = detail.preview_h + detail.panel.height;
	detail.max_scroll = content_h > view.h ? content_h - view.h : 0;
	if (detail.scroll > detail.max_scroll) detail.scroll = detail.max_scroll;
	if (detail.scroll < 0) detail.scroll = 0;
}

static void detail_enter(int pak_index, DetailSource source) {
	detail_cleanup();
	memset(&detail, 0, sizeof(detail));
	detail.active = 1;
	detail.pak_index = pak_index;
	detail.source = source;
	detail.fetch_slot = -1;
	detail.shot_index = 0;
	if (pak_index >= 0 && pak_index < storefront.count) {
		const Pak* pak = &storefront.paks[pak_index];
		detail.shot_count = pak->screenshot_count;
		if (detail.shot_count > PAKSTORE_MAX_SCREENSHOTS)
			detail.shot_count = PAKSTORE_MAX_SCREENSHOTS;
		for (int i = 0; i < PAKSTORE_MAX_SCREENSHOTS; i++)
			detail.shot_state[i] = i < detail.shot_count ? 0 : 3;
		detail.preview_h = detail.shot_count > 0 ? SHOT_STAGE_H + SHOT_GAP : 0;
	}
	SDL_Rect card, view, sb;
	detail_view_layout(&card, &view, &sb);
	detail.preview_h = detail.shot_count > 0 ? SHOT_STAGE_H + SHOT_GAP : 0;
	detail_rebuild_panel();
	detail_start_next_fetch();
	screen_id = SCREEN_DETAIL;
}

static void detail_refresh(void) {
	if (!detail.active) return;
	detail_rebuild_panel();
}

static void detail_resume(void) {
	if (!detail.active) return;
	detail_start_next_fetch();
}

static void detail_draw(void) {
	if (!detail.active || detail.pak_index < 0 || detail.pak_index >= storefront.count)
		return;
	const Pak* pak = &storefront.paks[detail.pak_index];
	header_draw(pak_display_name(pak));
	draw_tags_for_detail(pak);
	SDL_Rect card, view, sb;
	detail_view_layout(&card, &view, &sb);
	NEO_card(screen, card, NEO_color(NEO_PAPER), NEO_border_width(), NEO_shadow_offset());
	SDL_Rect clip = view;
	SDL_SetClipRect(screen, &clip);
	if (detail.preview_h > 0) {
		int stage_y = view.y - detail.scroll;
		SDL_Rect stage = { view.x, stage_y, view.w, SHOT_STAGE_H };
		if (stage_y < view.y + view.h && stage_y + SHOT_STAGE_H > view.y) {
			NEO_round_card_flat(screen, stage, NEO_color(NEO_BG),
				MAX(2, SCALE1(1)), NEO_RADIUS_SM);
			int inset = SCALE1(3);
			SDL_Rect box = { stage.x + inset, stage.y + inset,
				stage.w - inset * 2, stage.h - inset * 2 };
			int state = detail.shot_index >= 0 && detail.shot_index < detail.shot_count
				? detail.shot_state[detail.shot_index] : 3;
			SDL_Surface* shot = detail.shot_index >= 0 && detail.shot_index < detail.shot_count
				? detail.shot_surface[detail.shot_index] : NULL;
			if (state == 2 && shot) {
				double sx = (double)box.w / (double)shot->w;
				double sy = (double)box.h / (double)shot->h;
				double scale = sx < sy ? sx : sy;
				int dw = (int)((double)shot->w * scale + 0.5);
				int dh = (int)((double)shot->h * scale + 0.5);
				if (dw < 1) dw = 1;
				if (dh < 1) dh = 1;
				SDL_Rect dst = { box.x + (box.w - dw) / 2, box.y + (box.h - dh) / 2,
					dw, dh };
				SDL_BlitScaled(shot, NULL, screen, &dst);
			}
			else {
				const char* message = state == 3 ? "Image unavailable" : "Loading image...";
				int mh = TTF_FontHeight(font.label);
				NEO_text(screen, font.label, message, stage.x,
					stage.y + (stage.h - mh) / 2, stage.w,
					NEO_color(NEO_INK_SOFT), 0);
			}
			if (detail.shot_count > 1) {
				char counter[32];
				snprintf(counter, sizeof(counter), "%d / %d",
					detail.shot_index + 1, detail.shot_count);
				NEO_tag_colored(screen, font.label, counter,
					stage.x + SCALE1(3), stage.y + SCALE1(3),
					SCALE1(10), NEO_color(NEO_PAPER), NEO_color(NEO_INK));
			}
		}
	}
	if (detail.panel.surface) {
		SDL_Rect dst = { view.x, view.y + detail.preview_h - detail.scroll,
			detail.panel.width, detail.panel.height };
		SDL_BlitSurface(detail.panel.surface, NULL, screen, &dst);
	}
	SDL_SetClipRect(screen, NULL);
	int total_h = detail.preview_h + detail.panel.height;
	NEO_scrollbar(screen, sb, detail.scroll, view.h, total_h);

	InstalledPak* inst = pakdb_find_installed(&installed, pak);
	int has_update = inst && pak_has_update(inst->version, pak->version);
	const char* action = "INSTALL";
	if (detail.source == DETAIL_FROM_MANAGE) {
		action = "UNINSTALL";
	}
	else if (has_update) {
		action = "UPDATE";
	}
	else if (inst) {
		action = "UNINSTALL";
	}
	if (detail.shot_count > 1) {
		NEO_blitButtonGroup((char*[]){ "B", "BACK", "L/R", "IMAGE", NULL }, 0, screen, 0);
	}
	else {
		NEO_blitButtonGroup((char*[]){ "B", "BACK", NULL }, 0, screen, 0);
	}
	char* right[] = { "A", (char*)action, NULL };
	NEO_blitButtonGroup(right, 0, screen, 1);
}

static void draw_result_screen(void) {
	header_draw(result_state.title);
	int pad = SCALE1(PADDING);
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	int inner = SCALE1(5);
	int tag_h = SCALE1(11);
	int gap = SCALE1(3);
	int top = NEO_LIST_TOP;
	int bottom = screen->h - pad - NEO_HINT_H - SCALE1(6);
	int max_w = screen->w - pad * 2 - shadow;
	int card_w = MIN(max_w, SCALE1(235));
	int inner_w = card_w - inner * 2;
	char wrapped[2048];
	wrapped[0] = '\0';
	NEO_wrap_text_block(font.neoSmall, result_state.message, wrapped,
		sizeof(wrapped), inner_w);
	int msg_h = NEO_wrapped_text_height(font.neoSmall, wrapped, SCALE1(2));
	int title_h = TTF_FontHeight(font.neoBold);
	int card_h = inner * 2 + tag_h + gap + title_h + SCALE1(2) + msg_h;
	int max_h = bottom - top - SCALE1(6);
	if (card_h > max_h) card_h = max_h;
	SDL_Rect card = { pad + (screen->w - pad * 2 - card_w) / 2,
		top + (bottom - top - card_h) / 2, card_w, card_h };
	NEO_card(screen, card, NEO_color(NEO_PAPER), border, shadow);
	int x = card.x + inner;
	int y = card.y + inner;
	NEO_tag(screen, font.label, result_state.tag, x, y, tag_h,
		NEO_color(result_state.accent_role));
	y += tag_h + gap;
	char fitted_title[128];
	NEO_fit_text(font.neoBold, result_state.title, fitted_title, sizeof(fitted_title), inner_w);
	NEO_text(screen, font.neoBold, fitted_title, x, y, inner_w,
		NEO_color(NEO_INK), -1);
	y += title_h + SCALE1(2);
	NEO_text_wrapped(screen, font.neoSmall, wrapped, x, y, inner_w,
		NEO_color(NEO_INK), -1, SCALE1(2));
	if (result_state.route == RESULT_QUIT) {
		NEO_blitButtonGroup((char*[]){ "A", "EXIT", NULL }, 0, screen, 1);
	}
	else {
		NEO_blitButtonGroup((char*[]){ "A", "OK", NULL }, 0, screen, 1);
	}
}

static void draw_loading_screen(Uint32 now) {
	header_draw("PAK STORE");
	int pad = SCALE1(PADDING);
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	int inner = SCALE1(5);
	int tag_h = SCALE1(11);
	int gap = SCALE1(3);
	int top = NEO_LIST_TOP;
	int bottom = screen->h - pad - NEO_HINT_H - SCALE1(6);
	int card_w = MIN(screen->w - pad * 2 - shadow, SCALE1(225));
	int inner_w = card_w - inner * 2;
	int title_h = TTF_FontHeight(font.neoBold);
	int body_h = TTF_FontHeight(font.neoSmall);
	int card_h = inner * 2 + tag_h + gap + title_h + SCALE1(2) + body_h + SCALE1(1) + body_h;
	SDL_Rect card = { (screen->w - card_w) / 2,
		top + (bottom - top - card_h) / 2, card_w, card_h };
	NEO_card(screen, card, NEO_color(NEO_PAPER), border, shadow);
	int x = card.x + inner;
	int y = card.y + inner;
	NEO_tag(screen, font.label, "STOREFRONT", x, y, tag_h, NEO_color(NEO_YELLOW));
	y += tag_h + gap;
	int dots = (int)((now / 350) % 4);
	char title[64];
	snprintf(title, sizeof(title), "Loading paks%.*s", dots, "...");
	char fitted[128];
	NEO_fit_text(font.neoBold, title, fitted, sizeof(fitted), inner_w);
	NEO_text(screen, font.neoBold, fitted, x, y, inner_w, NEO_color(NEO_INK), -1);
	y += title_h + SCALE1(2);
	NEO_text(screen, font.neoSmall, "Fetching the community storefront.",
		x, y, inner_w, NEO_color(NEO_INK_SOFT), -1);
	y += body_h + SCALE1(1);
	NEO_text(screen, font.label, "CHECK WI-FI IF THIS TAKES LONG", x, y, inner_w,
		NEO_color(NEO_INK_SOFT), -1);
	NEO_blitButtonGroup((char*[]){ "B", "EXIT", NULL }, 0, screen, 1);
}

static void draw_load_error_screen(void) {
	header_draw("STORE ERROR");
	int pad = SCALE1(PADDING);
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	int inner = SCALE1(5);
	int tag_h = SCALE1(11);
	int gap = SCALE1(3);
	int top = NEO_LIST_TOP;
	int bottom = screen->h - pad - NEO_HINT_H - SCALE1(6);
	int max_w = screen->w - pad * 2 - shadow;
	int card_w = MIN(max_w, SCALE1(235));
	int inner_w = card_w - inner * 2;
	char wrapped[1024];
	wrapped[0] = '\0';
	NEO_wrap_text_block(font.neoSmall, load_error, wrapped, sizeof(wrapped), inner_w);
	int err_h = NEO_wrapped_text_height(font.neoSmall, wrapped, SCALE1(2));
	int title_h = TTF_FontHeight(font.neoBold);
	int body_h = TTF_FontHeight(font.neoSmall);
	int card_h = inner * 2 + tag_h + gap + title_h + SCALE1(2) + err_h + SCALE1(2) + body_h;
	if (card_h > bottom - top) card_h = bottom - top;
	SDL_Rect card = { (screen->w - card_w) / 2,
		top + (bottom - top - card_h) / 2, card_w, card_h };
	NEO_card(screen, card, NEO_color(NEO_PAPER), border, shadow);
	int x = card.x + inner;
	int y = card.y + inner;
	NEO_tag(screen, font.label, "STORE ERROR", x, y, tag_h, NEO_color(NEO_RED));
	y += tag_h + gap;
	NEO_text(screen, font.neoBold, "Couldn't load the store", x, y, inner_w,
		NEO_color(NEO_INK), -1);
	y += title_h + SCALE1(2);
	NEO_text_wrapped(screen, font.neoSmall, wrapped, x, y, inner_w,
		NEO_color(NEO_INK), -1, SCALE1(2));
	y += err_h + SCALE1(2);
	NEO_text(screen, font.neoSmall, "Check Wi-Fi, then retry.", x, y, inner_w,
		NEO_color(NEO_INK_SOFT), -1);
	NEO_blitButtonGroup((char*[]){ "B", "EXIT", NULL }, 0, screen, 0);
	NEO_blitButtonGroup((char*[]){ "A", "RETRY", NULL }, 0, screen, 1);
}

static void draw_info_screen(void) {
	header_draw("INFO");
	int pad = SCALE1(PADDING);
	int tag_h = SCALE1(11);
	int y = pad + NEO_HEADER_H + SCALE1(4);
	int x = pad;
	x += NEO_tag(screen, font.label, "NEO EDITION", x, y, tag_h,
		NEO_color(NEO_YELLOW)) + SCALE1(2);
	x += NEO_tag(screen, font.label, PAKSTORE_SELF_VERSION, x, y, tag_h,
		NEO_color(NEO_CYAN)) + SCALE1(2);
	(void)x;
	SDL_Rect card, view, sb;
	scroll_layout(&card, &view, &sb);
	NEO_card(screen, card, NEO_color(NEO_PAPER), NEO_border_width(), NEO_shadow_offset());
	SDL_Rect clip = view;
	SDL_SetClipRect(screen, &clip);
	if (info_panel.surface) {
		SDL_Rect dst = { view.x, view.y - info_scroll, info_panel.width, info_panel.height };
		SDL_BlitSurface(info_panel.surface, NULL, screen, &dst);
	}
	SDL_SetClipRect(screen, NULL);
	NEO_scrollbar(screen, sb, info_scroll, view.h, info_panel.height);
	NEO_blitButtonGroup((char*[]){ "B", "BACK", NULL }, 0, screen, 1);
}

static void info_build(void) {
	SDL_Rect card, view, sb;
	scroll_layout(&card, &view, &sb);
	int width = view.w;
	panel_clear(&info_panel);
	panel_section(&info_panel, "PAK STORE", width);
	panel_add(&info_panel, font.neoSmall, NEO_color(NEO_INK),
		"Find, install and update community-made Paks right on your device. "
		"This NBUI edition keeps the original Pak Store storefront, database and "
		"downloads, rebuilt with the shared Neo interface.", SCALE1(2), SCALE1(5), width);
	panel_section(&info_panel, "CREDITS", width);
	panel_add(&info_panel, font.neoSmall, NEO_color(NEO_INK),
		"Pak Store exists because of the NextUI community. Your emulators, tools "
		"and enhancements make this platform special. Thank you for sharing your "
		"creations and making NextUI better for everyone.", SCALE1(2), SCALE1(5), width);
	panel_section(&info_panel, "CONTROLS", width);
	panel_add(&info_panel, font.neoSmall, NEO_color(NEO_INK),
		"A  Select / open / install\n"
		"B  Back / cancel\n"
		"X  Settings from the main menu\n"
		"D-PAD  Move selection / scroll\n"
		"L/R or L1/R1  Change screenshot\n"
		"L2/R2  Page scroll", SCALE1(2), SCALE1(5), width);
	panel_section(&info_panel, "STORAGE", width);
	panel_add(&info_panel, font.neoSmall, NEO_color(NEO_INK_SOFT),
		"Installed paks are stored under Tools and Emus on your SD card. "
		"Pak Store keeps its installed list and settings in "
		".userdata/" PLATFORM "/nextui-pak-store.", SCALE1(2), SCALE1(5), width);
	panel_section(&info_panel, "STOREFRONT", width);
	panel_add(&info_panel, font.neoSmall, NEO_color(NEO_INK_SOFT),
		"https://raw.githubusercontent.com/LoveRetro/nextui-pak-store/refs/heads/gh-pages/storefront.json",
		SCALE1(2), SCALE1(5), width);
	panel_build(&info_panel, width);
	info_scroll = 0;
}

static void progress_draw(void) {
	const char* title = "INSTALLING";
	int accent_role = NEO_ROLE_CONFIRM;
	if (op_kind == OP_UPDATE) {
		title = "UPDATING";
		accent_role = NEO_ROLE_INFO;
	}
	else if (op_kind == OP_UPDATE_ALL) {
		title = "UPDATING ALL";
		accent_role = NEO_ROLE_INFO;
	}
	else if (op_kind == OP_UNINSTALL) {
		title = "REMOVING";
		accent_role = NEO_ROLE_ACTION;
	}
	header_draw(title);
	int pad = SCALE1(PADDING);
	int border = NEO_border_width();
	int shadow = NEO_shadow_offset();
	int content_x = pad;
	int content_w = screen->w - pad * 2;
	int content_top = NEO_LIST_TOP;
	int content_bottom = screen->h - pad - NEO_HINT_H - SCALE1(6);
	int inner = SCALE1(4);
	int col_gap = SCALE1(6);
	int label_h = TTF_FontHeight(font.label);
	int bar_h = SCALE1(10);
	int info_gap = SCALE1(1);
	int label_gap = SCALE1(2);
	int block_h = label_h + info_gap + label_h + label_gap + bar_h + shadow;
	int card_h = block_h + SCALE1(6) * 2;
	int gap = SCALE1(4);
	int row_h = NEO_ROW_H;
	int available = content_bottom - card_h - gap - content_top;
	if (available < row_h) available = row_h;
	int visible = available / row_h;
	if (visible < 1) visible = 1;
	if (visible > 6) visible = 6;
	int list_top = content_top;
	int card_y = content_bottom - card_h;

	int count = op_list.count;
	int active = op_list.active;
	if (count > 0) {
		if (active < 0) active = 0;
		if (active >= count) active = count - 1;
		int start = active - visible / 2;
		if (start < 0) start = 0;
		if (start + visible > count) start = count - visible;
		if (start < 0) start = 0;
		uint32_t dim_color = NEO_color_mix(NEO_color(NEO_INK), NEO_color(NEO_BG), 0.55f);
		for (int i = 0; i < visible; i++) {
			int index = start + i;
			if (index >= count) break;
			SDL_Rect row = { content_x, list_top + i * row_h, content_w, row_h };
			int is_active = index == active;
			int state = op_list.state[index];
			TTF_Font* row_font = is_active ? font.neoBold : font.neo;
			uint32_t color;
			if (is_active) color = NEO_color(NEO_ACCENT_INK);
			else if (state == 3) color = NEO_color(NEO_RED);
			else if (state == 2 || index < active) color = NEO_color(NEO_INK);
			else color = dim_color;
			if (is_active)
				NEO_card(screen, row, NEO_color(NEO_ROLE_SELECT), border, shadow);
			int text_x = row.x + SCALE1(8);
			int text_w = row.w - SCALE1(8) * 2;
			char fitted[256];
			NEO_fit_text(row_font, op_list.names[index], fitted, sizeof(fitted), text_w);
			NEO_text(screen, row_font, fitted, text_x,
				row.y + (row.h - TTF_FontHeight(row_font)) / 2, text_w, color, -1);
		}
	}

	SDL_Rect card = { content_x, card_y, content_w, card_h };
	NEO_card(screen, card, NEO_color(NEO_PAPER), border, shadow);
	int inner_w = card.w - inner * 2;
	int x = card.x + inner;
	int info_y = card.y + (card.h - block_h) / 2;
	int label_y = info_y + label_h + info_gap;
	int bar_y = label_y + label_h + label_gap;
	int col_w = (inner_w - col_gap) / 2;
	if (col_w < 1) col_w = 1;
	int col1_x = x;
	int col2_x = x + col_w + col_gap;

	char stage[64];
	copy_text(stage, sizeof(stage), op_progress.stage[0] ? op_progress.stage : "PREPARING");
	NEO_text(screen, font.label, stage, x, info_y, 0, NEO_color(NEO_INK), -1);
	char bytes[128] = "";
	if (op_progress.bytes_total > 0) {
		char done[32], total[32];
		format_bytes(op_progress.bytes_done, done, sizeof(done));
		format_bytes(op_progress.bytes_total, total, sizeof(total));
		snprintf(bytes, sizeof(bytes), "%s / %s", done, total);
	}
	else if (op_progress.bytes_done > 0) {
		char done[32];
		format_bytes(op_progress.bytes_done, done, sizeof(done));
		snprintf(bytes, sizeof(bytes), "%s", done);
	}
	if (bytes[0]) {
		NEO_text(screen, font.label, bytes, x, info_y, inner_w,
			NEO_color(NEO_INK_SOFT), 1);
	}

	int percent = op_progress.percent;
	if (percent < 0) percent = 0;
	if (percent > 100) percent = 100;
	char pct[16];
	snprintf(pct, sizeof(pct), "%d%%", percent);
	NEO_text(screen, font.label, "CURRENT PAK", col1_x, label_y, 0,
		NEO_color(NEO_INK_SOFT), -1);
	NEO_text(screen, font.label, pct, col1_x, label_y, col_w,
		NEO_color(NEO_INK), 1);
	NEO_progress(screen, (SDL_Rect){ col1_x, bar_y, col_w, bar_h },
		percent, NEO_color(accent_role));

	if (count < 1) count = 1;
	char overall_text[48];
	if (count > 1)
		snprintf(overall_text, sizeof(overall_text), "%d of %d paks", active + 1, count);
	else
		snprintf(overall_text, sizeof(overall_text), "1 of 1");
	int overall = op_progress.overall_percent;
	if (overall < 0) overall = 0;
	if (overall > 100) overall = 100;
	NEO_text(screen, font.label, "OVERALL", col2_x, label_y, 0,
		NEO_color(NEO_INK_SOFT), -1);
	NEO_text(screen, font.label, overall_text, col2_x, label_y, col_w,
		NEO_color(NEO_INK), 1);
	NEO_progress(screen, (SDL_Rect){ col2_x, bar_y, col_w, bar_h },
		overall, NEO_color(NEO_YELLOW));

	if (op_progress.cancellable) {
		NEO_blitButtonGroup((char*[]){ "B", "CANCEL", NULL }, 0, screen, 1);
	}
}

///////////////////////////////////////
// Operation wrappers

static int run_install_op(int pak_index, int is_update, int batch_index,
		int batch_count, int is_batch, char* err, size_t err_size) {
	const Pak* pak = &storefront.paks[pak_index];
	if (err && err_size) err[0] = '\0';
	pakstore_batch_index = batch_index;
	pakstore_batch_count = is_batch ? batch_count : 0;
	if (is_batch) {
		op_list.active = batch_index;
		if (batch_index >= 0 && batch_index < op_list.count)
			op_list.state[batch_index] = 1;
	}
	else {
		progress_list_begin_single(pak);
	}
	op_begin(is_batch ? OP_UPDATE_ALL : (is_update ? OP_UPDATE : OP_INSTALL),
		pak, batch_index, batch_count);
	int initial_overall = is_batch && batch_count > 0
		? batch_index * 100 / batch_count : -1;
	return pakops_install(pak, is_update, initial_overall, progress_tick, NULL,
		err, err_size);
}

static int run_uninstall_op(int pak_index, char* err, size_t err_size) {
	const Pak* pak = &storefront.paks[pak_index];
	if (err && err_size) err[0] = '\0';
	pakstore_batch_index = 0;
	pakstore_batch_count = 0;
	progress_list_begin_single(pak);
	op_begin(OP_UNINSTALL, pak, 0, 0);
	op_progress.stage[0] = '\0';
	op_progress.item[0] = '\0';
	return pakops_uninstall(pak, progress_tick, NULL, err, err_size);
}

static void perform_install_from_detail(int is_update) {
	if (!detail.active) return;
	int index = detail.pak_index;
	const Pak* pak = &storefront.paks[index];
	detail_pause_fetch();
	char err[256] = "";
	int result = run_install_op(index, is_update, 0, 0, 0, err, sizeof(err));
	if (result < 0) {
		screen_id = SCREEN_DETAIL;
		detail_resume();
		return;
	}
	if (result == 0) {
		show_result("FAILED", is_update ? "UPDATE FAILED" : "INSTALL FAILED",
			err[0] ? err : "The pak could not be installed.",
			NEO_ROLE_ACTION, RESULT_BACK_TO_DETAIL);
		return;
	}
	pakdb_record_install(pak);
	pakdb_reload(&installed);
	refresh_summary();
	if (pak_is_self(pak)) {
		detail_cleanup();
		show_result("UPDATED", "RESTART REQUIRED",
			"Pak Store was updated. Close and reopen it to use the new version.",
			NEO_ROLE_CONFIRM, RESULT_QUIT);
		return;
	}
	char message[512];
	snprintf(message, sizeof(message), "%s %s is ready to use.",
		pak_display_name(pak), pak->version);
	show_result(is_update ? "UPDATED" : "INSTALLED",
		is_update ? "PAK UPDATED" : "PAK INSTALLED", message,
		NEO_ROLE_CONFIRM, RESULT_BACK_TO_DETAIL);
}

static void perform_uninstall_from_detail(void) {
	if (!detail.active) return;
	int index = detail.pak_index;
	const Pak* pak = &storefront.paks[index];
	InstalledPak* inst = pakdb_find_installed(&installed, pak);
	InstalledPak copy;
	memset(&copy, 0, sizeof(copy));
	if (inst) copy = *inst;
	char display[200];
	copy_text(display, sizeof(display), pak_display_name(pak));
	detail_pause_fetch();
	char err[256] = "";
	int result = run_uninstall_op(index, err, sizeof(err));
	if (!result) {
		show_result("FAILED", "UNINSTALL FAILED",
			err[0] ? err : "The pak could not be removed.",
			NEO_ROLE_ACTION, RESULT_BACK_TO_DETAIL);
		return;
	}
	if (inst) pakdb_record_uninstall(&copy);
	pakdb_reload(&installed);
	refresh_summary();
	char message[512];
	snprintf(message, sizeof(message), "%s was removed from your card.", display);
	show_result("REMOVED", "UNINSTALLED", message, NEO_ROLE_ACTION,
		RESULT_AFTER_UNINSTALL);
}

static void perform_update_all(void) {
	int batch[MAX_LIST_ITEMS];
	int count = updates_count;
	if (count > MAX_LIST_ITEMS) count = MAX_LIST_ITEMS;
	for (int i = 0; i < count; i++) batch[i] = updates_indices[i];
	if (count == 0) {
		enter_main();
		return;
	}
	progress_list_begin_batch(batch, count);
	int updated = 0;
	int failed = 0;
	int cancelled = 0;
	char first_failed[200] = "";
	char first_error[256] = "";
	for (int i = 0; i < count; i++) {
		int index = batch[i];
		const Pak* pak = &storefront.paks[index];
		char err[256] = "";
		int result = run_install_op(index, 1, i, count, 1, err, sizeof(err));
		if (result < 0) {
			cancelled = 1;
			break;
		}
		if (result == 0) {
			if (i < op_list.count) op_list.state[i] = 3;
			failed++;
			if (!first_failed[0]) {
				copy_text(first_failed, sizeof(first_failed), pak_display_name(pak));
				copy_text(first_error, sizeof(first_error), err[0] ? err : "Install failed");
			}
			continue;
		}
		if (i < op_list.count) op_list.state[i] = 2;
		pakdb_record_install(pak);
		pakdb_reload(&installed);
		refresh_summary();
		updated++;
		if (pak_is_self(pak)) {
			show_result("UPDATED", "RESTART REQUIRED",
				"Pak Store was updated. Close and reopen it to use the new version.",
				NEO_ROLE_CONFIRM, RESULT_QUIT);
			return;
		}
	}
	pakdb_reload(&installed);
	refresh_summary();
	char message[1024];
	if (cancelled) {
		snprintf(message, sizeof(message), "Updated %d of %d paks before stopping.",
			updated, count);
		show_result("CANCELLED", "UPDATE CANCELLED", message, NEO_ROLE_INFO,
			RESULT_AFTER_UPDATE_BATCH);
	}
	else if (failed > 0) {
		snprintf(message, sizeof(message), "Updated %d paks. %d failed. %s: %s",
			updated, failed, first_failed, first_error);
		show_result("PARTIAL", "PARTIAL UPDATE", message, NEO_ROLE_ACTION,
			RESULT_AFTER_UPDATE_BATCH);
	}
	else {
		snprintf(message, sizeof(message), "Updated %d %s.", updated,
			updated == 1 ? "pak" : "paks");
		show_result("DONE", "ALL UPDATED", message, NEO_ROLE_CONFIRM,
			RESULT_AFTER_UPDATE_BATCH);
	}
}

///////////////////////////////////////
// Navigation entry points

static void reset_screen_anim(void) {
	NEO_shake_start(&list_shake, 0, 0);
}

static void enter_main(void) {
	refresh_summary();
	if (main_selected >= main_item_count()) main_selected = main_item_count() - 1;
	if (main_selected < 0) main_selected = 0;
	reset_screen_anim();
	screen_id = SCREEN_MAIN;
}

static void enter_browse(void) {
	refresh_browse();
	if (browse_selected >= browse_cat_count) browse_selected = browse_cat_count - 1;
	if (browse_selected < 0) browse_selected = 0;
	reset_screen_anim();
	screen_id = SCREEN_BROWSE;
}

static void enter_paklist(const char* category, int reset) {
	refresh_paklist(category);
	if (reset) {
		list_selected = 0;
		list_scroll = 0;
	}
	if (list_selected >= list_count) list_selected = list_count - 1;
	if (list_selected < 0) list_selected = 0;
	reset_screen_anim();
	screen_id = SCREEN_PAKLIST;
}

static void enter_updates(int reset) {
	refresh_updates();
	if (updates_count == 0) {
		enter_main();
		return;
	}
	if (reset) {
		updates_selected = 0;
		updates_scroll = 0;
	}
	int item_count = updates_count + (updates_count > 1 ? 1 : 0);
	if (updates_selected >= item_count) updates_selected = item_count - 1;
	if (updates_selected < 0) updates_selected = 0;
	reset_screen_anim();
	screen_id = SCREEN_UPDATES;
}

static void enter_manage(int reset) {
	refresh_manage();
	if (manage_count == 0) {
		enter_main();
		return;
	}
	if (reset) {
		manage_selected = 0;
		manage_scroll = 0;
	}
	if (manage_selected >= manage_count) manage_selected = manage_count - 1;
	if (manage_selected < 0) manage_selected = 0;
	reset_screen_anim();
	screen_id = SCREEN_MANAGE;
}

static void enter_settings(void) {
	reset_screen_anim();
	screen_id = SCREEN_SETTINGS;
}

static void enter_info(void) {
	info_build();
	screen_id = SCREEN_INFO;
}

static void open_detail(int index, DetailSource source) {
	detail_enter(index, source);
	reset_screen_anim();
}

///////////////////////////////////////
// Input handlers

static void handle_loading(Uint32 now, int* dirty) {
	(void)now;
	if (screen_id == SCREEN_LOADING) {
		if (!experimental_unlocked && PAD_isPressed(BTN_L1) &&
				PAD_isPressed(BTN_R1) && PAD_isPressed(BTN_START)) {
			experimental_unlocked = 1;
			experimental_notice_pending = 1;
		}
		if (PAD_justPressed(BTN_B)) {
			cancel_storefront_fetch();
			quit_requested = 1;
		}
		poll_storefront_load(dirty);
		if (screen_id == SCREEN_MAIN && experimental_notice_pending) {
			experimental_notice_pending = 0;
			overlay_open_info("UNLOCKED",
				"Experimental paks unlocked. Use at your own risk! Make sure you have backups.",
				NEO_ROLE_ACTION);
		}
		*dirty = 1;
	}
	else if (screen_id == SCREEN_LOAD_ERROR) {
		if (PAD_justPressed(BTN_A)) {
			start_storefront_load();
			*dirty = 1;
		}
		else if (PAD_justPressed(BTN_B)) {
			quit_requested = 1;
		}
	}
}

static void handle_main(Uint32 now, int* dirty) {
	(void)now;
	int count = main_item_count();
	if (count > 0) {
		if (PAD_justRepeated(BTN_UP)) {
			if (move_selection(&main_selected, count, -1, PAD_justPressed(BTN_UP))) {
				start_list_shake(-1);
				*dirty = 1;
			}
		}
		else if (PAD_justRepeated(BTN_DOWN)) {
			if (move_selection(&main_selected, count, 1, PAD_justPressed(BTN_DOWN))) {
				start_list_shake(1);
				*dirty = 1;
			}
		}
		if (PAD_justPressed(BTN_A)) {
			int item = main_selected;
			if (main_has_updates()) {
				if (item == 0) {
					enter_updates(1);
					*dirty = 1;
					return;
				}
				item--;
			}
			if (main_has_browse()) {
				if (item == 0) {
					enter_browse();
					*dirty = 1;
					return;
				}
				item--;
			}
			if (main_has_manage() && item == 0) {
				enter_manage(1);
				*dirty = 1;
				return;
			}
		}
	}
	if (PAD_justPressed(BTN_X)) {
		enter_settings();
		*dirty = 1;
	}
	else if (PAD_justPressed(BTN_B)) {
		quit_requested = 1;
	}
}

static void handle_browse(Uint32 now, int* dirty) {
	(void)now;
	if (browse_cat_count > 0) {
		if (PAD_justRepeated(BTN_UP)) {
			if (move_selection(&browse_selected, browse_cat_count, -1,
					PAD_justPressed(BTN_UP))) {
				start_list_shake(-1);
				*dirty = 1;
			}
		}
		else if (PAD_justRepeated(BTN_DOWN)) {
			if (move_selection(&browse_selected, browse_cat_count, 1,
					PAD_justPressed(BTN_DOWN))) {
				start_list_shake(1);
				*dirty = 1;
			}
		}
		if (PAD_justPressed(BTN_A)) {
			enter_paklist(browse_cats[browse_selected].name, 1);
			*dirty = 1;
			return;
		}
	}
	if (PAD_justPressed(BTN_B)) {
		enter_main();
		*dirty = 1;
	}
}

static void handle_paklist(Uint32 now, int* dirty) {
	(void)now;
	if (list_count > 0) {
		if (PAD_justRepeated(BTN_UP)) {
			if (move_selection(&list_selected, list_count, -1,
					PAD_justPressed(BTN_UP))) {
				start_list_shake(-1);
				*dirty = 1;
			}
		}
		else if (PAD_justRepeated(BTN_DOWN)) {
			if (move_selection(&list_selected, list_count, 1,
					PAD_justPressed(BTN_DOWN))) {
				start_list_shake(1);
				*dirty = 1;
			}
		}
		if (PAD_justPressed(BTN_A)) {
			open_detail(list_indices[list_selected], DETAIL_FROM_LIST);
			*dirty = 1;
			return;
		}
	}
	if (PAD_justPressed(BTN_B)) {
		enter_browse();
		*dirty = 1;
	}
}

static void handle_updates(Uint32 now, int* dirty) {
	(void)now;
	int include_all = updates_count > 1;
	int item_count = updates_count + (include_all ? 1 : 0);
	if (item_count > 0) {
		if (PAD_justRepeated(BTN_UP)) {
			if (move_selection(&updates_selected, item_count, -1,
					PAD_justPressed(BTN_UP))) {
				start_list_shake(-1);
				*dirty = 1;
			}
		}
		else if (PAD_justRepeated(BTN_DOWN)) {
			if (move_selection(&updates_selected, item_count, 1,
					PAD_justPressed(BTN_DOWN))) {
				start_list_shake(1);
				*dirty = 1;
			}
		}
		if (PAD_justPressed(BTN_A)) {
			if (include_all && updates_selected == 0) {
				char heading[160];
				snprintf(heading, sizeof(heading), "Update all %d paks?", updates_count);
				overlay_open(OVERLAY_CONFIRM_UPDATE_ALL, "UPDATE ALL",
					heading, NEO_ROLE_INFO, "UPDATE ALL");
				*dirty = 1;
				return;
			}
			int offset = include_all ? 1 : 0;
			int index = updates_indices[updates_selected - offset];
			open_detail(index, DETAIL_FROM_UPDATES);
			*dirty = 1;
			return;
		}
	}
	if (PAD_justPressed(BTN_B)) {
		enter_main();
		*dirty = 1;
	}
}

static void handle_manage(Uint32 now, int* dirty) {
	(void)now;
	if (manage_count > 0) {
		if (PAD_justRepeated(BTN_UP)) {
			if (move_selection(&manage_selected, manage_count, -1,
					PAD_justPressed(BTN_UP))) {
				start_list_shake(-1);
				*dirty = 1;
			}
		}
		else if (PAD_justRepeated(BTN_DOWN)) {
			if (move_selection(&manage_selected, manage_count, 1,
					PAD_justPressed(BTN_DOWN))) {
				start_list_shake(1);
				*dirty = 1;
			}
		}
		if (PAD_justPressed(BTN_A)) {
			open_detail(manage_indices[manage_selected], DETAIL_FROM_MANAGE);
			*dirty = 1;
			return;
		}
	}
	if (PAD_justPressed(BTN_B)) {
		enter_main();
		*dirty = 1;
	}
}

static void detail_scroll(int delta) {
	if (!detail.active) return;
	detail.scroll += delta;
	if (detail.scroll < 0) detail.scroll = 0;
	if (detail.scroll > detail.max_scroll) detail.scroll = detail.max_scroll;
}

static void detail_step_shot(int delta) {
	if (!detail.active || detail.shot_count < 2) return;
	detail.shot_index += delta;
	if (detail.shot_index < 0) detail.shot_index += detail.shot_count;
	if (detail.shot_index >= detail.shot_count) detail.shot_index %= detail.shot_count;
	detail_start_next_fetch();
}

static void handle_detail(Uint32 now, int* dirty) {
	(void)now;
	if (!detail.active) return;
	if (PAD_justRepeated(BTN_UP)) {
		detail_scroll(-SCROLL_STEP);
		*dirty = 1;
	}
	else if (PAD_justRepeated(BTN_DOWN)) {
		detail_scroll(SCROLL_STEP);
		*dirty = 1;
	}
	else if (PAD_justPressed(BTN_L2)) {
		int page = (screen->h - NEO_LIST_TOP) / 2;
		if (page < SCROLL_STEP) page = SCROLL_STEP;
		detail_scroll(-page);
		*dirty = 1;
	}
	else if (PAD_justPressed(BTN_R2)) {
		int page = (screen->h - NEO_LIST_TOP) / 2;
		if (page < SCROLL_STEP) page = SCROLL_STEP;
		detail_scroll(page);
		*dirty = 1;
	}
	else if (PAD_justPressed(BTN_LEFT) || PAD_justPressed(BTN_L1)) {
		detail_step_shot(-1);
		*dirty = 1;
	}
	else if (PAD_justPressed(BTN_RIGHT) || PAD_justPressed(BTN_R1)) {
		detail_step_shot(1);
		*dirty = 1;
	}
	else if (PAD_justPressed(BTN_A)) {
		const Pak* pak = &storefront.paks[detail.pak_index];
		InstalledPak* inst = pakdb_find_installed(&installed, pak);
		int has_update = inst && pak_has_update(inst->version, pak->version);
		if (detail.source == DETAIL_FROM_MANAGE) {
			overlay_open(OVERLAY_CONFIRM_UNINSTALL, "UNINSTALL",
				"Remove this pak and its files?", NEO_ROLE_ACTION, "UNINSTALL");
			char heading[512];
			snprintf(heading, sizeof(heading),
				"Uninstall %s? This removes the pak folder and its files.",
				pak_display_name(pak));
			copy_text(overlay.heading, sizeof(overlay.heading), heading);
			*dirty = 1;
		}
		else if (has_update) {
			perform_install_from_detail(1);
			*dirty = 1;
		}
		else if (inst) {
			overlay_open(OVERLAY_CONFIRM_UNINSTALL, "UNINSTALL",
				"Remove this pak and its files?", NEO_ROLE_ACTION, "UNINSTALL");
			char heading[512];
			snprintf(heading, sizeof(heading),
				"Uninstall %s? This removes the pak folder and its files.",
				pak_display_name(pak));
			copy_text(overlay.heading, sizeof(overlay.heading), heading);
			*dirty = 1;
		}
		else {
			perform_install_from_detail(0);
			*dirty = 1;
		}
	}
	else if (PAD_justPressed(BTN_B)) {
		DetailSource source = detail.source;
		detail_cleanup();
		if (source == DETAIL_FROM_MANAGE) enter_manage(0);
		else if (source == DETAIL_FROM_UPDATES) enter_updates(0);
		else screen_id = SCREEN_PAKLIST;
		*dirty = 1;
	}
}

static void handle_settings_toggle(int action) {
	if (action == 0) {
		config.platform_filter_all = !config.platform_filter_all;
		pakdb_save_config(&config);
		refresh_summary();
	}
	else if (action == 1) {
		if (experimental_unlocked) {
			experimental_unlocked = 0;
			refresh_summary();
		}
		else {
			overlay_open(OVERLAY_CONFIRM_EXPERIMENTAL, "EXPERIMENTAL",
				"Enable experimental paks? Use at your own risk! Make sure you have backups.",
				NEO_ROLE_HEADER_ALT, "ENABLE");
		}
	}
	else if (action == 2) {
		config.discover_existing = !config.discover_existing;
		pakdb_save_config(&config);
		if (config.discover_existing) {
			int added = pakdb_discover_existing(&storefront, &config);
			pakdb_reload(&installed);
			refresh_summary();
			char heading[256];
			if (added > 0)
				snprintf(heading, sizeof(heading), "Discovered %d existing %s.",
					added, added == 1 ? "pak" : "paks");
			else
				snprintf(heading, sizeof(heading), "No new installed paks found.");
			overlay_open_info("DISCOVERED", heading,
				added > 0 ? NEO_ROLE_CONFIRM : NEO_ROLE_INFO);
		}
	}
	else if (action == 3) {
		enter_info();
	}
}

static void handle_settings(Uint32 now, int* dirty) {
	(void)now;
	if (PAD_justRepeated(BTN_UP)) {
		if (move_selection(&settings_selected, 4, -1, PAD_justPressed(BTN_UP))) {
			start_list_shake(-1);
			*dirty = 1;
		}
	}
	else if (PAD_justRepeated(BTN_DOWN)) {
		if (move_selection(&settings_selected, 4, 1, PAD_justPressed(BTN_DOWN))) {
			start_list_shake(1);
			*dirty = 1;
		}
	}
	else if (PAD_justPressed(BTN_LEFT) || PAD_justPressed(BTN_RIGHT)) {
		handle_settings_toggle(settings_selected);
		*dirty = 1;
	}
	else if (PAD_justPressed(BTN_A)) {
		handle_settings_toggle(settings_selected);
		*dirty = 1;
	}
	else if (PAD_justPressed(BTN_B)) {
		enter_main();
		*dirty = 1;
	}
}

static void handle_info(Uint32 now, int* dirty) {
	(void)now;
	SDL_Rect card, view, sb;
	scroll_layout(&card, &view, &sb);
	int page = view.h * 3 / 4;
	if (page < SCROLL_STEP) page = SCROLL_STEP;
	int max_scroll = info_panel.height - view.h;
	if (max_scroll < 0) max_scroll = 0;
	if (PAD_justRepeated(BTN_UP)) {
		info_scroll -= SCROLL_STEP;
		if (info_scroll < 0) info_scroll = 0;
		*dirty = 1;
	}
	else if (PAD_justRepeated(BTN_DOWN)) {
		info_scroll += SCROLL_STEP;
		if (info_scroll > max_scroll) info_scroll = max_scroll;
		*dirty = 1;
	}
	else if (PAD_justPressed(BTN_L2)) {
		info_scroll -= page;
		if (info_scroll < 0) info_scroll = 0;
		*dirty = 1;
	}
	else if (PAD_justPressed(BTN_R2)) {
		info_scroll += page;
		if (info_scroll > max_scroll) info_scroll = max_scroll;
		*dirty = 1;
	}
	else if (PAD_justPressed(BTN_B)) {
		enter_settings();
		*dirty = 1;
	}
}

static void handle_result(Uint32 now, int* dirty) {
	(void)now;
	if (PAD_justPressed(BTN_A) || PAD_justPressed(BTN_B)) {
		dismiss_result();
		*dirty = 1;
	}
}

static void handle_overlay(Uint32 now, int* dirty) {
	(void)now;
	if (overlay.kind == OVERLAY_NONE) return;
	if (PAD_justPressed(BTN_A)) {
		OverlayKind kind = overlay.kind;
		overlay_close();
		*dirty = 1;
		if (kind == OVERLAY_CONFIRM_UNINSTALL) {
			perform_uninstall_from_detail();
			*dirty = 1;
		}
		else if (kind == OVERLAY_CONFIRM_EXPERIMENTAL) {
			experimental_unlocked = 1;
			refresh_summary();
			*dirty = 1;
		}
		else if (kind == OVERLAY_CONFIRM_UPDATE_ALL) {
			perform_update_all();
			*dirty = 1;
		}
		return;
	}
	if (PAD_justPressed(BTN_B)) {
		overlay_close();
		*dirty = 1;
	}
}

///////////////////////////////////////
// Main loop

static int animation_active(Uint32 now) {
	if (NEO_shake_active(&list_shake)) return 1;
	if (overlay.kind != OVERLAY_NONE && overlay.pop_active) {
		(void)now;
		return 1;
	}
	return 0;
}

static void draw_app(Uint32 now) {
	switch (screen_id) {
	case SCREEN_LOADING: draw_loading_screen(now); break;
	case SCREEN_LOAD_ERROR: draw_load_error_screen(); break;
	case SCREEN_MAIN: draw_main_screen(); break;
	case SCREEN_BROWSE: draw_browse_screen(); break;
	case SCREEN_PAKLIST: draw_paklist_screen(); break;
	case SCREEN_DETAIL: detail_draw(); break;
	case SCREEN_UPDATES: draw_updates_screen(); break;
	case SCREEN_MANAGE: draw_manage_screen(); break;
	case SCREEN_SETTINGS: draw_settings_screen(); break;
	case SCREEN_INFO: draw_info_screen(); break;
	case SCREEN_RESULT: draw_result_screen(); break;
	}
	if (overlay.kind != OVERLAY_NONE) overlay_draw(now);
	if (show_setting) NEO_blitHardwareHints(screen, show_setting);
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

	memset(&storefront, 0, sizeof(storefront));
	memset(&installed, 0, sizeof(installed));
	memset(&overlay, 0, sizeof(overlay));
	memset(&result_state, 0, sizeof(result_state));
	memset(&detail, 0, sizeof(detail));
	memset(&info_panel, 0, sizeof(info_panel));
	detail.pak_index = -1;
	detail.fetch_slot = -1;
	load_pid = 0;
	load_active = 0;
	load_tmp_path[0] = '\0';

	start_storefront_load();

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

		if (overlay.kind != OVERLAY_NONE) {
			handle_overlay(now, &dirty);
		}
		else if (screen_id == SCREEN_LOADING || screen_id == SCREEN_LOAD_ERROR) {
			handle_loading(now, &dirty);
		}
		else if (screen_id == SCREEN_MAIN) {
			handle_main(now, &dirty);
		}
		else if (screen_id == SCREEN_BROWSE) {
			handle_browse(now, &dirty);
		}
		else if (screen_id == SCREEN_PAKLIST) {
			handle_paklist(now, &dirty);
		}
		else if (screen_id == SCREEN_DETAIL) {
			handle_detail(now, &dirty);
		}
		else if (screen_id == SCREEN_UPDATES) {
			handle_updates(now, &dirty);
		}
		else if (screen_id == SCREEN_MANAGE) {
			handle_manage(now, &dirty);
		}
		else if (screen_id == SCREEN_SETTINGS) {
			handle_settings(now, &dirty);
		}
		else if (screen_id == SCREEN_INFO) {
			handle_info(now, &dirty);
		}
		else if (screen_id == SCREEN_RESULT) {
			handle_result(now, &dirty);
		}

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

		if (screen_id == SCREEN_DETAIL) detail_poll_shots(&dirty);

		if (GFX_hdmiChanged()) quit_requested = 1;

		if (dirty || animation_active(now) || screen_id == SCREEN_LOADING) {
			uint32_t draw_now = SDL_GetTicks();
			draw_app(draw_now);
			GFX_flip(screen);
			dirty = (animation_active(draw_now) || screen_id == SCREEN_LOADING) ? 1 : 0;
		}
		else {
			GFX_sync();
		}
	}

	cancel_storefront_fetch();
	detail_cleanup();
	panel_clear(&info_panel);
	free_surface(&overlay.surface);
	storefront_free(&storefront);
	pakdb_free_list(&installed);
	pakdb_close();
	QuitSettings();
	PWR_quit();
	PAD_quit();
	GFX_quit();
	return EXIT_SUCCESS;
}
