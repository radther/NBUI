# UpdaterNB

NBUI's standalone over-the-air updater pak. It points at the `radther/NBUI`
release feed and uses the same Neo menu UI as Settings and the home screen.

The updater is not a separate UI. `workspace/all/settings/otamenu.cpp` contains
the release feed, version selector, download and staging code. `settings.cpp`
exposes it through the `--updaternb` entry point, which the pak launches:

```sh
./updaternb --updaternb
```

`settings.elf` is copied into `UpdaterNB.pak` at package time, so the pak keeps
working after switching the firmware back to upstream NextUI. The original
firmware `Updater` pak is left untouched so users can switch back.

## Build

Build Settings for each platform first (`make tg5040`, `make tg5050`,
`make h700`), then run:

```sh
./scripts/package-updaternb.sh
```

By default that packages all three platforms. Set `PLATFORMS` to build a single
platform for local testing:

```sh
PLATFORMS=tg5040 ./scripts/package-updaternb.sh
```

The output is `build/BASE/UpdaterNB.pakz`, which `make package` includes in the
base release. The boot installer unpacks the matching platform folder.

## Controls

- D-pad Up/Down: navigate
- A: select
- B: back/exit
- Left/Right on Version: choose an older or newer release
