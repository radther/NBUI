# UpdaterNB

NBUI's on-device updater pak. It points at the `radther/NBUI` GitHub release
feed and uses the Neo UI style. The firmware's original `Updater` pak is kept
alongside it so users can switch back to upstream NextUI.

## Build

On an aarch64 Linux host (or a matching cross toolchain):

```sh
cargo build --release
scripts/create_pak.sh
```

The pak source is packaged as `UpdaterNB.pakz`, containing
`Tools/<platform>/UpdaterNB.pak` for tg5040, tg5050 and h700. Copy that pakz to
the SD card root and reboot; the installer will unpack the matching platform's
pak.

## Controls

- D-pad Up/Down: navigate
- A: select
- B: back/exit
- X: version selector
