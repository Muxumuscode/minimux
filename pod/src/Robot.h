#pragma once

#include <cstdint>

#include "Fx.h"
#include "Ui.h"

// The assistant's face (Phase 8: eyebrows, eyelids and moods). Two glowing
// eyes with brows; it breathes, blinks, winks and looks around when idle,
// gets sleepy after two quiet minutes, opens wide with raised brows while
// listening, looks up with one brow raised and a thought bubble while
// thinking (squints with a spinning ring when it takes long), talks with an
// equaliser mouth, smiles ^ ^ with glowing cheeks after answering, droops
// in amber on an error, and pops wide-eyed when surprised.
namespace robot {

void enter();  // reset the full-screen face (screen switched to the robot)
// Draws the full-screen face and its texts into the canvas bound with
// fx::bind() (does not push).
void draw(const ui::RobotView& v, uint32_t ms);
// How the data colours the Home face (robot face home, 2026-11-27): eye
// colour from the risk band, worried brows when the risk is high, sleepy and
// dim at night (a touch wakes it for two minutes), tired on a low battery.
// Applies only while idle; listening, thinking and answering look as usual.
struct Look {
  bool on = false;
  fx::Rgb tint{0, 214, 255};
  float worry = 0;     // 0..1
  bool night = false;  // the panels are not producing
  bool tired = false;  // low battery, not charging
};
// The same face centred on (cx, cy) at `scale` (the Home screen): no texts,
// rings or bubbles. `look` (optional) colours it from the data.
void drawMini(const ui::RobotView& v, uint32_t ms, float cx, float cy, float scale, const Look* look = nullptr);
// True while the face needs full frames (listening: the ring pulses all round).
bool animating(const ui::RobotView& v, uint32_t ms);
// Changes whenever a still part of the robot screen changes (texts, mode).
uint32_t stillKey(const ui::RobotView& v, uint32_t ms);

// Word-wrapped text across the round screen between yTop and yBottom; long
// text scrolls a line every 2.6 s (sinceMs = how long it has been shown).
void textBlock(const char* s, fx::Rgb c, float yTop, float yBottom, uint32_t sinceMs);

// Moments: a wide-eyed "oh!" (new band), a glance left (-1) or right (+1)
// for a couple of seconds (a number changed there), and poke() on any touch
// or button (wakes it from sleepy).
void surprise();
void glance(int dir);
void poke();
void sleepNow();  // pod-dev: sleepy at once (as if untouched for minutes)

}  // namespace robot