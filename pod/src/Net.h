#pragma once

#include <cstddef>
#include <atomic>
#include <cstdint>

#include "Data.h"

// All network work runs on its own FreeRTOS task, so the screen keeps
// animating while the radio connects, fetches the dashboard or waits for the
// assistant. The main loop starts a job and polls for its result.
//
// The radio is on only while a job runs, plus while keepAwake() holds it
// (the robot screen keeps it up so a question goes out without a 3 s connect).
namespace net {

enum class State : uint8_t { Idle, Busy, Done };

// The robot's spending, from the Worker (Phase 3): local day, ISO
// week, month, year and all time.
struct Spend {
  int asks = 0, free = 0;
  float usd = 0;
};
struct Totals {
  bool valid = false;
  Spend day, week, month, year, total;
};

struct AskResult {
  Totals totals;          // sent with answers and with most errors
  bool ok = false;
  char reply[700] = "";   // what the robot shows
  char heard[200] = "";   // what the assistant understood
  char lang[4] = "en";    // "en" or "es"
  bool spoken = false;    // voice::render() produced speech for the reply
  char model[48] = "";
  float cost = 0;         // USD, as reported by OpenRouter
};

void begin(bool devKeepWifi);

// How the pod reaches the internet (Phase 7b). Both: the phone when linked,
// else saved Wi-Fi. PhoneOnly: Wi-Fi never turns on. WifiOnly: the phone
// link is off (main also calls phone::setEnabled(false)).
enum class Route : uint8_t { Both, PhoneOnly, WifiOnly };
void setRoute(Route r);
Route route();
const char* routeKey(Route r);  // "both", "phone", "wifi"

// What carries requests right now, and what carried the last good update.
enum class Via : uint8_t { None, Phone, Wifi };
Via now();
Via lastVia();

State state();
// The radio is connected (any job or keep-awake).
bool online();

// Fetch /risk/device. On Done: fetchOk(), snapshot() and error().
bool startFetch();
bool fetchOk();
const Snapshot& snapshot();
const char* error();  // plain-language failure reason

// Ask the assistant. Pass 16 kHz mono samples (the recording) or, for tests,
// a typed question with samples = nullptr. The samples must stay valid until
// Done. On Done: ask() (ok or not; error() says why).
bool startAsk(const int16_t* samples, size_t count, const char* typed);

// A live question through the phone (2026-11-27, faster answers): the
// recording goes out while he talks. startLiveAsk() when the recording starts
// (true only when the phone carries questions and nothing else is running);
// the task reads samples[0..*count) as they grow. finishLiveAsk(true) when he
// lets go: the answer then arrives like startAsk()'s; false drops it.
bool startLiveAsk(const int16_t* samples, const std::atomic<size_t>* count);
void finishLiveAsk(bool send);
const AskResult& ask();

// Call after reading a Done result.
void clear();

// Phase 2b reminders. With the phone linked, the app sends them (phone::
// takeReminder). Without it, each Wi-Fi dashboard update also asks the brain
// for reminders that are due: they come out here, once each.
bool takeReminder(int* id, char* text, size_t cap);
// Done (true) or snooze 1 hour (false), sent in the background through the
// phone or Wi-Fi; it waits while the pod is offline (until a restart).
void todoAction(int id, bool done);
// The phone or Wi-Fi could carry it right now (for the "Done" toast).
bool canSendNow();
// A reminder closed elsewhere: drop it if it is still waiting to show.
void dropReminder(int id);

// Keep the radio connected until millis() reaches `untilMs` (0 = drop it now).
void keepAwake(uint32_t untilMs);

// Hand the radio to the Wi-Fi setup page: the task stops connecting and
// switching the radio off, and a running connect gives up. Returns true once
// the task has let go of the radio (false after timeoutMs). resume() ends it.
bool pauseForSetup(uint32_t timeoutMs);
void resume();

}  // namespace net