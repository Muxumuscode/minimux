# MiniMux

A pocket voice assistant you build yourself: a small round gadget with a
screen, microphone and speaker (an M5Stack TriviaPOD) that talks to an AI
"brain" you run on your own Cloudflare account, and to your Android phone.
Hold the screen, ask a question, hear the answer. It remembers things, keeps
to-dos and reminders, shows a clock and weather, and can connect to Claude and
to your Google calendar, tasks and mail.

> **Status: early.** The code is the working code of one real device. The
> step-by-step build guide is in [`docs/BUILD_GUIDE.md`](docs/BUILD_GUIDE.md),
> but nobody but the author has followed it yet. Expect rough edges, and
> please say what broke.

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
