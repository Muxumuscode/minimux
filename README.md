# MiniMux

A pocket voice assistant you build yourself: a small round gadget with a
screen, microphone and speaker (an M5Stack TriviaPOD) that talks to an AI
"brain" you run on your own Cloudflare account, and to your Android phone.
Hold the screen, ask a question, hear the answer. It remembers things, keeps
to-dos and reminders, shows a clock, and can connect to Claude and to your
Google calendar, tasks and mail.

## Status today (2026-12-01, updated in the evening): please read this first

MiniMux is a one-person project, shared early. This is exactly what you can and
cannot do with it right now. The step-by-step guide is
[`docs/BUILD_GUIDE.md`](docs/BUILD_GUIDE.md).

**Works** (on the author's own pod and Android phone; this repo is that same code
with the personal values taken out):
- Hold the screen, ask a question, get the answer on screen and out loud, in
  English or Spanish.
- Memory, to-dos and reminders; the Bluetooth link to the phone, with Wi-Fi as a backup.
- Optional: your Google calendar, tasks and mail (it saves drafts, never sends), and
  a connector so Claude can read and write the same memory.
- Dual boot: MiniMux next to the pod's trivia game.

**Builds, but has not been run from this repo yet:**
- The exact public set-up (no dashboard pages, no SAM voice): the firmware builds from a
  clean copy of this repo (rebuilt from scratch on 2026-12-01 evening, 2.4 MB, fits the
  slot), the Android app builds, and both Workers bundle. None of those public copies has
  been flashed, installed or deployed by anyone yet; the author runs the same code with his
  own settings.
- **The build guide.** Nobody but the author has followed it. Expect gaps, and please
  open an issue ("I got stuck following the build guide") for each one.

**Not possible yet, or known problems:**
1. **The dual-boot bootloader is now in the repo** (`pod/bootloader/bootloader.bin`, SHA-256
   in the guide). It is byte-for-byte the bootloader running on the author's pod, but nobody
   else has flashed it yet, so the first-time dual-boot install (guide step 7c) is untested
   by anyone but him. Back up your own pod's flash first, as the guide says.
2. **Battery.** With the screen off and the phone connected the pod drains about **6 to 8%
   an hour**; with the phone's Bluetooth off the author measured about **2.7% an hour**. So
   this version has **link sleep**: on battery, two minutes after the screen goes off the pod
   turns its Bluetooth off, and turns it back on when you touch it (and for a short check-in
   every 30 minutes). It is brand new and **has not been through a full battery test yet**.
   Reminders and risk alerts can arrive late while the pod rests. Plan to charge it every day.
3. **No page for your own data.** The pod's Risk and Solar pages only understand the
   author's own feed format. A page for your own numbers is planned, not built. Without a
   feed the pod shows the robot face and a clock (no weather, which comes from that feed).
4. **Phone app fixes are in, but only partly re-tested.** Earlier the app could keep saying
   "Connected" after Bluetooth was switched off, lost reminder alarms after a restart or an
   update, and had a hard-to-read first-run guide. Those fixes are in this version and were
   installed on the author's phone; not every case has been tried again. While the pod rests
   (link sleep) the app says "Pod out of range, waiting for it": a clearer message is planned.
5. **Limits.** Android only (no iPhone), the M5Stack TriviaPOD only, the app is in English,
   and the guide has been written and checked on Windows only.

**Next:** the battery test of link sleep, a page for your own data, a clearer "pod is
resting" message in the app, and the first build by someone other than the author.

## What it looks like

The pod's face has moods: ready, thinking, thinking hard, a problem, surprised and
sleepy.

![The robot face in six moods](pod/docs/screens/robot-moods.png)

The quick settings (swipe down from the top): connection, volume, brightness,
vibration and voice.

<img src="pod/docs/screens/phase7b-quick.png" alt="The quick settings screen" width="260">

## What is here

| Folder | What it is |
|---|---|
| `pod/` | the gadget's firmware (PlatformIO, Arduino 3 / ESP-IDF 5) |
| `android/PocketLink/` | the phone app, MiniMux Link (Bluetooth link, memory, settings) |
| `workers/pod-assistant/` | the brain: a Cloudflare Worker (questions, voice, memory, Google) |
| `workers/pod-mcp/` | the Claude bridge: lets Claude read and write MiniMux's memory |
| `hardware/3d/` | 3D-printable clip, stand and robot holder |

## What you need

- An **M5Stack TriviaPOD** (other boards would need real porting).
- An **Android phone** (the app uses Android Bluetooth; there is no iPhone version).
- A free **Cloudflare** account, and an **OpenRouter** account for the AI
  models. AI and voice are paid per use (a few cents a day); Cloudflare's free
  plan covers the rest. Google is optional.
- A Windows, Mac or Linux computer with PlatformIO, Node.js and Android Studio.
- About an hour of patience for the first build (a ~2 GB tool download).

## Make it yours

Everything personal is in three files, with examples to copy:

- `pod/src/Settings.h`: your brain's address, time zone, optional data pages.
- `android/PocketLink/minimux.properties` (copy `minimux.example.properties`).
- `workers/*/wrangler.toml`: your name, place, language, Cloudflare ids.

Secrets (the pod's token, your API keys) are never in these files; see
`pod/README.md` (Secrets).

## Before you flash

The pod runs the maker's trivia game from the factory. MiniMux installs next
to it ("dual boot"). **First read your own device's flash with `esptool
read-flash` and keep the file safe**, so you can always go back. See
`pod/README.md`.

## Licence

Code: GPL-3.0-or-later. 3D files: CC BY-SA 4.0. Credits and a "not
affiliated" note: `NOTICE.md`. Contributions: `CONTRIBUTING.md`.
