# Haptic Lab

Experimental standalone PAK for testing the TrimUI Brick vibration motor. It is
not part of the firmware and does not change the firmware's VIB code.

The Brick exposes:

- `/sys/class/gpio/gpio227/value` — motor enable (`1` on, `0` off)
- `/sys/class/motor/voltage` — analog motor supply in microvolts (firmware uses
  0.5–3.3 V on Brick and caps Brick Pro at 2.5 V)

There is no PWM, frequency, waveform, or force-feedback input device exposed:
it is a simple on/off motor with adjustable voltage, not a Taptic-style
waveform actuator. Haptic Lab still lets you sweep the controls available.

## Controls

- Up/Down: select Power, Length, Pulses, Off gap, or Repeat.
- Left/Right: change the selected value (1% power, 0.1/1 ms preset, 1 pulse).
- L1/R1: big step (10% power, 5 presets, 1 pulse).
- A: fire the pattern once.
- X: toggle continuous repeat.
- Start: reset to defaults (10% power, 20 ms, 1 pulse, 20 ms gap).
- B/Menu: exit (also stops the motor).

Length and off-gap presets include 0.2 ms, 0.5 ms, 1 ms, 2 ms, 3 ms, 5 ms, 8
ms, 10 ms, 15 ms, 20 ms, 25 ms, 30 ms, 40 ms, 50 ms, 75 ms, 100 ms, 150 ms, 200
ms, 250 ms, 300 ms, 400 ms, 500 ms, 750 ms, 1 s, 1.5 s, 2 s, 3 s, 5 s, 7.5 s and
10 s. The info card shows the requested length's actual GPIO/sysfs span.

## Build

Use the tg5040 cross toolchain environment from the repo, then:

```sh
cd experiments/hapticlab
make PLATFORM=tg5040
```

Copy `build/tg5040/hapticlab.elf`, `launch.sh`, and `pak.json` into
`Tools/tg5040/.debug/Haptic Lab.pak/` on the SD card. The pak is hidden from the Tools list unless **Settings → Appearance → Show debug tools** is enabled.
