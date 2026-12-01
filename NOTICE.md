# Notices and credits

MiniMux is licensed **GPL-3.0-or-later** (see `LICENSE`), because it builds in
eSpeak NG. The 3D files are CC BY-SA 4.0 (`hardware/3d/LICENSE.md`).

| Part | What | Licence |
|---|---|---|
| `pod/lib/espeak-ng` | eSpeak NG speech engine (text to speech on the pod) | GPL-3.0-or-later; its own `COPYING*` files are kept |
| `pod/lib/BoardSupport` | board setup for the M5Stack TriviaPOD, from the Papwick project | MIT (`pod/lib/LICENSE-papwick.txt`) |
| `pod/tools/fonts/Inter.ttf` | Inter typeface | SIL Open Font Licence 1.1 (`pod/tools/fonts/OFL.txt`) |
| M5Unified, M5GFX | display, touch and power library (downloaded by PlatformIO) | MIT |
| ArduinoJson | JSON library (downloaded by PlatformIO) | MIT |
| `pod/bootloader/bootloader.bin` | the prebuilt dual-boot bootloader, built from `pod/bootloader` with ESP-IDF v4.4.7 (SHA-256 in `bootloader.bin.sha256`) | Apache-2.0 (ESP-IDF, Espressif), plus this project's small override (`bootloader_start.c`, GPL-3.0-or-later) |
| ESP-IDF components in `pod/managed_components` | Espressif | their own licences, in each folder |
| MCP SDK and OAuth provider (`workers/pod-mcp`, installed with `npm ci`) | Claude bridge | their own licences |

Not affiliated with, or endorsed by, M5Stack, TriviaPOD, Anthropic (Claude),
Cloudflare, OpenRouter or Google. Those names are used only to say what
MiniMux works with.

**Use at your own risk.** Flashing a device can brick it or void its
warranty. AI answers can be wrong. Never publish a copy of your device's
original firmware: it belongs to its maker.
