# ScreenScraper backend

Headless ScreenScraper client for the NBUI ROM library. It stores metadata and
the physical-media scans the launcher uses for its floating 3D artwork.

## What it does

- Walks `Roms/<system>/` recursively and skips sidecars such as saves,
  screenshots and existing artwork.
- Maps NextUI system folders to ScreenScraper system ids, including disc
  systems such as PlayStation, PSP, Sega CD, Saturn and Dreamcast, plus DS and
  arcade sets.
- Hashes raw cartridge ROMs with CRC32, MD5 and SHA-1. Disc images and
  archives are matched by filename/size because their on-disk hash is not the
  hash ScreenScraper indexes.
- Recognises cue/gdi/ccd/mds descriptors and skips their track files, so a
  folder-based disc game is scraped once instead of once per track.
- Calls `jeuInfos.php` and stores a normalized metadata sidecar.
- Downloads the `support-2D` media: the 2D cartridge label or disc scan.
  Multi-disc games get one image per disc.
- Never stores raw ScreenScraper responses. They contain the API credentials
  in `commandRequested` and in media URLs.

## Output

For `Roms/Game Boy Advance (GBA)/Metroid Fusion (USA).gba`:

```text
Roms/Game Boy Advance (GBA)/.media/Metroid Fusion (USA).json
Roms/Game Boy Advance (GBA)/.media/Metroid Fusion (USA).support.png
```

Multi-disc example:

```text
Roms/Sony PlayStation (PS)/Final Fantasy VII.m3u
Roms/Sony PlayStation (PS)/.media/Final Fantasy VII.json
Roms/Sony PlayStation (PS)/.media/Final Fantasy VII.support-1.png
Roms/Sony PlayStation (PS)/.media/Final Fantasy VII.support-2.png
Roms/Sony PlayStation (PS)/.media/Final Fantasy VII.support-3.png
```

The metadata file contains the matched game id/rom id, selected title, release
date, developer, publisher, players, rating, genres, English synopsis (falling
back to another language) and the downloaded media entries. A lookup with no
match writes a small `not_found` sidecar so it is not retried on every run.

## Credentials

Create `/.userdata/shared/screenscraper.txt` on the SD card:

```text
devid=your_developer_id
devpassword=your_developer_password
softname=NBUI

# Optional: a personal ScreenScraper account raises the request rate.
ssid=your_user_id
sspassword=your_user_password
```

Do not commit this file. A different location can be passed with
`--credentials`.

## Usage

On the Brick, launch **Tools → Scraper**. The tool lists the ROM folders on
the card, shows Wi-Fi and credential status, and streams the backend's progress
into a Neo-styled screen. Counts include disc descriptors inside game folders,
so folder-based PlayStation and Dreamcast libraries appear alongside cartridge
systems. Choose **All systems** or one system, press A, and press B to stop a
running scrape.

The same backend can still be run over adb:

```sh
scraper.elf                        # all mapped systems
scraper.elf --system GBA           # one folder or suffix
scraper.elf --force                # overwrite existing metadata/images
scraper.elf --no-media             # metadata only
scraper.elf --dry-run --verbose    # list candidates without network calls
scraper.elf --limit 5              # stop after five ROMs
```

On the Brick the release copies the binary to
`/.system/tg5040/bin/scraper.elf`, so it can be run over adb:

```sh
adb shell /.system/tg5040/bin/scraper.elf --system GBA
```

The device must be online before running a real scrape. The scraper uses the
same curl/DNS path as the rest of NextUI; if Wi-Fi is disconnected it reports
`HTTP -1`. `--dry-run` still works offline and is a quick check that the
credentials file and folder mappings are correct.

Credentials for the current device are at
`/.userdata/shared/screenscraper.txt`; they are not part of the release.

## Limitations / next steps

- Only `support-2D` is downloaded. Box art, screenshots, wheels and manuals are
  not fetched yet.
- The system table covers the bundled NextUI systems and common suffixes.
  Unknown folders are skipped; add their suffix to `system_suffixes` in
  `scraper.c`.
- Disc hashing (CHD/CUE/GDI/M3U) is not implemented; those are matched by
  filename so a heavily renamed or translated disc may miss.
