#pragma once

#include <cstddef>
#include <cstdint>

// The phone link (Phase 7): a Bluetooth Low Energy service the "Pocket Link"
// Android app connects to. The app is a relay: the pod asks it to call one of
// our two Workers ("device" or "ask"), the app makes the HTTPS call and sends
// the answer back. Protocol v2: the design notes, Phase 7
// and 7b.
namespace phone {

void begin();
// Call from the main loop: deferred work (refusing a phone that pairs outside
// the pairing window, a forget the app asked for, the status notification).
void loop();

bool connected();  // a phone is connected (maybe not paired yet)
// Battery sleep (2026-11-29): with the screen off the pod asks the phone for
// a slow link (100-200 ms between radio check-ins), back to quick on waking.
void lowPower(bool on);
// Link sleep (2026-12-01): on = the radio is off (no advertising, the phone is
// dropped, the bond is kept); off = back on, and the phone reconnects by itself
// within a few seconds. Used with the screen off on battery.
void rest(bool on);
bool isResting();
// Paired, encrypted, and the phone says it has internet: requests can go.
bool ready();
bool secure();       // paired and encrypted (the phone may still be offline)
int phoneBattery();  // the phone's battery %, -1 = unknown
bool bonded();       // a phone is paired with this pod (even if away)

// Phase 7b: "Wi-Fi only" turns the link off (no advertising, the phone is
// dropped; the bond is kept, so switching back needs no new code).
void setEnabled(bool on);
bool enabled();

// New phones can pair only while this window is open (Connections > "Pair a
// new phone"). A phone that already paired reconnects any time.
void openPairing(uint32_t ms);
void closePairing();
uint32_t pairingLeftMs();  // 0 = closed

// Pairing: the 6-digit code to show on the pod while a phone pairs (0 = none).
uint32_t pairingCode();

// What the pod tells the app (status characteristic): battery, USB, and the
// connection mode ("both", "phone", "wifi"). Cheap to call often: it only
// notifies on a change, or every 5 minutes.
void setStatus(int battery, bool usb, const char* mode);
// The app asked for a mode (0 both, 1 phone only, 2 Wi-Fi only); -1 = none.
int takeModeRequest();

// Phase 2b: a reminder the app says is due now (id > 0, and its text), once.
bool takeReminder(int* id, char* text, size_t cap);
// A reminder the app closed (Done or Snooze on the phone), or 0.
int takeReminderOff();

// Sends a request through the phone and waits for the answer (call from the
// network task, never the main loop). worker: "device" or "ask", or
// "todo/<id>/<done|snooze|taken>" (Phase 2b); ct: the
// body's content type ("" for a GET). On success returns the HTTP status and
// *out (malloc'ed, zero-terminated; the caller frees it) with *outLen; -1 when
// the link failed or timed out.
int request(const char* worker, const char* ct, const uint8_t* body, size_t len, uint32_t timeoutMs, char** out,
            size_t* outLen);

// Protocol v3 (2026-11-25): a streamed answer. The app sends a header with
// "stream":true, then body frames as the data arrives (the natural voice:
// one self-contained 16 kHz IMA ADPCM block per frame), then end. onData gets
// each frame's payload on the Bluetooth task, as it comes. Returns the HTTP
// status once the stream ended, or -1 (link lost, or 10 s without a frame).
// worker "speak" needs a Pocket Link app from 2026-11-25 or later; an older
// app answers 403.
using StreamFn = void (*)(const uint8_t* data, size_t n);

// A request whose body is still being made (2026-11-27, faster answers): the
// recording goes to the phone while he talks. src() is called again and
// again and gives the body so far; done = it is complete; cancel = give up
// without sending the end (the app drops it when the next request starts).
// The header says "len": -1. Returns like request(), or -2 when cancelled.
struct LiveBody {
  const uint8_t* data;
  size_t avail;
  bool done;
  bool cancel;
};
using LiveFn = LiveBody (*)();
int requestLive(const char* worker, const char* ct, LiveFn src, uint32_t timeoutMs, char** out, size_t* outLen);
int requestStream(const char* worker, const char* ct, const uint8_t* body, size_t len, uint32_t timeoutMs,
                  StreamFn onData);

// Removes every bonded phone and drops the link (a phone must pair again,
// inside a pairing window).
void forget();

}  // namespace phone