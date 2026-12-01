#pragma once

#include <cstdint>

// Dual boot (the design notes). The custom bootloader
// (pod/bootloader) boots Pocket by default; this asks it to boot the stock
// TriviaPOD firmware until the next power-off.
//
// Contract with the bootloader (keep both sides in sync):
//   RTC_CNTL_STORE0 (marked "Reserved" in ESP-IDF v4.4 and v5) survives
//   software/watchdog restarts and clears at power-on.
//   PMM_TRIVIA in it on a non-power-on reset -> boot app0 (TriviaPOD).
//   The bootloader writes PMM_POCKET when it boots Pocket.
namespace bootswitch {

constexpr uint32_t kTrivia = 0x504D5431u;  // "PMT1"
constexpr uint32_t kPocket = 0x504D5030u;  // "PMP0"

// True when this boot came through the dual-boot bootloader.
bool dualBootActive();

// Sets the register and restarts. Returns false (and does not restart) when
// the dual-boot bootloader is not installed.
bool playTriviaOnce();

}  // namespace bootswitch