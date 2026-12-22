#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <msettings.h>
#include <sys/types.h>
#include <dirent.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <libgen.h>  // For dirname()
#include "defines.h"
#include "api.h"
#include "utils.h"
#include "config.h"
#include "neo.h"
#include "feedback_audio.h"
#include "neo_cart3d.h"
#include <sys/resource.h>
#include <pthread.h>
#include <assert.h>
#include <limits.h>

///////////////////////////////////////

typedef struct Array {
	int count;
	int capacity;
	void** items;
} Array;

static Array* Array_new(void) {
	Array* self = malloc(sizeof(Array));
	self->count = 0;
	self->capacity = 8;
	self->items = malloc(sizeof(void*) * self->capacity);
	return self;
}
static void Array_push(Array* self, void* item) {
	if (self->count>=self->capacity) {
		self->capacity *= 2;
		self->items = realloc(self->items, sizeof(void*) * self->capacity);
	}
	self->items[self->count++] = item;
}
static void Array_unshift(Array* self, void* item) {
	if (self->count==0) return Array_push(self, item);
	Array_push(self, NULL); // ensures we have enough capacity
	for (int i=self->count-2; i>=0; i--) {
		self->items[i+1] = self->items[i];
	}
	self->items[0] = item;
}
static void* Array_pop(Array* self) {
	if (self->count==0) return NULL;
	return self->items[--self->count];
}
static void Array_remove(Array* self, void* item) {
	if (self->count==0 || item == NULL)
		return;
	int i = 0;
	while (self->items[i] != item) i++;
	for (int j = i; j < self->count-1; j++)
		self->items[j] = self->items[j+1];
	self->count--;
}
static void Array_reverse(Array* self) {
	int end = self->count-1;
	int mid = self->count/2;
	for (int i=0; i<mid; i++) {
		void* item = self->items[i];
		self->items[i] = self->items[end-i];
		self->items[end-i] = item;
	}
}
static void Array_free(Array* self) {
	free(self->items);
	free(self);
}
static void Array_yoink(Array* self, Array* other) {
	// append entries to self and take ownership
	for (int i = 0; i < other->count; i++)
        Array_push(self, other->items[i]);
    Array_free(other); // `self` now owns the entries
}

static int StringArray_indexOf(Array* self, char* str) {
	for (int i=0; i<self->count; i++) {
		if (exactMatch(self->items[i], str)) return i;
	}
	return -1;
}
static void StringArray_free(Array* self) {
	for (int i=0; i<self->count; i++) {
		free(self->items[i]);
	}
	Array_free(self);
}

///////////////////////////////////////

typedef struct Hash {
	Array* keys;
	Array* values;
} Hash; // not really a hash

static Hash* Hash_new(void) {
	Hash* self = malloc(sizeof(Hash));
	self->keys = Array_new();
	self->values = Array_new();
	return self;
}
static void Hash_free(Hash* self) {
	StringArray_free(self->keys);
	StringArray_free(self->values);
	free(self);
}
static void Hash_set(Hash* self, char* key, char* value) {
	Array_push(self->keys, strdup(key));
	Array_push(self->values, strdup(value));
}
static char* Hash_get(Hash* self, char* key) {
	int i = StringArray_indexOf(self->keys, key);
	if (i==-1) return NULL;
	return self->values->items[i];
}

///////////////////////////////////////

enum EntryType {
	ENTRY_DIR,
	ENTRY_PAK,
	ENTRY_ROM,
	ENTRY_DIP,
};
typedef struct Entry {
	char* path;
	char* name;
	char* unique;
	int type;
	int alpha; // index in parent Directory's alphas Array, which points to the index of an Entry in its entries Array :sweat_smile:
} Entry;

static Entry* Entry_new(char* path, int type) {
	char display_name[256];
	getDisplayName(path, display_name);
	Entry* self = malloc(sizeof(Entry));
	self->path = strdup(path);
	self->name = strdup(display_name);
	self->unique = NULL;
	self->type = type;
	self->alpha = 0;
	return self;
}

static Entry* Entry_newNamed(char* path, int type, char* displayName) {
	Entry *self = Entry_new(path, type);
	self->name = strdup(displayName);
	return self;
}

static void Entry_free(Entry* self) {
	free(self->path);
	free(self->name);
	if (self->unique) free(self->unique);
	free(self);
}

static int EntryArray_indexOf(Array* self, char* path) {
	for (int i=0; i<self->count; i++) {
		Entry* entry = self->items[i];
		if (exactMatch(entry->path, path)) return i;
	}
	return -1;
}
static int EntryArray_sortEntry(const void* a, const void* b) {
	Entry* item1 = *(Entry**)a;
	Entry* item2 = *(Entry**)b;
	return strcasecmp(item1->name, item2->name);
}
static void EntryArray_sort(Array* self) {
	qsort(self->items, self->count, sizeof(void*), EntryArray_sortEntry);
}

static void EntryArray_free(Array* self) {
	for (int i=0; i<self->count; i++) {
		Entry_free(self->items[i]);
	}
	Array_free(self);
}

///////////////////////////////////////

#define INT_ARRAY_MAX 27
typedef struct IntArray {
	int count;
	int items[INT_ARRAY_MAX];
} IntArray;
static IntArray* IntArray_new(void) {
	IntArray* self = malloc(sizeof(IntArray));
	self->count = 0;
	memset(self->items, 0, sizeof(int) * INT_ARRAY_MAX);
	return self;
}
static void IntArray_push(IntArray* self, int i) {
	self->items[self->count++] = i;
}
static void IntArray_free(IntArray* self) {
	free(self);
}

///////////////////////////////////////

typedef struct Directory {
	char* path;
	char* name;
	Array* entries;
	IntArray* alphas;
	// rendering
	int selected;
	int start;
	int end;
} Directory;

// Keep one row of context above and below the cursor whenever the list is
// longer than the window. At the very start/end the margin collapses so the
// cursor can reach the first/last item.
static void Neo_adjust_list_window(Directory* top, int total, int selected) {
	int rows = MAIN_ROW_COUNT;
	top->start = NEO_list_scroll_start(selected, top->start, total, rows);
	top->end = MIN(total, top->start + rows);
}

static int getIndexChar(char* str) {
	char i = 0;
	char c = tolower(str[0]);
	if (c>='a' && c<='z') i = (c-'a')+1;
	return i;
}

static void getUniqueName(Entry* entry, char* out_name) {
	char* filename = strrchr(entry->path, '/')+1;
	char emu_tag[256];
	getEmuName(entry->path, emu_tag);

	char *tmp;
	strcpy(out_name, entry->name);
	tmp = out_name + strlen(out_name);
	strcpy(tmp, " (");
	tmp = out_name + strlen(out_name);
	strcpy(tmp, emu_tag);
	tmp = out_name + strlen(out_name);
	strcpy(tmp, ")");
}

static void Directory_index(Directory* self) {
    int is_collection = prefixMatch(COLLECTIONS_PATH, self->path);
    int skip_index = exactMatch(FAUX_RECENT_PATH, self->path) || is_collection; // not alphabetized

    Hash* map = NULL;
    char map_path[256];
    sprintf(map_path, "%s/map.txt", is_collection ? COLLECTIONS_PATH : self->path);

    if (exists(map_path)) {
        FILE* file = fopen(map_path, "r");
        if (file) {
            map = Hash_new();
            char line[256];
            while (fgets(line, 256, file) != NULL) {
                normalizeNewline(line);
                trimTrailingNewlines(line);
                if (strlen(line) == 0) continue; // skip empty lines

                char* tmp = strchr(line, '\t');
                if (tmp) {
                    tmp[0] = '\0';
                    char* key = line;
                    char* value = tmp + 1;
                    Hash_set(map, key, strdup(value)); // Ensure strdup to store value properly
                }
            }
            fclose(file);

            int resort = 0;
            int filter = 0;
            for (int i = 0; i < self->entries->count; i++) {
                Entry* entry = self->entries->items[i];
                char* filename = strrchr(entry->path, '/') + 1;
                char* alias = Hash_get(map, filename);
                if (alias) {
                    free(entry->name);  // Free before overwriting
                    entry->name = strdup(alias);
                    resort = 1;
                    if (!filter && hide(entry->name)) filter = 1;
                }
            }

            if (filter) {
                Array* entries = Array_new();
                for (int i = 0; i < self->entries->count; i++) {
                    Entry* entry = self->entries->items[i];
                    if (hide(entry->name)) {
                        Entry_free(entry); // Ensure Entry_free handles all memory cleanup
                    } else {
                        Array_push(entries, entry);
                    }
                }
                Array_free(self->entries);
                self->entries = entries;
            }
            if (resort) EntryArray_sort(self->entries);
        }
    }

    Entry* prior = NULL;
    int alpha = -1;
    int index = 0;
    for (int i = 0; i < self->entries->count; i++) {
        Entry* entry = self->entries->items[i];
        if (map) {
            char* filename = strrchr(entry->path, '/') + 1;
            char* alias = Hash_get(map, filename);
            if (alias) {
                free(entry->name);  // Free before overwriting
                entry->name = strdup(alias);
            }
        }

        if (prior != NULL && exactMatch(prior->name, entry->name)) {
            free(prior->unique);
            free(entry->unique);
            prior->unique = NULL;
            entry->unique = NULL;

            char* prior_filename = strrchr(prior->path, '/') + 1;
            char* entry_filename = strrchr(entry->path, '/') + 1;
            if (exactMatch(prior_filename, entry_filename)) {
                char prior_unique[256];
                char entry_unique[256];
                getUniqueName(prior, prior_unique);
                getUniqueName(entry, entry_unique);

                prior->unique = strdup(prior_unique);
                entry->unique = strdup(entry_unique);
            } else {
                prior->unique = strdup(prior_filename);
                entry->unique = strdup(entry_filename);
            }
        }

        if (!skip_index) {
            int a = getIndexChar(entry->name);
            if (a != alpha) {
                index = self->alphas->count;
                IntArray_push(self->alphas, i);
                alpha = a;
            }
            entry->alpha = index;
        }

        prior = entry;
    }

    if (map) Hash_free(map);  // Free the map at the end
}

static Array* getRoot(void);
static Array* getRoms(void);
static Array* getRecents(void);
static Array* getCollection(char* path);
static Array* getDiscs(char* path);
static Array* getEntries(char* path);

static Directory* Directory_new(char* path, int selected) {
	char display_name[256];
	getDisplayName(path, display_name);

	Directory* self = malloc(sizeof(Directory));
	self->path = strdup(path);
	self->name = strdup(display_name);
	if (exactMatch(path, SDCARD_PATH)) {
		self->entries = getRoot();
	}
	else if (exactMatch(path, FAUX_RECENT_PATH)) {
		self->entries = getRecents();
	}
	else if (exactMatch(path, ROMS_PATH)) {
		self->entries = getRoms();
	}
	else if (!exactMatch(path, COLLECTIONS_PATH) && prefixMatch(COLLECTIONS_PATH, path) && suffixMatch(".txt", path)) {
		self->entries = getCollection(path);
	}
	else if (suffixMatch(".m3u", path)) {
		self->entries = getDiscs(path);
	}
	else {
		self->entries = getEntries(path);
	}
	self->alphas = IntArray_new();
	self->selected = selected;
	Directory_index(self);
	return self;
}
static void Directory_free(Directory* self) {
	free(self->path);
	free(self->name);
	EntryArray_free(self->entries);
	IntArray_free(self->alphas);
	free(self);
}

static void DirectoryArray_pop(Array* self) {
	Directory_free(Array_pop(self));
}
static void DirectoryArray_free(Array* self) {
	for (int i=0; i<self->count; i++) {
		Directory_free(self->items[i]);
	}
	Array_free(self);
}

///////////////////////////////////////

typedef struct Recent {
	char* path; // NOTE: this is without the SDCARD_PATH prefix!
	char* alias;
	int available;
} Recent;
 // yiiikes
static char* recent_alias = NULL;

static int hasEmu(char* emu_name);
static Recent* Recent_new(char* path, char* alias) {
	Recent* self = malloc(sizeof(Recent));

	char sd_path[256]; // only need to get emu name
	sprintf(sd_path, "%s%s", SDCARD_PATH, path);

	char emu_name[256];
	getEmuName(sd_path, emu_name);

	self->path = strdup(path);
	self->alias = alias ? strdup(alias) : NULL;
	self->available = hasEmu(emu_name);
	return self;
}
static void Recent_free(Recent* self) {
	free(self->path);
	if (self->alias) free(self->alias);
	free(self);
}

static int RecentArray_indexOf(Array* self, char* str) {
	for (int i=0; i<self->count; i++) {
		Recent* item = self->items[i];
		if (exactMatch(item->path, str)) return i;
	}
	return -1;
}
static void RecentArray_free(Array* self) {
	for (int i=0; i<self->count; i++) {
		Recent_free(self->items[i]);
	}
	Array_free(self);
}

///////////////////////////////////////

static Directory* top;
static Array* stack; // DirectoryArray
static Array* recents; // RecentArray
static Array *quick; // EntryArray
static Array *quickActions; // EntryArray

static int quit = 0;
static int can_resume = 0;
static int should_resume = 0; // set to 1 on BTN_RESUME but only if can_resume==1
static int has_preview = 0;
static int simple_mode = 0;
static int switcher_selected = 0;
static char slot_path[256];
static char preview_path[256];
static int animationdirection = 0;

static int restore_depth = -1;
static int restore_relative = -1;
static int restore_selected = 0;
static int restore_start = 0;
static int restore_end = 0;
static int startgame = 0;

// Launch transition state. Launching shows a bottom "BOOTING..." toast over
// the current screen while the app starts; its frame is saved so the app can
// hand off from that screen to its first frame and back to home.
static int neo_launch_pending = 0;
static int neo_launch_keep_frame = 0;
static int neo_launch_ui_ready = 0;
static char neo_launch_cmd[1024] = "";
static SDL_Surface* neo_startup_return_surface = NULL;
static SDL_Surface* neo_startup_launch_surface = NULL;
static int neo_startup_return_pending = 0;

#define RETURN_VIEW_PATH "/tmp/nextui_return_view"
#define BOOT_CHIRP_MARKER_PATH "/tmp/nextui_boot_chirp_played"

// Snapshot of where the user is when a launch starts, so tools can return to
// the same list position or Quick Menu instead of falling back to home.
static int neo_ui_screen = SCREEN_GAMELIST;
static int neo_ui_qm_row = 0;
static int neo_ui_qm_col = 0;
static int neo_ui_qm_slot = 0;
static int neo_ui_qm_shift = 0;

// A directory opened from Quick Menu (such as Tools) returns to Quick Menu
// on Back or after a launched tool exits. Keep the list that was underneath
// Quick Menu so closing it again lands where the user started.
static int quick_origin_active = 0;
static int quick_origin_depth = 0;
static char quick_origin_path[PATH_MAX] = "";
static char quick_underlay_path[PATH_MAX] = "";
static int quick_underlay_selected = 0;
static int quick_underlay_start = 0;
static int quick_underlay_end = 0;
///////////////////////////////////////

#define MAX_RECENTS 24 // a multiple of all menu rows
static void saveRecents(void) {
	FILE* file = fopen(RECENT_PATH, "w");
	if (file) {
		for (int i=0; i<recents->count; i++) {
			Recent* recent = recents->items[i];
			fputs(recent->path, file);
			if (recent->alias) {
				fputs("\t", file);
				fputs(recent->alias, file);
			}
			putc('\n', file);
		}
		fclose(file);
	}
}
static void addRecent(char* path, char* alias) {
	path += strlen(SDCARD_PATH); // makes paths platform agnostic
	int id = RecentArray_indexOf(recents, path);
	if (id==-1) { // add
		while (recents->count>=MAX_RECENTS) {
			Recent_free(Array_pop(recents));
		}
		Array_unshift(recents, Recent_new(path, alias));
	}
	else if (id>0) { // bump to top
		for (int i=id; i>0; i--) {
			void* tmp = recents->items[i-1];
			recents->items[i-1] = recents->items[i];
			recents->items[i] = tmp;
		}
	}
	saveRecents();
}

static Entry* entryFromPakName(char* pak_name)
{
	char pak_path[256];
	// Check in Tools
	sprintf(pak_path, "%s/Tools/%s/%s.pak", SDCARD_PATH, PLATFORM, pak_name);
	if(exists(pak_path))
		return Entry_newNamed(pak_path, ENTRY_PAK, pak_name);

	// Check in Emus
	sprintf(pak_path, "%s/Emus/%s.pak", PAKS_PATH, pak_name);
	if(exists(pak_path))
		return Entry_newNamed(pak_path, ENTRY_PAK, pak_name);

	// Check in platform Emus
	sprintf(pak_path, "%s/Emus/%s/%s.pak", SDCARD_PATH, PLATFORM, pak_name);
	if(exists(pak_path))
		return Entry_newNamed(pak_path, ENTRY_PAK, pak_name);

	return NULL;
}

static int hasEmu(char* emu_name) {
	char pak_path[256];
	sprintf(pak_path, "%s/Emus/%s.pak/launch.sh", PAKS_PATH, emu_name);
	if (exists(pak_path)) return 1;

	sprintf(pak_path, "%s/Emus/%s/%s.pak/launch.sh", SDCARD_PATH, PLATFORM, emu_name);
	return exists(pak_path);
}
static int hasCue(char* dir_path, char* cue_path) { // NOTE: dir_path not rom_path
	char* tmp = strrchr(dir_path, '/') + 1; // folder name
	sprintf(cue_path, "%s/%s.cue", dir_path, tmp);
	return exists(cue_path);
}
static int hasM3u(char* rom_path, char* m3u_path) { // NOTE: rom_path not dir_path
	char* tmp;

	strcpy(m3u_path, rom_path);
	tmp = strrchr(m3u_path, '/') + 1;
	tmp[0] = '\0';

	// path to parent directory
	char base_path[256];
	strcpy(base_path, m3u_path);

	tmp = strrchr(m3u_path, '/');
	tmp[0] = '\0';

	// get parent directory name
	char dir_name[256];
	tmp = strrchr(m3u_path, '/');
	strcpy(dir_name, tmp);

	// dir_name is also our m3u file name
	tmp = m3u_path + strlen(m3u_path);
	strcpy(tmp, dir_name);

	// add extension
	tmp = m3u_path + strlen(m3u_path);
	strcpy(tmp, ".m3u");

	return exists(m3u_path);
}

static int hasRecents(void) {
	LOG_info("hasRecents %s\n", RECENT_PATH);
	int has = 0;
	RecentArray_free(recents);
	recents = Array_new();

	Array* parent_paths = Array_new();
	if (exists(CHANGE_DISC_PATH)) {
		char sd_path[256];
		getFile(CHANGE_DISC_PATH, sd_path, 256);
		if (exists(sd_path)) {
			char* disc_path = sd_path + strlen(SDCARD_PATH); // makes path platform agnostic
			Recent* recent = Recent_new(disc_path, NULL);
			if (recent->available) has += 1;
			Array_push(recents, recent);

			char parent_path[256];
			strcpy(parent_path, disc_path);
			char* tmp = strrchr(parent_path, '/') + 1;
			tmp[0] = '\0';
			Array_push(parent_paths, strdup(parent_path));
		}
		unlink(CHANGE_DISC_PATH);
	}

	FILE *file = fopen(RECENT_PATH, "r"); // newest at top
	if (file) {
		char line[256];
		while (fgets(line,256,file)!=NULL) {
			normalizeNewline(line);
			trimTrailingNewlines(line);
			if (strlen(line)==0) continue; // skip empty lines

			// LOG_info("line: %s\n", line);

			char* path = line;
			char* alias = NULL;
			char* tmp = strchr(line,'\t');
			if (tmp) {
				tmp[0] = '\0';
				alias = tmp+1;
			}

			char sd_path[256];
			sprintf(sd_path, "%s%s", SDCARD_PATH, path);
			if (exists(sd_path)) {
				if (recents->count<MAX_RECENTS) {
					// this logic replaces an existing disc from a multi-disc game with the last used
					char m3u_path[256];
					if (hasM3u(sd_path, m3u_path)) { // TODO: this might tank launch speed
						char parent_path[256];
						strcpy(parent_path, path);
						char* tmp = strrchr(parent_path, '/') + 1;
						tmp[0] = '\0';

						int found = 0;
						for (int i=0; i<parent_paths->count; i++) {
							char* path = parent_paths->items[i];
							if (prefixMatch(path, parent_path)) {
								found = 1;
								break;
							}
						}
						if (found) continue;

						Array_push(parent_paths, strdup(parent_path));
					}

					// LOG_info("path:%s alias:%s\n", path, alias);

					Recent* recent = Recent_new(path, alias);
					if (recent->available) has += 1;
					Array_push(recents, recent);
				}
			}
		}
		fclose(file);
	}

	saveRecents();

	StringArray_free(parent_paths);
	return has>0;
}
static int hasCollections(void) {
	int has = 0;
	if (!exists(COLLECTIONS_PATH)) return has;

	DIR *dh = opendir(COLLECTIONS_PATH);
	struct dirent *dp;
	while((dp = readdir(dh)) != NULL) {
		if (hide(dp->d_name)) continue;
		has = 1;
		break;
	}
	closedir(dh);
	return has;
}
static int hasRoms(char* dir_name) {
	int has = 0;
	char emu_name[256];
	char rom_path[256];

	getEmuName(dir_name, emu_name);

	// check for emu pak
	if (!hasEmu(emu_name)) return has;

	// check for at least one non-hidden file (we're going to assume it's a rom)
	sprintf(rom_path, "%s/%s/", ROMS_PATH, dir_name);
	DIR *dh = opendir(rom_path);
	if (dh!=NULL) {
		struct dirent *dp;
		while((dp = readdir(dh)) != NULL) {
			if (hide(dp->d_name)) continue;
			has = 1;
			break;
		}
		closedir(dh);
	}
	// if (!has) printf("No roms for %s!\n", dir_name);
	return has;
}

static int hasTools(void) {
	char tools_path[256];
    snprintf(tools_path, sizeof(tools_path), "%s/Tools/%s", SDCARD_PATH, PLATFORM);
	return exists(tools_path);
}

static Array* getRoms()
{
	Array* entries = Array_new();
    DIR* dh = opendir(ROMS_PATH);
    if (dh) {
        struct dirent* dp;
        char full_path[256];
        snprintf(full_path, sizeof(full_path), "%s/", ROMS_PATH);
        char* tmp = full_path + strlen(full_path);

        Array* emus = Array_new();
        while ((dp = readdir(dh)) != NULL) {
            if (hide(dp->d_name)) continue;
            if (hasRoms(dp->d_name)) {
                strcpy(tmp, dp->d_name);
                Array_push(emus, Entry_new(full_path, ENTRY_DIR));
            }
        }
        closedir(dh); // Ensure directory is closed immediately after use

        EntryArray_sort(emus);
        Entry* prev_entry = NULL;
        for (int i = 0; i < emus->count; i++) {
            Entry* entry = emus->items[i];
            if (prev_entry && exactMatch(prev_entry->name, entry->name)) {
                Entry_free(entry);
                continue;
            }
            Array_push(entries, entry);
            prev_entry = entry;
        }
        Array_free(emus); // Only frees container, entries now owns the items
    }

	// Handle mapping logic
    char map_path[256];
    snprintf(map_path, sizeof(map_path), "%s/map.txt", ROMS_PATH);
    if (entries->count > 0 && exists(map_path)) {
        FILE* file = fopen(map_path, "r");
        if (file) {
            Hash* map = Hash_new();
            char line[256];

            while (fgets(line, sizeof(line), file)) {
                normalizeNewline(line);
                trimTrailingNewlines(line);
                if (strlen(line) == 0) continue; // Skip empty lines

                char* tmp = strchr(line, '\t');
                if (tmp) {
                    *tmp = '\0';
                    char* key = line;
                    char* value = tmp + 1;
                    Hash_set(map, key, strdup(value)); // Ensure strdup
                }
            }
            fclose(file);

            int resort = 0;
            for (int i = 0; i < entries->count; i++) {
                Entry* entry = entries->items[i];
                char* filename = strrchr(entry->path, '/') + 1;
                char* alias = Hash_get(map, filename);
                if (alias) {
                    free(entry->name);  // Free before overwriting
                    entry->name = strdup(alias);
                    resort = 1;
                }
            }
            if (resort) EntryArray_sort(entries);
            Hash_free(map);
        }
    }

	return entries;
}

static Array* getCollections(void)
{
	DIR* dh = opendir(COLLECTIONS_PATH);
	if (dh) {
		struct dirent* dp;
		char full_path[256];
		snprintf(full_path, sizeof(full_path), "%s/", COLLECTIONS_PATH);
		char* tmp = full_path + strlen(full_path);

		Array* collections = Array_new();
		while ((dp = readdir(dh)) != NULL) {
			if (hide(dp->d_name)) continue;
			strcpy(tmp, dp->d_name);
			Array_push(collections, Entry_new(full_path, ENTRY_DIR)); // Collections are fake directories
		}
		closedir(dh); // Close immediately after use
		EntryArray_sort(collections);
		return collections;
	}
	return NULL;
}

static Array* getQuickEntries(void) {
	Array* entries = Array_new();

	// We assume Menu_init was already called and populated this
	if (recents && recents->count)
		Array_push(entries, Entry_newNamed(FAUX_RECENT_PATH, ENTRY_DIR, "Recents"));

	if (hasCollections())
		Array_push(entries, Entry_new(COLLECTIONS_PATH, ENTRY_DIR));

	// Not sure we need this, its just a button press away (B)
	Array_push(entries, Entry_newNamed(ROMS_PATH, ENTRY_DIR, "Games"));

	// Add tools if applicable
    if (hasTools() && !simple_mode) {
		char tools_path[256];
		snprintf(tools_path, sizeof(tools_path), "%s/Tools/%s", SDCARD_PATH, PLATFORM);
        Array_push(entries, Entry_new(tools_path, ENTRY_DIR));
    }

	return entries;
}

static Array* getQuickToggles(void) {
	Array *entries = Array_new();

	Entry *settings = entryFromPakName("Settings");
	if (settings)
		Array_push(entries, settings);

	Entry *store = entryFromPakName("Pak Store");
	if (store)
		Array_push(entries, store);

	// quick actions
	if(WIFI_supported())
		Array_push(entries, Entry_new("Wifi", ENTRY_DIP));
	if(BT_supported())
		Array_push(entries, Entry_new("Bluetooth", ENTRY_DIP));
	if(PLAT_supportsDeepSleep() && !simple_mode)
		Array_push(entries, Entry_new("Sleep", ENTRY_DIP));
	Array_push(entries, Entry_new("Reboot", ENTRY_DIP));
	Array_push(entries, Entry_new("Poweroff", ENTRY_DIP));

	return entries;
}

static Array* getRoot(void) {
    Array* root = Array_new();

    if (hasRecents() && CFG_getShowRecents())
		Array_push(root, Entry_new(FAUX_RECENT_PATH, ENTRY_DIR));

	Array *entries = getRoms();

	// Handle collections
	if (hasCollections() && CFG_getShowCollections()) {
        if (entries->count) {
            Array_push(root, Entry_new(COLLECTIONS_PATH, ENTRY_DIR));
        } else { // No visible systems, promote collections to root
			Array *collections = getCollections();
			Array_yoink(entries, collections);
        }
    }

    // Move entries to root
	Array_yoink(root, entries);

	// Add tools if applicable
    if (hasTools() && CFG_getShowTools() && !simple_mode) {
		char tools_path[256];
		snprintf(tools_path, sizeof(tools_path), "%s/Tools/%s", SDCARD_PATH, PLATFORM);
        Array_push(root, Entry_new(tools_path, ENTRY_DIR));
    }

    return root;
}

static Entry* entryFromRecent(Recent* recent)
{
	if(!recent || !recent->available)
		return NULL;

	char sd_path[256];
	sprintf(sd_path, "%s%s", SDCARD_PATH, recent->path);
	int type = suffixMatch(".pak", sd_path) ? ENTRY_PAK : ENTRY_ROM; // ???
	Entry* entry = Entry_new(sd_path, type);
	if (recent->alias) {
		free(entry->name);
		entry->name = strdup(recent->alias);
	}
	return entry;
}

static Array* getRecents(void) {
	Array* entries = Array_new();
	for (int i=0; i<recents->count; i++) {
		Recent *recent = recents->items[i];
		Entry *entry = entryFromRecent(recent);
		if(entry)
			Array_push(entries, entry);
	}
	return entries;
}

static Array* getCollection(char* path) {
	Array* entries = Array_new();
	FILE* file = fopen(path, "r");
	if (file) {
		char line[256];
		while (fgets(line,256,file)!=NULL) {
			normalizeNewline(line);
			trimTrailingNewlines(line);
			if (strlen(line)==0) continue; // skip empty lines

			char sd_path[256];
			sprintf(sd_path, "%s%s", SDCARD_PATH, line);
			if (exists(sd_path)) {
				int type = suffixMatch(".pak", sd_path) ? ENTRY_PAK : ENTRY_ROM; // ???
				Array_push(entries, Entry_new(sd_path, type));

				// char emu_name[256];
				// getEmuName(sd_path, emu_name);
				// if (hasEmu(emu_name)) {
					// Array_push(entries, Entry_new(sd_path, ENTRY_ROM));
				// }
			}
		}
		fclose(file);
	}
	return entries;
}
static Array* getDiscs(char* path){

	// TODO: does path have SDCARD_PATH prefix?

	Array* entries = Array_new();

	char base_path[256];
	strcpy(base_path, path);
	char* tmp = strrchr(base_path, '/') + 1;
	tmp[0] = '\0';

	// TODO: limit number of discs supported (to 9?)
	FILE* file = fopen(path, "r");
	if (file) {
		char line[256];
		int disc = 0;
		while (fgets(line,256,file)!=NULL) {
			normalizeNewline(line);
			trimTrailingNewlines(line);
			if (strlen(line)==0) continue; // skip empty lines

			char disc_path[256];
			sprintf(disc_path, "%s%s", base_path, line);

			if (exists(disc_path)) {
				disc += 1;
				Entry* entry = Entry_new(disc_path, ENTRY_ROM);
				free(entry->name);
				char name[16];
				sprintf(name, "Disc %i", disc);
				entry->name = strdup(name);
				Array_push(entries, entry);
			}
		}
		fclose(file);
	}
	return entries;
}
static int getFirstDisc(char* m3u_path, char* disc_path) { // based on getDiscs() natch
	int found = 0;

	char base_path[256];
	strcpy(base_path, m3u_path);
	char* tmp = strrchr(base_path, '/') + 1;
	tmp[0] = '\0';

	FILE* file = fopen(m3u_path, "r");
	if (file) {
		char line[256];
		while (fgets(line,256,file)!=NULL) {
			normalizeNewline(line);
			trimTrailingNewlines(line);
			if (strlen(line)==0) continue; // skip empty lines

			sprintf(disc_path, "%s%s", base_path, line);

			if (exists(disc_path)) found = 1;
			break;
		}
		fclose(file);
	}
	return found;
}

static void addEntries(Array* entries, char* path) {
	DIR *dh = opendir(path);
	if (dh!=NULL) {
		struct dirent *dp;
		char* tmp;
		char full_path[256];
		sprintf(full_path, "%s/", path);
		tmp = full_path + strlen(full_path);
		while((dp = readdir(dh)) != NULL) {
			if (hide(dp->d_name)) continue;
			strcpy(tmp, dp->d_name);
			int is_dir = dp->d_type==DT_DIR;
			int type;
			if (is_dir) {
				// TODO: this should make sure launch.sh exists
				if (suffixMatch(".pak", dp->d_name)) {
					type = ENTRY_PAK;
				}
				else {
					type = ENTRY_DIR;
				}
			}
			else {
				if (prefixMatch(COLLECTIONS_PATH, full_path)) {
					type = ENTRY_DIR; // :shrug:
				}
				else {
					type = ENTRY_ROM;
				}
			}
			Array_push(entries, Entry_new(full_path, type));
		}
		closedir(dh);
	}
}

static int isConsoleDir(char* path) {
	char* tmp;
	char parent_dir[256];
	strcpy(parent_dir, path);
	tmp = strrchr(parent_dir, '/');
	tmp[0] = '\0';

	return exactMatch(parent_dir, ROMS_PATH);
}

static Array* getEntries(char* path){
	Array* entries = Array_new();

	if (isConsoleDir(path)) { // top-level console folder, might collate
		char collated_path[256];
		strcpy(collated_path, path);
		char* tmp = strrchr(collated_path, '(');
		// 1 because we want to keep the opening parenthesis to avoid collating "Game Boy Color" and "Game Boy Advance" into "Game Boy"
		// but conditional so we can continue to support a bare tag name as a folder name
		if (tmp) tmp[1] = '\0';

		DIR *dh = opendir(ROMS_PATH);
		if (dh!=NULL) {
			struct dirent *dp;
			char full_path[256];
			sprintf(full_path, "%s/", ROMS_PATH);
			tmp = full_path + strlen(full_path);
			// while loop so we can collate paths, see above
			while((dp = readdir(dh)) != NULL) {
				if (hide(dp->d_name)) continue;
				if (dp->d_type!=DT_DIR) continue;
				strcpy(tmp, dp->d_name);

				if (!prefixMatch(collated_path, full_path)) continue;
				addEntries(entries, full_path);
			}
			closedir(dh);
		}
	}
	else addEntries(entries, path); // just a subfolder

	EntryArray_sort(entries);
	return entries;
}

///////////////////////////////////////

static void saveToolReturnView(void) {
	if (!top) return;
	char mode = 'L';
	if (neo_ui_screen == SCREEN_QUICKMENU) mode = 'Q';
	else if (quick_origin_active) mode = 'D';
	int store_qm = mode == 'Q' || mode == 'D';
	FILE* file = fopen(RETURN_VIEW_PATH, "w");
	if (!file) return;
	fprintf(file, "%c\n%d %d %d %d\n%d\n%s\n", mode,
		store_qm ? neo_ui_qm_row : 0,
		store_qm ? neo_ui_qm_col : 0,
		store_qm ? neo_ui_qm_slot : 0,
		store_qm ? neo_ui_qm_shift : 0,
		top->selected, top->path);
	if (mode == 'D') {
		fprintf(file, "%d %d %d %d\n", quick_origin_depth,
			quick_underlay_selected, quick_underlay_start,
			quick_underlay_end);
		fprintf(file, "%s\n", quick_origin_path);
		fprintf(file, "%s\n", quick_underlay_path);
	}
	fclose(file);
}

static int consumeReturnView(char* mode, int* row, int* col, int* slot,
		int* shift, int* selected, char* path, size_t path_size,
		int* quick_depth, int* quick_selected, int* quick_start,
		int* quick_end, char* quick_origin, size_t quick_origin_size,
		char* quick_underlay, size_t quick_underlay_size) {
	FILE* file = fopen(RETURN_VIEW_PATH, "r");
	if (!file) return 0;
	char line[PATH_MAX];
	char header[8] = "";
	*mode = 0;
	*row = *col = *slot = *shift = *selected = 0;
	if (path && path_size) path[0] = '\0';
	if (quick_depth) *quick_depth = 0;
	if (quick_selected) *quick_selected = 0;
	if (quick_start) *quick_start = 0;
	if (quick_end) *quick_end = 0;
	if (quick_origin && quick_origin_size) quick_origin[0] = '\0';
	if (quick_underlay && quick_underlay_size) quick_underlay[0] = '\0';
	if (fgets(header, sizeof(header), file)) *mode = header[0];
	if (fgets(line, sizeof(line), file)) {
		sscanf(line, "%d %d %d %d", row, col, slot, shift);
	}
	if (fgets(line, sizeof(line), file)) *selected = atoi(line);
	if (path && path_size && fgets(line, sizeof(line), file)) {
		char* nl = strpbrk(line, "\r\n");
		if (nl) *nl = '\0';
		snprintf(path, path_size, "%s", line);
	}
	if (*mode == 'D') {
		if (fgets(line, sizeof(line), file)) {
			sscanf(line, "%d %d %d %d", quick_depth, quick_selected,
				quick_start, quick_end);
		}
		if (quick_origin && quick_origin_size && fgets(line, sizeof(line), file)) {
			char* nl = strpbrk(line, "\r\n");
			if (nl) *nl = '\0';
			snprintf(quick_origin, quick_origin_size, "%s", line);
		}
		if (quick_underlay && quick_underlay_size && fgets(line, sizeof(line), file)) {
			char* nl = strpbrk(line, "\r\n");
			if (nl) *nl = '\0';
			snprintf(quick_underlay, quick_underlay_size, "%s", line);
		}
	}
	fclose(file);
	unlink(RETURN_VIEW_PATH);
	return *mode != 0;
}

static void queueNext(char* cmd) {
	LOG_info("cmd: %s\n", cmd);
	if (!neo_launch_ui_ready) {
		// Boot-time auto resume launches before the UI exists.
		unlink("/tmp/nextui_return.raw");
		unlink("/tmp/nextui_launch.raw");
		putFile("/tmp/next", cmd);
		quit = 1;
		return;
	}
	snprintf(neo_launch_cmd, sizeof(neo_launch_cmd), "%s", cmd);
	neo_launch_pending = 1;
}

// based on https://stackoverflow.com/a/31775567/145965
static int replaceString(char *line, const char *search, const char *replace) {
   char *sp; // start of pattern
   if ((sp = strstr(line, search)) == NULL) {
      return 0;
   }
   int count = 1;
   int sLen = strlen(search);
   int rLen = strlen(replace);
   if (sLen > rLen) {
      // move from right to left
      char *src = sp + sLen;
      char *dst = sp + rLen;
      while((*dst = *src) != '\0') { dst++; src++; }
   } else if (sLen < rLen) {
      // move from left to right
      int tLen = strlen(sp) - sLen;
      char *stop = sp + rLen;
      char *src = sp + sLen + tLen;
      char *dst = sp + rLen + tLen;
      while(dst >= stop) { *dst = *src; dst--; src--; }
   }
   memcpy(sp, replace, rLen);
   count += replaceString(sp + rLen, search, replace);
   return count;
}
static char* escapeSingleQuotes(char* str) {
	// why not call replaceString directly?
	// call points require the modified string be returned
	// but replaceString is recursive and depends on its
	// own return value (but does it need to?)
	replaceString(str, "'", "'\\''");
	return str;
}

///////////////////////////////////////

static void readyResumePath(char* rom_path, int type) {
	char* tmp;
	can_resume = 0;
	has_preview = 0;
	char path[256];
	strcpy(path, rom_path);

	if (!prefixMatch(ROMS_PATH, path)) return;

	char auto_path[256];
	if (type==ENTRY_DIR) {
		if (!hasCue(path, auto_path)) { // no cue?
			tmp = strrchr(auto_path, '.') + 1; // extension
			strcpy(tmp, "m3u"); // replace with m3u
			if (!exists(auto_path)) return; // no m3u
		}
		strcpy(path, auto_path); // cue or m3u if one exists
	}

	if (!suffixMatch(".m3u", path)) {
		char m3u_path[256];
		if (hasM3u(path, m3u_path)) {
			// change path to m3u path
			strcpy(path, m3u_path);
		}
	}

	char emu_name[256];
	getEmuName(path, emu_name);

	char rom_file[256];
	tmp = strrchr(path, '/') + 1;
	strcpy(rom_file, tmp);

	sprintf(slot_path, "%s/.minui/%s/%s.txt", SHARED_USERDATA_PATH, emu_name, rom_file); // /.userdata/.minui/<EMU>/<romname>.ext.txt
	can_resume = exists(slot_path);

	// slot_path contains a single integer representing the last used slot
	if (can_resume) {
		char slot[16];
		getFile(slot_path, slot, 16);
		int s = atoi(slot);
		sprintf(preview_path, "%s/.minui/%s/%s.%0d.bmp", SHARED_USERDATA_PATH, emu_name, rom_file, s); // /.userdata/.minui/<EMU>/<romname>.ext.<n>.bmp
		has_preview = exists(preview_path);
	}
}
static void readyResume(Entry* entry) {
	readyResumePath(entry->path, entry->type);
}

static void saveLast(char* path);
static void loadLast(void);

static int autoResume(void) {
	// NOTE: bypasses recents

	if (!exists(AUTO_RESUME_PATH)) return 0;

	char path[256];
	getFile(AUTO_RESUME_PATH, path, 256);
	unlink(AUTO_RESUME_PATH);
	sync();

	// make sure rom still exists
	char sd_path[256];
	sprintf(sd_path, "%s%s", SDCARD_PATH, path);
	if (!exists(sd_path)) return 0;

	// make sure emu still exists
	char emu_name[256];
	getEmuName(sd_path, emu_name);

	char emu_path[256];
	getEmuPath(emu_name, emu_path);

	if (!exists(emu_path)) return 0;

	// putFile(LAST_PATH, FAUX_RECENT_PATH); // saveLast() will crash here because top is NULL

	char act[256];
	sprintf(act, "gametimectl.elf start '%s'", escapeSingleQuotes(sd_path));
	system(act);

	char cmd[256];
	// dont escape sd_path again because it was already escaped for gametimectl and function modifies input str aswell
	sprintf(cmd, "'%s' '%s'", escapeSingleQuotes(emu_path), sd_path);
	putInt(RESUME_SLOT_PATH, AUTO_RESUME_SLOT);
	queueNext(cmd);
	return 1;
}

static void openPak(char* path) {
	// NOTE: escapeSingleQuotes() modifies the passed string
	// so we need to save the path before we call that
	// if (prefixMatch(ROMS_PATH, path)) {
	// 	addRecent(path);
	// }
	saveToolReturnView();
	if (top && top->entries->count > 0) {
		Entry* entry = top->entries->items[top->selected];
		saveLast(entry->path);
	}

	char cmd[256];
	sprintf(cmd, "'%s/launch.sh'", escapeSingleQuotes(path));
	queueNext(cmd);
}

// Run the action bound to a user-assignable button (0 == FN1, 1 == FN2).
// Returns 1 if something was launched.
static int runFnAction(int index) {
	const char* action = CFG_getFnAction(index);
	if (!action || !action[0]) return 0; // unassigned

	// only "launch a Tools pak" exists so far; ignore kinds we don't know so a card
	// configured on a newer build just does nothing here instead of misfiring
	size_t prefix_len = strlen(FN_ACTION_PAK_PREFIX);
	if (strncmp(action, FN_ACTION_PAK_PREFIX, prefix_len)!=0) return 0;

	const char* rel = action + prefix_len;
	if (!rel[0]) return 0;

	char pak_path[256];
	snprintf(pak_path, sizeof(pak_path), "%s/Tools/%s/%s", SDCARD_PATH, PLATFORM, rel);

	char launch_path[256];
	snprintf(launch_path, sizeof(launch_path), "%s/launch.sh", pak_path);
	if (!exists(launch_path)) return 0; // stale binding, eg. the pak was deleted

	// unlike openPak() we save where the user *is*, not the pak itself, so exiting
	// the pak comes back to the same spot in the list
	saveToolReturnView();
	if (top && top->entries->count>0) {
		Entry* entry = top->entries->items[top->selected];
		saveLast(entry->path);
	}

	char cmd[256];
	// NOTE: escapeSingleQuotes() modifies pak_path in place
	snprintf(cmd, sizeof(cmd), "'%s/launch.sh'", escapeSingleQuotes(pak_path));
	queueNext(cmd);
	return 1;
}
static void openRom(char* path, char* last) {
	LOG_info("openRom(%s,%s)\n", path, last);
	unlink(RETURN_VIEW_PATH);

	char sd_path[256];
	strcpy(sd_path, path);

	char m3u_path[256];
	int has_m3u = hasM3u(sd_path, m3u_path);

	char recent_path[256];
	strcpy(recent_path, has_m3u ? m3u_path : sd_path);

	if (has_m3u && suffixMatch(".m3u", sd_path)) {
		getFirstDisc(m3u_path, sd_path);
	}

	char emu_name[256];
	getEmuName(sd_path, emu_name);

	if (should_resume) {
		char slot[16];
		getFile(slot_path, slot, 16);
		putFile(RESUME_SLOT_PATH, slot);
		should_resume = 0;

		if (has_m3u) {
			char rom_file[256];
			strcpy(rom_file, strrchr(m3u_path, '/') + 1);

			// get disc for state
			char disc_path_path[256];
			sprintf(disc_path_path, "%s/.minui/%s/%s.%s.txt", SHARED_USERDATA_PATH, emu_name, rom_file, slot); // /.userdata/arm-480/.minui/<EMU>/<romname>.ext.0.txt

			if (exists(disc_path_path)) {
				// switch to disc path
				char disc_path[256];
				getFile(disc_path_path, disc_path, 256);
				if (disc_path[0]=='/') strcpy(sd_path, disc_path); // absolute
				else { // relative
					strcpy(sd_path, m3u_path);
					char* tmp = strrchr(sd_path, '/') + 1;
					strcpy(tmp, disc_path);
				}
			}
		}
	}
	else putInt(RESUME_SLOT_PATH,8); // resume hidden default state

	char emu_path[256];
	getEmuPath(emu_name, emu_path);

	// NOTE: escapeSingleQuotes() modifies the passed string
	// so we need to save the path before we call that
	addRecent(recent_path, recent_alias); // yiiikes
	saveLast(last==NULL ? sd_path : last);
	char act[256];
	sprintf(act, "gametimectl.elf start '%s'", escapeSingleQuotes(sd_path));
	system(act);
	char cmd[256];
	// dont escape sd_path again because it was already escaped for gametimectl and function modifies input str aswell
	sprintf(cmd, "'%s' '%s'", escapeSingleQuotes(emu_path), sd_path);
	queueNext(cmd);
}

static bool isDirectSubdirectory(const Directory* parent, const char* child_path) {
    const char* parent_path = parent->path;

    size_t parent_len = strlen(parent_path);
    size_t child_len = strlen(child_path);

    // Child must be longer than parent to be a subdirectory
    if (child_len <= parent_len || strncmp(child_path, parent_path, parent_len) != 0) {
        return false;
    }

    // Next char after parent path must be '/'
    if (child_path[parent_len] != '/') return false;

    // Walk through the child path after parent, skipping PLATFORM segments
    const char* cursor = child_path + parent_len + 1; // skip the slash

    int levels = 0;
    while (*cursor) {
        const char* next = strchr(cursor, '/');
        size_t segment_len = next ? (size_t)(next - cursor) : strlen(cursor);

        if (segment_len == 0) break;

        // Copy segment into a buffer to compare
        char segment[PATH_MAX];
        if (segment_len >= PATH_MAX) return false;
        strncpy(segment, cursor, segment_len);
        segment[segment_len] = '\0';

        // Count level only if it's not PLATFORM
        if (strcmp(segment, PLATFORM) != 0 && strcmp(segment, "Roms") != 0) {
            levels++;
        }

        if (!next) break;
        cursor = next + 1;
    }

    return (levels == 1);  // exactly one meaningful level deeper
}

Array* pathToStack(const char* path) {
	Array* array = Array_new();

	if (!path || strlen(path) == 0) return array;

	if (!prefixMatch(SDCARD_PATH, path)) return array;

	// Always include root directory
	Directory* root_dir = Directory_new(SDCARD_PATH, 0);
	root_dir->start = 0;
	root_dir->end = (root_dir->entries->count < MAIN_ROW_COUNT) ? root_dir->entries->count : MAIN_ROW_COUNT;
	Array_push(array, root_dir);

	if (exactMatch(path, SDCARD_PATH)) return array;

	char temp_path[PATH_MAX];
	strcpy(temp_path, SDCARD_PATH);
	size_t current_len = strlen(SDCARD_PATH);

	const char* cursor = path + current_len;
	if (*cursor == '/') cursor++;

	while (*cursor) {
		const char* next = strchr(cursor, '/');
		size_t segment_len = next ? (size_t)(next - cursor) : strlen(cursor);
		if (segment_len == 0 || segment_len >= PATH_MAX) break;

		char segment[PATH_MAX];
		strncpy(segment, cursor, segment_len);
		segment[segment_len] = '\0';

		// Append '/' if needed
		if (temp_path[current_len - 1] != '/') {
			if (current_len + 1 >= PATH_MAX) break;
			temp_path[current_len++] = '/';
			temp_path[current_len] = '\0';
		}

		// Append segment
		if (current_len + segment_len >= PATH_MAX) break;
		strcat(temp_path, segment);
		current_len += segment_len;

		if (strcmp(segment, PLATFORM) == 0) {
			// Merge with previous directory
			if (array->count > 0) {
				// Remove the previous directory
				Directory* last = (Directory*)array->items[array->count - 1];
				Array_pop(array);
				Directory_free(last); // assuming you have a Directory_free

				// Replace with updated one using combined path
				Directory* merged = Directory_new(temp_path, 0);
				merged->start = 0;
				merged->end = (merged->entries->count < MAIN_ROW_COUNT) ? merged->entries->count : MAIN_ROW_COUNT;
				Array_push(array, merged);
			}
		} else {
			Directory* dir = Directory_new(temp_path, 0);
			dir->start = 0;
			dir->end = (dir->entries->count < MAIN_ROW_COUNT) ? dir->entries->count : MAIN_ROW_COUNT;
			Array_push(array, dir);
		}

		if (!next) break;
		cursor = next + 1;
	}

	return array;
}

static void restoreQuickUnderlay(void) {
	if (quick_underlay_path[0]) {
		DirectoryArray_free(stack);
		stack = pathToStack(quick_underlay_path);
		if (stack->count == 0) {
			DirectoryArray_free(stack);
			stack = pathToStack(SDCARD_PATH);
		}
		top = stack->items[stack->count - 1];
		int count = top->entries->count;
		int selected = quick_underlay_selected;
		if (selected < 0) selected = 0;
		if (selected >= count) selected = count > 0 ? count - 1 : 0;
		top->selected = selected;
		if (quick_underlay_end > quick_underlay_start &&
				quick_underlay_start >= 0 && quick_underlay_end <= count) {
			top->start = quick_underlay_start;
			top->end = quick_underlay_end;
		}
		else {
			Neo_adjust_list_window(top, count, selected);
		}
	}
	quick_origin_active = 0;
	quick_origin_depth = 0;
	quick_origin_path[0] = '\0';
	quick_underlay_path[0] = '\0';
	quick_underlay_selected = 0;
	quick_underlay_start = 0;
	quick_underlay_end = 0;
}

static void openDirectory(char* path, int auto_launch) {
	char auto_path[256];
	if (hasCue(path, auto_path) && auto_launch) {
		openRom(auto_path, path);
		return;
	}

	char m3u_path[256];
	strcpy(m3u_path, auto_path);
	char* tmp = strrchr(m3u_path, '.') + 1; // extension
	strcpy(tmp, "m3u"); // replace with m3u
	if (exists(m3u_path) && auto_launch) {
		auto_path[0] = '\0';
		if (getFirstDisc(m3u_path, auto_path)) {
			openRom(auto_path, path);
			return;
		}
		// TODO: doesn't handle empty m3u files
	}

	// If this is the exact same directory for some reason, just return.
	if(top && strcmp(top->path, path) == 0)
		return;

	// If this path is a direct subdirectory of top, push it on top of the stack
	// If it isnt, we need to recreate the stack to keep navigation consistent
	if(!top || isDirectSubdirectory(top, path)) {
		int selected = 0;
		int start = 0;
		int end = 0;
		if (top && top->entries->count>0) {
			if (restore_depth==stack->count && top->selected==restore_relative) {
				selected = restore_selected;
				start = restore_start;
				end = restore_end;
			}
		}

		top = Directory_new(path, selected);
		top->start = start;
		top->end = end ? end : ((top->entries->count<MAIN_ROW_COUNT) ? top->entries->count : MAIN_ROW_COUNT);

		Array_push(stack, top);
	}
	else {
		// keep a copy of path, which might be a reference into stack which is about to be freed
		char temp_path[256];
		strcpy(temp_path, path);

		// construct a fresh stack by walking upwards until SDCARD_ROOT
		DirectoryArray_free(stack);

		stack = pathToStack(temp_path);
		top = stack->items[stack->count - 1];
	}
}

static void closeDirectory(void) {
	restore_selected = top->selected;
	restore_start = top->start;
	restore_end = top->end;
	DirectoryArray_pop(stack);
	restore_depth = stack->count;
	top = stack->items[stack->count-1];
	restore_relative = top->selected;
}

static void cleanupImageLoaderPool(void); // Forward declaration

static void toggleQuick(Entry* self)
{
	if(!self)
		return;

	if(!strcmp(self->name, "Wifi")) {
		WIFI_enable(!WIFI_enabled());
	}
	else if(!strcmp(self->name, "Bluetooth")) {
		BT_enable(!BT_enabled());
	}
	else if(!strcmp(self->name, "Sleep")) {
		PWR_sleep();
	}
	else if(!strcmp(self->name, "Reboot")) {
		cleanupImageLoaderPool();  // Stop worker threads before SDL cleanup
		PWR_powerOff(1);
	}
	else if(!strcmp(self->name, "Poweroff")) {
		cleanupImageLoaderPool();  // Stop worker threads before SDL cleanup
		PWR_powerOff(0);
	}
}

static void Entry_open(Entry* self) {
	recent_alias = self->name;  // yiiikes
	if (self->type==ENTRY_ROM) {
		startgame = 1;
		char *last = NULL;
		if (prefixMatch(COLLECTIONS_PATH, top->path)) {
			char* tmp;
			char filename[256];

			tmp = strrchr(self->path, '/');
			if (tmp) strcpy(filename, tmp+1);

			char last_path[256];
			sprintf(last_path, "%s/%s", top->path, filename);
			last = last_path;
		}
		openRom(self->path, last);
	}
	else if (self->type==ENTRY_PAK) {
		startgame = 1;
		openPak(self->path);
	}
	else if (self->type==ENTRY_DIR) {
		openDirectory(self->path, 1);
	}
	else if (self->type==ENTRY_DIP) {
		toggleQuick(self);
	}
}

///////////////////////////////////////

static void saveLast(char* path) {
	// special case for recently played
	if (exactMatch(top->path, FAUX_RECENT_PATH)) {
		// NOTE: that we don't have to save the file because
		// your most recently played game will always be at
		// the top which is also the default selection
		path = FAUX_RECENT_PATH;
	}
	putFile(LAST_PATH, path);
}
static void loadLast(void) { // call after loading root directory
	if (!exists(LAST_PATH)) return;

	char last_path[256];
	getFile(LAST_PATH, last_path, 256);

	char full_path[256];
	strcpy(full_path, last_path);

	char* tmp;
	char filename[256];
	tmp = strrchr(last_path, '/');
	if (tmp) strcpy(filename, tmp);

	Array* last = Array_new();
	while (!exactMatch(last_path, SDCARD_PATH)) {
		Array_push(last, strdup(last_path));

		char* slash = strrchr(last_path, '/');
		last_path[(slash-last_path)] = '\0';
	}

	while (last->count>0) {
		char* path = Array_pop(last);
		if (!exactMatch(path, ROMS_PATH)) { // romsDir is effectively root as far as restoring state after a game
			char collated_path[256];
			collated_path[0] = '\0';
			if (suffixMatch(")", path) && isConsoleDir(path)) {
				strcpy(collated_path, path);
				tmp = strrchr(collated_path, '(');
				if (tmp) tmp[1] = '\0'; // 1 because we want to keep the opening parenthesis to avoid collating "Game Boy Color" and "Game Boy Advance" into "Game Boy"
			}

			for (int i=0; i<top->entries->count; i++) {
				Entry* entry = top->entries->items[i];

				// NOTE: strlen() is required for collated_path, '\0' wasn't reading as NULL for some reason
				if (exactMatch(entry->path, path) || (strlen(collated_path) && prefixMatch(collated_path, entry->path)) || (prefixMatch(COLLECTIONS_PATH, full_path) && suffixMatch(filename, entry->path))) {
					top->selected = i;
					if (i>=top->end) {
						top->start = i;
						top->end = top->start + MAIN_ROW_COUNT;
						if (top->end>top->entries->count) {
							top->end = top->entries->count;
							top->start = top->end - MAIN_ROW_COUNT;
						}
					}
					if (last->count==0 && !exactMatch(entry->path, FAUX_RECENT_PATH) && !(!exactMatch(entry->path, COLLECTIONS_PATH) && prefixMatch(COLLECTIONS_PATH, entry->path))) break; // don't show contents of auto-launch dirs

					if (entry->type==ENTRY_DIR) {
						openDirectory(entry->path, 0);
						break;
					}
				}
			}
		}
		free(path); // we took ownership when we popped it
	}

	StringArray_free(last);

	if (top->selected >= 0 && top->selected < top->entries->count) {
		Entry *selected_entry = top->entries->items[top->selected];
		readyResume(selected_entry);
	}
}

///////////////////////////////////////

static void QuickMenu_init(void) {
	quick = getQuickEntries();
	quickActions = getQuickToggles();
}
static void QuickMenu_quit(void) {
	EntryArray_free(quick);
	EntryArray_free(quickActions);
}

static void Menu_init(void) {
	stack = Array_new(); // array of open Directories
	recents = Array_new();

	openDirectory(SDCARD_PATH, 0);
	loadLast(); // restore state when available

	QuickMenu_init(); // needs Menu_init
}
static void Menu_quit(void) {
	RecentArray_free(recents);
	DirectoryArray_free(stack);

	QuickMenu_quit();
}

///////////////////////////////////////

static int dirty = 1;

///////////////////////////////////////

enum {
	ANIM_NONE = 0,
	SLIDE_LEFT = 1,
	SLIDE_RIGHT = 2,
	SLIDE_UP = 3,
	SLIDE_DOWN = 4,
};

typedef void (*BackgroundLoadedCallback)(SDL_Surface* surface);

typedef struct {
    char imagePath[MAX_PATH];
    BackgroundLoadedCallback callback;
    void* userData;
} LoadBackgroundTask;

typedef struct finishedTask {
	int startX;
	int targetX;
	int startY;
	int targetY;
	int targetTextY;
	int move_y;
	int move_w;
	int move_h;
	int frames;
	int done;
	void* userData;
	  char *entry_name;
	SDL_Rect dst;
} finishedTask;

typedef void (*AnimTaskCallback)(finishedTask *task);
typedef struct AnimTask {
	int startX;
	int targetX;
	int startY;
	int targetY;
	int targetTextY;
	int move_w;
	int move_h;
	int frames;
	AnimTaskCallback callback;
	void* userData;
	 char *entry_name;
	SDL_Rect dst;
} AnimTask;

typedef struct TaskNode {
    LoadBackgroundTask* task;
    struct TaskNode* next;
} TaskNode;
typedef struct AnimTaskNode {
	AnimTask* task;
    struct AnimTaskNode* next;
} AnimTaskNode;

static TaskNode* taskBGQueueHead = NULL;
static TaskNode* taskBGQueueTail = NULL;
static TaskNode* taskThumbQueueHead = NULL;
static TaskNode* taskThumbQueueTail = NULL;
static AnimTaskNode* animTaskQueueHead = NULL;
static AnimTaskNode* animTtaskQueueTail = NULL;
static SDL_mutex* bgqueueMutex = NULL;
static SDL_mutex* thumbqueueMutex = NULL;
static SDL_mutex* animqueueMutex = NULL;
static SDL_cond* bgqueueCond = NULL;
static SDL_cond* thumbqueueCond = NULL;
static SDL_cond* animqueueCond = NULL;

static SDL_mutex* bgMutex = NULL;
static SDL_mutex* thumbMutex = NULL;
static SDL_mutex* animMutex = NULL;
static SDL_mutex* frameMutex = NULL;
static SDL_mutex* fontMutex = NULL;
static SDL_cond* flipCond = NULL;

static SDL_Thread* bgLoadThread = NULL;
static SDL_Thread* thumbLoadThread = NULL;
static SDL_Thread* animWorkerThread = NULL;

static SDL_atomic_t workerThreadsShutdown; // Flag to signal threads to exit (atomic for thread safety)

static SDL_Surface* folderbgbmp = NULL;
static SDL_Surface* thumbbmp = NULL;
static SDL_Surface* screen = NULL; // Must be assigned externally
static SDL_Surface* neo_bg = NULL;
static SDL_Surface* globalpill = NULL;

static int had_thumb = 0;
static int neo_thumb_x = 0, neo_thumb_y = 0, neo_thumb_w = 0, neo_thumb_h = 0;
static int ox;
static int oy;
static SDL_atomic_t animationDrawAtomic;
static SDL_atomic_t needDrawAtomic;

static inline void setAnimationDraw(int v) { SDL_AtomicSet(&animationDrawAtomic, v); }
static inline void setNeedDraw(int v) { SDL_AtomicSet(&needDrawAtomic, v); }
static inline int getNeedDraw(void) { return SDL_AtomicGet(&needDrawAtomic); }

///////////////////////////////////////
// Neo-brutalist chrome


static int Neo_blitHardwareGroup(SDL_Surface* dst, int show_setting) {
	return NEO_blitHardwareGroup(dst, show_setting);
}

static void Neo_blitHardwareHints(SDL_Surface* dst, int show_setting) {
	NEO_blitHardwareHints(dst, show_setting);
}

static int Neo_blitButtonGroup(char** pairs, int primary, SDL_Surface* dst, int align_right) {
	return NEO_blitButtonGroup(pairs, primary, dst, align_right);
}

static void Neo_header(SDL_Surface* dst, const char* kicker, const char* title, int max_right) {
	NEO_header(dst, kicker, title, max_right);
}

static void Neo_art_frame(SDL_Surface* dst, SDL_Rect art) {
	int b = NEO_border_width();
	int gap = SCALE1(4);
	int shadow = NEO_shadow_offset();
	SDL_Rect frame = {art.x - b - gap, art.y - b - gap, art.w + (b + gap) * 2, art.h + (b + gap) * 2};
	NEO_round_shadow(dst, frame, NEO_RADIUS, shadow, shadow, NEO_color(NEO_BLACK));
	NEO_card_flat(dst, frame, NEO_color(NEO_PAPER), b);
}

static void Neo_wrap_title(TTF_Font* font, const char* title, int maxw, char* out, int out_size) {
	char work[256];
	snprintf(work, sizeof(work), "%s", title);
	char* words[32];
	int word_count = 0;
	char* save = NULL;
	for (char* w = strtok_r(work, " ", &save); w && word_count < 32; w = strtok_r(NULL, " ", &save))
		words[word_count++] = w;

	out[0] = '\0';
	char line[256] = "";
	int line_count = 0;
	for (int i = 0; i < word_count; i++) {
		char candidate[256];
		if (line[0]) snprintf(candidate, sizeof(candidate), "%s %s", line, words[i]);
		else snprintf(candidate, sizeof(candidate), "%s", words[i]);
		if (NEO_text_width(font, candidate) <= maxw || !line[0]) {
			snprintf(line, sizeof(line), "%s", candidate);
		} else {
			strncat(out, line, out_size - strlen(out) - 1);
			strncat(out, "\n", out_size - strlen(out) - 1);
			line_count++;
			snprintf(line, sizeof(line), "%s", words[i]);
			if (line_count >= 2) {
				// Last line: fit what remains and stop.
				char fitted[256];
				NEO_fit_text(font, line, fitted, sizeof(fitted), maxw);
				strncat(out, fitted, out_size - strlen(out) - 1);
				return;
			}
		}
	}
	if (line[0]) {
		char fitted[256];
		NEO_fit_text(font, line, fitted, sizeof(fitted), maxw);
		strncat(out, fitted, out_size - strlen(out) - 1);
	}
}

static void Neo_poster(SDL_Surface* dst, SDL_Rect r, const char* kicker, const char* title, const char* meta, int accent_role, int index) {
	int b = NEO_border_width();
	int pad = SCALE1(6);
	NEO_card(dst, r, NEO_color(accent_role), b, NEO_shadow_offset());

	char num[8];
	snprintf(num, sizeof(num), "%02d", index + 1);
	int num_w = NEO_text_width(font.display, num);
	uint32_t poster_ink = NEO_color(NEO_ACCENT_INK);
	NEO_text(dst, font.display, num, r.x + r.w - pad - num_w, r.y + pad - SCALE1(2), num_w, poster_ink, 1);
	NEO_text(dst, font.label, kicker, r.x + pad, r.y + pad, r.w - pad * 2 - num_w - SCALE1(2), poster_ink, -1);

	char title_buf[256];
	Neo_wrap_title(font.poster, title, r.w - pad * 2, title_buf, sizeof(title_buf));
	char* lines[3] = {title_buf, NULL, NULL};
	int line_count = 1;
	char* nl = strchr(title_buf, '\n');
	while (nl && line_count < 3) {
		*nl = '\0';
		lines[line_count++] = nl + 1;
		nl = strchr(lines[line_count - 1], '\n');
	}
	int line_h = TTF_FontHeight(font.poster) + SCALE1(2);
	int title_y = r.y + SCALE1(24);
	for (int i = 0; i < line_count; i++)
		NEO_text(dst, font.poster, lines[i], r.x + pad, title_y + i * line_h, r.w - pad * 2, poster_ink, -1);

	// A monogram sticker gives the cover a focal point instead of a blank middle.
	int sticker = SCALE1(34);
	int sx = r.x + (r.w - sticker) / 2;
	int sy = r.y + (int)(r.h * 0.60f) - sticker / 2;
	NEO_round_card(dst, (SDL_Rect){sx, sy, sticker, sticker}, NEO_color(NEO_PAPER), b, NEO_shadow_offset(), sticker / 2);
	char letter[2] = { (char)toupper((unsigned char)title[0]), 0 };
	NEO_text(dst, font.display, letter, sx, sy + (sticker - TTF_FontHeight(font.display)) / 2, sticker, NEO_color(NEO_INK), 0);

	int bottom = r.y + r.h - pad - SCALE1(9);
	NEO_text(dst, font.label, "NBUI", r.x, bottom - SCALE1(24), r.w, poster_ink, 0);
	NEO_fill(dst, (SDL_Rect){r.x + pad, bottom - SCALE1(4), r.w - pad * 2, MAX(2, SCALE1(1))}, poster_ink);

	SDL_Rect chip = {r.x + pad, bottom, NEO_text_width(font.label, meta) + SCALE1(7), SCALE1(9)};
	NEO_card_flat(dst, chip, NEO_color(NEO_PAPER), MAX(2, SCALE1(1)));
	NEO_text(dst, font.label, meta, chip.x, chip.y + (chip.h - TTF_FontHeight(font.label)) / 2, chip.w, NEO_color(NEO_INK), 0);

	int arrow = SCALE1(9);
	SDL_Rect ar = {r.x + r.w - pad - arrow, bottom, arrow, SCALE1(9)};
	NEO_round_card_flat(dst, ar, NEO_color(NEO_INK), 0, SCALE1(2));
	NEO_text(dst, font.label, ">", ar.x, ar.y + (ar.h - TTF_FontHeight(font.label)) / 2, ar.w, NEO_color(NEO_PAPER), 0);
}

static void Neo_message(SDL_Surface* dst, const char* msg, SDL_Rect area) {
	int w = MIN(area.w - SCALE1(80), SCALE1(520));
	int h = SCALE1(40);
	SDL_Rect card = {area.x + (area.w - w) / 2, area.y + (area.h - h) / 2, w, h};
	NEO_card(dst, card, NEO_color(NEO_PAPER), NEO_border_width(), NEO_shadow_offset());
	NEO_text(dst, font.neoBold, msg, card.x, card.y + (card.h - TTF_FontHeight(font.neoBold)) / 2, card.w, NEO_color(NEO_INK), 0);
}

static uint32_t Neo_accent_for(const char* name, int index) {
	if (!strcmp(name, "Recents")) return NEO_color(NEO_YELLOW);
	if (!strcmp(name, "Games")) return NEO_color(NEO_LILAC);
	if (!strcmp(name, "Tools")) return NEO_color(NEO_ORANGE);
	if (!strcmp(name, "Settings")) return NEO_color(NEO_YELLOW);
	if (!strcmp(name, "Wifi") || !strcmp(name, "Bluetooth")) return NEO_color(NEO_BLUE);
	if (!strcmp(name, "Sleep")) return NEO_color(NEO_LILAC);
	if (!strcmp(name, "Reboot")) return NEO_color(NEO_ORANGE);
	if (!strcmp(name, "Poweroff")) return NEO_color(NEO_RED);
	if (!strcmp(name, "Pak Store")) return NEO_color(NEO_GREEN);
	static const int fallback[] = {NEO_YELLOW, NEO_CYAN, NEO_LILAC, NEO_ORANGE, NEO_GREEN, NEO_BLUE};
	return NEO_color(fallback[index % 6]);
}

static const char* Neo_short_action(const char* name) {
	if (!strcmp(name, "Bluetooth")) return "BT";
	if (!strcmp(name, "Settings")) return "SET";
	if (!strcmp(name, "Reboot")) return "RBT";
	if (!strcmp(name, "Poweroff")) return "PWR";
	if (!strcmp(name, "Pak Store")) return "STORE";
	if (!strcmp(name, "Wifi")) return "WIFI";
	if (!strcmp(name, "Sleep")) return "SLEEP";
	return name;
}

///////////////////////////////////////
// Cached 3D physical-media art for the game list

#define NEO_CART_CACHE_MAX 6
#define NEO_CART_FLOAT_RATE 1.7f
#define NEO_CART_FLOAT_CENTER_MS ((Uint32)((M_PI * 0.5 / NEO_CART_FLOAT_RATE) * 1000.0))

typedef struct {
	char key[1200];
	NeoCart3D cart;
	SDL_Texture* texture;
	int draw_width;
	int draw_height;
	unsigned int stamp;
} NeoCartCacheEntry;

static NeoCartCacheEntry neo_cart_cache[NEO_CART_CACHE_MAX];
static int neo_cart_cache_count = 0;
static unsigned int neo_cart_stamp = 0;

// Physical media family used by the floating game object. The artwork
// silhouette still drives the 3D outline; the family supplies sensible
// defaults for games that have no ScreenScraper support scan and controls how
// thick the extrusion should be.
typedef enum {
	NEO_MEDIA_CART = 0,
	NEO_MEDIA_DISC,
	NEO_MEDIA_UMD,
	NEO_MEDIA_FLOPPY,
	NEO_MEDIA_CASSETTE,
	NEO_MEDIA_CARD,
} NeoMediaKind;

static int Neo_entry_is_media_dir(Entry* entry) {
	if (!entry || entry->type != ENTRY_DIR || !entry->path) return 0;
	if (!prefixMatch(ROMS_PATH, entry->path)) return 0;
	const char* rest = entry->path + strlen(ROMS_PATH);
	if (*rest != '/') return 0;
	// A path with another separator after the system folder is a game folder.
	// Root system rows stay plain so the systems list does not carry art.
	return strchr(rest + 1, '/') != NULL;
}

static const char* Neo_entry_extension(Entry* entry) {
	if (!entry || entry->type != ENTRY_ROM || !entry->path) return "";
	const char* dot = strrchr(entry->path, '.');
	if (!dot || !dot[1] || strchr(dot + 1, '/')) return "";
	return dot + 1;
}

static int Neo_ext_is(const char* ext, const char* wanted) {
	return ext && wanted && !strcasecmp(ext, wanted);
}

static int Neo_ext_in(const char* ext, const char* const* list) {
	for (int i = 0; list[i]; i++) {
		if (Neo_ext_is(ext, list[i])) return 1;
	}
	return 0;
}

static NeoMediaKind Neo_media_tag_kind(const char* tag) {
	if (!tag || !tag[0]) return NEO_MEDIA_CART;
	if (!strcasecmp(tag, "PS") || !strcasecmp(tag, "PSX") ||
			!strcasecmp(tag, "SEGACD") || !strcasecmp(tag, "DC") ||
			!strcasecmp(tag, "SAT") || !strcasecmp(tag, "SATURN") ||
			!strcasecmp(tag, "MCD") || !strcasecmp(tag, "PCCD") ||
			!strcasecmp(tag, "TGCD") || !strcasecmp(tag, "CD") ||
			!strcasecmp(tag, "PRBOOM")) {
		return NEO_MEDIA_DISC;
	}
	if (!strcasecmp(tag, "PSP")) return NEO_MEDIA_UMD;
	if (!strcasecmp(tag, "NDS") || !strcasecmp(tag, "SMS") ||
			!strcasecmp(tag, "PCE") || !strcasecmp(tag, "SGX") ||
			!strcasecmp(tag, "FDS")) {
		return NEO_MEDIA_CARD;
	}
	if (!strcasecmp(tag, "PUAE") || !strcasecmp(tag, "C64") ||
			!strcasecmp(tag, "C128") || !strcasecmp(tag, "PET")) {
		return NEO_MEDIA_FLOPPY;
	}
	if (!strcasecmp(tag, "CPC")) return NEO_MEDIA_CASSETTE;
	return NEO_MEDIA_CART;
}

static NeoMediaKind Neo_entry_media_kind(Entry* entry) {
	const char* ext = Neo_entry_extension(entry);
	static const char* cassette_exts[] = { "tap", "t64", "cas", "cdt", "wav", NULL };
	static const char* floppy_exts[] = {
		"adf", "dsk", "st", "d64", "g64", "d71", "d81", "ipf", "msa", "atr", NULL
	};
	static const char* cart_exts[] = {
		"gba", "gbc", "gb", "sfc", "smc", "fig", "mgd", "swc", "nes",
		"md", "gen", "smd", "gg", "32x", "vb", "n64",
		"z64", "v64", "ngp", "ngc", "ws", "wsc", "a26", "a52", "a78", "lnx",
		"col", "rom", "crt", "min", "p8", NULL
	};
	static const char* disc_exts[] = {
		"cue", "chd", "iso", "gdi", "cdi", "cso", "ccd", "mdf", "mds",
		"nrg", "pbp", "img", "m3u", NULL
	};

	if (Neo_ext_in(ext, cassette_exts)) return NEO_MEDIA_CASSETTE;
	if (Neo_ext_in(ext, floppy_exts)) return NEO_MEDIA_FLOPPY;
	if (Neo_ext_in(ext, cart_exts)) return NEO_MEDIA_CART;
	if (Neo_ext_in(ext, disc_exts)) {
		char tag[MAX_PATH] = "";
		if (entry && entry->path) getEmuName(entry->path, tag);
		return !strcasecmp(tag, "PSP") ? NEO_MEDIA_UMD : NEO_MEDIA_DISC;
	}

	char tag[MAX_PATH] = "";
	if (entry && entry->path) getEmuName(entry->path, tag);
	return Neo_media_tag_kind(tag);
}

static float Neo_media_depth(NeoMediaKind kind) {
	switch (kind) {
		case NEO_MEDIA_DISC: return 0.030f;
		case NEO_MEDIA_UMD: return 0.042f;
		case NEO_MEDIA_FLOPPY: return 0.045f;
		case NEO_MEDIA_CASSETTE: return 0.070f;
		case NEO_MEDIA_CARD: return 0.035f;
		case NEO_MEDIA_CART:
		default: return 0.10f;
	}
}

static uint32_t Neo_media_shell(NeoMediaKind kind) {
	switch (kind) {
		case NEO_MEDIA_DISC: return 0xFFD6D2C6;
		case NEO_MEDIA_UMD: return 0xFFE7E4DC;
		case NEO_MEDIA_FLOPPY: return 0xFF30343D;
		case NEO_MEDIA_CASSETTE: return 0xFF30343D;
		case NEO_MEDIA_CARD: return 0xFF50555F;
		case NEO_MEDIA_CART:
		default: return 0xFF3F434D;
	}
}

static int Neo_entry_support_path(Entry* entry, char* out, size_t out_size) {
	if (!entry || !entry->path) return 0;
	if (entry->type != ENTRY_ROM && !Neo_entry_is_media_dir(entry)) return 0;

	char folder[MAX_PATH];
	char base[MAX_PATH];
	if (entry->type == ENTRY_ROM) {
		char copy[MAX_PATH];
		snprintf(copy, sizeof(copy), "%s", entry->path);
		snprintf(folder, sizeof(folder), "%s", dirname(copy));
		char* no_ext = removeExtension(baseName(entry->path));
		snprintf(base, sizeof(base), "%s", no_ext ? no_ext : "");
		free(no_ext);
	}
	else {
		snprintf(folder, sizeof(folder), "%s", entry->path);
		snprintf(base, sizeof(base), "%s", baseName(entry->path));
	}
	if (!base[0]) return 0;

	if (out_size == 0) return 0;
	snprintf(out, out_size, "%s/.media/%s.support.png", folder, base);
	if (exists(out)) return 1;
	// Multi-disc scrapes number the scans by disc. A folder holding only Disc 2
	// may therefore have support-2 without a support-1.
	for (int i = 1; i <= 3; i++) {
		snprintf(out, out_size, "%s/.media/%s.support-%d.png", folder, base, i);
		if (exists(out)) return 1;
	}
	out[0] = '\0';
	return 0;
}

static int Neo_cart_available(Entry* entry) {
	if (!entry || !CFG_getShowGameArt()) return 0;
	if (entry->type == ENTRY_ROM) return 1;
	return Neo_entry_is_media_dir(entry);
}

static int Neo_entry_media_info(Entry* entry, char* art, size_t art_size,
		char* tag, size_t tag_size, NeoMediaKind* kind) {
	if (!Neo_cart_available(entry)) return 0;
	if (tag && tag_size) {
		tag[0] = '\0';
		if (entry->path) getEmuName(entry->path, tag);
	}
	if (art && art_size) {
		art[0] = '\0';
		if (!Neo_entry_support_path(entry, art, art_size)) {
			if (entry && entry->path)
				getEmuPlaceholderPath(entry->path, art, art_size);
		}
	}
	if (kind) *kind = Neo_entry_media_kind(entry);
	return 1;
}

static int Neo_media_identity(Entry* entry, char* out, size_t out_size) {
	char art[MAX_PATH];
	char tag[MAX_PATH];
	NeoMediaKind kind;
	if (!Neo_entry_media_info(entry, art, sizeof(art), tag, sizeof(tag), &kind)) return 0;
	if (art[0]) snprintf(out, out_size, "%s", art);
	else snprintf(out, out_size, "@blank:%d:%s", kind, tag);
	return 1;
}

static void Neo_cart_cache_clear(void) {
	for (int i = 0; i < neo_cart_cache_count; i++) {
		if (neo_cart_cache[i].texture) PLAT_destroyTexture(neo_cart_cache[i].texture);
		neo_cart_cache[i].texture = NULL;
		neo_cart_cache[i].key[0] = '\0';
	}
	neo_cart_cache_count = 0;
}

// A generic physical media object for games that have no ScreenScraper
// support scan. Each family is drawn at a fixed size so its label stays
// legible when the list scales it; the alpha silhouette becomes the 3D
// outline.
static SDL_Surface* Neo_media_surface(int w, int h) {
	SDL_Surface* art = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
	if (!art) return NULL;
	SDL_FillRect(art, NULL, SDL_MapRGBA(art->format, 0, 0, 0, 0));
	return art;
}

static void Neo_media_draw_cart(SDL_Surface* art, const char* tag) {
	(void)tag;
	const uint32_t shell = 0x3f434dff;
	const uint32_t bevel = 0x50555fff;
	const uint32_t ink = 0x13110eff;
	const uint32_t paper = 0xf4eddeff;
	const uint32_t yellow = 0xf1cc63ff;

	NEO_round_fill(art, (SDL_Rect){6, 6, 388, 238}, 22, shell);
	NEO_round_fill(art, (SDL_Rect){12, 10, 376, 32}, 15, bevel);
	NEO_round_fill(art, (SDL_Rect){12, 224, 376, 14}, 7, 0x33363eff);

	SDL_Rect label = {56, 42, 288, 174};
	NEO_round_fill(art, label, 13, ink);
	SDL_Rect inner = {label.x + 4, label.y + 4, label.w - 8, label.h - 8};
	NEO_round_fill(art, inner, 9, 0x1e2128ff);

	NEO_round_fill(art, (SDL_Rect){inner.x + 8, inner.y + 8, inner.w - 16, 22}, 5, yellow);
	NEO_text(art, font.label, "NBUI", inner.x + 8, inner.y + 12, inner.w - 16, paper, 0);

	int sticker = 74;
	int sx = inner.x + (inner.w - sticker) / 2;
	int sy = inner.y + 44;
	NEO_round_fill(art, (SDL_Rect){sx, sy, sticker, sticker}, sticker / 2, paper);
	NEO_text(art, font.large, "N", sx, sy + (sticker - TTF_FontHeight(font.large)) / 2, sticker, ink, 0);

	NEO_text(art, font.label, "GAME PAK", inner.x + 8, inner.y + inner.h - 26, inner.w - 16, paper, 0);
}

static void Neo_media_draw_disc(SDL_Surface* art, const char* tag, int umd) {
	const uint32_t ink = 0x13110eff;
	const uint32_t paper = 0xf4eddeff;
	const uint32_t silver = 0xd8d4c8ff;
	const uint32_t silver_light = 0xebe7dbff;
	const uint32_t accent = umd ? 0x6fa8dcff : 0xf1cc63ff;
	const char* label = tag && tag[0] ? tag : (umd ? "UMD" : "DISC");

	NEO_round_fill(art, (SDL_Rect){16, 16, 568, 568}, 284, silver);
	NEO_round_fill(art, (SDL_Rect){34, 34, 532, 532}, 266, silver_light);
	NEO_round_fill(art, (SDL_Rect){58, 58, 484, 484}, 242, silver);
	NEO_round_fill(art, (SDL_Rect){112, 112, 376, 376}, 188, accent);
	NEO_round_fill(art, (SDL_Rect){126, 126, 348, 348}, 174, paper);
	NEO_round_fill(art, (SDL_Rect){154, 154, 292, 292}, 146, paper);
	NEO_round_fill(art, (SDL_Rect){270, 270, 60, 60}, 30, ink);
	NEO_round_fill(art, (SDL_Rect){284, 284, 32, 32}, 16, silver_light);

	NEO_text(art, font.label, "NBUI", 90, 178, 420, ink, 0);
	NEO_text(art, font.display, label, 60, 204, 480, ink, 0);
	NEO_text(art, font.label, umd ? "UMD" : "DISC", 90, 350, 420, ink, 0);
}

static void Neo_media_draw_floppy(SDL_Surface* art, const char* tag) {
	const uint32_t ink = 0x13110eff;
	const uint32_t paper = 0xf4eddeff;
	const uint32_t silver = 0xc9c6bdff;
	const uint32_t body = 0x30343dff;

	NEO_round_fill(art, (SDL_Rect){14, 14, 472, 472}, 16, body);
	NEO_round_fill(art, (SDL_Rect){150, 20, 200, 150}, 10, silver);
	NEO_fill(art, (SDL_Rect){320, 20, 30, 150}, ink);

	SDL_Rect label = {66, 186, 368, 254};
	NEO_round_fill(art, label, 10, 0x1e2128ff);
	NEO_outline(art, label, 3, 0x5c5c60ff);
	NEO_text(art, font.label, "NBUI", label.x + 16, label.y + 18, label.w - 32, paper, 0);
	NEO_text(art, font.display, tag && tag[0] ? tag : "DISK",
		label.x + 16, label.y + 52, label.w - 32, paper, 0);
	NEO_text(art, font.label, "DISK", label.x + 16, label.y + label.h - 38, label.w - 32, paper, 0);
}

static void Neo_media_draw_cassette(SDL_Surface* art, const char* tag) {
	const uint32_t ink = 0x13110eff;
	const uint32_t paper = 0xf4eddeff;
	const uint32_t body = 0x30343dff;
	const uint32_t bevel = 0x40454fff;

	NEO_round_fill(art, (SDL_Rect){10, 10, 540, 320}, 18, body);
	NEO_round_fill(art, (SDL_Rect){40, 34, 480, 42}, 8, bevel);
	NEO_round_fill(art, (SDL_Rect){130, 92, 110, 110}, 55, paper);
	NEO_round_fill(art, (SDL_Rect){320, 92, 110, 110}, 55, paper);
	NEO_round_fill(art, (SDL_Rect){165, 127, 40, 40}, 20, ink);
	NEO_round_fill(art, (SDL_Rect){355, 127, 40, 40}, 20, ink);

	SDL_Rect label = {40, 220, 480, 80};
	NEO_round_fill(art, label, 8, 0x1e2128ff);
	NEO_text(art, font.label, "NBUI", label.x + 14, label.y + 12, 180, paper, -1);
	NEO_text(art, font.large, tag && tag[0] ? tag : "TAPE", label.x + 200, label.y + 8, 160, paper, 0);
	NEO_text(art, font.label, "TAPE", label.x + 14, label.y + 48, label.w - 28, paper, -1);
}

static void Neo_media_draw_card(SDL_Surface* art, const char* tag) {
	const uint32_t ink = 0x13110eff;
	const uint32_t paper = 0xf4eddeff;
	const uint32_t body = 0x50555fff;

	NEO_round_fill(art, (SDL_Rect){10, 10, 440, 300}, 18, body);
	SDL_Rect label = {48, 48, 364, 224};
	NEO_round_fill(art, label, 10, 0x1e2128ff);
	NEO_outline(art, label, 3, 0x5c5c60ff);
	NEO_text(art, font.label, "NBUI", label.x + 16, label.y + 16, label.w - 32, paper, 0);
	NEO_text(art, font.display, tag && tag[0] ? tag : "CARD",
		label.x + 16, label.y + 50, label.w - 32, paper, 0);
	NEO_text(art, font.label, "GAME CARD", label.x + 16, label.y + label.h - 38,
		label.w - 32, paper, 0);
}

static SDL_Surface* Neo_media_make_blank_art(NeoMediaKind kind, const char* tag) {
	int w = 400, h = 250;
	switch (kind) {
		case NEO_MEDIA_DISC:
		case NEO_MEDIA_UMD: w = 600; h = 600; break;
		case NEO_MEDIA_FLOPPY: w = 500; h = 500; break;
		case NEO_MEDIA_CASSETTE: w = 560; h = 340; break;
		case NEO_MEDIA_CARD: w = 460; h = 320; break;
		case NEO_MEDIA_CART:
		default: break;
	}
	SDL_Surface* art = Neo_media_surface(w, h);
	if (!art) return NULL;
	switch (kind) {
		case NEO_MEDIA_DISC: Neo_media_draw_disc(art, tag, 0); break;
		case NEO_MEDIA_UMD: Neo_media_draw_disc(art, tag, 1); break;
		case NEO_MEDIA_FLOPPY: Neo_media_draw_floppy(art, tag); break;
		case NEO_MEDIA_CASSETTE: Neo_media_draw_cassette(art, tag); break;
		case NEO_MEDIA_CARD: Neo_media_draw_card(art, tag); break;
		case NEO_MEDIA_CART:
		default: Neo_media_draw_cart(art, tag); break;
	}
	return art;
}

static NeoCartCacheEntry* neo_cart_overlay_cart = NULL;
static void Neo_cart_enqueue(const char* path, const char* key, int target_w, int target_h, float depth);

static NeoCartCacheEntry* Neo_cart_cache_store(const char* key, SDL_Surface* art,
		NeoCart3D* cart, int target_w, int target_h) {
	if (!key || !art || !cart || cart->outline_count < 4) {
		if (art) SDL_FreeSurface(art);
		return NULL;
	}
	float aspect = cart->aspect > 0 ? cart->aspect : 1.69f;
	int draw_w = target_w;
	int draw_h = (int)(draw_w / aspect);
	if (draw_h > target_h) {
		draw_h = target_h;
		draw_w = (int)(draw_h * aspect);
	}
	SDL_Texture* texture = PLAT_createTextureFromSurface(art);
	if (!texture) {
		SDL_FreeSurface(art);
		return NULL;
	}
	cart->art = NULL;
	SDL_FreeSurface(art);

	NeoCartCacheEntry* slot = NULL;
	for (int i = 0; i < neo_cart_cache_count; i++) {
		if (!strcmp(neo_cart_cache[i].key, key)) {
			slot = &neo_cart_cache[i];
			if (slot->texture) PLAT_destroyTexture(slot->texture);
			break;
		}
	}
	if (!slot) {
		if (neo_cart_cache_count < NEO_CART_CACHE_MAX) {
			slot = &neo_cart_cache[neo_cart_cache_count++];
		}
		else {
			int oldest = -1;
			for (int i = 0; i < neo_cart_cache_count; i++) {
				if (&neo_cart_cache[i] == neo_cart_overlay_cart) continue;
				if (oldest < 0 || neo_cart_cache[i].stamp < neo_cart_cache[oldest].stamp) oldest = i;
			}
			if (oldest < 0) {
				PLAT_destroyTexture(texture);
				return NULL;
			}
			slot = &neo_cart_cache[oldest];
			if (slot->texture) PLAT_destroyTexture(slot->texture);
		}
	}
	slot->stamp = ++neo_cart_stamp;
	slot->cart = *cart;
	slot->texture = texture;
	slot->draw_width = draw_w;
	slot->draw_height = draw_h;
	snprintf(slot->key, sizeof(slot->key), "%s", key);
	return slot;
}

static NeoCartCacheEntry* Neo_get_cart_entry(Entry* entry, int target_w, int target_h) {
	char art_path[MAX_PATH];
	char tag[MAX_PATH];
	NeoMediaKind kind;
	if (!Neo_entry_media_info(entry, art_path, sizeof(art_path), tag, sizeof(tag), &kind)) return NULL;
	if (target_w < SCALE1(80)) target_w = SCALE1(80);
	if (target_h < SCALE1(80)) target_h = SCALE1(80);

	char key[1200];
	if (art_path[0]) snprintf(key, sizeof(key), "%s@%d@%d@%d", art_path, (int)kind, target_w, target_h);
	else snprintf(key, sizeof(key), "@blank:%d:%s@%d@%d", (int)kind, tag, target_w, target_h);
	unsigned int stamp = ++neo_cart_stamp;
	for (int i = 0; i < neo_cart_cache_count; i++) {
		if (!strcmp(neo_cart_cache[i].key, key)) {
			neo_cart_cache[i].stamp = stamp;
			return &neo_cart_cache[i];
		}
	}
	if (art_path[0]) {
		Neo_cart_enqueue(art_path, key, target_w, target_h, Neo_media_depth(kind));
		return NULL;
	}

	// No support scan and no shipped placeholder: generated media is cheap.
	SDL_Surface* art = Neo_media_make_blank_art(kind, tag);
	if (!art) return NULL;
	NeoCart3D cart;
	Neo_cart3d_prepare(&cart, art, Neo_media_shell(kind));
	cart.depth = Neo_media_depth(kind);
	if (cart.outline_count < 4) {
		SDL_FreeSurface(art);
		return NULL;
	}
	return Neo_cart_cache_store(key, art, &cart, target_w, target_h);
}

#define NEO_CART_QUEUE_MAX 2

typedef struct NeoCartJob {
	char key[1200];
	char path[MAX_PATH];
	int target_w, target_h;
	float depth;
	struct NeoCartJob* next;
} NeoCartJob;

typedef struct NeoCartResult {
	char key[1200];
	SDL_Surface* art;
	NeoCart3D cart;
	int target_w, target_h;
	struct NeoCartResult* next;
} NeoCartResult;

static SDL_Thread* cartLoadThread = NULL;
static SDL_mutex* cartMutex = NULL;
static SDL_cond* cartCond = NULL;
static NeoCartJob* cartJobHead = NULL;
static NeoCartJob* cartJobTail = NULL;
static NeoCartResult* cartResultHead = NULL;
static NeoCartResult* cartResultTail = NULL;
static int cartJobCount = 0;

// Decode and prepare the support image off the main thread. The main thread
// only creates the GPU texture when the result is ready.
static int Neo_cart_load_worker(void* unused) {
	(void)unused;
	SDL_SetThreadPriority(SDL_THREAD_PRIORITY_LOW);
	while (!SDL_AtomicGet(&workerThreadsShutdown)) {
		SDL_LockMutex(cartMutex);
		while (!cartJobHead && !SDL_AtomicGet(&workerThreadsShutdown)) {
			SDL_CondWait(cartCond, cartMutex);
		}
		if (SDL_AtomicGet(&workerThreadsShutdown)) {
			SDL_UnlockMutex(cartMutex);
			break;
		}
		NeoCartJob* job = cartJobHead;
		cartJobHead = job->next;
		if (!cartJobHead) cartJobTail = NULL;
		cartJobCount--;
		SDL_UnlockMutex(cartMutex);

		SDL_Surface* image = IMG_Load(job->path);
		SDL_Surface* art = NULL;
		if (image) {
			art = SDL_ConvertSurfaceFormat(image, SDL_PIXELFORMAT_ARGB8888, 0);
			SDL_FreeSurface(image);
		}
		NeoCart3D cart;
		memset(&cart, 0, sizeof(cart));
		if (art) {
			uint32_t shell = Neo_cart3d_shell_from_art(art, 0xFF2a2c31);
			Neo_cart3d_prepare(&cart, art, shell);
			if (job->depth > 0) cart.depth = job->depth;
			if (cart.outline_count < 4) {
				SDL_FreeSurface(art);
				art = NULL;
			}
		}

		if (art) {
			NeoCartResult* result = (NeoCartResult*)calloc(1, sizeof(NeoCartResult));
			if (result) {
				snprintf(result->key, sizeof(result->key), "%s", job->key);
				result->art = art;
				result->cart = cart;
				result->target_w = job->target_w;
				result->target_h = job->target_h;
				SDL_LockMutex(cartMutex);
				if (cartResultTail) cartResultTail->next = result;
				else cartResultHead = result;
				cartResultTail = result;
				SDL_UnlockMutex(cartMutex);
			}
			else {
				SDL_FreeSurface(art);
			}
		}
		free(job);
	}
	return 0;
}

static void Neo_cart_loader_init(void) {
	if (cartLoadThread) return;
	cartMutex = SDL_CreateMutex();
	cartCond = SDL_CreateCond();
	if (!cartMutex || !cartCond) return;
	cartLoadThread = SDL_CreateThread(Neo_cart_load_worker, "NeoCartLoadWorker", NULL);
}

static void Neo_cart_loader_quit(void) {
	if (!cartLoadThread) return;
	SDL_LockMutex(cartMutex);
	SDL_CondSignal(cartCond);
	SDL_UnlockMutex(cartMutex);
	SDL_WaitThread(cartLoadThread, NULL);
	cartLoadThread = NULL;

	while (cartJobHead) {
		NeoCartJob* next = cartJobHead->next;
		free(cartJobHead);
		cartJobHead = next;
	}
	cartJobTail = NULL;
	cartJobCount = 0;
	while (cartResultHead) {
		NeoCartResult* next = cartResultHead->next;
		if (cartResultHead->art) SDL_FreeSurface(cartResultHead->art);
		free(cartResultHead);
		cartResultHead = next;
	}
	cartResultTail = NULL;
	if (cartCond) SDL_DestroyCond(cartCond);
	if (cartMutex) SDL_DestroyMutex(cartMutex);
	cartCond = NULL;
	cartMutex = NULL;
}

static void Neo_cart_enqueue(const char* path, const char* key, int target_w, int target_h, float depth) {
	if (!cartMutex || !path || !key || !*key) return;
	SDL_LockMutex(cartMutex);
	for (NeoCartJob* job = cartJobHead; job; job = job->next) {
		if (!strcmp(job->key, key)) {
			SDL_UnlockMutex(cartMutex);
			return;
		}
	}
	for (NeoCartResult* result = cartResultHead; result; result = result->next) {
		if (!strcmp(result->key, key)) {
			SDL_UnlockMutex(cartMutex);
			return;
		}
	}
	if (cartJobCount >= NEO_CART_QUEUE_MAX) {
		NeoCartJob* old = cartJobHead;
		cartJobHead = old->next;
		if (!cartJobHead) cartJobTail = NULL;
		free(old);
		cartJobCount--;
	}
	NeoCartJob* job = (NeoCartJob*)calloc(1, sizeof(NeoCartJob));
	if (!job) {
		SDL_UnlockMutex(cartMutex);
		return;
	}
	snprintf(job->key, sizeof(job->key), "%s", key);
	snprintf(job->path, sizeof(job->path), "%s", path);
	job->target_w = target_w;
	job->target_h = target_h;
	job->depth = depth;
	if (cartJobTail) cartJobTail->next = job;
	else cartJobHead = job;
	cartJobTail = job;
	cartJobCount++;
	SDL_CondSignal(cartCond);
	SDL_UnlockMutex(cartMutex);
}

// Main-thread integration: turn completed worker results into textures/cache
// entries. Usually 1-2 ms per cart, instead of a 20-50 ms PNG decode.
static void Neo_cart_poll(void) {
	if (!cartMutex) return;
	SDL_LockMutex(cartMutex);
	NeoCartResult* results = cartResultHead;
	cartResultHead = cartResultTail = NULL;
	SDL_UnlockMutex(cartMutex);

	while (results) {
		NeoCartResult* next = results->next;
		if (results->art) {
			Neo_cart_cache_store(results->key, results->art, &results->cart,
				results->target_w, results->target_h);
		}
		free(results);
		results = next;
	}
}

static int neo_cart_overlay_visible = 0;
static int neo_cart_overlay_cx = 0;
static int neo_cart_overlay_cy = 0;
static int neo_cart_overlay_w = 0;
static float neo_cart_overlay_pitch = 0;
static float neo_cart_overlay_yaw = 0.40f;

// Live transition state used by both the overlay cart and the main loop.
static int neo_transition_active = 0;
static int neo_transition_page_x = 0;
static int neo_transition_page_y = 0;

static char neo_cart_current_path[MAX_PATH];
static Uint32 neo_cart_float_epoch = 0;
static Uint32 neo_cart_yaw_epoch = 0;
static NEO_Shake neo_cart_shake;
static int neo_cart_shake_axis = 1; // 0=horizontal, 1=vertical
static int neo_cart_last_row = -1;
static int neo_cart_last_start = -1;
// Axis of the most recent game-list navigation: Up/Down vertical,
// Left/Right and L1/R1 horizontal.
static int neo_list_nav_axis = 1;

static void Neo_cart_overlay_hide(void) {
	neo_cart_overlay_visible = 0;
	neo_cart_overlay_cart = NULL;
	neo_cart_current_path[0] = '\0';
	NEO_shake_start(&neo_cart_shake, 0, 0);
	neo_cart_shake_axis = 1;
	neo_cart_last_row = -1;
	neo_cart_last_start = -1;
	neo_cart_float_epoch = SDL_GetTicks();
	neo_cart_yaw_epoch = neo_cart_float_epoch;
}

static void Neo_cart_overlay_draw(void) {
	if (!neo_cart_overlay_visible || !neo_cart_overlay_cart || !neo_cart_overlay_cart->texture) return;
	int cx = neo_cart_overlay_cx;
	int cy = neo_cart_overlay_cy;
	if (neo_transition_active) {
		cx += neo_transition_page_x;
		cy += neo_transition_page_y;
	}
	Neo_cart3d_draw_gpu(&neo_cart_overlay_cart->cart, neo_cart_overlay_cart->texture,
		cx, cy, neo_cart_overlay_w,
		neo_cart_overlay_yaw, neo_cart_overlay_pitch, 0.0f, 1.0f, -1);
}

static void Neo_cart_tick(Entry* entry) {
	if (!Neo_cart_available(entry)) {
		Neo_cart_overlay_hide();
		return;
	}
	Neo_cart_poll();
	char identity[MAX_PATH + 16];
	if (!Neo_media_identity(entry, identity, sizeof(identity))) {
		Neo_cart_overlay_hide();
		return;
	}
	double frac = CFG_getGameArtWidth();
	if (frac < 0.22) frac = 0.22;
	if (frac > 0.44) frac = 0.44;
	int pane_w = (int)(screen->w * frac);
	int target_w = (int)(pane_w * 0.92);
	int target_h = (int)(screen->h * 0.62);
	Uint32 now = SDL_GetTicks();
	int changed = neo_cart_current_path[0] && strcmp(neo_cart_current_path, identity) != 0;

	// Resolve the selected cart immediately: cached art swaps on this frame,
	// while uncached art is decoded on the worker and the previous cart stays
	// visible until the result arrives.
	NeoCartCacheEntry* cart = Neo_get_cart_entry(entry, target_w, target_h);
	NeoCartCacheEntry* visual = cart;
	if (!visual && neo_cart_overlay_cart && neo_cart_overlay_visible) {
		visual = neo_cart_overlay_cart;
	}
	if (!visual || !visual->texture) {
		Neo_cart_overlay_hide();
		return;
	}
	int cart_row = (top && top->start >= 0) ? top->selected - top->start : -1;
	int list_start = top ? top->start : -1;
	if (!neo_cart_current_path[0]) {
		// Start the first appearance centred, at the base left-facing pose,
		// rather than at the bottom of the float cycle.
		neo_cart_float_epoch = now - NEO_CART_FLOAT_CENTER_MS;
		neo_cart_yaw_epoch = now;
		neo_cart_last_row = cart_row;
		neo_cart_last_start = list_start;
	}
	float lowest = SCALE1(4.5f);
	float phase = (float)(now - neo_cart_float_epoch) / 1000.0f * NEO_CART_FLOAT_RATE + (float)M_PI / 2.0f;
	float normal_bob = sinf(phase) * lowest;
	// The yaw sway is intentionally on a different cycle from the bob, so the
	// two motions drift in and out of sync. At t=0 it is exactly the old
	// left-facing base pose.
	float yaw_phase = (float)(now - neo_cart_yaw_epoch) / 1000.0f * 1.13f;
	float yaw_base = 0.40f + (5.0f * (float)M_PI / 180.0f) * sinf(yaw_phase);

	if (changed) {
		int dir = 0;
		if (neo_cart_last_row >= 0 && cart_row >= 0) {
			// Same direction rules as the yellow selection pill.
			if (cart_row > neo_cart_last_row) dir = 1;
			else if (cart_row < neo_cart_last_row) dir = -1;
			else if (list_start > neo_cart_last_start) dir = 1;
			else if (list_start < neo_cart_last_start) dir = -1;
		}
		if (dir != 0) {
			neo_cart_shake_axis = neo_list_nav_axis;
			NEO_shake_start(&neo_cart_shake, dir, CFG_getMenuAnimations());
		}
	}
	neo_cart_last_row = cart_row;
	neo_cart_last_start = list_start;
	snprintf(neo_cart_current_path, sizeof(neo_cart_current_path), "%s", identity);

	float bob = normal_bob;
	int bump_x = 0;
	int bump_y = 0;
	float pitch = -3.0f * (float)M_PI / 180.0f;
	float yaw = yaw_base;

	if (NEO_shake_active(&neo_cart_shake)) {
		int bump = NEO_shake_offset(&neo_cart_shake);
		if (!NEO_shake_active(&neo_cart_shake))
			neo_cart_float_epoch = now - NEO_CART_FLOAT_CENTER_MS;
		if (neo_cart_shake_axis == 0) bump_x = bump;
		else bump_y = bump;
		// The pop is anchored at the centre of the float, not at the bottom.
		bob = 0;
	}
	int list_top = NEO_LIST_TOP;
	int bottom = screen->h - SCALE1(PADDING + PILL_SIZE) - SCALE1(8);
	if (bottom <= list_top) return;
	int cx = screen->w - SCALE1(PADDING) - pane_w / 2 + bump_x;
	int cy = list_top + (bottom - list_top) / 2 + (int)bob + bump_y;
	int w = visual->draw_width;
	int h = visual->draw_height;
	if (cx - w / 2 < 0) cx = w / 2;
	if (cx + w / 2 > screen->w) cx = screen->w - w / 2;
	if (cy - h / 2 < list_top) cy = list_top + h / 2;
	if (cy + h / 2 > bottom) cy = bottom - h / 2;

	neo_cart_overlay_cart = visual;
	neo_cart_overlay_cx = cx;
	neo_cart_overlay_cy = cy;
	neo_cart_overlay_w = w;
	neo_cart_overlay_pitch = pitch;
	neo_cart_overlay_yaw = yaw;
	neo_cart_overlay_visible = 1;
}

///////////////////////////////////////
// Live spring transitions
//
// The incoming screen stays current while the pan runs. Input keeps updating
// the directory/list state; a dirty render rebuilds the incoming composition
// before that frame is drawn. Only the outgoing composition is frozen.

static Uint32 neo_transition_start = 0;
static int neo_transition_duration = 0;
static int neo_transition_dx = 0;
static int neo_transition_dy = 0;
static uint32_t neo_transition_bg = 0;
static int neo_transition_screen = SCREEN_OFF;
static Directory* neo_transition_top = NULL;
static int neo_transition_depth = 0;
static int neo_transition_settle = 0;
static int neo_transition_show_pill = 0;
static int neo_transition_pill_dirty = 0;
static int neo_transition_first_frame = 0;
static int neo_transition_compose_pending = 0;
static int neo_transition_bg_ready = 0;
static SDL_Texture* neo_transition_pill_tex = NULL;
static SDL_Texture* neo_transition_pill_text_tex = NULL;

// Pill layer helpers are defined below; the live transition draws that layer
// every frame so the bump and text fade keep animating on the incoming page.
static int neo_pill_to_y;
static int neo_pill_shake_axis = 1; // 0=horizontal, 1=vertical
static NEO_Shake neo_pill_shake;
static SDL_Surface* globalpill_text;
static void Neo_pill_render_pos(int* x, int* y);
static int Neo_pill_text_fading(void);
static float Neo_pill_text_mix(void);
static void Neo_draw_pill_text(int x, int y);

static void Neo_transition_destroy_pill_textures(void) {
	if (neo_transition_pill_tex) {
		PLAT_destroyTexture(neo_transition_pill_tex);
		neo_transition_pill_tex = NULL;
	}
	if (neo_transition_pill_text_tex) {
		PLAT_destroyTexture(neo_transition_pill_text_tex);
		neo_transition_pill_text_tex = NULL;
	}
}

static void Neo_transition_refresh_pill_textures(void) {
	Neo_transition_destroy_pill_textures();
	if (globalpill) neo_transition_pill_tex = PLAT_createTextureFromSurface(globalpill);
	if (globalpill_text) neo_transition_pill_text_tex = PLAT_createTextureFromSurface(globalpill_text);
}

static void Neo_transition_cleanup(void) {
	Neo_transition_destroy_pill_textures();
}

static void Neo_transition_direction(int direction, int* dx, int* dy) {
	*dx = 0;
	*dy = 0;
	if (direction == SLIDE_LEFT) *dx = 1;
	else if (direction == SLIDE_RIGHT) *dx = -1;
	else if (direction == SLIDE_UP) *dy = -1;
	else if (direction == SLIDE_DOWN) *dy = 1;
}

// Screens that can keep their incoming page live while the spring runs. Their
// content is drawn into the base screen, so a dirty frame can recompose it
// without disturbing the frozen outgoing page.
static int Neo_transition_live_screen(int screen_id) {
	return screen_id == SCREEN_GAMELIST || screen_id == SCREEN_QUICKMENU;
}

static void Neo_transition_start(Uint32 now, int direction, int duration, int screen_id) {
	neo_transition_active = 1;
	neo_transition_compose_pending = 1;
	neo_transition_first_frame = 1;
	neo_transition_bg_ready = 0;
	neo_transition_pill_dirty = 1;
	neo_transition_start = now;
	neo_transition_duration = duration;
	Neo_transition_direction(direction, &neo_transition_dx, &neo_transition_dy);
	neo_transition_bg = NEO_color(NEO_BG);
	neo_transition_screen = screen_id;
	neo_transition_top = top;
	neo_transition_depth = stack ? stack->count : 0;
}

static void Neo_transition_draw(Uint32 now, int screen_id) {
	if (!neo_transition_active) return;
	float t = neo_transition_duration > 0
		? (float)(now - neo_transition_start) / (float)neo_transition_duration
		: 1.0f;
	if (t < 0.0f) t = 0.0f;
	if (t > 1.0f) t = 1.0f;

	if (screen_id == SCREEN_GAMELIST && top && top->entries->count > 0 &&
			top->selected >= 0 && top->selected < top->entries->count) {
		Neo_cart_tick(top->entries->items[top->selected]);
	}

	// A dirty frame recomposes the incoming page from the freshly rendered
	// screen. Idle frames reuse that composition and only redraw the moving
	// strip, so a scroll always lands on the frame that produced it.
	if (neo_transition_compose_pending) {
		if (screen_id != SCREEN_GAMELIST || !neo_transition_show_pill) {
			GFX_clearLayers(LAYER_SCROLLTEXT);
		}
		GFX_clearLayers(LAYER_THUMBNAIL);
		GFX_clearLayers(LAYER_IDK2);
		GFX_prepareSpringTransitionLiveBase();
		neo_transition_compose_pending = 0;
	}

	if (screen_id == SCREEN_GAMELIST && neo_transition_show_pill && globalpill) {
		int draw_pill = neo_transition_pill_dirty || NEO_shake_active(&neo_pill_shake) || Neo_pill_text_fading();
		if (neo_transition_pill_dirty) {
			Neo_transition_refresh_pill_textures();
			neo_transition_pill_dirty = 0;
		}
		if (draw_pill) {
			SDL_LockMutex(animMutex);
			GFX_clearLayers(LAYER_SCROLLTEXT);
			int pill_x, pill_y;
			Neo_pill_render_pos(&pill_x, &pill_y);
			if (neo_transition_pill_tex) {
				PLAT_drawTextureOnLayer(neo_transition_pill_tex, pill_x, pill_y,
					globalpill->w, globalpill->h, 0.0, 255, LAYER_SCROLLTEXT);
			}
			else {
				GFX_drawOnLayer(globalpill, pill_x, pill_y, globalpill->w, globalpill->h, 1.0f, 0, LAYER_SCROLLTEXT);
			}
			if (neo_transition_pill_text_tex && globalpill_text) {
				Uint8 alpha = (Uint8)(255.0f * Neo_pill_text_mix());
				PLAT_drawTextureOnLayer(neo_transition_pill_text_tex, pill_x, pill_y,
					globalpill_text->w, globalpill_text->h, 0.0, alpha, LAYER_SCROLLTEXT);
			}
			else {
				Neo_draw_pill_text(pill_x, pill_y);
			}
			SDL_UnlockMutex(animMutex);
		}
	}

	GFX_springTransitionOffset(t, neo_transition_dx, neo_transition_dy,
		&neo_transition_page_x, &neo_transition_page_y);

	// The previous frame is exactly the outgoing page at t=0. Prepare the
	// incoming composition now (it is not visible yet), then start the spring
	// clock so the first visible frame begins from a clean t=0 instead of
	// inheriting the preparation time as a stutter.
	if (neo_transition_first_frame) {
		neo_transition_first_frame = 0;
		neo_transition_start = SDL_GetTicks();
		return;
	}

	GFX_drawSpringTransition(t, neo_transition_dx, neo_transition_dy,
		LAYER_THUMBNAIL, neo_transition_bg);
	if (t < 1.0f) return;

	GFX_endSpringTransition(LAYER_THUMBNAIL);
	neo_transition_active = 0;
	neo_transition_compose_pending = 0;
	neo_transition_first_frame = 0;
	neo_transition_bg_ready = 0;
	neo_transition_page_x = 0;
	neo_transition_page_y = 0;
	neo_transition_settle = 1;
	if (screen_id == SCREEN_GAMELIST && top && top->entries->count > 0 &&
			top->selected >= 0 && top->selected < top->entries->count) {
		neo_cart_float_epoch = SDL_GetTicks() - NEO_CART_FLOAT_CENTER_MS;
		Neo_cart_tick(top->entries->items[top->selected]);
	}
}

// Land the current pan immediately. Used when the user requests another screen
// before this one has finished; the new page becomes the outgoing frame.
static void Neo_transition_finish_instant(void) {
	if (!neo_transition_active) return;
	GFX_drawSpringTransition(1.0f, neo_transition_dx, neo_transition_dy,
		LAYER_THUMBNAIL, neo_transition_bg);
	GFX_endSpringTransition(LAYER_THUMBNAIL);
	neo_transition_active = 0;
	neo_transition_compose_pending = 0;
	neo_transition_first_frame = 0;
	neo_transition_bg_ready = 0;
	neo_transition_page_x = 0;
	neo_transition_page_y = 0;
}

static int Neo_transition_screen_changed(int screen_id) {
	if (!neo_transition_active) return 0;
	return screen_id != neo_transition_screen ||
		top != neo_transition_top ||
		(stack ? stack->count : 0) != neo_transition_depth;
}

///////////////////////////////////////
// Launch transition

static void Neo_launch_perform(void) {
	if (neo_transition_active) Neo_transition_finish_instant();

	int have_cart = neo_cart_overlay_visible && neo_cart_overlay_cart &&
		neo_cart_overlay_cart->texture && neo_cart_overlay_w > 0;
	if (have_cart) {
		GFX_clearLayers(LAYER_IDK2);
		Neo_cart3d_draw_gpu(&neo_cart_overlay_cart->cart, neo_cart_overlay_cart->texture,
			neo_cart_overlay_cx, neo_cart_overlay_cy, neo_cart_overlay_w,
			neo_cart_overlay_yaw, neo_cart_overlay_pitch, 0.0f, 1.0f, LAYER_IDK2);
	}
	else {
		GFX_clearLayers(LAYER_IDK2);
	}

	// Snapshot the current screen (including the GPU cart and pill layers) so
	// the toast and the later app reveal use the exact page the user was on.
	SDL_Surface* base = SDL_CreateRGBSurfaceWithFormat(0, screen->w, screen->h,
		32, SDL_PIXELFORMAT_ARGB8888);
	if (base && PLAT_captureScreenshot(base) != 0) {
		SDL_FreeSurface(base);
		base = NULL;
	}
	if (!base) {
		base = SDL_CreateRGBSurfaceWithFormat(0, screen->w, screen->h,
			32, SDL_PIXELFORMAT_ARGB8888);
		if (base) SDL_BlitSurface(screen, NULL, base, NULL);
	}
	neo_cart_overlay_visible = 0;
	GFX_clearLayers(LAYER_ALL);

	SDL_Surface* toast = NEO_toast_create("BOOTING...", screen->w);
	SDL_Rect target = toast ? NEO_toast_rect(screen, toast) : (SDL_Rect){0};
	if (base && toast) {
		int duration = CFG_getMenuTransitionDuration();
		if (duration < 1) duration = 1;
		Uint32 start = SDL_GetTicks();
		for (;;) {
			Uint32 frame_start = SDL_GetTicks();
			float progress = (float)(frame_start - start) / (float)duration;
			if (progress < 0.0f) progress = 0.0f;
			if (progress > 1.0f) progress = 1.0f;
			NEO_toast_draw(screen, base, toast, target, progress);
			GFX_flip(screen);
			if (progress >= 1.0f) break;
			Uint32 spent = SDL_GetTicks() - frame_start;
			if (spent < 16) SDL_Delay(16 - spent);
		}
	}
	else if (base) {
		SDL_BlitSurface(base, NULL, screen, NULL);
		GFX_flip(screen);
	}
	if (base) SDL_FreeSurface(base);
	if (toast) SDL_FreeSurface(toast);

	PLAT_saveFrameFile("/tmp/nextui_launch.raw", screen);
	unlink("/tmp/nextui_return.raw");
	putFile("/tmp/next", neo_launch_cmd);
	neo_launch_keep_frame = 1;
	neo_launch_pending = 0;
	quit = 1;
}

#define NEO_ROW_TEXT_CACHE_MAX 24

typedef struct {
	char name[256];
	int width;
	TTF_Font* font;
	uint32_t color;
	SDL_Surface* surf;
	unsigned int stamp;
} NeoRowText;

static NeoRowText neo_row_text[NEO_ROW_TEXT_CACHE_MAX];
static int neo_row_text_count = 0;
static unsigned int neo_row_text_stamp = 0;

static SDL_Surface* Neo_get_row_text(const char* name, int width) {
	uint32_t color = NEO_color(NEO_INK);
	unsigned int stamp = ++neo_row_text_stamp;
	for (int i = 0; i < neo_row_text_count; i++) {
		NeoRowText* e = &neo_row_text[i];
		if (e->font == font.neo && e->width == width && e->color == color &&
				!strcmp(e->name, name)) {
			e->stamp = stamp;
			return e->surf;
		}
	}

	char fitted[256];
	NEO_fit_text(font.neo, name, fitted, sizeof(fitted), width);
	SDL_LockMutex(fontMutex);
	SDL_Surface* surf = TTF_RenderUTF8_Blended(font.neo, fitted, NEO_sdl_color(NEO_INK));
	SDL_UnlockMutex(fontMutex);
	if (!surf) return NULL;

	NeoRowText* slot = NULL;
	if (neo_row_text_count < NEO_ROW_TEXT_CACHE_MAX) {
		slot = &neo_row_text[neo_row_text_count++];
	}
	else {
		slot = &neo_row_text[0];
		for (int i = 1; i < neo_row_text_count; i++) {
			if (neo_row_text[i].stamp < slot->stamp) slot = &neo_row_text[i];
		}
		if (slot->surf) SDL_FreeSurface(slot->surf);
	}
	snprintf(slot->name, sizeof(slot->name), "%s", name);
	slot->width = width;
	slot->font = font.neo;
	slot->color = color;
	slot->surf = surf;
	slot->stamp = stamp;
	return surf;
}

static void Neo_row_text_clear(void) {
	for (int i = 0; i < neo_row_text_count; i++) {
		if (neo_row_text[i].surf) SDL_FreeSurface(neo_row_text[i].surf);
		neo_row_text[i].surf = NULL;
	}
	neo_row_text_count = 0;
}

typedef struct { char name[64]; SDL_Surface* surf; } NeoIcon;
static NeoIcon neo_icons[8];
static int neo_icon_count = 0;

static SDL_Surface* Neo_get_icon(const char* name) {
	for (int i = 0; i < neo_icon_count; i++) {
		if (!strcmp(neo_icons[i].name, name)) return neo_icons[i].surf;
	}
	if (neo_icon_count >= 8) return NULL;
	char path[MAX_PATH];
	snprintf(path, sizeof(path), SDCARD_PATH "/.system/res/%s@%ix.png", name, FIXED_SCALE);
	SDL_Surface* bmp = IMG_Load(path);
	if (!bmp) return NULL;
	SDL_Surface* converted = SDL_ConvertSurfaceFormat(bmp, screen->format->format, 0);
	SDL_FreeSurface(bmp);
	if (!converted) return NULL;
	snprintf(neo_icons[neo_icon_count].name, sizeof(neo_icons[neo_icon_count].name), "%s", name);
	neo_icons[neo_icon_count].surf = converted;
	neo_icon_count++;
	return converted;
}

static NEO_Shake neo_qm_shake;
static int neo_qm_anim_row = -1;
static int neo_qm_anim_col = -1;
static int neo_qm_shake_axis = 0;


static int neo_pill_to_y = 0;
static int neo_pill_last_row = -1;
static int neo_pill_last_start = -1;
static int neo_pill_last_depth = -1;
static int neo_pill_last_w = 0;
static char neo_pill_last_name[256] = "";

static SDL_Surface* globalpill_text = NULL;
static Uint32 neo_pill_text_start = 0;
static int neo_pill_text_fade = 0;

static void Neo_pill_render_pos(int* x, int* y) {
	int offset = NEO_shake_offset(&neo_pill_shake);
	int shake_x = neo_pill_shake_axis == 0 ? offset : 0;
	int shake_y = neo_pill_shake_axis == 1 ? offset : 0;
	if (x) *x = SCALE1(PADDING) + shake_x;
	if (y) *y = neo_pill_to_y + shake_y;
}

static float Neo_pill_text_mix(void) {
	if (!neo_pill_text_fade) return 1.0f;
	float t = (float)(SDL_GetTicks() - neo_pill_text_start) / 70.0f;
	if (t < 0.0f) t = 0.0f;
	if (t > 1.0f) t = 1.0f;
	return NEO_ease_out_cubic(t);
}

static int Neo_pill_text_fading(void) {
	return neo_pill_text_fade && (SDL_GetTicks() - neo_pill_text_start) < 70;
}

static void Neo_draw_pill_text(int x, int y) {
	if (!globalpill_text) return;
	Uint8 alpha = (Uint8)(255.0f * Neo_pill_text_mix());
	SDL_SetSurfaceAlphaMod(globalpill_text, alpha);
	GFX_drawOnLayer(globalpill_text, x, y, globalpill_text->w, globalpill_text->h, 1.0f, 0, LAYER_SCROLLTEXT);
}

static void Neo_render_pill(const char* entry_name, int card_w, int card_h, bool fade_text) {
	int sh = NEO_shadow_offset();
	SDL_LockMutex(animMutex);
	if (globalpill) {
		SDL_FreeSurface(globalpill);
		globalpill = NULL;
	}
	globalpill = SDL_CreateRGBSurfaceWithFormat(0, card_w + sh, card_h + sh, 32, SDL_PIXELFORMAT_ARGB8888);
	if (globalpill) {
		SDL_FillRect(globalpill, NULL, SDL_MapRGBA(globalpill->format, 0, 0, 0, 0));
		NEO_card(globalpill, (SDL_Rect){0, 0, card_w, card_h}, NEO_color(NEO_ROLE_SELECT), NEO_border_width(), sh);
	}

	if (globalpill_text) {
		SDL_FreeSurface(globalpill_text);
		globalpill_text = NULL;
	}
	globalpill_text = SDL_CreateRGBSurfaceWithFormat(0, card_w, card_h, 32, SDL_PIXELFORMAT_ARGB8888);
	if (globalpill_text) {
		SDL_FillRect(globalpill_text, NULL, SDL_MapRGBA(globalpill_text->format, 0, 0, 0, 0));
		int text_w = card_w - SCALE1(8) * 2 - SCALE1(10);
		char fitted[256];
		NEO_fit_text(font.neoBold, entry_name, fitted, sizeof(fitted), text_w);
		int ty = (card_h - TTF_FontHeight(font.neoBold)) / 2;
		NEO_text(globalpill_text, font.neoBold, fitted, SCALE1(8), ty, text_w, NEO_color(NEO_ACCENT_INK), -1);
	}
	neo_pill_text_start = SDL_GetTicks();
	neo_pill_text_fade = fade_text ? 1 : 0;
	SDL_UnlockMutex(animMutex);
}

// Shared by the normal list render and the live-transition selection shortcut.
static void Neo_update_selection_pill(const char* name, int selected_row, int list_start,
		int depth, int card_w, int card_h) {
	bool same_depth = (neo_pill_last_depth == depth);
	bool selection_changed = (selected_row != neo_pill_last_row) ||
		(list_start != neo_pill_last_start) ||
		!same_depth;
	bool content_changed = (card_w != neo_pill_last_w) || strcmp(name, neo_pill_last_name);
	if (!(selection_changed || content_changed)) return;

	int target_y = NEO_LIST_TOP + selected_row * NEO_ROW_H;
	int dir = 0;
	if (selection_changed && same_depth && neo_pill_last_row >= 0) {
		if (selected_row > neo_pill_last_row) dir = 1;
		else if (selected_row < neo_pill_last_row) dir = -1;
		else if (list_start > neo_pill_last_start) dir = 1;
		else if (list_start < neo_pill_last_start) dir = -1;
	}
	neo_pill_to_y = target_y;
	NEO_shake_start(&neo_pill_shake, 0, 0);
	if (selection_changed && dir != 0) {
		neo_pill_shake_axis = neo_list_nav_axis;
		NEO_shake_start(&neo_pill_shake, dir, CFG_getMenuAnimations());
	}
	Neo_render_pill(name, card_w, card_h, selection_changed && same_depth);
	neo_pill_last_row = selected_row;
	neo_pill_last_start = list_start;
	neo_pill_last_depth = depth;
	neo_pill_last_w = card_w;
	snprintf(neo_pill_last_name, sizeof(neo_pill_last_name), "%s", name);
	neo_transition_pill_dirty = 1;
}

int folderbgchanged=0;
int thumbchanged=0;

// queue a new image load task :D
#define MAX_QUEUE_SIZE 1

int currentBGQueueSize = 0;
int currentThumbQueueSize = 0;
int currentAnimQueueSize = 0;

void enqueueBGTask(LoadBackgroundTask* task) {
	SDL_LockMutex(bgqueueMutex);
    TaskNode* node = (TaskNode*)malloc(sizeof(TaskNode));
    node->task = task;
    node->next = NULL;

    // If queue is full, drop the oldest task (head)
    if (currentBGQueueSize >= MAX_QUEUE_SIZE) {
        TaskNode* oldNode = taskBGQueueHead;
        if (oldNode) {
            taskBGQueueHead = oldNode->next;
            if (!taskBGQueueHead) {
                taskBGQueueTail = NULL;
            }
            if (oldNode->task) {
                free(oldNode->task);  // Only if task was malloc'd
            }
            free(oldNode);
            currentBGQueueSize--;
        }
    }

    // Enqueue the new task
    if (taskBGQueueTail) {
        taskBGQueueTail->next = node;
        taskBGQueueTail = node;
    } else {
        taskBGQueueHead = taskBGQueueTail = node;
    }

    currentBGQueueSize++;
    SDL_CondSignal(bgqueueCond);
    SDL_UnlockMutex(bgqueueMutex);
}
void enqueueThumbTask(LoadBackgroundTask* task) {
	SDL_LockMutex(thumbqueueMutex);
    TaskNode* node = (TaskNode*)malloc(sizeof(TaskNode));
    node->task = task;
    node->next = NULL;

    // If queue is full, drop the oldest task (head)
    if (currentThumbQueueSize >= MAX_QUEUE_SIZE) {
        TaskNode* oldNode = taskThumbQueueHead;
        if (oldNode) {
            taskThumbQueueHead = oldNode->next;
            if (!taskThumbQueueHead) {
                taskThumbQueueTail = NULL;
            }
            if (oldNode->task) {
                free(oldNode->task);  // Only if task was malloc'd
            }
            free(oldNode);
            currentThumbQueueSize--;
        }
    }

    // Enqueue the new task
    if (taskThumbQueueTail) {
        taskThumbQueueTail->next = node;
        taskThumbQueueTail = node;
    } else {
        taskThumbQueueHead = taskThumbQueueTail = node;
    }

    currentThumbQueueSize++;
    SDL_CondSignal(thumbqueueCond);
    SDL_UnlockMutex(thumbqueueMutex);
}

// Worker thread
int BGLoadWorker(void* unused) {
    while (!SDL_AtomicGet(&workerThreadsShutdown)) {
        SDL_LockMutex(bgqueueMutex);
        while (!taskBGQueueHead && !SDL_AtomicGet(&workerThreadsShutdown)) {
        	SDL_CondWait(bgqueueCond, bgqueueMutex);
        }
        if (SDL_AtomicGet(&workerThreadsShutdown)) {
            SDL_UnlockMutex(bgqueueMutex);
            break;
        }
        TaskNode* node = taskBGQueueHead;
        taskBGQueueHead = node->next;
        if (!taskBGQueueHead) taskBGQueueTail = NULL;
        SDL_UnlockMutex(bgqueueMutex);
		// give processor lil space in between queue items for other shit
		//SDL_Delay(100);
        LoadBackgroundTask* task = node->task;
        free(node);

        SDL_Surface* result = NULL;
        if (access(task->imagePath, F_OK) == 0) {
            SDL_Surface* image = IMG_Load(task->imagePath);
            if (image) {
                SDL_Surface* imageRGBA = SDL_ConvertSurfaceFormat(image, screen->format->format, 0);
                SDL_FreeSurface(image);
                result = imageRGBA;
            }
        }

        if (task->callback) {
			task->callback(result);
		}
        free(task);
		SDL_LockMutex(bgqueueMutex);
		if (!taskBGQueueHead) taskBGQueueTail = NULL;
		currentBGQueueSize--;  // <-- add this
		SDL_UnlockMutex(bgqueueMutex);
    }
    return 0;
}
int ThumbLoadWorker(void* unused) {
    while (!SDL_AtomicGet(&workerThreadsShutdown)) {
        SDL_LockMutex(thumbqueueMutex);
        while (!taskThumbQueueHead && !SDL_AtomicGet(&workerThreadsShutdown)) {
        	SDL_CondWait(thumbqueueCond, thumbqueueMutex);
        }
        if (SDL_AtomicGet(&workerThreadsShutdown)) {
            SDL_UnlockMutex(thumbqueueMutex);
            break;
        }
        TaskNode* node = taskThumbQueueHead;
        taskThumbQueueHead = node->next;
        if (!taskThumbQueueHead) taskThumbQueueTail = NULL;
        SDL_UnlockMutex(thumbqueueMutex);
		// give processor lil space in between queue items for other shit
		//SDL_Delay(100);
        LoadBackgroundTask* task = node->task;
        free(node);

        SDL_Surface* result = NULL;
        if (access(task->imagePath, F_OK) == 0) {
            SDL_Surface* image = IMG_Load(task->imagePath);
            if (image) {
                SDL_Surface* imageRGBA = SDL_ConvertSurfaceFormat(image, screen->format->format, 0);
                SDL_FreeSurface(image);
                result = imageRGBA;
            }
        }

        if (task->callback) {
			task->callback(result);
		}
        free(task);
		SDL_LockMutex(thumbqueueMutex);
		if (!taskThumbQueueHead) taskThumbQueueTail = NULL;
		currentThumbQueueSize--;  // <-- add this
		SDL_UnlockMutex(thumbqueueMutex);
    }
    return 0;
}

void startLoadFolderBackground(const char* imagePath, BackgroundLoadedCallback callback, void* userData) {
    LoadBackgroundTask* task = malloc(sizeof(LoadBackgroundTask));
    if (!task) return;

 	snprintf(task->imagePath, sizeof(task->imagePath), "%s", imagePath);
    task->callback = callback;
    task->userData = userData;
    enqueueBGTask(task);
}

void onBackgroundLoaded(SDL_Surface* surface) {
	SDL_LockMutex(bgMutex);
	folderbgchanged = 1;
	if (folderbgbmp) SDL_FreeSurface(folderbgbmp);
    if (!surface) {
		folderbgbmp = NULL;
		SDL_UnlockMutex(bgMutex);
		return;
	}
    folderbgbmp = surface;
	NEO_tint_background(folderbgbmp, NEO_color(NEO_BG), 165);
	setNeedDraw(1);
	SDL_UnlockMutex(bgMutex);
}

// Draw the current folder background into the background layer. `force`
// redraws even when the async loader has not reported a change.
static void Neo_refresh_background_layer(int force) {
	SDL_LockMutex(bgMutex);
	if (force || folderbgchanged) {
		if (folderbgbmp) {
			GFX_drawOnLayer(folderbgbmp, 0, 0, screen->w, screen->h, 1.0f, 0, LAYER_BACKGROUND);
		}
		else {
			GFX_clearLayers(LAYER_BACKGROUND);
		}
		folderbgchanged = 0;
	}
	SDL_UnlockMutex(bgMutex);
}

void startLoadThumb(const char* thumbpath, BackgroundLoadedCallback callback, void* userData) {
    LoadBackgroundTask* task = malloc(sizeof(LoadBackgroundTask));
    if (!task) return;

    snprintf(task->imagePath, sizeof(task->imagePath), "%s", thumbpath);
    task->callback = callback;
    task->userData = userData;
    enqueueThumbTask(task);
}
void onThumbLoaded(SDL_Surface* surface) {
	SDL_LockMutex(thumbMutex);
	thumbchanged = 1;
	if (thumbbmp) SDL_FreeSurface(thumbbmp);
    if (!surface) {
		thumbbmp = NULL;
		SDL_UnlockMutex(thumbMutex);
		return;
	}


    thumbbmp = surface;
	int img_w = thumbbmp->w;
	int img_h = thumbbmp->h;
	double aspect_ratio = (double)img_h / img_w;
	int max_w = (int)(screen->w * CFG_getGameArtWidth());
	int max_h = (int)(screen->h * 0.6);
	int new_w = max_w;
	int new_h = (int)(new_w * aspect_ratio);

	if (new_h > max_h) {
		new_h = max_h;
		new_w = (int)(new_h / aspect_ratio);
	}

	GFX_ApplyRoundedCorners_8888(
		thumbbmp,
		&(SDL_Rect){0, 0, thumbbmp->w, thumbbmp->h},
		SCALE1((float)CFG_getThumbnailRadius() * ((float)img_w / (float)new_w))
	);
	setNeedDraw(1);
	dirty = 1;
	SDL_UnlockMutex(thumbMutex);
}

SDL_Rect pillRect;
int pilltargetY =0;
void animcallback(finishedTask *task) {
	SDL_LockMutex(animMutex);
	pillRect = task->dst;
	if(pillRect.w > 0 && pillRect.h > 0) {
		pilltargetY = +screen->w; // move offscreen
		if(task->done) {
			pilltargetY = task->targetY;
		}
		setNeedDraw(1);
	}
	SDL_UnlockMutex(animMutex);
	setAnimationDraw(1);
}
bool frameReady = true;
bool pillanimdone = false;

int animWorker(void* unused) {
	  while (!SDL_AtomicGet(&workerThreadsShutdown)) {
 		SDL_LockMutex(animqueueMutex);
    while (!animTaskQueueHead && !SDL_AtomicGet(&workerThreadsShutdown)) {
        SDL_CondWait(animqueueCond, animqueueMutex);
    }
    if (SDL_AtomicGet(&workerThreadsShutdown)) {
        SDL_UnlockMutex(animqueueMutex);
        break;
    }
    AnimTaskNode* node = animTaskQueueHead;
    animTaskQueueHead = node->next;
    if (!animTaskQueueHead) animTtaskQueueTail = NULL;
		SDL_UnlockMutex(animqueueMutex);

    AnimTask* task = node->task;
		finishedTask* finaltask = (finishedTask*)malloc(sizeof(finishedTask));
		int total_frames = task->frames;
		for (int frame = 0; frame <= total_frames; frame++) {
			// Check for shutdown at start of each frame
			if (SDL_AtomicGet(&workerThreadsShutdown)) break;

			float t = (float)frame / total_frames;
			if (t > 1.0f) t = 1.0f;
			t = NEO_ease_out_back(t);

			int current_x = task->startX + (int)((task->targetX - task->startX) * t);
			int current_y = task->startY + (int)(( task->targetY -  task->startY) * t);

			SDL_Rect moveDst = { current_x, current_y, task->move_w, task->move_h };
			finaltask->dst = moveDst;
			finaltask->entry_name = task->entry_name;
			finaltask->move_w = task->move_w;
			finaltask->move_h = task->move_h;
			finaltask->targetY = task->targetY;
			finaltask->targetTextY = task->targetTextY;
			finaltask->move_y = SCALE1(PADDING + task->targetY) + (task->targetTextY - task->targetY);
			finaltask->done = 0;
			if(frame >= total_frames) finaltask->done=1;
			task->callback(finaltask);
			SDL_LockMutex(frameMutex);
			while (!frameReady && !SDL_AtomicGet(&workerThreadsShutdown)) {
				SDL_CondWait(flipCond, frameMutex);
			}
			frameReady = false;
			SDL_UnlockMutex(frameMutex);

		}
		SDL_LockMutex(animqueueMutex);
		if (!animTaskQueueHead) animTtaskQueueTail = NULL;
		currentAnimQueueSize--;  // <-- add this
		SDL_UnlockMutex(animqueueMutex);

		SDL_LockMutex(animMutex);
		pillanimdone = true;
		free(finaltask);
		SDL_UnlockMutex(animMutex);
	}
}

void enqueueanmimtask(AnimTask* task) {
    AnimTaskNode* node = (AnimTaskNode*)malloc(sizeof(AnimTaskNode));
    node->task = task;
    node->next = NULL;

    SDL_LockMutex(animqueueMutex);
	pillanimdone = false;
    // If queue is full, drop the oldest task (head)
    if (currentAnimQueueSize >= 1) {
        AnimTaskNode* oldNode = animTaskQueueHead;
        if (oldNode) {
            animTaskQueueHead = oldNode->next;
            if (!animTaskQueueHead) {
                animTtaskQueueTail = NULL;
            }
            if (oldNode->task) {
                free(oldNode->task);  // Only if task was malloc'd
            }
            free(oldNode);
            currentAnimQueueSize--;
        }
    }

    // Enqueue the new task
    if (animTtaskQueueTail) {
        animTtaskQueueTail->next = node;
        animTtaskQueueTail = node;
    } else {
        animTaskQueueHead = animTtaskQueueTail = node;
    }

    currentAnimQueueSize++;
    SDL_CondSignal(animqueueCond);
    SDL_UnlockMutex(animqueueMutex);
}

void animPill(AnimTask *task) {
	task->callback = animcallback;
	enqueueanmimtask(task);
}

void initImageLoaderPool() {
	// Initialize shutdown flag to 0
	SDL_AtomicSet(&workerThreadsShutdown, 0);
	SDL_AtomicSet(&animationDrawAtomic, 1);
	SDL_AtomicSet(&needDrawAtomic, 0);

    thumbqueueMutex = SDL_CreateMutex();
    bgqueueMutex = SDL_CreateMutex();
    bgqueueCond = SDL_CreateCond();
    thumbqueueCond = SDL_CreateCond();
	bgMutex = SDL_CreateMutex();
	thumbMutex = SDL_CreateMutex();
	animMutex = SDL_CreateMutex();
	animqueueMutex = SDL_CreateMutex();
	animqueueCond = SDL_CreateCond();
	frameMutex = SDL_CreateMutex();
	fontMutex = SDL_CreateMutex();
	flipCond = SDL_CreateCond();

    bgLoadThread = SDL_CreateThread(BGLoadWorker, "BGLoadWorker", NULL);
    thumbLoadThread = SDL_CreateThread(ThumbLoadWorker, "ThumbLoadWorker", NULL);
	animWorkerThread = SDL_CreateThread(animWorker, "animWorker", NULL);
	Neo_cart_loader_init();
}

void cleanupImageLoaderPool() {
	// Signal all worker threads to exit (atomic set for thread safety)
	SDL_AtomicSet(&workerThreadsShutdown, 1);

	// Wake up all waiting threads
	if (bgqueueCond) SDL_CondSignal(bgqueueCond);
	if (thumbqueueCond) SDL_CondSignal(thumbqueueCond);
	if (animqueueCond) SDL_CondSignal(animqueueCond);
	if (flipCond) SDL_CondSignal(flipCond);  // Wake up animWorker if stuck waiting for frame flip
	if (cartCond) SDL_CondSignal(cartCond);

	// Wait for all worker threads to finish
	if (bgLoadThread) {
		SDL_WaitThread(bgLoadThread, NULL);
		bgLoadThread = NULL;
	}
	if (thumbLoadThread) {
		SDL_WaitThread(thumbLoadThread, NULL);
		thumbLoadThread = NULL;
	}
	if (animWorkerThread) {
		SDL_WaitThread(animWorkerThread, NULL);
		animWorkerThread = NULL;
	}
	Neo_cart_loader_quit();

	// Small delay to ensure llvmpipe/OpenGL threads have completed any pending operations
	SDL_Delay(10);

	// Acquire and release each mutex before destroying to ensure no thread is in a critical section
	// This creates a memory barrier and ensures proper synchronization
	if (bgqueueMutex) { SDL_LockMutex(bgqueueMutex); SDL_UnlockMutex(bgqueueMutex); }
	if (thumbqueueMutex) { SDL_LockMutex(thumbqueueMutex); SDL_UnlockMutex(thumbqueueMutex); }
	if (animqueueMutex) { SDL_LockMutex(animqueueMutex); SDL_UnlockMutex(animqueueMutex); }
	if (bgMutex) { SDL_LockMutex(bgMutex); SDL_UnlockMutex(bgMutex); }
	if (thumbMutex) { SDL_LockMutex(thumbMutex); SDL_UnlockMutex(thumbMutex); }
	if (animMutex) { SDL_LockMutex(animMutex); SDL_UnlockMutex(animMutex); }
	if (frameMutex) { SDL_LockMutex(frameMutex); SDL_UnlockMutex(frameMutex); }
	if (fontMutex) { SDL_LockMutex(fontMutex); SDL_UnlockMutex(fontMutex); }

	// Destroy mutexes and condition variables
	if (bgqueueMutex) SDL_DestroyMutex(bgqueueMutex);
	if (thumbqueueMutex) SDL_DestroyMutex(thumbqueueMutex);
	if (animqueueMutex) SDL_DestroyMutex(animqueueMutex);
	if (bgMutex) SDL_DestroyMutex(bgMutex);
	if (thumbMutex) SDL_DestroyMutex(thumbMutex);
	if (animMutex) SDL_DestroyMutex(animMutex);
	if (frameMutex) SDL_DestroyMutex(frameMutex);
	if (fontMutex) SDL_DestroyMutex(fontMutex);

	if (bgqueueCond) SDL_DestroyCond(bgqueueCond);
	if (thumbqueueCond) SDL_DestroyCond(thumbqueueCond);
	if (animqueueCond) SDL_DestroyCond(animqueueCond);
	if (flipCond) SDL_DestroyCond(flipCond);

	// Set pointers to NULL after destruction
	bgqueueMutex = NULL;
	thumbqueueMutex = NULL;
	animqueueMutex = NULL;
	bgMutex = NULL;
	thumbMutex = NULL;
	animMutex = NULL;
	frameMutex = NULL;
	fontMutex = NULL;
	bgqueueCond = NULL;
	thumbqueueCond = NULL;
	animqueueCond = NULL;
	flipCond = NULL;
}
///////////////////////////////////////

int main (int argc, char *argv[]) {
	// LOG_info("time from launch to:\n");
	// unsigned long main_begin = SDL_GetTicks();
	// unsigned long first_draw = 0;

	// Play the boot chirp once per boot, not every time NextUI relaunches
	// after an app exits. /tmp is cleared on reboot.
	int play_boot_chirp = !exists(BOOT_CHIRP_MARKER_PATH);
	if (play_boot_chirp) touch(BOOT_CHIRP_MARKER_PATH);

	if (autoResume()) return 0; // nothing to do

	simple_mode = exists(SIMPLE_MODE_PATH);

	LOG_info("NextUI\n");
	InitSettings();

	GFX_UI_NEO = 1;
	screen = GFX_init(MODE_MAIN);
	GFX_setClearColor(0xff000000U | (NEO_color(NEO_BG) >> 8));
	neo_bg = NEO_make_background(screen->w, screen->h);
// LOG_info("- graphics init: %lu\n", SDL_GetTicks() - main_begin);

	PAD_init();
	// LOG_info("- input init: %lu\n", SDL_GetTicks() - main_begin);
	VIB_init();
	PWR_init();
	FeedbackAudioEngine_init();
	if (!HAS_POWER_BUTTON && !simple_mode) PWR_disableSleep();
	// LOG_info("- power init: %lu\n", SDL_GetTicks() - main_begin);

	// start my threaded image loader :D
	initImageLoaderPool();
	Menu_init();
	int qm_row = 0;
	int qm_col = 0;
	int qm_slot = 0;
	int qm_shift = 0;
	int qm_slots = QUICK_SWITCHER_COUNT > quick->count ? quick->count : QUICK_SWITCHER_COUNT;
	// LOG_info("- menu init: %lu\n", SDL_GetTicks() - main_begin);

	int lastScreen = SCREEN_OFF;
	int currentScreen = CFG_getDefaultView();

	if(exists(GAME_SWITCHER_PERSIST_PATH)) {
		// consider this "consumed", dont bring up the switcher next time we regularly exit a game
		unlink(GAME_SWITCHER_PERSIST_PATH);
		currentScreen = SCREEN_GAMESWITCHER;
	}

	// add a nice fade into the game switcher
	if(currentScreen == SCREEN_GAMESWITCHER)
		lastScreen = SCREEN_GAME;

	char view_mode = 0;
	int view_row = 0, view_col = 0, view_slot = 0, view_shift = 0;
	int view_selected = 0;
	char view_path[256] = "";
	int view_quick_depth = 0, view_quick_selected = 0;
	int view_quick_start = 0, view_quick_end = 0;
	char view_quick_origin[PATH_MAX] = "";
	char view_quick_underlay[PATH_MAX] = "";
	if (consumeReturnView(&view_mode, &view_row, &view_col, &view_slot,
			&view_shift, &view_selected, view_path, sizeof(view_path),
			&view_quick_depth, &view_quick_selected, &view_quick_start,
			&view_quick_end, view_quick_origin, sizeof(view_quick_origin),
			view_quick_underlay, sizeof(view_quick_underlay))) {
		int valid_path = view_path[0] && (exactMatch(view_path, SDCARD_PATH) ||
			exactMatch(view_path, FAUX_RECENT_PATH) || prefixMatch(COLLECTIONS_PATH, view_path) ||
			exists(view_path));
		if (valid_path) {
			openDirectory(view_path, 0);
			if (top && top->entries->count > 0) {
				if (view_selected < 0) view_selected = 0;
				if (view_selected >= top->entries->count)
					view_selected = top->entries->count - 1;
				top->selected = view_selected;
				Neo_adjust_list_window(top, top->entries->count, top->selected);
				readyResume(top->entries->items[top->selected]);
			}
		}
		if (view_mode == 'Q') {
			currentScreen = SCREEN_QUICKMENU;
			qm_row = view_row;
			qm_col = view_col;
			qm_slot = view_slot;
			qm_shift = view_shift;
			if (qm_row < 0 || qm_row > 1) qm_row = 0;
			int qm_total = qm_row == 0 ? quick->count : quickActions->count;
			if (qm_col < 0 || qm_col >= qm_total) qm_col = 0;
			if (qm_slot < 0) qm_slot = 0;
			if (qm_shift < 0) qm_shift = 0;
			neo_qm_anim_row = qm_row;
			neo_qm_anim_col = qm_col;
			NEO_shake_start(&neo_qm_shake, 0, 0);
		}
		else {
			currentScreen = SCREEN_GAMELIST;
			if (view_mode == 'D' && view_quick_origin[0]) {
				qm_row = view_row;
				qm_col = view_col;
				qm_slot = view_slot;
				qm_shift = view_shift;
				if (qm_row < 0 || qm_row > 1) qm_row = 0;
				int qm_total = qm_row == 0 ? quick->count : quickActions->count;
				if (qm_col < 0 || qm_col >= qm_total) qm_col = 0;
				if (qm_slot < 0) qm_slot = 0;
				if (qm_shift < 0) qm_shift = 0;
				neo_qm_anim_row = qm_row;
				neo_qm_anim_col = qm_col;
				quick_origin_active = 1;
				quick_origin_depth = view_quick_depth > 0
					? view_quick_depth : stack->count;
				snprintf(quick_origin_path, sizeof(quick_origin_path),
					"%s", view_quick_origin);
				snprintf(quick_underlay_path, sizeof(quick_underlay_path),
					"%s", view_quick_underlay);
				quick_underlay_selected = view_quick_selected;
				quick_underlay_start = view_quick_start;
				quick_underlay_end = view_quick_end;
			}
		}
	}

	// make sure we have no running games logged as active anymore (we might be launching back into the UI here)
	system("gametimectl.elf stop_all");

	GFX_setVsync(VSYNC_STRICT);
	PWR_setCPUSpeed(CPU_SPEED_AUTO);

	PAD_reset();
	GFX_clearLayers(LAYER_ALL);
	GFX_clear(screen);
	PLAT_setOverlayCallback(Neo_cart_overlay_draw);

	int show_setting = 0; // 1=brightness,2=volume
	int was_online = PWR_isOnline();
    int had_bt = PLAT_btIsConnected();
	int had_sink = GetAudioSink();

	int selected_row = top->selected - top->start;
	bool list_show_entry_names = true;

	char folderBgPath[1024];
	folderBgPath[0] = '\0';
	folderbgbmp = NULL;

	SDL_Surface * blackBG = SDL_CreateRGBSurfaceWithFormat(0,screen->w,screen->h,screen->format->BitsPerPixel,screen->format->format);
	SDL_FillRect(blackBG,NULL,SDL_MapRGBA(screen->format,0,0,0,255));

	SDL_LockMutex(animMutex);
	globalpill = SDL_CreateRGBSurfaceWithFormat(SDL_SWSURFACE, screen->w, SCALE1(PILL_SIZE), FIXED_DEPTH, screen->format->format);
	SDL_UnlockMutex(animMutex);

	// A raw frame left by a launched app/emulator lets the first home frame
	// pan in from what the user was just looking at instead of flashing black.
	neo_startup_return_surface = PLAT_loadFrameFile("/tmp/nextui_return.raw", screen->w, screen->h);
	neo_startup_launch_surface = PLAT_loadFrameFile("/tmp/nextui_launch.raw", screen->w, screen->h);
	unlink("/tmp/nextui_return.raw");
	unlink("/tmp/nextui_launch.raw");
	SDL_Surface* startup_frame = NULL;
	if (neo_startup_return_surface) {
		startup_frame = neo_startup_return_surface;
		neo_startup_return_surface = NULL;
	}
	else if (neo_startup_launch_surface) {
		startup_frame = neo_startup_launch_surface;
		neo_startup_launch_surface = NULL;
	}
	if (neo_startup_launch_surface) {
		SDL_FreeSurface(neo_startup_launch_surface);
		neo_startup_launch_surface = NULL;
	}
	if (startup_frame && CFG_getMenuTransitions() != TRANSITION_OFF &&
			Neo_transition_live_screen(currentScreen)) {
		neo_startup_return_surface = startup_frame;
		neo_startup_return_pending = 1;
		animationdirection = SLIDE_RIGHT;
	}
	else if (startup_frame) {
		SDL_FreeSurface(startup_frame);
	}
	neo_launch_ui_ready = 1;
	if (play_boot_chirp) {
		FeedbackAudioEngine_play(FEEDBACK_SOUND_BOOT_CHIRP, FEEDBACK_CHIRP_VARIATION);
		play_boot_chirp = 0;
	}

	//LOG_info("Start time time %ims\n",SDL_GetTicks());
	while (!quit) {
		GFX_startFrame();
		unsigned long now = SDL_GetTicks();

		neo_ui_screen = currentScreen;
		neo_ui_qm_row = qm_row;
		neo_ui_qm_col = qm_col;
		neo_ui_qm_slot = qm_slot;
		neo_ui_qm_shift = qm_shift;

		if (thumbchanged || folderbgchanged) dirty = 1;
		// Keep redrawing until the shake renders its final zero-offset frame;
		// the render clears the shake when it reaches the end.
		if (currentScreen == SCREEN_QUICKMENU && NEO_shake_active(&neo_qm_shake)) dirty = 1;

		PAD_poll();
		if (PAD_shouldQuit()) {
			quit = 1;
			break;
		}
		if (currentScreen != SCREEN_GAMELIST) Neo_cart_overlay_hide();

		int selected = top->selected;
		int total = top->entries->count;

		PWR_update(&dirty, &show_setting, NULL, NULL);

		// user-assignable buttons, handled before the per-screen input so they work
		// from the game list, the game switcher and the quick menu alike.
		// skipped while the brightness/volume overlay owns input, same as L1/R1 below.
		if (!show_setting) {
			if (PAD_justPressed(BTN_FN1)) runFnAction(0);
			else if (PAD_justPressed(BTN_FN2)) runFnAction(1);
			else if (PAD_justPressed(BTN_FN3)) runFnAction(2);
		}

		int is_online = PWR_isOnline();
		if (was_online!=is_online)
			dirty = 1;
		was_online = is_online;

        int has_bt = PLAT_btIsConnected();
        if (had_bt != has_bt)
            dirty = 1;
        had_bt = has_bt;

		int has_sink = GetAudioSink();
		if (had_sink != has_sink)
			dirty = 1;
		had_sink = has_sink;

		int gsanimdir = ANIM_NONE;

		if (currentScreen == SCREEN_QUICKMENU) {
			int qm_total = qm_row == 0 ? quick->count : quickActions->count;

			if (PAD_justPressed(BTN_B) || PAD_tappedMenu(now)) {
				currentScreen = SCREEN_GAMELIST;
				animationdirection = SLIDE_DOWN;
				folderbgchanged = 1; // The background painting code is a clusterfuck, just force a repaint here
				dirty = 1;
			}
			else if (PAD_justReleased(BTN_A)) {
				Entry *selected = qm_row == 0 ? quick->items[qm_col] : quickActions->items[qm_col];
				int quick_dir = selected->type == ENTRY_DIR;
				if(selected->type != ENTRY_DIP) {
					// Quick actions (Settings/Pak Store) launch immediately, so
					// leave the list underneath Quick Menu untouched for the
					// return trip. Directory tiles switch into the game list.
					if (selected->type != ENTRY_PAK) {
						if (quick_dir && top) {
							quick_underlay_path[0] = '\0';
							snprintf(quick_underlay_path, sizeof(quick_underlay_path), "%s", top->path);
							quick_underlay_selected = top->selected;
							quick_underlay_start = top->start;
							quick_underlay_end = top->end;
						}
						currentScreen = SCREEN_GAMELIST;
						total = top->entries->count;
						// prevent restoring list state, game list screen currently isnt our nav origin
						top->selected = 0;
						top->start = 0;
						top->end = top->start + MAIN_ROW_COUNT;
						restore_depth = -1;
						restore_relative = -1;
						restore_start = 0;
						restore_end = 0;
						restore_selected = 0;
						if (selected->type == ENTRY_DIR)
							animationdirection = SLIDE_DOWN;
					}
				}
				Entry_open(selected);
				if (quick_dir) {
					quick_origin_active = 1;
					quick_origin_depth = stack->count;
					snprintf(quick_origin_path, sizeof(quick_origin_path), "%s", top->path);
				}
				total = top->entries->count;
				selected = top->selected;
				if (total > 0) readyResume(top->entries->items[top->selected]);
				dirty = 1;
			}
			else if (PAD_justPressed(BTN_RIGHT)) {
				if(qm_row == 0 && qm_total > qm_slots) {
					int previous = qm_col;
					if (NEO_list_move_selection(&qm_col, qm_total, 1, 1)) {
						if (previous == qm_total - 1) {
							qm_shift = 0;
							qm_slot = 0;
						}
						else {
							qm_slot++;
							if(qm_slot >= qm_slots) {
								qm_slot = qm_slots - 1;
								qm_shift++;
							}
						}
					}
				}
				else {
					NEO_list_move_selection(&qm_col, qm_total, 1, 1);
				}
				dirty = 1;
			}
			else if (PAD_justPressed(BTN_LEFT)) {
				if(qm_row == 0  && qm_total > qm_slots) {
					int previous = qm_col;
					if (NEO_list_move_selection(&qm_col, qm_total, -1, 1)) {
						if (previous == 0) {
							qm_shift = qm_total - qm_slots;
							qm_slot = qm_slots - 1;
						}
						else {
							qm_slot--;
							if(qm_slot < 0) {
								qm_slot = 0;
								qm_shift--;
							}
						}
					}
				}
				else {
					NEO_list_move_selection(&qm_col, qm_total, -1, 1);
				}
				dirty = 1;
			}
			else if(PAD_justPressed(BTN_DOWN)) {
				if(qm_row == 0) {
					if (NEO_list_move_selection(&qm_row, 2, 1, 0)) {
						qm_col = 0;
						dirty = 1;
					}
				}
			}
			else if(PAD_justPressed(BTN_UP)) {
				if(qm_row == 1) {
					if (NEO_list_move_selection(&qm_row, 2, -1, 0)) {
						qm_col = qm_slot + qm_shift;
						dirty = 1;
					}
				}
			}
		}
		else if(currentScreen == SCREEN_GAMESWITCHER) {
			if (PAD_justPressed(BTN_B) || PAD_tappedSelect(now)) {
				currentScreen = SCREEN_GAMELIST;
				switcher_selected = 0;
				dirty = 1;
				folderbgchanged = 1; // The background painting code is a clusterfuck, just force a repaint here
			}
			else if (recents->count > 0 && PAD_justReleased(BTN_A)) {
				// this will drop us back into game switcher after leaving the game
				putFile(GAME_SWITCHER_PERSIST_PATH, "unused");
				startgame = 1;
				Entry *selectedEntry = entryFromRecent(recents->items[switcher_selected]);
				should_resume = can_resume;
				Entry_open(selectedEntry);
				dirty = 1;
				Entry_free(selectedEntry);
			}
			else if (recents->count > 0 && PAD_justReleased(BTN_Y)) {
				// remove
				Recent* recentEntry = recents->items[switcher_selected--];
				Array_remove(recents, recentEntry);
				Recent_free(recentEntry);
				saveRecents();
				if(switcher_selected < 0)
					switcher_selected = recents->count - 1; // wrap
				dirty = 1;
			}
			else if (PAD_justPressed(BTN_RIGHT)) {
				if (recents->count > 0)
					NEO_list_move_selection(&switcher_selected, recents->count, 1, 1);
				dirty = 1;
				gsanimdir = SLIDE_LEFT;
			}
			else if (PAD_justPressed(BTN_LEFT)) {
				if (recents->count > 0)
					NEO_list_move_selection(&switcher_selected, recents->count, -1, 1);
				dirty = 1;
				gsanimdir = SLIDE_RIGHT;
			}
		}
		else {
			if (PAD_tappedMenu(now)) {
				currentScreen = SCREEN_QUICKMENU;
				animationdirection = SLIDE_UP;
				qm_col = 0;
				qm_row = 0;
				qm_shift = 0;
				qm_slot = 0;
				neo_qm_anim_row = qm_row;
				neo_qm_anim_col = qm_col;
				NEO_shake_start(&neo_qm_shake, 0, 0);
				quick_origin_active = 0;
				quick_origin_depth = 0;
				quick_origin_path[0] = '\0';
				quick_underlay_path[0] = '\0';
				dirty = 1;
				folderbgchanged = 1; // The background painting code is a clusterfuck, just force a repaint here
				if (!HAS_POWER_BUTTON && !simple_mode) PWR_enableSleep();
			}
			else if (PAD_tappedSelect(now)) {
				currentScreen = SCREEN_GAMESWITCHER;
				switcher_selected = 0;
				dirty = 1;
			}
			else if (total>0) {
				if (PAD_justRepeated(BTN_UP)) {
					// First press wraps; repeats stop at the top.
					if (NEO_list_move_selection(&selected, total, -1, PAD_justPressed(BTN_UP)))
						neo_list_nav_axis = 1;
				}
				else if (PAD_justRepeated(BTN_DOWN)) {
					// First press wraps; repeats stop at the bottom.
					if (NEO_list_move_selection(&selected, total, 1, PAD_justPressed(BTN_DOWN)))
						neo_list_nav_axis = 1;
				}
				if (PAD_justRepeated(BTN_LEFT)) {
					if (NEO_list_move_selection(&selected, total, -MAIN_ROW_COUNT, 0))
						neo_list_nav_axis = 0;
				}
				else if (PAD_justRepeated(BTN_RIGHT)) {
					if (NEO_list_move_selection(&selected, total, MAIN_ROW_COUNT, 0))
						neo_list_nav_axis = 0;
				}
			}

			if (PAD_justRepeated(BTN_L1) && !PAD_isPressed(BTN_R1) && !PWR_ignoreSettingInput(BTN_L1, show_setting)) { // previous alpha
				Entry* entry = top->entries->items[selected];
				int i = entry->alpha-1;
				if (i>=0) {
					int target = top->alphas->items[i];
					if (NEO_list_move_selection(&selected, total, target - selected, 0))
						neo_list_nav_axis = 0;
				}
			}
			else if (PAD_justRepeated(BTN_R1) && !PAD_isPressed(BTN_L1) && !PWR_ignoreSettingInput(BTN_R1, show_setting)) { // next alpha
				Entry* entry = top->entries->items[selected];
				int i = entry->alpha+1;
				if (i<top->alphas->count) {
					int target = top->alphas->items[i];
					if (NEO_list_move_selection(&selected, total, target - selected, 0))
						neo_list_nav_axis = 0;
				}
			}

			int prev_start = top->start;
			int prev_end = top->end;
			Neo_adjust_list_window(top, total, selected);
			if (selected!=top->selected || top->start!=prev_start || top->end!=prev_end) {
				top->selected = selected;
				// Moving inside the visible window during a live transition
				// only changes the pill/cart overlays. The base list already
				// contains every row label, so skip the expensive full repaint.
				if (neo_transition_active && currentScreen == SCREEN_GAMELIST &&
						top->start == prev_start && top->end == prev_end) {
					Entry* live_entry = top->entries->items[top->selected];
					char* live_name = live_entry->name;
					char* live_unique = live_entry->unique;
					trimSortingMeta(&live_name);
					if (live_unique) trimSortingMeta(&live_unique);
					const char* name = live_unique ? live_unique : live_name;
					int card_w = screen->w - SCALE1(PADDING) * 2;
					Neo_update_selection_pill(name, top->selected - top->start,
						top->start, stack->count, card_w, NEO_ROW_H);
					Neo_cart_tick(live_entry);
				}
				else {
					dirty = 1;
				}
			}

			Entry* entry = top->entries->items[top->selected];

			if (dirty && total>0)
				readyResume(entry);

			if (total>0 && can_resume && PAD_justReleased(BTN_RESUME)) {
				should_resume = 1;
				Entry_open(entry);

				dirty = 1;
			}
			else if (total>0 && PAD_justPressed(BTN_A)) {
				Entry_open(entry);
				if(entry->type == ENTRY_DIR) {
					animationdirection = SLIDE_LEFT;
					total = top->entries->count;
				}
				dirty = 1;

				if (total>0) readyResume(top->entries->items[top->selected]);
			}
			else if (PAD_justPressed(BTN_B) &&
					quick_origin_active && stack->count <= quick_origin_depth &&
					exactMatch(top->path, quick_origin_path)) {
				restoreQuickUnderlay();
				currentScreen = SCREEN_QUICKMENU;
				animationdirection = SLIDE_UP;
				folderbgchanged = 1;
				total = top->entries->count;
				selected = top->selected;
				neo_qm_anim_row = qm_row;
				neo_qm_anim_col = qm_col;
				NEO_shake_start(&neo_qm_shake, 0, 0);
				if (!HAS_POWER_BUTTON && !simple_mode) PWR_enableSleep();
				dirty = 1;
				if (total>0) readyResume(top->entries->items[top->selected]);
			}
			else if (PAD_justPressed(BTN_B) && stack->count>1) {
				closeDirectory();
				animationdirection = SLIDE_RIGHT;
				total = top->entries->count;
				dirty = 1;

				if (total>0) readyResume(top->entries->items[top->selected]);
			}
		}

		if (neo_launch_pending) {
			if (CFG_getMenuTransitions() != TRANSITION_OFF) {
				Neo_launch_perform();
			}
			else {
				unlink("/tmp/nextui_return.raw");
				unlink("/tmp/nextui_launch.raw");
				putFile("/tmp/next", neo_launch_cmd);
				neo_launch_pending = 0;
				startgame = 1;
				quit = 1;
			}
			break;
		}

		if(dirty) {
			if (currentScreen != SCREEN_GAMELIST) Neo_cart_overlay_hide();
			SDL_Surface *tmpOldScreen = NULL;
			SDL_Surface * switcherSur = NULL;
			// Spring transitions compose the outgoing frame on the GPU; the
			// game-switcher path still needs its CPU surface for its own fade.
			bool spring_transition = (animationdirection != ANIM_NONE && CFG_getMenuTransitions());
			bool live_transition = spring_transition && Neo_transition_live_screen(currentScreen);

			// If the live pan is still running but the incoming screen has
			// changed again (a new directory, Back, quick menu, or a game
			// launch), land it first and use that page as the next outgoing
			// frame.
			if (neo_transition_active &&
					(Neo_transition_screen_changed(currentScreen) || startgame ||
					 (spring_transition && !live_transition))) {
				Neo_transition_finish_instant();
			}
			if (spring_transition) {
				if (neo_transition_active) Neo_transition_finish_instant();
				if (neo_startup_return_pending && neo_startup_return_surface) {
					PLAT_beginSpringTransitionFromSurface(neo_startup_return_surface);
					SDL_FreeSurface(neo_startup_return_surface);
					neo_startup_return_surface = NULL;
					neo_startup_return_pending = 0;
				}
				else {
					GFX_beginSpringTransition();
				}
			}
			else if (animationdirection == ANIM_NONE && lastScreen==SCREEN_GAMELIST && currentScreen == SCREEN_GAMESWITCHER) {
				tmpOldScreen = GFX_captureRendererToSurface();
				if (tmpOldScreen) SDL_SetSurfaceBlendMode(tmpOldScreen,SDL_BLENDMODE_BLEND);
			}

			bool transition_incoming = live_transition ||
				(neo_transition_active && Neo_transition_live_screen(currentScreen));

			// clear only background layer on start
			if(lastScreen==SCREEN_GAME || lastScreen==SCREEN_OFF) {
				GFX_clearLayers(LAYER_ALL);
			}
			else {
				GFX_clearLayers(LAYER_TRANSITION);
				if(lastScreen!=SCREEN_GAMELIST)
					GFX_clearLayers(LAYER_THUMBNAIL);
				GFX_clearLayers(LAYER_SCROLLTEXT);
				GFX_clearLayers(LAYER_IDK2);
			}
			GFX_clear(screen);
			SDL_LockMutex(bgMutex);
			int neo_has_bg = folderbgbmp != NULL;
			SDL_UnlockMutex(bgMutex);
			if (!neo_has_bg || currentScreen == SCREEN_GAMESWITCHER || currentScreen == SCREEN_QUICKMENU) NEO_fill(screen, (SDL_Rect){0, 0, screen->w, screen->h}, NEO_color(NEO_BG));
			NEO_blit_background(screen, neo_bg);

			if(CFG_getGameSwitcherCurtain() > 0 && currentScreen == SCREEN_GAMESWITCHER) {
				GFX_blitTopCurtain(screen);
				GFX_blitBottomCurtain(screen);
			}

			int ow = Neo_blitHardwareGroup(screen, show_setting);
			if (currentScreen == SCREEN_QUICKMENU) {
				SDL_LockMutex(bgMutex);
				if (folderbgbmp) SDL_BlitSurface(folderbgbmp, NULL, screen, NULL);
				SDL_UnlockMutex(bgMutex);
				NEO_blit_background(screen, neo_bg);
				Neo_header(screen, "SYSTEM", "QUICK MENU", screen->w - SCALE1(PADDING) - ow - SCALE1(12));
				if(lastScreen != SCREEN_QUICKMENU) {
					GFX_clearLayers(LAYER_BACKGROUND);
					GFX_clearLayers(LAYER_THUMBNAIL);
				}

				Entry *current = qm_row == 0 ? quick->items[qm_col] : quickActions->items[qm_col];
				char newBgPath[MAX_PATH];
				char fallbackBgPath[MAX_PATH];

				sprintf(newBgPath, SDCARD_PATH "/.media/quick_%s%s.png", current->name, 
					!strcmp(current->name,"Wifi") && !CFG_getWifi() || 							// wifi or wifi_off, based on state
					!strcmp(current->name,"Bluetooth") && !CFG_getBluetooth() ? "_off" : "");	// bluetooth or bluetooth_off, based on state
				sprintf(fallbackBgPath, SDCARD_PATH "/.media/quick.png");

				// background
				if(!exists(newBgPath))
					strncpy(newBgPath, fallbackBgPath, sizeof(newBgPath) - 1);

				if(strcmp(newBgPath, folderBgPath) != 0) {
					strncpy(folderBgPath, newBgPath, sizeof(folderBgPath) - 1);
					startLoadFolderBackground(newBgPath, onBackgroundLoaded, NULL);
				}

				// buttons (duped and trimmed from below)
				if (show_setting && !GetHDMI()) Neo_blitHardwareHints(screen, show_setting);
				else Neo_blitButtonGroup((char*[]){ BTN_SLEEP==BTN_POWER?"POWER":"MENU","SLEEP",  NULL }, 0, screen, 0);

				Neo_blitButtonGroup((char*[]){ "B","BACK", "A","OPEN", NULL }, 1, screen, 1);

				if(CFG_getShowQuickswitcherUI()) {
					int pad = SCALE1(PADDING);
					int border = NEO_border_width();
					int shadow = NEO_shadow_offset();
					int top_size = SCALE1(78);
					int top_gap = SCALE1(12);
					int top_available = screen->w - pad * 2;
					if (qm_slots > 0) {
						int fit = (top_available - (qm_slots - 1) * top_gap) / qm_slots;
						if (fit < top_size) top_size = fit;
					}
					int top_total = qm_slots * top_size + (qm_slots - 1) * top_gap;
					int top_x = (screen->w - top_total) / 2 - qm_shift * (top_size + top_gap);
					int top_y = SCALE1(PILL_SIZE + PADDING + BUTTON_MARGIN + 14);

					if (qm_row != neo_qm_anim_row || qm_col != neo_qm_anim_col) {
						int prev_row = neo_qm_anim_row;
						int prev_col = neo_qm_anim_col;
						neo_qm_anim_row = qm_row;
						neo_qm_anim_col = qm_col;
						int dir = 0;
						if (prev_row >= 0 && prev_col >= 0) {
							if (qm_row != prev_row) {
								dir = (qm_row > prev_row) ? 1 : -1;
								neo_qm_shake_axis = 1;
							}
							else if (qm_col != prev_col) {
								dir = (qm_col > prev_col) ? 1 : -1;
								neo_qm_shake_axis = 0;
							}
						}
						NEO_shake_start(&neo_qm_shake, dir, CFG_getMenuAnimations());
					}
					int qm_shake_offset = NEO_shake_offset(&neo_qm_shake);
					int qm_shake_x = neo_qm_shake_axis == 0 ? qm_shake_offset : 0;
					int qm_shake_y = neo_qm_shake_axis == 1 ? qm_shake_offset : 0;

					for (int c = 0; c < quick->count; c++) {
						Entry *item = quick->items[c];
						int selected = (qm_row == 0 && qm_col == c);
						int x = top_x + c * (top_size + top_gap) + (selected ? qm_shake_x : 0);
						int y = top_y + (selected ? qm_shake_y : 0);
						uint32_t accent = Neo_accent_for(item->name, c);
						uint32_t fill = selected ? accent : NEO_color(NEO_PAPER);
						uint32_t fg = selected ? NEO_color(NEO_ACCENT_INK) : NEO_color(NEO_INK);
						NEO_card(screen, (SDL_Rect){x, y, top_size, top_size}, fill, border, shadow);
						if (!selected) {
							int inset = border + SCALE1(3);
							NEO_round_fill(screen, (SDL_Rect){x + inset, y + inset, top_size - inset * 2, SCALE1(2)}, SCALE1(1), accent);
						}
						SDL_Surface* bmp = Neo_get_icon(item->name);
						if (bmp) {
							int icon_y = y + (top_size - SCALE1(FONT_TINY + BUTTON_MARGIN) - bmp->h) / 2;
							GFX_blitSurfaceColor(bmp, NULL, screen, &(SDL_Rect){x + (top_size - bmp->w) / 2, icon_y}, fg);
						}
						int label_y = y + top_size - TTF_FontHeight(font.neoSmall) - SCALE1(7);
						NEO_text(screen, font.neoSmall, item->name, x, label_y, top_size, fg, 0);
					}

					int action_size = SCALE1(32);
					int action_gap = SCALE1(10);
					int action_total = quickActions->count * action_size + (quickActions->count - 1) * action_gap;
					if (action_total > screen->w - pad * 2 - SCALE1(20)) {
						action_size = (screen->w - pad * 2 - SCALE1(20) - (quickActions->count - 1) * action_gap) / quickActions->count;
						action_total = quickActions->count * action_size + (quickActions->count - 1) * action_gap;
					}
					int action_x = (screen->w - action_total) / 2;
					int action_y = top_y + top_size + SCALE1(30);
					NEO_text(screen, font.label, "ACTIONS", action_x, action_y - TTF_FontHeight(font.label) - SCALE1(4), action_total, NEO_color(NEO_INK), -1);

					for (int c = 0; c < quickActions->count; c++) {
						Entry *item = quickActions->items[c];
						int selected = (qm_row == 1 && qm_col == c);
						int x = action_x + c * (action_size + action_gap) + (selected ? qm_shake_x : 0);
						int y = action_y + (selected ? qm_shake_y : 0);
						uint32_t accent = Neo_accent_for(item->name, c);
						uint32_t fill = selected ? accent : NEO_color(NEO_PAPER);
						uint32_t fg = selected ? NEO_color(NEO_ACCENT_INK) : NEO_color(NEO_INK);
						NEO_card(screen, (SDL_Rect){x, y, action_size, action_size}, fill, border, shadow);

						int asset = ASSET_SETTINGS;
						if (!strcmp(item->name, "Wifi")) asset = CFG_getWifi() ? ASSET_WIFI : ASSET_WIFI_OFF;
						else if (!strcmp(item->name, "Bluetooth")) asset = CFG_getBluetooth() ? ASSET_BLUETOOTH : ASSET_BLUETOOTH_OFF;
						else if (!strcmp(item->name, "Sleep")) asset = ASSET_SUSPEND;
						else if (!strcmp(item->name, "Reboot")) asset = ASSET_RESTART;
						else if (!strcmp(item->name, "Poweroff")) asset = ASSET_POWEROFF;
						else if (!strcmp(item->name, "Settings")) asset = ASSET_SETTINGS;
						else if (!strcmp(item->name, "Pak Store")) asset = ASSET_STORE;
						SDL_Rect ar;
						GFX_assetRect(asset, &ar);
						GFX_blitAssetColor(asset, NULL, screen, &(SDL_Rect){x + (action_size - ar.w) / 2, y + (action_size - ar.h) / 2 - SCALE1(5)}, fg);
						NEO_text(screen, font.label, Neo_short_action(item->name), x, y + action_size - TTF_FontHeight(font.label) - SCALE1(4), action_size, fg, 0);
					}
				}
				lastScreen = SCREEN_QUICKMENU;
			}
			else if(startgame) {
				//pilltargetY = +screen->w;
				//animationdirection = ANIM_NONE;
				GFX_clearLayers(LAYER_ALL);
				GFX_clear(screen);
				GFX_flipHidden();
				GFX_animateSurfaceOpacity(tmpOldScreen,0,0,screen->w,screen->h,255,0,CFG_getMenuTransitions() ? 150:20,LAYER_BACKGROUND);
			}
			else if(currentScreen == SCREEN_GAMESWITCHER) {
				GFX_clearLayers(LAYER_ALL);
				ox = 0;
				oy = 0;
				int sw_pad = SCALE1(PADDING);
				int sw_top = NEO_LIST_TOP + SCALE1(6);
				int sw_bottom = screen->h - SCALE1(PADDING + PILL_SIZE) - SCALE1(30);
				int sw_side = SCALE1(30);
				int sw_art_x = sw_pad + sw_side + SCALE1(16);
				int sw_art_w = screen->w - (sw_pad + sw_side + SCALE1(16)) * 2;
				int sw_art_y = sw_top;
				int sw_art_h = sw_bottom - sw_top;

				if(recents->count > 0) {
					Entry *selectedEntry = entryFromRecent(recents->items[switcher_selected]);
					readyResume(selectedEntry);
					char kicker[64];
					snprintf(kicker, sizeof(kicker), "RECENT %d/%d", switcher_selected + 1, recents->count);
					Neo_header(screen, kicker, selectedEntry->name, screen->w - SCALE1(PADDING) - ow - SCALE1(12));

					if(recents->count > 1) {
						SDL_Rect lb = {sw_pad, screen->h / 2 - sw_side / 2, sw_side, sw_side};
						SDL_Rect rb = {screen->w - sw_pad - sw_side, lb.y, sw_side, sw_side};
						NEO_badge(screen, font.neoBold, lb, "<", NEO_color(NEO_LILAC), NEO_color(NEO_ACCENT_INK), NEO_border_width(), NEO_shadow_offset());
						NEO_badge(screen, font.neoBold, rb, ">", NEO_color(NEO_LILAC), NEO_color(NEO_ACCENT_INK), NEO_border_width(), NEO_shadow_offset());
					}

					Neo_blitButtonGroup((char*[]){ "B","BACK", NULL }, 0, screen, 0);
					if(can_resume) Neo_blitButtonGroup((char*[]){ "Y", "REMOVE", "A","RESUME", NULL }, 1, screen, 1);
					else Neo_blitButtonGroup((char*[]){ "A","OPEN", NULL }, 1, screen, 1);

					int drew_preview = 0;
					if(has_preview) {
						SDL_Surface* bmp = IMG_Load(preview_path);
						if(bmp) {
							SDL_Surface* raw_preview = SDL_ConvertSurfaceFormat(bmp, screen->format->format, 0);
							if(raw_preview) { SDL_FreeSurface(bmp); bmp = raw_preview; }
						}
						if(bmp) {
							int max_w = sw_art_w - SCALE1(14);
							int max_h = sw_art_h - SCALE1(14);
							float ar = (float)bmp->w / (float)bmp->h;
							int aw = max_w;
							int ah = (int)(aw / ar);
							if(ah > max_h) { ah = max_h; aw = (int)(ah * ar); }
							int ax = sw_art_x + (sw_art_w - aw) / 2;
							int ay = sw_art_y + (sw_art_h - ah) / 2;
							Neo_art_frame(screen, (SDL_Rect){ax, ay, aw, ah});

							if(lastScreen == SCREEN_GAMESWITCHER && gsanimdir != ANIM_NONE) {
								GFX_flipHidden();
								GFX_clearLayers(LAYER_THUMBNAIL);
								if(gsanimdir == SLIDE_LEFT)
									GFX_animateSurface(bmp, ax + screen->w, ay, ax, ay, aw, ah, CFG_getMenuTransitions() ? 90 : 20, 0, 255, LAYER_THUMBNAIL);
								else
									GFX_animateSurface(bmp, ax - screen->w, ay, ax, ay, aw, ah, CFG_getMenuTransitions() ? 90 : 20, 0, 255, LAYER_THUMBNAIL);
							}
							else if(lastScreen != SCREEN_GAMESWITCHER) {
								GFX_flipHidden();
								GFX_animateSurfaceOpacity(bmp, ax, ay, aw, ah, 0, 255, CFG_getMenuTransitions() ? 120 : 20, LAYER_THUMBNAIL);
							}
							GFX_clearLayers(LAYER_THUMBNAIL);
							GFX_drawOnLayer(bmp, ax, ay, aw, ah, 1.0f, 0, LAYER_THUMBNAIL);
							drew_preview = 1;
							SDL_FreeSurface(bmp);
						}
					}
					if(!drew_preview) {
						Neo_poster(screen, (SDL_Rect){sw_art_x, sw_art_y, sw_art_w, sw_art_h}, "RECENT", selectedEntry->name, "NO PREVIEW", NEO_LILAC, switcher_selected);
					}
					Entry_free(selectedEntry);
				}
				else {
					Neo_header(screen, "RECENT", "NO RECENTS", screen->w - SCALE1(PADDING) - ow - SCALE1(12));
					Neo_poster(screen, (SDL_Rect){sw_art_x, sw_art_y, sw_art_w, sw_art_h}, "LIBRARY", "NO RECENTS", "PRESS B", NEO_BLUE, 0);
					Neo_blitButtonGroup((char*[]){ "B","BACK", NULL }, 1, screen, 1);
				}

				if (recents->count > 0) {
					int dot = SCALE1(6);
					int gap = SCALE1(5);
					int total = recents->count * dot + (recents->count - 1) * gap;
					int dx = (screen->w - total) / 2;
					int dy = sw_bottom + SCALE1(4);
					for (int i = 0; i < recents->count; i++) {
						int active = (i == switcher_selected);
						SDL_Rect dr = {dx + i * (dot + gap), dy - (active ? SCALE1(2) : 0), dot, dot};
						NEO_round_card(screen, dr, active ? NEO_color(NEO_YELLOW) : NEO_color(NEO_PAPER), MAX(2, SCALE1(1)), active ? SCALE1(2) : 0, dot / 2);
					}
				}

				GFX_flipHidden();

				if(switcherSur) SDL_FreeSurface(switcherSur);
				switcherSur = GFX_captureRendererToSurface();
				lastScreen = SCREEN_GAMESWITCHER;
			}
			else { // if currentscreen == SCREEN_GAMELIST
				Neo_header(screen, stack->count > 1 ? "COLLECTION" : "POCKET LIBRARY", stack->count > 1 ? top->name : "SYSTEMS", screen->w - SCALE1(PADDING) - ow - SCALE1(12));
				// background and game art file path stuff
				Entry* entry = top->entries->items[top->selected];
				assert(entry);
				char path_copy[1024];
				strncpy(path_copy, entry->path, sizeof(path_copy) - 1);
				path_copy[sizeof(path_copy) - 1] = '\0';
				char* rompath = dirname(path_copy);

				static int lastType = -1;

				// this is only a choice on the root folder
				list_show_entry_names = stack->count > 1 || CFG_getShowFolderNamesAtRoot();

				// load folder background
				char defaultBgPath[512];
				snprintf(defaultBgPath, sizeof(defaultBgPath), SDCARD_PATH "/bg.png");

				if(((entry->type == ENTRY_DIR || entry->type == ENTRY_ROM) && CFG_getRomsUseFolderBackground())) {
					char *newBg = entry->type == ENTRY_DIR ? entry->path:rompath;
					if((strcmp(newBg, folderBgPath) != 0 || lastType != entry->type) && sizeof(folderBgPath) != 1) {
						lastType = entry->type;
						char tmppath[512];
						strncpy(folderBgPath, newBg, sizeof(folderBgPath) - 1);
						if (entry->type == ENTRY_DIR)
							snprintf(tmppath, sizeof(tmppath), "%s/.media/bg.png", folderBgPath);
						else if (entry->type == ENTRY_ROM)
							snprintf(tmppath, sizeof(tmppath), "%s/.media/bglist.png", folderBgPath);
						if(!exists(tmppath)) {
							// Safeguard: If no background is available, still render the text to leave the user a way out
							list_show_entry_names = true;
							snprintf(tmppath, sizeof(tmppath), defaultBgPath, folderBgPath);
						}
						startLoadFolderBackground(tmppath, onBackgroundLoaded, NULL);
					}
				}
				else if(strcmp(defaultBgPath, folderBgPath) != 0 && exists(defaultBgPath)) {
					strncpy(folderBgPath, defaultBgPath, sizeof(folderBgPath) - 1);
					startLoadFolderBackground(defaultBgPath, onBackgroundLoaded, NULL);
				}
				else {
					// Safeguard: If no background is available, still render the text to leave the user a way out
					list_show_entry_names = true;
				}
				// Full-width list; the 3D cart is drawn on the top layer.
				int neo_pad = SCALE1(PADDING);
				int neo_list_w = screen->w - neo_pad * 2;

				// buttons
				if (show_setting && !GetHDMI()) Neo_blitHardwareHints(screen, show_setting);
				else if (can_resume) Neo_blitButtonGroup((char*[]){ "X","RESUME",  NULL }, 0, screen, 0);
				else Neo_blitButtonGroup((char*[]){
					BTN_SLEEP==BTN_POWER?"POWER":"MENU",
					BTN_SLEEP==BTN_POWER||simple_mode?"SLEEP":"INFO",
					NULL }, 0, screen, 0);

				if (total==0) {
					if (stack->count>1) {
						Neo_blitButtonGroup((char*[]){ "B","BACK",  NULL }, 0, screen, 1);
					}
				}
				else {
					if (stack->count>1) {
						Neo_blitButtonGroup((char*[]){ "B","BACK", "A","OPEN", NULL }, 1, screen, 1);
					}
					else {
						Neo_blitButtonGroup((char*[]){ "A","OPEN", NULL }, 0, screen, 1);
					}
				}

				// list
				if (total > 0) {
					Neo_adjust_list_window(top, total, top->selected);
					selected_row = top->selected - top->start;
					for (int i = top->start, j = 0; i < top->end; i++, j++) {
						Entry* row_entry = top->entries->items[i];
						char* entry_name = row_entry->name;
						char* entry_unique = row_entry->unique;
						bool row_is_selected = (j == selected_row);

						trimSortingMeta(&entry_name);
						if (entry_unique) trimSortingMeta(&entry_unique);
						char* name = entry_unique ? entry_unique : entry_name;

						// Draw every row's text into the base screen. The
						// selected row keeps its regular label underneath the
						// opaque pill card, which lets a live transition move
						// the selection without re-rendering the whole screen.
						if (list_show_entry_names) {
							int row_y = NEO_LIST_TOP + j * NEO_ROW_H;
							int text_x = SCALE1(PADDING + 8);
							int text_w = neo_list_w - SCALE1(8);
							SDL_Surface* text = Neo_get_row_text(name, text_w);
							if (text) {
								int offset = (NEO_ROW_H - text->h + 1) >> 1;
								SDL_Rect dst = {text_x, row_y + offset};
								SDL_BlitSurface(text, NULL, screen, &dst);
							}
						}
						if (row_is_selected) {
							Neo_update_selection_pill(name, selected_row, top->start,
								stack->count, neo_list_w, NEO_ROW_H);
						}
					}
					// Live transitions drive the cart from Neo_transition_draw so
					// it stays on the overlay and moves with the incoming page.
					if (!transition_incoming) {
						if (animationdirection == ANIM_NONE || !CFG_getMenuTransitions()) {
							Neo_cart_tick(entry);
						}
						else {
							Neo_cart_overlay_hide();
						}
					}
					if(lastScreen==SCREEN_GAMESWITCHER) {
						if(switcherSur) {
							// update cpu surface here first
							GFX_clearLayers(LAYER_ALL);
							folderbgchanged=1;

							GFX_flipHidden();
							GFX_animateSurface(switcherSur,0,0,0,0-screen->h,screen->w,screen->h,CFG_getMenuTransitions() ? 100:20,255,255,LAYER_BACKGROUND);
							animationdirection = ANIM_NONE;
						}
					}
					if(lastScreen==SCREEN_OFF && !transition_incoming) {
						GFX_animateSurfaceOpacity(blackBG,0,0,screen->w,screen->h,255,0,CFG_getMenuTransitions() ? 200:20,LAYER_THUMBNAIL);
					}

				}
				else {
					Neo_cart_overlay_hide();
					// TODO: for some reason screen's dimensions end up being 0x0 in GFX_blitMessage...
					Neo_message(screen, "Empty folder", (SDL_Rect){0,0,screen->w,screen->h});
				}

				lastScreen = SCREEN_GAMELIST;
			}

			if (transition_incoming) {
				if (live_transition) {
					int duration = CFG_getMenuTransitionDuration();
					Neo_transition_start((Uint32)now, animationdirection, duration, currentScreen);
					animationdirection = ANIM_NONE;
				}
				// The background layer persists between transition frames. Draw
				// it only when the incoming folder changes, not on every scroll.
				Neo_refresh_background_layer(!neo_transition_bg_ready);
				neo_transition_bg_ready = 1;
				neo_transition_show_pill = (currentScreen == SCREEN_GAMELIST && total > 0 &&
					globalpill && list_show_entry_names);
				// The screen changed, so rebuild the incoming composition on
				// this frame before the strip is drawn.
				neo_transition_compose_pending = 1;
			}
			else if (animationdirection != ANIM_NONE) {
				// Menu transitions are disabled for this move; land on the
				// destination without animating.
				animationdirection = ANIM_NONE;
			}

			if(lastScreen == SCREEN_QUICKMENU) {
				Neo_refresh_background_layer(0);
			}
			else if(lastScreen == SCREEN_GAMELIST) {
				Neo_refresh_background_layer(0);
				SDL_LockMutex(thumbMutex);
				if(thumbbmp && thumbchanged) {
					int new_w = neo_thumb_w;
					int new_h = neo_thumb_h;
					int target_x = neo_thumb_x;
					int center_y = neo_thumb_y;
					if (new_w <= 0 || new_h <= 0) {
						double aspect_ratio = (double)thumbbmp->h / thumbbmp->w;
						double art_frac = CFG_getGameArtWidth();
						if (art_frac > 0.38) art_frac = 0.38;
						int max_w = (int)(screen->w * art_frac);
						int max_h = (int)(screen->h * 0.60);
						new_w = max_w;
						new_h = (int)(new_w * aspect_ratio);
						if (new_h > max_h) { new_h = max_h; new_w = (int)(new_h / aspect_ratio); }
						target_x = screen->w - (new_w + SCALE1(BUTTON_MARGIN * 3));
						center_y = (int)(screen->h * 0.50) - new_h / 2;
					}
					GFX_clearLayers(LAYER_THUMBNAIL);
					GFX_drawOnLayer(thumbbmp,target_x,center_y,new_w,new_h,1.0f,0,LAYER_THUMBNAIL);
				} else if(thumbchanged) {
					GFX_clearLayers(LAYER_THUMBNAIL);
				}
				SDL_UnlockMutex(thumbMutex);

				if (!neo_transition_active) {
					GFX_clearLayers(LAYER_TRANSITION);
					GFX_clearLayers(LAYER_SCROLLTEXT);
					SDL_LockMutex(animMutex);
					if (list_show_entry_names && globalpill) {
						int pill_x, pill_y;
						Neo_pill_render_pos(&pill_x, &pill_y);
						GFX_drawOnLayer(globalpill, pill_x, pill_y, globalpill->w, globalpill->h, 1.0f, 0, LAYER_SCROLLTEXT);
						Neo_draw_pill_text(pill_x, pill_y);
					}
					SDL_UnlockMutex(animMutex);
				}
			}
			if (neo_transition_active) {
				Neo_transition_draw((Uint32)now, currentScreen);
			}
			else if(!startgame) { // dont flip if game gonna start
				GFX_flip(screen);
			}

			static int neo_list_warmup = 0;
			if (currentScreen == SCREEN_GAMELIST && neo_list_warmup < 4) {
				neo_list_warmup++;
				dirty = 1;
			}
			else dirty = 0;
		} else if (neo_transition_active) {
			Neo_transition_draw((Uint32)now, currentScreen);
		} else if(NEO_shake_active(&neo_pill_shake) || Neo_pill_text_fading() || folderbgchanged || thumbchanged) {
			// Selection card and background updates.
			Neo_refresh_background_layer(0);
			SDL_LockMutex(thumbMutex);
			if(thumbbmp && thumbchanged) {
				int img_w = thumbbmp->w;
				int img_h = thumbbmp->h;
				double aspect_ratio = (double)img_h / img_w;

				int new_w = neo_thumb_w;
				int new_h = neo_thumb_h;
				int target_x = neo_thumb_x;
				int center_y = neo_thumb_y;
				if (new_w <= 0 || new_h <= 0) {
					double ar = (double)thumbbmp->h / thumbbmp->w;
					double art_frac = CFG_getGameArtWidth();
					if (art_frac > 0.38) art_frac = 0.38;
					int max_w = (int)(screen->w * art_frac);
					int max_h = (int)(screen->h * 0.60);
					new_w = max_w;
					new_h = (int)(new_w * ar);
					if (new_h > max_h) { new_h = max_h; new_w = (int)(new_h / ar); }
					target_x = screen->w - (new_w + SCALE1(BUTTON_MARGIN * 3));
					center_y = (int)(screen->h * 0.50) - new_h / 2;
				}
				GFX_clearLayers(LAYER_THUMBNAIL);
				GFX_drawOnLayer(thumbbmp,target_x,center_y,new_w,new_h,1.0f,0,LAYER_THUMBNAIL);
				thumbchanged = 0;
			} else if(thumbchanged) {
				GFX_clearLayers(LAYER_THUMBNAIL);
				thumbchanged = 0;
			}
			SDL_UnlockMutex(thumbMutex);
			if (currentScreen != SCREEN_GAMESWITCHER && currentScreen != SCREEN_QUICKMENU) {
				GFX_clearLayers(LAYER_TRANSITION);
				GFX_clearLayers(LAYER_SCROLLTEXT);
				SDL_LockMutex(animMutex);
				if (list_show_entry_names && globalpill) {
					int pill_x, pill_y;
					Neo_pill_render_pos(&pill_x, &pill_y);
					GFX_drawOnLayer(globalpill, pill_x, pill_y, globalpill->w, globalpill->h, 1.0f, 0, LAYER_SCROLLTEXT);
					Neo_draw_pill_text(pill_x, pill_y);
				}
				SDL_UnlockMutex(animMutex);
				if (currentScreen == SCREEN_GAMELIST && top && top->entries->count > 0 &&
						Neo_cart_available(top->entries->items[top->selected])) {
					Neo_cart_tick(top->entries->items[top->selected]);
				}
				PLAT_GPU_Flip();
			}
			else {
				GFX_sync();
			}
			dirty = 0;
		}
		else if (currentScreen == SCREEN_GAMELIST && top && top->entries->count > 0 &&
				Neo_cart_available(top->entries->items[top->selected])) {
			Neo_cart_tick(top->entries->items[top->selected]);
			PLAT_GPU_Flip();
		}
		else {
			// want to draw only if needed
			SDL_LockMutex(bgqueueMutex);
			SDL_LockMutex(thumbqueueMutex);
			SDL_LockMutex(animqueueMutex);
			if(getNeedDraw()) {
				PLAT_GPU_Flip();
				setNeedDraw(0);
			} else {
				GFX_sync();
			}
			SDL_UnlockMutex(animqueueMutex);
			SDL_UnlockMutex(thumbqueueMutex);
			SDL_UnlockMutex(bgqueueMutex);
		}

		if (neo_transition_settle) {
			neo_transition_settle = 0;
			dirty = 1;
		}

		SDL_LockMutex(frameMutex);
		frameReady = true;
		SDL_CondSignal(flipCond);
		SDL_UnlockMutex(frameMutex);

		// animation does not carry over between loops, this should only ever be set by
		// input handling and directly consumed by the following render pass
		assert(animationdirection == ANIM_NONE);

		// handle HDMI change
		static int had_hdmi = -1;
		int has_hdmi = GetHDMI();
		if (had_hdmi==-1) had_hdmi = has_hdmi;
		if (has_hdmi!=had_hdmi) {
			had_hdmi = has_hdmi;

			Entry* entry = top->entries->items[top->selected];
			LOG_info("restarting after HDMI change... (%s)\n", entry->path);
			saveLast(entry->path); // NOTE: doesn't work in Recents (by design)
			sleep(1); // cable-seating debounce; the output switch itself happens at next app start
			quit = 1;
		}
	}

	Menu_quit();
	PWR_quit();
	PAD_quit();

	// Cleanup worker threads and their synchronization primitives
	cleanupImageLoaderPool();

	if (neo_bg) SDL_FreeSurface(neo_bg);
	neo_bg = NULL;
	if (neo_startup_return_surface) {
		SDL_FreeSurface(neo_startup_return_surface);
		neo_startup_return_surface = NULL;
	}
	if (neo_startup_launch_surface) {
		SDL_FreeSurface(neo_startup_launch_surface);
		neo_startup_launch_surface = NULL;
	}
	Neo_cart_cache_clear();
	Neo_transition_cleanup();
	Neo_row_text_clear();
	PLAT_setOverlayCallback(NULL);
	FeedbackAudioEngine_quit();

	if (neo_launch_keep_frame)
		GFX_quitPreserve(); // keep the launch popup visible while the app starts
	else
		GFX_quit(); // Cleanup video subsystem first to stop GPU threads

	// Now safe to free surfaces after GPU threads are stopped
	if(blackBG)	SDL_FreeSurface(blackBG);
	if (folderbgbmp) SDL_FreeSurface(folderbgbmp);
	if (thumbbmp) SDL_FreeSurface(thumbbmp);

	QuitSettings();
}
