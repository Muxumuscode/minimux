# Build your own MiniMux

This guide takes you from a box of parts to a pocket assistant that answers
when you hold its screen. It is written for someone who has never flashed a
device. Take it one step at a time and do not skip the backup in step 5.

> **Honest status.** Everything here was done by the author on Windows 11 with
> one pod and one Android phone. Nobody else has followed this guide yet, so
> expect a few rough spots, and please open an issue when one bites you. The
> riskiest parts (the first-time dual boot in step 7c, and the optional extras in
> step 10) work for the author but have never been followed by a second person, so
> they are the most likely to need fixing. Mac and Linux should work for most
> steps but are untested.

## 0. Read this first

**What you are building.** Three parts that talk to each other:

| Part | Where it lives | What it does |
|---|---|---|
| **The pod** | the M5Stack TriviaPOD in your hand | screen, microphone, speaker; shows the robot face and answers |
| **The brain** | a free-to-start Cloudflare account (`workers/pod-assistant`) | understands questions, remembers things, keeps to-dos, talks to the AI |
| **The phone app** | your Android phone (`android/PocketLink`, "MiniMux Link") | Bluetooth link so the pod works without Wi-Fi, plus memory and settings screens |

**Time.** About half a day for the first build, most of it waiting for downloads
and a long first compile (about an hour).

**Money.** Cloudflare's free plan covers a light user. The AI and voice are paid
per use at OpenRouter: a few cents a day for normal use. See "Costs" at the end.

**Risks.**
- Flashing can **brick** a device or **void its warranty**. The pod's USB
  download mode always stays available, so a bad flash can be fixed by
  flashing again, but you can lose the stock game if you skip the backup.
- MiniMux **replaces the stock "recovery" app area** of the pod to make room
  (details in step 7). The trivia game keeps working next to it.
- AI answers can be wrong. Do not use MiniMux for medical, legal or money
  decisions.
- Your pod's flash is not encrypted: anyone with a USB cable can read it. That
  is why no API key ever lives on the pod, only a low-value token (step 6).

## 1. What you need

- An **M5Stack TriviaPOD** (model TP-01-A) and a USB-C cable that carries data.
  Other boards need real porting work.
- An **Android phone**, Android 12 or newer. There is no iPhone version.
- A computer with Windows 10/11 and about 10 GB free disk space.
- Patience for downloads.

## 2. Accounts

| Account | Needed? | Why |
|---|---|---|
| **Cloudflare** (free) | yes | hosts the brain |
| **OpenRouter** | yes | the AI models; add a few dollars of credit and create an API key |
| **Google** (Personal mode app) | optional | calendar, tasks, mail |
| **GitHub** | optional | only for the Claude connector (`workers/pod-mcp`) |

Never paste an API key into a file in this repo or into a chat. Keys are set
with `wrangler secret put` (step 6) and stay on Cloudflare.

## 3. Install the tools (Windows)

Do everything in **PowerShell** (not Git Bash, not Command Prompt). It matters:
PlatformIO's tool installer only works from PowerShell.

1. **Git**, **Python 3.11 or newer**, and **Node.js** (LTS).
2. **PlatformIO and esptool:**
   ```powershell
   python -m pip install --user platformio esptool
   ```
3. **Wrangler** (Cloudflare's tool): `npm install -g wrangler`, then `wrangler login`.
4. **For the phone app:** JDK 17 and either Android Studio (easiest) or the
   Android command-line tools. Either way you need **Android SDK Platform 35**
   and **Build-Tools 34**, and you must accept Google's SDK licence once. Android
   Studio's SDK Manager offers both and is the easiest place to accept the licence.
   With the command-line tools, the older `sdkmanager` does it:
   ```powershell
   sdkmanager --licenses
   sdkmanager "platforms;android-35" "build-tools;34.0.0"
   ```
   Newer command-line tools say `sdkmanager` is deprecated; their replacement is
   `android sdk install platforms/android-35 build-tools/34.0.0` (run
   `android sdk list` to see what is installed). If Gradle later says licences
   have not been accepted, accept them in Android Studio's SDK Manager.
   Also check `JAVA_HOME` points to a Java folder that exists (`echo $env:JAVA_HOME`);
   if a Java update moved it, Gradle stops with "JAVA_HOME is set to an invalid
   directory".
5. **Use folders without spaces.** The first build refuses paths with spaces.
   Put the repo in something like `C:\dev\minimux`, not under a user folder
   with a space in its name.
6. **Check that `PLATFORMIO_CORE_DIR` is not set:**
   ```powershell
   echo $env:PLATFORMIO_CORE_DIR
   ```
   If it prints a path, that setting overrides this project's own tool folder
   (`core_dir` in `pod/platformio.ini`, `C:\pio-minimux`), and projects that
   share a tool folder keep replacing each other's tools. Remove the variable
   (Settings, search "environment variables") or give your other PlatformIO
   projects their own `core_dir`, then open a new PowerShell.

## 4. Get the code

```powershell
cd C:\dev
git clone https://github.com/Muxumuscode/minimux.git
cd minimux
```

## 5. Back up the pod's original firmware (do not skip)

The stock trivia firmware has **no public download**. This backup is your only
way back. It contains your pod's saved Wi-Fi and account data, so keep it
private and **never put it in git**.

1. Plug in the pod. Find its port in Device Manager under "Ports (COM & LPT)",
   for example `COM5`. The pod enters download mode by itself over USB.
2. Read the whole 32 MB flash:
   ```powershell
   python -m esptool --chip esp32s3 -p COM5 read-flash 0 0x2000000 triviapod_backup_32MB.bin
   ```
3. Write down its SHA-256 and store the file and the number somewhere safe
   (two places):
   ```powershell
   Get-FileHash triviapod_backup_32MB.bin -Algorithm SHA256
   ```
4. **Check your pod's partition table matches the one MiniMux expects.** Read
   it from the backup:
   ```powershell
   python -m esptool --chip esp32s3 -p COM5 read-flash 0x8000 0xC00 stock_partitions.bin
   ```
   The stock layout MiniMux was made for has: `nvs` at 0x9000, `otadata` at
   0xE000, a 3.5 MB `recovery` app at 0x10000, a 15 MB `app0` at 0x390000 and
   `spiffs` at 0x1290000. **If yours differs, stop and ask in an issue**, because
   the dual-boot layout in `pod/partitions_dualboot.csv` assumes the stock one.

To go back to stock later: write the backup back with
`python -m esptool --chip esp32s3 -p COM5 write-flash 0 triviapod_backup_32MB.bin`.

## 6. Deploy the brain (Cloudflare)

All commands run in `workers\pod-assistant`.

```powershell
cd workers\pod-assistant
```

1. **Create the storage** and note the ids it prints:
   ```powershell
   wrangler d1 create pod-memory
   wrangler kv namespace create POD_KV
   wrangler vectorize create pod-facts --dimensions=1024 --metric=cosine
   ```
2. **Open `wrangler.toml`** and fill in the `YOUR_...` placeholders:
   - `account_id`: from the Cloudflare dashboard. Open **Compute, Workers & Pages**;
     the **Account details** panel on the right shows your Account ID and your
     workers.dev subdomain (blacked out here). The subdomain is the part in your
     Worker's address, `pod-assistant.<subdomain>.workers.dev`.

     <img src="images/cloudflare-account-id.png" alt="The Account details panel on Cloudflare's Workers and Pages page, with the Account ID and subdomain hidden" width="300">
   - the D1 `database_id` and the KV `id` from the previous commands.
   - under `[vars]`: `OWNER_NAME`, `OWNER_ABOUT`, `OWNER_PLACE`, `OWNER_LANGUAGES`
     and `TIMEZONE` (an IANA name like `America/New_York`; daylight saving is
     handled). The assistant uses these to know who you are.
   - `PUBLIC_BASE` after your first deploy (it is your Worker's address).
   - leave `FEED_URL` empty unless you have your own data feed
     (see "Your own data", below).
3. **Create the tables:**
   ```powershell
   wrangler d1 migrations apply pod-memory --remote
   ```
4. **Set the two secrets.** First make the device token (a random string). This
   prints one; copy it, because the pod needs the same one in step 7:
   ```powershell
   node -e "console.log(require('crypto').randomBytes(24).toString('hex'))"
   ```
   Then set the secrets. Wrangler asks you to paste each value, and nothing is
   stored in the repo:
   ```powershell
   wrangler secret put POD_TOKEN
   wrangler secret put OPENROUTER_API_KEY
   ```
   `POD_TOKEN` is the token you just made; `OPENROUTER_API_KEY` is your OpenRouter key.
5. **Deploy:**
   ```powershell
   wrangler deploy
   ```
   It prints an address like `https://pod-assistant.YOUR-ACCOUNT.workers.dev`.
   Put it in `PUBLIC_BASE` if you have not, and deploy once more.
6. **Check it:** open `https://pod-assistant.YOUR-ACCOUNT.workers.dev/health` in a
   browser. You should see `"ok":true` and `"brain":true`. If `brain` is false the
   OpenRouter key is missing. The model names after it can differ from this
   example; that is normal.

   <img src="images/cloudflare-health.png" alt="The brain's health page showing ok true and brain true" width="700">

## 7. Flash the pod

### 7a. Set your values

- `pod\src\Secrets.h`: copy `Secrets.example.h` to `Secrets.h` and put the **same
  token** as `POD_TOKEN` in step 6. This file is never committed.
- `pod\src\Settings.h`: set `MINIMUX_BRAIN` to your Worker address (no slash at the
  end) and `kTimeZone` to your time zone as a POSIX string (examples are in the
  file; `"UTC0"` is the default). Keep `kFeedUrl = ""` and `kPageRisk`/`kPageSolar`
  `false` unless you have a feed.

### 7b. Build

```powershell
cd pod
python -m platformio run -e pod
```

The first build downloads about 2 GB and rebuilds the core libraries, which takes
**about an hour**. It also usually **stops once** with
`IncompatiblePlatform: ... PlatformIO Core v6.2.0-post.1`. That is a known quirk:
**run the same command again** and it finishes. Later builds take a few minutes.

If you see `tool-esptoolpy ... does not appear to be a Python project`, the tool
installer ran outside PowerShell. Delete the half-installed folder
`C:\pio-minimux\packages\tool-esptoolpy` and build again from PowerShell.

The result is `pod\.pio\build\pod\firmware.bin` (about 2.4 MB; it must stay under
3,670,016 bytes) and `pod\.pio\build\pod\partitions.bin`.

### 7c. First-time dual boot **(works for the author; not yet tried by anyone else)**

MiniMux lives next to the trivia game: turn the pod on and you get MiniMux; hold
the **green button** while turning it on, or pick "Play Trivia" in the menu, and
you get the game. This needs three writes, **in this order**, checking after each.
Never run a plain `platformio run -t upload`: it would replace the bootloader.

Replace `COM5` with your port.

1. **The partition table** (the game keeps working after this):
   ```powershell
   python -m esptool --chip esp32s3 -p COM5 write-flash 0x8000 .pio\build\pod\partitions.bin
   ```
   Restart the pod and check the trivia game still plays.
2. **MiniMux itself** into its slot, then verify:
   ```powershell
   python -m esptool --chip esp32s3 -p COM5 write-flash 0x10000 .pio\build\pod\firmware.bin
   python -m esptool --chip esp32s3 -p COM5 verify-flash 0x10000 .pio\build\pod\firmware.bin
   ```
   The stock bootloader ignores this slot, so the game still starts.
3. **The dual-boot bootloader** at address 0. A ready-built copy is in the repo:
   `pod\bootloader\bootloader.bin` (22,048 bytes). It was built from `pod\bootloader`
   with **ESP-IDF v4.4.7** (the same version as the stock game) and is the one that runs on
   the author's pod. Check that your copy is intact first; the SHA-256 must be
   `4ebc1b7ea6a6fa78796edf42b6dac44cbfc1619b727ca46abdd00d76bad1face`:
   ```powershell
   Get-FileHash pod\bootloader\bootloader.bin -Algorithm SHA256
   python -m esptool --chip esp32s3 -p COM5 write-flash 0x0 pod\bootloader\bootloader.bin
   ```
   (If you would rather build it yourself, `pod\README.md` shows how.)
   Turn the pod off and on: you should see MiniMux. Hold green while turning it
   on: you should get the trivia game.

A broken MiniMux image can never stop the pod from booting: the bootloader falls
back to the game. If the bootloader itself goes wrong, the pod's USB download
mode still works and you can write the stock first 64 KB back from your backup
(`write-flash 0 backup.bin` writes it all).

### 7d. Updating later

After the first time, update **only** MiniMux's slot:

```powershell
python -m esptool --chip esp32s3 -p COM5 --after hard-reset write-flash 0x10000 .pio\build\pod\firmware.bin
```

## 8. The phone app

1. In `android\PocketLink`, copy `minimux.example.properties` to
   `minimux.properties` and set:
   - `brainUrl`: your Worker address, the same as in `Settings.h`
   - `applicationId`: your own id, like `com.yourname.minimux`
   - leave `feedUrl` empty unless you have a feed.
2. Build the app. Easiest: open the `android\PocketLink` folder in Android Studio
   and press Run with your phone plugged in (USB debugging on). From a command
   line: `.\gradlew.bat assembleDebug` (needs JDK 17 and the Android SDK), then
   install `app\build\outputs\apk\debug\app-debug.apk` on the phone.
3. Allow what the app asks for. Android asks for Bluetooth and notifications. The
   app's own setup guide then offers two more permissions, **Run in the
   background** (keeps the link alive with the screen off) and **Reminders on time**
   (exact alarms). Say yes to both: without them the link drops when the screen
   turns off.

   <img src="images/app-keep-it-running.png" alt="The app's Keep it running setup page with two permission buttons" width="260">
4. **Pair:** on the pod, swipe up for the menu, open **Connections**, tap
   **Pair a phone** (open for 2 minutes). The pod shows a 6-digit code; type it
   into MiniMux Link when Android asks. The app's own pairing page repeats these
   steps (Settings, then Pairing help):

   <img src="images/app-pair-with-your-pod.png" alt="The app's Pair with your pod page" width="260">
5. **Check it:** when it works, the app's Home shows "Connected to your pod" with
   the pod's battery, and Settings shows how the pod connects (Phone, Both or
   Wi-Fi). Both is a good default: the phone first, the pod's saved Wi-Fi when the
   phone is away.

   <img src="images/app-home.png" alt="The app's Home screen: Connected to your pod, Pod 79%, Phone + Wi-Fi" width="260">
   &nbsp;
   <img src="images/app-settings.png" alt="The app's Settings screen" width="260">

**Known problems in this version of the app** (fixed by the author, not in this repo yet):
- If you switch the phone's Bluetooth off, the app can keep saying "Connected to your pod",
  and it does not reconnect when Bluetooth comes back. Fix: force-stop and reopen the app.
- Reminder alarms are lost when the phone restarts or the app is updated. They come back
  at the next sync (within about 5 minutes), but they may ring late until then.
- On the first run, the setup guide's headings are dark gray text on a dark background.
  The words are the same as in the screenshot above, just hard to read.

## 9. Your first question

Go to the robot face, **hold the screen**, say "what time is it?", let go. It
should answer on screen and out loud. Then try "remember that my favorite color
is green" and, a minute later, "what is my favorite color?".

If it answers "My brain did not answer", see Troubleshooting.

## 10. Optional extras

None of these are needed for a working MiniMux. Each one **works for the author**;
what nobody else has tried yet is following the steps below from a fresh account,
so tell us where they were unclear. Google's and GitHub's pages change their
wording from time to time, so if a button is called something else, look for the
closest one.

### 10a. Your own data (a price, a number, anything)

The brain accepts a feed that returns:

```json
{"lines": ["Bitcoin price: $96,400", "Home solar: 2.8 kW"]}
```

Up to 30 lines, each one a short fact the assistant can use when you ask. Host it
anywhere that serves JSON over https. Put its address in `FEED_URL` and a short
description in `FEED_LABEL` (both in `workers\pod-assistant\wrangler.toml`), then
`wrangler deploy` again. A dedicated page on the pod that shows a feed is planned
and not built yet.

### 10b. Google calendar, tasks and mail

What it can do: read your calendars, add an event **only after you say yes**,
read and search mail, and save a Gmail **draft** (it can never send: the send
permission is not requested). It also keeps a Google Tasks list called "MiniMux"
in step with your to-dos. Mail text is treated as data, never as instructions.

1. **Create a Google Cloud project in "Personal mode."** In Google Cloud Console,
   open the Auth Platform setup and choose Personal mode (the page is at
   `console.cloud.google.com/auth/overview/personal` at the time of writing). Personal mode
   means only your own account can sign in, with no app review and no 7-day token
   expiry. You choose it once, when the project is created.
2. **Turn on three APIs** in that project: Gmail API, Google Calendar API and
   Google Tasks API.
3. **Create an OAuth client** of type *Web application* with this authorized
   redirect address (your own Worker address):
   ```
   https://pod-assistant.YOUR-ACCOUNT.workers.dev/google/callback
   ```
   Google shows the client **secret only once**: copy it now.
4. **Give the brain the settings.** Put the Client ID (it is public) in
   `GOOGLE_CLIENT_ID` in `wrangler.toml`. Make the lock key, which must be exactly
   32 random bytes in base64, and set both secrets:
   ```powershell
   node -e "console.log(require('crypto').randomBytes(32).toString('base64'))"
   wrangler secret put GOOGLE_CLIENT_SECRET
   wrangler secret put GOOGLE_TOKEN_KEY
   wrangler deploy
   ```
   `GOOGLE_CLIENT_SECRET` is the secret from step 3; `GOOGLE_TOKEN_KEY` is the
   base64 line the first command printed. The brain uses the key to keep your
   Google sign-in encrypted on Cloudflare.
5. **Sign in once.** Ask the brain for a one-time link (valid 10 minutes), using
   your device token, then open the link it returns in your browser and approve:
   ```powershell
   curl.exe -X POST -H "x-pod-token: YOUR_DEVICE_TOKEN" https://pod-assistant.YOUR-ACCOUNT.workers.dev/google/link
   ```
   The answer is `{"url": "...", "expiresInMin": 10}`. Open that `url`. You should
   see "Google connected." Check any time with `GET /google/status`, and undo it
   with `POST /google/disconnect` (same header).
6. Try it: "what is on my calendar tomorrow?" or "add lunch with Ana on Friday at
   1." It reads the event back and waits for your yes before adding it.

Google ends access after you change your Google password or leave the sign-in
unused for 6 months. When Google questions stop working, check
`GET /google/status` and repeat step 5.

### 10c. Claude connector (let Claude read and write the same memory)

This lets Claude (claude.ai, the phone app, Claude Code) use MiniMux's memory and
to-dos through a small Worker, `workers\pod-mcp`. Only **your** GitHub account can
sign in.

1. **Make a GitHub OAuth app:** GitHub, Settings, Developer settings, OAuth Apps,
   New OAuth App. Homepage URL: `https://pod-mcp.YOUR-ACCOUNT.workers.dev`.
   Authorization callback URL: `https://pod-mcp.YOUR-ACCOUNT.workers.dev/callback`.
   Copy the Client ID and generate a client secret.
2. **Find your numeric GitHub id** (a name can change hands; the number never does):
   ```powershell
   curl.exe https://api.github.com/users/YOUR-GITHUB-NAME
   ```
   Look for `"id": 12345678`.
3. **Create its own sign-in storage** and fill in `workers\pod-mcp\wrangler.toml`:
   ```powershell
   cd workers\pod-mcp
   wrangler kv namespace create OAUTH_KV
   ```
   Put the printed id under `OAUTH_KV`; put the **same** D1 `database_id` and
   Vectorize index name you used for the brain (it shares the memory); fill in
   `account_id`, your name, place and time zone as in step 6, `PUBLIC_BASE`
   (`https://pod-mcp.YOUR-ACCOUNT.workers.dev`), `GITHUB_CLIENT_ID` and
   `ALLOWED_GITHUB_ID`.
4. **Install, set the secret, deploy:**
   ```powershell
   npm ci
   wrangler secret put GITHUB_CLIENT_SECRET
   wrangler deploy
   ```
5. **Add it in Claude:** Settings, Connectors, add a custom connector, with the
   address `https://pod-mcp.YOUR-ACCOUNT.workers.dev/mcp`. Sign in with GitHub when
   asked. Try: "what to-dos does MiniMux have?"

Anything Claude writes that would change or forget an important fact waits for
your approval in the phone app first.

## 11. Costs

| Item | Per month |
|---|---|
| Cloudflare Workers, D1, KV, Vectorize | free for light use; the Workers Paid plan is $5 if you outgrow the free limits |
| AI answers and the voice (OpenRouter), 30 to 60 minutes of talking a day | about $1 to $3 |
| Memory (embeddings, extraction) | under $1 |
| Google, Claude connector | $0 |

Free-plan limits worth knowing: Workers AI has a small daily allowance (the
natural voice and meaning search use it; when it runs out they fall back to
cheaper paths), and KV allows 1,000 writes a day across your whole account. MiniMux
keeps its spend counters in D1 so it does not eat the KV allowance.

The brain stops at the daily limits in `wrangler.toml` (`DAILY_ASKS`, `DAILY_USD`).

## 12. Troubleshooting

| Symptom | Likely cause and fix |
|---|---|
| First build stops with `IncompatiblePlatform` | Known quirk. Run the same build command again. |
| `does not appear to be a Python project` (tool-esptoolpy) | You are not in PowerShell. Delete `<tool folder>\packages\tool-esptoolpy` and build again from PowerShell. |
| Build refuses a path | The path has a space. Use a space-free folder. |
| You changed `custom_sdkconfig` but nothing changed | PlatformIO silently kept the old settings. Rename `pod\sdkconfig.pod` and `pod\sdkconfig.defaults` (both generated), build again (about 25 minutes plus one re-run), then check `<core_dir>\packages\framework-arduinoespressif32-libs\esp32s3\sdkconfig` shows your lines (for example `CONFIG_PM_ENABLE=y`, not `# CONFIG_PM_ENABLE is not set`). |
| `PLATFORMIO_CORE_DIR` is set | It overrides the project's tool folder. Remove it (step 3.6). |
| Build stops with "Secrets.h is missing" | Do step 7a. |
| "My brain did not answer" | The token in `Secrets.h` differs from the Worker's `POD_TOKEN`, or the Worker address is wrong, or `/health` shows `brain:false`. |
| The pod answers but the phone is not used | Pair again (step 8.4); check Bluetooth and the app's permissions. |
| The pod does not boot MiniMux after step 7c | Hold green while powering on to get the game, then repeat the steps in order; if stuck, restore from your backup. |
| Battery drains with the screen off | Known work in progress. Do not leave the `pod-dev` build on the pod: it keeps Wi-Fi on. |

## 13. Going back to stock

Write your backup back: `python -m esptool --chip esp32s3 -p COM5 write-flash 0 triviapod_backup_32MB.bin`.
This restores the game, its data and your Wi-Fi settings exactly as they were.
