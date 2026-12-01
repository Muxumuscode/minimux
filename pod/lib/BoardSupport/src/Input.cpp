#include "Input.h"

#include <Logging.h>
#include <M5Unified.h>

#include <algorithm>
#include <cstdlib>

namespace board {

namespace {

constexpr const char* TAG = "INPUT";
constexpr int kSwipeMin = 60;
constexpr uint32_t kRepeatMs = 110;
// A tap: the finger moves at most kTapSlop px and lifts within kTapMaxMs.
constexpr int kTapSlop = 25;
constexpr uint32_t kTapMaxMs = 800;
// A hold: the finger stays within kTapSlop for kHoldMs.
constexpr uint32_t kHoldMs = 500;

// The M5PM1 click events miss double clicks, so poll() counts the clicks from the button state register.
constexpr uint32_t kPm1Freq = 100000;
constexpr uint8_t kBtnStatus = 0x48, kBtnPressed = 0x01, kBtnFlag = 0x80;
constexpr uint8_t kBtnCfg2 = 0x4A, kDoubleOffDisable = 0x01;
constexpr uint32_t kClickGapMs = 350;
constexpr uint32_t kClickMaxMs = 800;

// Returns the number of clicks of a finished click series, or 0.
int redClicks() {
  static bool down = false;
  static uint32_t pressMs = 0, releaseMs = 0;
  static int clicks = 0;
  const uint8_t s = M5.In_I2C.readRegister8(m5::M5PM1_Class::DEFAULT_ADDRESS, kBtnStatus, kPm1Freq);
  const uint32_t ms = millis();
  const bool pressed = s & kBtnPressed;
  if (pressed && !down) pressMs = ms;
  // The flag catches a press that starts and ends between two reads.
  if ((!pressed && down && ms - pressMs <= kClickMaxMs) || (!pressed && !down && (s & kBtnFlag))) {
    ++clicks;
    releaseMs = ms;
  }
  down = pressed;
  if (down || clicks == 0 || ms - releaseMs < kClickGapMs) return 0;
  const int n = clicks;
  clicks = 0;
  return n;
}

}  // namespace

void beginInput() {
  // By default the M5PM1 powers the device off on a double click.
  // MiniMux change (upstream Papwick SETS DOUBLE_OFF_DIS for its own
  // "Power off?" menu): keep the factory behaviour, and restore it if anything
  // disabled it. The M5PM1 keeps this bit for as long as the battery powers
  // it, so disabling it here also disabled double-click power-off in the
  // stock TriviaPOD firmware on the dual-boot pod.
  const uint8_t cfg = M5.In_I2C.readRegister8(m5::M5PM1_Class::DEFAULT_ADDRESS, kBtnCfg2, kPm1Freq);
  if ((cfg & kDoubleOffDisable) &&
      !M5.In_I2C.writeRegister8(m5::M5PM1_Class::DEFAULT_ADDRESS, kBtnCfg2,
                                static_cast<uint8_t>(cfg & ~kDoubleOffDisable), kPm1Freq)) {
    LOG_ERR(TAG, "Red button setup failed");
  }
  // Drop the press that powered the device on. Else poll() reads it as a click.
  M5.In_I2C.readRegister8(m5::M5PM1_Class::DEFAULT_ADDRESS, kBtnStatus, kPm1Freq);
}

bool Input::any() const {
  return tap || hold || repeat || swipeLeft || swipeRight || swipeUp || swipeDown || blue || green || red || redDouble;
}

Input poll() {
  // The touch being followed: where and when it went down, how far it strayed.
  static bool down = false, held = false;
  static int downX = 0, downY = 0, lastX = 0, lastY = 0, stray = 0;
  static uint32_t downMs = 0, lastRepeat = 0, seenMs = 0;  // seenMs: the last poll that saw the finger
  Input in;
  const auto t = M5.Touch.getDetail();
  const uint32_t ms = millis();
  const bool pressed = t.isPressed();
  if (pressed) {
    if (!down) {
      down = true;
      held = false;
      downX = lastX = t.x;
      downY = lastY = t.y;
      downMs = ms;
      stray = 0;
    }
    lastX = t.x;
    lastY = t.y;
    seenMs = ms;
    stray = std::max(stray, std::max(std::abs(lastX - downX), std::abs(lastY - downY)));
    in.pressed = true;
    in.px = lastX;
    in.py = lastY;
    in.startX = downX;
    in.startY = downY;
    if (!held && stray <= kTapSlop && ms - downMs >= kHoldMs) {
      held = true;
      in.hold = true;
      in.x = downX;
      in.y = downY;
      lastRepeat = ms;
    } else if (held && ms - lastRepeat >= kRepeatMs) {
      in.repeat = true;
      in.x = lastX;
      in.y = lastY;
      lastRepeat = ms;
    }
  } else if (down) {
    // The finger lifted: a tap, a swipe, or nothing.
    down = false;
    const int dx = lastX - downX, dy = lastY - downY;
    in.distance = std::max(std::abs(dx), std::abs(dy));
    in.startX = downX;
    in.startY = downY;
    // timed to the last poll that saw the finger: a slow frame in between
    // must not turn a tap into nothing
    if (!held && stray <= kTapSlop && seenMs - downMs <= kTapMaxMs) {
      in.tap = true;
      in.x = downX;
      in.y = downY;
    } else if (in.distance >= kSwipeMin) {
      if (std::abs(dx) > std::abs(dy)) {
        in.swipeLeft = dx < 0;
        in.swipeRight = dx > 0;
      } else {
        in.swipeUp = dy < 0;
        in.swipeDown = dy > 0;
      }
    }
  }
  in.blue = M5.BtnA.wasPressed();
  in.green = M5.BtnB.wasPressed();
  in.greenDown = M5.BtnB.isPressed();
  const int clicks = redClicks();
  in.red = clicks == 1;
  in.redDouble = clicks >= 2;

  if (in.tap) LOG_DBG(TAG, "Tap %d,%d", in.x, in.y);
  if (in.hold) LOG_DBG(TAG, "Hold %d,%d", in.x, in.y);
  if (in.swipeLeft || in.swipeRight || in.swipeUp || in.swipeDown) {
    LOG_DBG(TAG, "Swipe %s", in.swipeLeft ? "left" : in.swipeRight ? "right" : in.swipeUp ? "up" : "down");
  }
  if (in.blue || in.green) LOG_DBG(TAG, "Button %s", in.blue ? "blue" : "green");
  if (in.red || in.redDouble) LOG_DBG(TAG, "Power %s", in.redDouble ? "double click" : "click");
  return in;
}

}  // namespace board