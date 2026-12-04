#pragma once

// The part of the pod that is YOURS: where your brain lives, where you live,
// and which pages it shows. Change this file (and nothing else) to make your
// own MiniMux. Nothing secret lives here: the flash of this device can be read
// back over USB. The secret token is in src/Secrets.h (see pod/README.md).
//
// (Public repo plan, the design notes, 2026-11-29: everything that
// used to be written into the code for one owner is here.)

namespace cfg {

// ---- your brain (the pod-assistant Worker you deployed on Cloudflare) ------
// Its address, no slash at the end. The phone app has the same address in
// android/PocketLink/minimux.properties: keep the two the same.
#define MINIMUX_BRAIN "https://pod-assistant.YOUR-ACCOUNT.workers.dev"
constexpr const char* kBrainUrl = MINIMUX_BRAIN;
constexpr const char* kBrainUrlAlerts = MINIMUX_BRAIN "/dashboard-alerts";
// POST a WAV (or {"text":..}) with the x-pod-token header from Secrets.h.
constexpr const char* kAskUrl = MINIMUX_BRAIN "/ask";
// The natural voice (Kokoro through the Worker, ~$0.0002 an answer): raw
// 16-bit PCM streamed back. Wi-Fi only for now (the phone link carries at
// most 64 KB per answer); the robot voice stays the fallback.
constexpr const char* kSpeakUrl = MINIMUX_BRAIN "/speak";
// Reminders: GET <url>due?take=1 (the pod on Wi-Fi, no phone),
// POST <url><id>/done | <id>/snooze {"minutes":60}
constexpr const char* kTodosUrl = MINIMUX_BRAIN "/todos/";
constexpr bool kNaturalVoice = true;

// ---- your dashboard feed (optional) -----------------------------------------
// A web address the pod reads every 5 minutes for its Risk and Solar pages.
// "" = no feed: the pod then has the robot face, the assistant, to-dos and
// reminders and a clock, and no Risk or Solar page. The format is the
// the dashboard feed "/risk/device" JSON (see Data.h); a generic feed is planned.
constexpr const char* kFeedUrl = "";
constexpr bool kHasFeed = kFeedUrl[0] != 0;
// Which feed pages to show (only with a feed).
constexpr bool kPageRisk = false;
constexpr bool kPageSolar = false;

// ---- where you live ---------------------------------------------------------
// The pod's clock: a POSIX time zone string (daylight saving included), for
// example "AST4" (local, UTC-4, none), "EST5EDT,M3.2.0,M11.1.0"
// (New York), "CET-1CEST,M3.5.0,M10.5.0/3" (Madrid), "UTC0".
// The brain's own zone is the TIMEZONE setting in its wrangler.toml.
constexpr const char* kTimeZone = "UTC0";

}  // namespace cfg
