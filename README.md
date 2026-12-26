<div align="center">

  <img width=220px alt="NBUI logo" src="github/nbui-logo.png">

</div>

<hr>

<h4 align="center">
  <a href="https://nextui.loveretro.games/usage/#getting-started" target="_blank">Installation Guide</a>
  ·
  <a href="https://nextui.loveretro.games/docs/" target="_blank">Documentation</a>
  ·
  <a href="https://discord.gg/HKd7wqZk3h" target="_blank">Discord</a>
</h4>

<div align="center"><p>
    <a href="https://github.com/radther/NBUI/releases/latest">
      <img alt="Latest release" src="https://img.shields.io/github/v/release/radther/NBUI?style=for-the-badge&logo=starship&include_prerelease=false&color=C9CBFF&logoColor=D9E0EE&labelColor=302D41&sort=semver" />
    </a>
    <a href="https://github.com/radther/NBUI/pulse">
      <img alt="Last commit" src="https://img.shields.io/github/last-commit/radther/NBUI?style=for-the-badge&logo=starship&color=8bd5ca&logoColor=D9E0EE&labelColor=302D41"/>
    </a>
    <a href="https://github.com/radther/NBUI/blob/main/LICENSE">
      <img alt="License" src="https://img.shields.io/github/license/radther/NBUI?style=for-the-badge&logo=starship&color=ee999f&logoColor=D9E0EE&labelColor=302D41" />
    </a>
    <a href="https://github.com/radther/NBUI/stargazers">
      <img alt="Stars" src="https://img.shields.io/github/stars/radther/NBUI?style=for-the-badge&logo=starship&color=c69ff5&logoColor=D9E0EE&labelColor=302D41" />
    </a>
    <a href="https://github.com/radther/NBUI/issues">
      <img alt="Issues" src="https://img.shields.io/github/issues/radther/NBUI?style=for-the-badge&logo=bilibili&color=F5E0DC&logoColor=D9E0EE&labelColor=302D41" />
    </a>
</div>

---

NBUI is a fork of [NextUI](https://github.com/LoveRetro/NextUI) with a refreshed Neo design language, implemented purely on vibes (AI). It builds on NextUI's rebuilt emulation engine and extensive feature set for the TrimUI Brick and Smart Pro and more.

For a more extensive device library, check out [MinUI](https://github.com/shauninman/MinUI).

## Screenshots

| Game Boy Advance (Light) | Game Boy Advance (Dark) |
| :-: | :-: |
| <img src="screenshots/neo/cart3d-light.png" alt="NBUI Game Boy Advance game list in light mode" width="420"> | <img src="screenshots/neo/cart3d-dark.png" alt="NBUI Game Boy Advance game list in dark mode" width="420"> |
| **Game Tracker (Light)** | **Game Tracker (Dark)** |
| <img src="screenshots/neo/gametracker-light.png" alt="NBUI Game Tracker in light mode" width="420"> | <img src="screenshots/neo/gametracker-dark.png" alt="NBUI Game Tracker in dark mode" width="420"> |
| **Quick Menu (Light)** | **Quick Menu (Dark)** |
| <img src="screenshots/neo/quick.png" alt="NBUI quick menu in light mode" width="420"> | <img src="screenshots/neo/dark-quick.png" alt="NBUI quick menu in dark mode" width="420"> |

## License

This project is licensed under [PolyForm Noncommercial 1.0.0](https://polyformproject.org/licenses/noncommercial/1.0.0).
Personal, educational, and non-commercial use is freely permitted. Commercial use is not.
See [LICENSE](LICENSE) and [NOTICE](NOTICE) for full details.

> **Note:** This project was previously licensed under GPL 3.0. As of August 15, 2026, the license
> has changed to PolyForm Noncommercial 1.0.0. The full transition history and rationale
> is documented in [issue #765](https://github.com/LoveRetro/NextUI/issues/765).

## Changes and additions

NBUI adds a refreshed Neo design language, implemented purely on vibes (AI), on top of NextUI:

- Neo design language across the launcher, Settings, Pak Store, Files, Clock, Battery, Scraper, and in-game pause menus
- Light and Dark themes using the shared Neo palette roles
- New NBUI boot logos, install/update splash screens, and power-off screen
- Floating 3D game media cards in game lists (cartridges, discs, and more)
- Redesigned Pak Store, Files, Clock, Battery, and Scraper apps
- Bundles Startup Speeder Upper in Base and All builds for compatible TrimUI Brick models; it is an opt-in tool in Tools and leaves boot behaviour unchanged until enabled

It also carries over NextUI's rebuilt emulation engine and feature set:

- Fixed both screen tearing and sync stutter problems of MinUI by rebuilding the emulator engine core
- Game switcher menu (Onion OS style) by [@frysee](https://github.com/frysee)
- High audio quality, due to advanced resampling engine using [libsamplerate](https://github.com/libsndfile/libsamplerate) (with quality/performance setting per emulator)
- Much lower latency (average 20ms, 1 frame of 60fps)
- Shaders!
- Fully OpenGL/GPU based for faster performance!
- native WiFi support
- Game art/media support
- Game time tracker!
- Cheats support
- Integrated WiFi
- Bluetooth Audio
- Overlays support!
- Dynamic cpu speed scaling (keeps your device cool and extends battery life, but gives the performance right when needed)
- Fully GPU OpenGL based for faster performance
- Custom bootlogos contributed by [@SolvalouArt](https://bsky.app/profile/solvalouart.bsky.social)
- Color and font settings to customize the interface
- Menu animations
- LED control, change colors, effects, brightness
- LED indicators, low battery, stand by, charging (brightness can be set seperately)
- Haptic feedback in the menu by [@ExonakiDev](https://github.com/exonakidev)
- Ambient LED mode, the LEDS act like Ambient light TV's for extra immersion, configurable per emulator
- Display controls (color temperature, brightness, contrast, saturation, exposure)
- Support for automatic NTP time synchronization with timezones and realtime clock (RTC)
- Deep Sleep mode, gives instant ON and avoids the overheat bug on the Brick by [@zhaofengli](https://github.com/zhaofengli)
- Battery Monitoring including history graph and time left prediction
- Scrolling animated titles for longer game names
- Updated and optimized build emulation cores
- Rumble strength fixed and is now variable as used by the games
- FBNeo Arcade screen rotation
- PAL Mode
- Default font supports CJK for JP/CN etc. ROM names
- Lot of other smaller fixes and optimizations

---

## Currently supported devices:
- TrimUI Brick
- TrimUI Brick Pro
- TrimUI Smart Pro
- TrimUI Smart Pro S
- Anbernic H700 devices

---

## Installing

NBUI uses the same installation process as NextUI. Follow the [NextUI installation guide](https://nextui.loveretro.games/usage/#getting-started), then download the latest release from the [NBUI releases page](https://github.com/radther/NBUI/releases).

---

## How to use

While in menu:

- Hold `start` and press `volume up` or `volume down` to adjust brightness
- Hold `select` and press `volume up` or `volume down` to adjust color temperature
- Short press `select` to open the game switcher
- Switch between the Light and Dark Neo themes in Settings > Appearance > Dark mode

While in game:

- `Menu` opens in game options menu, adjusting controls, scaling and what not
- Hold `menu` and `select` at same time to open up the game switcher

Deep sleep:

When the device is left idle it will enter light sleep. Light sleep turns the screen off and pulses the leds 5 times.

After two minutes the device will go into deep sleep. The leds will turn completely off.

---

## What about X feature?

NBUI supports the same optional extras as NextUI, called Paks, that are maintained by community members.

The [NextUI wiki](https://nextui.loveretro.games/pak-store/) has a list of all available Paks, and they can be downloaded from the Pak Store straight on your device.

---

## Credits

- [LoveRetro](https://github.com/LoveRetro) and the NextUI contributors for [NextUI](https://github.com/LoveRetro/NextUI), which NBUI is forked from
- [josegonzalez](https://github.com/josegonzalez) for [minui-keyboard](https://github.com/josegonzalez/minui-keyboard)
- [knulli-cfw](https://github.com/knulli-cfw)/[Mikhailzrick](https://github.com/Mikhailzrick) for [fan-control-daemon](https://github.com/knulli-cfw/knulli-linux/commit/5c1b4724330b59cbe8af79d0a7f1dac86f1c221a)
- [Kenney](www.kenney.nl) for [Input Prompts](https://kenney.nl/assets/input-prompts)

---

## NextUI coverage

> NBUI is built on NextUI. These videos cover the upstream project.

### Play Retro's review of NextUI

[![image](https://github.com/user-attachments/assets/43217a30-e052-4f67-88a9-c4361f82e72f)](https://www.youtube.com/watch?v=m_7ObMHAFK4)

### Retro Handhelds' coverage of NextUI

[![image](https://github.com/user-attachments/assets/5fd538ea-285b-46e9-add4-1ef99b2ee9e5)](https://www.youtube.com/watch?v=KlYVmtYDqRI)

---

## For all other info visit the [NextUI website](https://nextui.loveretro.games) or the [NBUI repository](https://github.com/radther/NBUI).
