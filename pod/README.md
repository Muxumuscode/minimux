# MiniMux pod (TriviaPOD firmware)

Turns the M5Stack TriviaPOD (TP-01-A) into a pocket assistant:

- **MiniMux, a little robot assistant**: hold the screen, ask a question in
  English or Spanish, let go. It answers on screen and out loud;
- optional Risk and Solar pages, which only understand the author's own feed format
  (set in `src/Settings.h`); a page for your own numbers is planned, not built yet.

Everything is drawn with smooth (anti-aliased) Inter fonts and soft glows on
true black, so the AMOLED shows deep blacks and the pixels that show nothing
stay off. Screens animate in (the gauge sweeps up, numbers count up, the
history line draws itself); once settled only the moving parts (breathing
glows, the sun's rays, twinkling stars, the robot's eyes) are redrawn.

Data comes from the public `GET /risk/device` endpoint, the same one the
desk display uses. Plan and decisions: the build guide.

## Controls

| Action | Effect |
|---|---|
| Green button / swipe left | Next screen (Risk → Solar → Robot) |
| Blue button / swipe right | Previous screen |
| Any touch or button | Wakes the screen |
| Swipe up / hold the screen | Menu: Play Trivia (dual boot), Wi-Fi setup (on the Robot screen, hold = talk) |
| Robot screen: hold the screen | Talk (up to 15 s); let go to send. Hold again to interrupt an answer |
| Red button | Screen off / on |
| Red button twice | Power off, by the power chip itself, in Pocket AND in the TriviaPOD game (on USB only the screen turns off; unplug first) |

The screen dims after half the timeout and turns off after 1 min on battery,
or 10 min on USB. Any touch or button wakes it.

## The robot assistant

- The pod records 16 kHz audio while you hold the screen, then sends it as a
  WAV to the `pod-assistant` Cloudflare Worker (`../workers/pod-assistant/`).
- The Worker adds the live dashboard data, asks OpenRouter (the free
  `nvidia/nemotron-3-nano-omni-30b-a3b-reasoning:free` first, then
  `google/gemini-2.5-flash-lite`, about $0.0002 per question), and returns a
  short answer plus a "speech" version with the numbers in words.
- Answers are spoken by the natural cloud voice (through the brain) and, as the
  fallback with no network, by eSpeak on the pod.
- Limits: 150 questions and $0.50 per day (Worker vars).
- On the Robot screen the radio stays connected (3 min after the last use,
  never with the screen off) so a question goes out at once.

### Secrets

- `pod/src/Secrets.h` (gitignored) holds `#define POD_TOKEN "..."`, the
  device token. It must equal the Worker's `POD_TOKEN` secret.
- Make it once: copy `src/Secrets.example.h` to `src/Secrets.h`, put a long random token in it, and
  set the same token on the brain: `cd workers/pod-assistant && wrangler secret put POD_TOKEN`.
  The build stops with a message if the file is missing.
- The OpenRouter key lives ONLY in the Worker:
  `cd workers/pod-assistant` then `wrangler secret put OPENROUTER_API_KEY`.
  Until it is set the robot answers "my brain is not connected yet".
- The pod's flash can be read over USB, so the device token is not a strong
  secret: it only unlocks the capped assistant. Rotate it by changing both.

## Wi-Fi setup

On first start, or after holding the screen, the pod opens a hotspot
`PocketMM-XXXX` and shows a QR code.

1. Join the hotspot with your phone. The setup page opens by itself (or go to
   `192.168.4.1`).
2. Pick a network and type its password. The pod saves it and restarts.

Up to 3 networks are kept, newest first (for example home and work). They are
stored only on the pod, never in this repo.

## Build and flash

See [`../docs/BUILD_GUIDE.md`](../docs/BUILD_GUIDE.md), steps 7a to 7d. **Never run a plain `platformio run -t upload`**: it would replace the dual-boot bootloader.

## Back up / restore the stock (Etermax trivia) firmware

The stock firmware has **no public download**, so make a backup before the
first flash. Keep your own backup (a full 32 MB image read with esptool) somewhere safe.

It contains the device's saved Wi-Fi and account data, so never put it in git.

To restore:

```
python -m esptool --chip esp32s3 -p COM3 write-flash 0 "%USERPROFILE%\Documents\TriviaPOD-backup\triviapod_original_32MB.bin"
```

## Security notes

- The pod's flash is NOT encrypted (eFuses: secure boot off, flash encryption
  off). Anyone with a USB cable can read it.
- So no API key is ever stored on the pod. The assistant uses a Cloudflare
  Worker that holds the OpenRouter key; the pod only has the low-value device
  token (see "Secrets").
- TLS certificates are not pinned: `/risk/device` is public and read-only,
  and Cloudflare rotates the certificate authorities of workers.dev, so a
  pinned root would one day silently break the robot. The worst case of a
  man-in-the-middle is a leaked device token for a capped assistant.

## Development build (screenshots from the PC)

`python -m platformio run -e pod-dev` builds a version that keeps the Wi-Fi
on and serves, on port 80 of the pod's home-network IP:

| URL | Does |
|---|---|
| `/screen.bmp` | the current frame as a BMP |
| `/key?k=green` (or blue, red, tap, hold, up, left, right) | presses a button / gesture |
| `/ask?text=...` | asks the robot a typed question |
| `/say?text=...` | speaks text with the robot voice |
| `/rec?ms=3000` | records from the microphone as if the screen were held |
| `/state` | screen, robot state, frame timings, free memory |

Find the IP with `arp -a` (MAC `c4-9e-7e-13-f3-68`). Never leave the dev build
on the pod: it drains the battery. Flash `-e pod` back when done.

Debugging without a serial console (the USB log stays silent): `gDiag` in
`main.cpp` (RTC memory, survives resets) counts boots and records the last
stage reached. Read it with
`python -m esptool --chip esp32s3 -p COM3 read-mem 0x50000200` (then +4, +8,
...; check the address with `nm firmware.elf | grep gDiag`).

## Fonts

`tools/gen_vlw.py` renders `tools/fonts/Inter.ttf` (variable font, SIL OFL
1.1, `tools/fonts/OFL.txt`) into 8-bit anti-aliased glyphs and writes
`src/FontData.cpp` (about 250 KB). Sizes: 150 px score digits, 64 px values,
30 px titles, 22 px body, 17 px labels, with Spanish accents. To change a size
or add characters, edit `FONTS` in the script and run
`python tools/gen_vlw.py tools/fonts/Inter.ttf <tmp dir> src/FontData.cpp`.

## Third-party code

`lib/BoardSupport/` and `lib/Logging/` are copied from
[Papwick](https://github.com/bigbag/papwick) (commit `901e8d6`, 2026-11-19),
MIT License © 2026 Pavel Liashkov. See `lib/LICENSE-papwick.txt`.

Papwick also worked out the TriviaPOD pin map and the M5Unified settings this
firmware relies on.

The local changes are listed under "Dual boot" below, plus the hotspot name
`PocketMM-XXXX` instead of `Papwick-XXXX`.

`lib/espeak-ng/` is eSpeak NG (GPL-3.0-or-later); its licence files are kept next to it.

Inter is © The Inter Project Authors, SIL Open Font License 1.1.

## Dual boot

This firmware is built for the dual-boot layout in `partitions_dualboot.csv`
(see the build guide):

- Pocket runs from the `pocket` app/test slot at **0x10000** (3.5 MB,
  since 2026-11-25: it took over the stock recovery app's area; see
  the build guide). Keep `firmware.bin` under
  3,670,016 bytes. The old slot at 0xD80000 is an unlisted spare area: writing
  there does nothing.
- Its settings live in `pmm_nvs`; the stock firmware's `nvs` is never
  touched.
- "Play Trivia" (menu) writes the `pmm_boot` flag that the custom bootloader
  reads.

Flashing is staged; see the build guide, step 7c. Never run a plain `-t upload`, which
would write the default bootloader.

Local changes to Papwick's library:

- `Input.cpp` `beginInput()` now CLEARS the M5PM1 `DOUBLE_OFF_DIS` bit
  (register 0x4A bit 0) instead of setting it. Papwick sets it for its own
  power-off menu, but the M5PM1 keeps the bit for as long as the battery has
  charge, so it also disabled the double-click power-off in the stock
  TriviaPOD game on this dual-boot pod.
- `Wifi.h` / `Wifi.cpp` were renamed to
`BoardWifi.h` / `BoardWifi.cpp`. On Windows' case-insensitive file system,
`Wifi.h` shadowed Arduino's own `WiFi.h`.

## Building the dual-boot bootloader

A ready-built copy is `pod/bootloader/bootloader.bin` (SHA-256 in
`pod/bootloader/bootloader.bin.sha256`; it is the one running on the author's pod).
You only need to build it yourself to change it.

`pod/bootloader/` is an ESP-IDF **v4.4.7** project, the same version as the
stock firmware. Only its `build/bootloader/bootloader.bin` is used; the
override is in `bootloader_components/main/bootloader_start.c`.

ESP-IDF v4.4 can't handle spaces in paths, so build it from a copy:

```
xcopy /E /I /Y pod\bootloader C:\esp\pmm-bootloader
copy /Y pod\partitions_dualboot.csv C:\esp\pmm-bootloader\partitions.csv
C:\esp\build_pmm_bootloader.bat
```

## Updating Pocket on a dual-boot pod

Write ONLY Pocket's slot. The bootloader and partition table stay as they
are:

```
python -m esptool --chip esp32s3 -p COM3 --after hard-reset write-flash 0x10000 pod\.pio\build\pod\firmware.bin
```

The build is about 2.39 MB of the 3.5 MB slot (2026-11-25).

**Build from PowerShell, with no `PLATFORMIO_CORE_DIR` set (2026-12-01).**
- PlatformIO's tool installer only works from PowerShell: from Git Bash one tool
  (`tool-esptoolpy`) installs half-way and the build stops with "does not
  appear to be a Python project". If that happened, delete the half-installed
  folder (`<core_dir>\packages\tool-esptoolpy`) and build again from PowerShell.
- The `PLATFORMIO_CORE_DIR` environment variable beats `core_dir` in
  platformio.ini. If it is set (check with `echo $env:PLATFORMIO_CORE_DIR`),
  the build goes into that folder, and two projects sharing one folder keep
  replacing each other's tools. Remove it, and give every other PlatformIO
  project its own `core_dir` in its platformio.ini.
- The very first build in a new folder takes about an hour (toolchain download
  and a rebuild of the core libraries) and stops once with "IncompatiblePlatform";
  run it again and it finishes. Later builds take a few minutes.
- **Changed `custom_sdkconfig` in platformio.ini (power, Bluetooth, memory settings)?**
  Make sure it really took effect, because PlatformIO can silently keep the old
  one. Two generated, gitignored files hold the old settings: `pod/sdkconfig.pod`
  (a leftover one wins over your new lines) and the hash on the first line of
  `pod/sdkconfig.defaults` (while it matches, the core libraries are not rebuilt).
  Rename both (not delete) and build again: it recompiles the libraries (about 25
  minutes plus one re-run). Then check the result:
  `<core_dir>\packages\framework-arduinoespressif32-libs\esp32s3\sdkconfig` must
  show your lines, for example `CONFIG_PM_ENABLE=y` instead of
  `# CONFIG_PM_ENABLE is not set`.

**Paths with spaces:** the core rebuild (`custom_sdkconfig`) refuses paths with spaces. Build from a folder without spaces and keep PlatformIO's own folder space-free (`core_dir` in platformio.ini).

then flash `C:\esp\pocket\.pio\build\pod\firmware.bin` at 0x10000. `pod-dev` is the same plus the dev server.
