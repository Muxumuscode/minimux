#pragma once

#include <cstdint>

#include "Settings.h"  // addresses, time zone and pages: the part that is yours

// MiniMux settings. Nothing secret lives here (or anywhere on the
// pod): the flash of this device can be read back over USB.
namespace cfg {

// Longest question the robot records (16 kHz mono in PSRAM, 32 KB per second).
constexpr uint32_t kMaxRecordMs = 15000;
// A press shorter than this is a tap or a swipe, not "hold to talk".
constexpr uint32_t kTalkHoldMs = 280;
// The robot screen keeps the radio up this long so questions go out at once.
constexpr uint32_t kRobotWifiMs = 3UL * 60UL * 1000UL;
// After an answer, the robot shows it this long, then goes back to idle.
constexpr uint32_t kAnswerShowMs = 45000;

// Poll every 5 minutes. The radio is on only while a fetch runs.
constexpr uint32_t kPollMs = 5UL * 60UL * 1000UL;
// With the screen off: refresh every 30 minutes instead (still catches a new
// risk band and buzzes), and the main loop checks input every 50 ms (battery
// sleep, 2026-11-29; it was every 10 ms).
constexpr uint32_t kOffPollMs = 30UL * 60UL * 1000UL;
constexpr uint32_t kOffLoopMs = 50;
// Link sleep (2026-12-01): with the screen off on battery, the phone link (Bluetooth)
// keeps the chip from sleeping (measured: about 7 %/h with the link, 2.7 %/h without).
// So the pod turns its Bluetooth off after the screen has been off this long, and
// wakes it for the 30-minute refresh (waiting up to kCheckinMs for the phone) or on
// any touch or button. On USB nothing rests.
constexpr uint32_t kLinkRestAfterMs = 2UL * 60UL * 1000UL;
constexpr uint32_t kCheckinMs = 45UL * 1000UL;
// Deep sleep (2026-12-02): after the screen has been off this long on battery (and the pod is
// idle: no question, no pairing, no setup, no reminder, no check-in), the chip goes into deep
// sleep: nothing runs, the phone link and Wi-Fi are off. The blue or green button wakes it with a
// restart of 2-3 s (the red button and the touch screen cannot wake a sleeping chip on this board).
// Reminders only reach the phone's own notification while it sleeps; the next wake refreshes the
// dashboard at once. This is the default: Menu > Deep sleep changes it (10 min, 30 min, 1 h, 2 h, never)
// and the choice is saved on the pod. Measured before: link sleep alone 4.6 %/h (12.3 h).
constexpr uint32_t kDeepSleepAfterMs = 30UL * 60UL * 1000UL;
// The battery log (typed "b" over USB prints it): one entry every 10 minutes.
constexpr uint32_t kBatLogMs = 10UL * 60UL * 1000UL;
// After a failed fetch, try again sooner.
constexpr uint32_t kRetryMs = 60UL * 1000UL;
// Each saved network gets this long to connect.
constexpr uint32_t kConnectMs = 12000;

// Staleness rules, the same as the desk display (the design notes):
// risk data is stale when now - chk > 6.5 h; solar is stale when it is on and
// now - t > 30 min.
constexpr int64_t kRiskStaleS = 6L * 3600L + 30L * 60L;
constexpr int64_t kSolarStaleS = 30L * 60L;

// Screen light: dims at half of this, turns off at this (AMOLED burn-in and
// battery). Any touch or button turns it back on.
constexpr uint32_t kLightUsbMs = 10UL * 60UL * 1000UL;
constexpr uint32_t kLightBatteryMs = 60UL * 1000UL;

constexpr int kMaxNetworks = 3;

}  // namespace cfg