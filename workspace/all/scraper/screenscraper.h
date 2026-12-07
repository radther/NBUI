#ifndef __SCREENSCRAPER_H__
#define __SCREENSCRAPER_H__

#include <stddef.h>
#include <stdint.h>

#define SC_MAX_MEDIA 24
#define SC_MAX_GENRES 4
#define SC_MAX_SYNOPSIS 4096
#define SC_MAX_TITLE 256
#define SC_MAX_NAME 128
#define SC_MAX_URL 2048

typedef struct {
	char devid[64];
	char devpassword[128];
	char ssid[64];
	char sspassword[128];
	char softname[64];
} SC_Credentials;

typedef struct {
	char region[16];
	int index;             // 1-based disc/support number, 0 when not specified
	char format[8];
	char crc32[16];
	char md5[40];
	char sha1[48];
	char url[SC_MAX_URL];  // runtime only; never write this to disk
} SC_Media;

typedef struct {
	int game_id;
	int rom_id;
	char title[SC_MAX_TITLE];
	char title_region[8];
	char release_date[24];
	char release_region[8];
	char developer[SC_MAX_NAME];
	char publisher[SC_MAX_NAME];
	char players[32];
	char rating[16];
	char genres[SC_MAX_GENRES][96];
	int genre_count;
	char synopsis[SC_MAX_SYNOPSIS];
	char synopsis_language[8];
	char matched_by[16];
	SC_Media media[SC_MAX_MEDIA];
	int media_count;
} SC_Game;

// Load devid/devpassword/softname plus optional ssid/sspassword.
// Returns 0 on success, -1 if the file is missing or incomplete.
int SC_load_credentials(const char* path, SC_Credentials* creds);

// Look up one ROM. Returns 0 on a match, 1 when ScreenScraper has no match,
// and -1 on a transport/API error. Errors are safe to print (no credentials).
int SC_lookup(const SC_Credentials* creds, int system_id, const char* rom_name,
	uint64_t rom_size, const char* crc32, const char* md5, const char* sha1,
	SC_Game* game, char* error, size_t error_size);

// Download one media URL to dest (atomically via dest.tmp).
int SC_download(const char* url, const char* dest, char* error, size_t error_size);

#endif
