#pragma once

namespace board {

// The input events of one loop. The touch events carry their point in x and y.
// poll() decides taps and swipes itself, from where the finger went down and
// where it lifted: M5Unified's own click needs the finger to stay within 8 px
// and lift within 500 ms, which a real fingertip often misses (2026-11-24,
// the design notes).
struct Input {
  // A short touch that barely moved. x, y = where the finger went down.
  bool tap = false;
  // The touch stayed still past the hold time. Comes once per touch; that
  // touch then gives no tap.
  bool hold = false;
  // The touch stays held after the hold time. Comes every 110 ms.
  bool repeat = false;
  int x = 0, y = 0;
  // A finger is on the screen now, at px, py (for press highlights).
  bool pressed = false;
  int px = 0, py = 0;
  // Swipes come when the finger lifts. startX, startY = where it went down
  // (also set while the finger is down).
  bool swipeLeft = false, swipeRight = false, swipeUp = false, swipeDown = false;
  int startX = 0, startY = 0;
  // The swipe length in px along its main axis.
  int distance = 0;
  // The blue button is on the left (BtnA, GPIO2). The green button is on the right (BtnB, GPIO1).
  bool blue = false, green = false;
  // The green button is down now, for push-to-talk.
  bool greenDown = false;
  // The red power button. A series of more than two clicks counts as a double click.
  bool red = false, redDouble = false;
  bool any() const;
};

// Sets up the red button in the M5PM1. board::begin() calls it.
void beginInput();
// Reads the touch and the buttons. Call it once in each loop after M5.update().
Input poll();

}  // namespace board