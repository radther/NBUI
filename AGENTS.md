# Agent workflow

- Commit after every turn.
- Never push unless the user explicitly asks for a push in that turn.
- One push is not permission for future pushes. Ask for and receive fresh
  explicit permission before every push.
- After every push, ask the user whether a CI build and release should be
  run. Do not trigger one until they confirm.
- Keep experimental work on its own branch. Do not merge an experiment into
  `main` without explicit permission.

## CI builds and releases

- `CI` (`ci.yaml`) and `Development/Desktop` (`dev.yaml`) are disabled manually
  in GitHub Actions; do not wait on them. Verify with local builds or a release.
- **NBUI versioning:** releases are tagged `YY.X` (no `v` prefix), where `YY`
  is the current two-digit UTC year and `X` increments by 1 on every NBUI
  release, independent of year changes. Counting from 0 at the first public
  NBUI release, the eight releases `v6.15.1` through `v6.18.0` are updates
  `0` through `7`, so the first release under the new scheme is `26.8`.
  The release workflow computes the next tag from the latest `YY.X` tag (and
  defaults to `26.8` before the first one exists).
- Releases are cut from `main` by manually dispatching the active
  **Release NextUI** workflow (`release.yaml`). It computes and pushes the next
  `YY.X` tag, builds `all`/`base`/`extras` zips plus `UpdaterNB.pakz`, and
  publishes the GitHub release:
  ```sh
  gh workflow run release.yaml --repo radther/NBUI --ref main
  gh run list --repo radther/NBUI --workflow release.yaml --limit 3
  gh run watch <run-id> --repo radther/NBUI --exit-status
  gh release view <tag> --repo radther/NBUI
  ```
- Before reporting a release as done, confirm the run succeeded, the tag points
  at the expected `main` SHA, and every asset (including `UpdaterNB.pakz`) is
  attached.
- ScreenScraper app credentials are injected from repository secrets
  (`SCREENSCRAPER_DEVID`, `SCREENSCRAPER_DEVPASSWORD`). Never put real
  credentials in git, public files, or build logs.

# Project notes

- See `UI_NOTES.md` for the Neo UI design language and the in-game UI notes.
- Always use the shared UI library, palette roles, and styles in
  `workspace/all/common/neo.h` / `neo.c` (and the shared chrome:
  `NEO_header`, `NEO_blitHardwareGroup`, `NEO_blitButtonGroup`, `NEO_message`).
  This library is used by both the main UI and every pak/app bundled with the
  firmware.
- Put common visual patterns (e.g. offset hard shadows, thick outlines, cards,
  badges, text helpers) in reusable shared functions instead of duplicating
  them per screen. If you create a new component, add it to the shared library
  so the main UI and all bundled paks/apps can use it.
- Use `NEO_color(...)` roles (`NEO_ROLE_*`) and shared geometry/constants
  rather than hard-coded colours so light/dark themes and layouts stay
  consistent.

# Local builds, simulator, and device testing

- **No Docker or Podman is installed or needed.** Docker is not available on
  this Mac; do not try `docker`, `docker build`, or container-based builds.
  Local Linux builds and simulator testing use the existing Lima VM named
  `cartridge`. Lima uses Apple's built-in Virtualization framework (`vz`), so
  it is a VM, not a container. Check it with `limactl list`; start it if needed
  with `limactl start cartridge`.

- **tg5040 device build:** run `./scripts/lima-build.sh` from the repo root.
  It runs `scripts/build-tg5040-release.sh` inside the Lima VM, installs the
  official aarch64 toolchain/libs if needed, runs `make setup` and builds
  tg5040 apps/cores into `build/`. The multi-minute build log is printed to
  the terminal; the build script wipes and recreates `build/` via `make setup`.
  After it completes, package on the macOS host:

  ```sh
  PLATFORMS=tg5040 make special package
  ```

  `PLATFORMS=tg5040` is required for a local single-platform package because
  `package` also runs `package-updaternb.sh`, which expects Settings binaries
  for every platform in `PLATFORMS`. CI builds all platforms.

- **Install on a connected TrimUI Brick:** the device exposes ADB over USB.
  Check `adb devices -l`; then run:

  ```sh
  NEO_BACKUP_DIR="$HOME/NextUI-backups/<name>" ./scripts/install-neo-tg5040.sh
  ```

  The script waits for ADB, pushes `build/BASE/MinUI.zip`, verifies the hash,
  reboots into the updater, and verifies the version plus ROM/save inventory.
  If the built version is unchanged, push `build/BASE/MinUI.zip` manually.
  Device logs are under `/mnt/SDCARD/.userdata/tg5040/logs/nextui.txt` (view
  with `adb shell 'tail -100 /mnt/SDCARD/.userdata/tg5040/logs/nextui.txt'`).
  Allow the device time to finish the update/reboot before expecting
  `pidof nextui.elf` to return a process.

- **Desktop simulator (Linux ARM64 inside Lima, not on the macOS host):**
  the Brick simulator fixture is `./.ui-sd` on the host, symlinked inside the
  VM to `/var/tmp/nextui/sdcard`. Because the simulator runs under Xvfb inside
  the Lima VM, it needs **Linux ARM64 desktop ELF binaries**, not the macOS
  host binaries. Build desktop targets inside the VM, for example:

  ```sh
  limactl shell cartridge -- bash -lc 'cd /Users/toomosin/Developer/NextUI &&
    export CROSS_COMPILE=/usr/bin/ PREFIX=/usr PREFIX_LOCAL=/var/tmp/nextui \
      UNAME_S=Linux PLATFORM=desktop UNION_PLATFORM=desktop DEVICE=brick &&
    make -C workspace/desktop/libmsettings clean build &&
    make -C workspace/all/nextui'
  ```

  - Quick screenshot loop: `scripts/lima-ui.sh root|gba|quick|switcher` (or
    `limactl shell cartridge -- bash -lc "cd '$PWD' && ./scripts/ui-shot-vm.sh gba"`).
    It builds NextUI's desktop target under Xvfb and writes
    `/tmp/neo-ui-<state>.png` inside the VM; pull it out with
    `limactl shell cartridge -- cat /tmp/neo-ui-<state>.png > /tmp/shot.png`.
  - Full fixture/tool smoke test: copy the freshly VM-built desktop binaries
    into `.ui-sd/.system/desktop/bin/`, `.ui-sd/Tools/desktop/*/`, and refresh
    `.ui-sd/.system/desktop/lib/` (notably `libmsettings.so`,
    `libgametimedb.so`, `libbatmondb.so`), then launch
    `.ui-sd/.system/desktop/paks/MinUI.pak/launch.sh` under `Xvfb` inside the
    VM and drive it with `xdotool`. Existing patterns live in
    `.worktrees/neo-marketing/scripts/record-ui-clips-vm.sh` and
    `scripts/ui-shot-vm.sh`. Desktop simulator keyboard mapping is in
    `workspace/desktop/platform/platform.h` (`s` = A/confirm, `a` = B/back,
    space = MENU, arrows = navigation).
  - `.ui-sd` is the ignored/untracked demo fixture (Roms, media, Saves,
    userdata, tool paks). Do not commit it. Host `.env_desktop`/VS Code launch
    configs build macOS desktop binaries for native UI checks; do not copy
    those Mach-O binaries into the Lima simulator fixture.
