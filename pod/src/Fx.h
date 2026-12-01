#pragma once

#include <M5GFX.h>

#include <cstdint>

// Anti-aliased drawing with transparency, straight into a 16-bit canvas
// buffer. M5GFX draws arcs and fills without anti-aliasing and has no alpha,
// which made the old screens look jagged; everything round on the new screens
// goes through here instead.
namespace fx {

extern uint32_t gProf[8];  // pod-dev profiling (Fx.cpp)

struct Rgb {
  uint8_t r, g, b;
};

// A smooth font in VLW format (8-bit alpha glyphs), drawn straight into the
// canvas buffer: about ten times faster than M5GFX's per-pixel read-back.
struct Font {
  bool load(const uint8_t* vlw);
  int find(uint32_t codepoint) const;  // glyph index or -1
  const uint8_t* data = nullptr;
  int count = 0;
  int ascent = 0, descent = 0;  // the largest, as M5GFX measures them
  uint32_t* code = nullptr;
  uint8_t *w = nullptr, *h = nullptr, *adv = nullptr;
  int16_t *dx = nullptr, *dy = nullptr;
  uint32_t* off = nullptr;  // bitmap offset in data
};

constexpr Rgb kBlack{0, 0, 0};
constexpr Rgb kWhite{255, 255, 255};

Rgb mix(Rgb a, Rgb b, float t);  // t = 0 -> a, 1 -> b
Rgb scale(Rgb c, float k);       // k = 0 -> black, 1 -> c
uint32_t to888(Rgb c);           // for M5GFX setTextColor()

// The canvas the functions below draw into.
void bind(M5Canvas& canvas);

// Colour along an arc or a gradient, t = 0..1.
using Grad = Rgb (*)(float t, const void* ctx);

// Thick arc with round caps, centre radius rMid, half width hw. Angles in
// degrees, 0 = 3 o'clock, clockwise. deg1 - deg0 >= 360 draws a full ring.
void arc(float cx, float cy, float rMid, float hw, float deg0, float deg1, Rgb c0, Rgb c1, float alpha = 1.0f);
void arc(float cx, float cy, float rMid, float hw, float deg0, float deg1, Grad g, const void* ctx,
         float alpha = 1.0f);

// Builds a big ring's lookup table now (at start-up), so the first time a
// screen draws that ring does not stall (smoother screens, 2026-11-27).
void warmRing(float cx, float cy, float rMid, float hw);
void disc(float cx, float cy, float r, Rgb c, float alpha = 1.0f);
// Disc (cx, cy, r) minus disc (bx, by, br): a crescent.
void crescent(float cx, float cy, float r, float bx, float by, float br, Rgb c, float alpha = 1.0f);
// Rounded rectangle centred on cx, cy.
void roundRect(float cx, float cy, float w, float h, float radius, Rgb c, float alpha = 1.0f);
// A pie slice around (cx, cy): radii r0..r1, centred on midDeg (0 = 3
// o'clock, clockwise) with halfDeg on each side, its straight sides moved in
// by gap/2 (so slices side by side leave a gap of `gap` px), corners rounded
// by `corner`. Colour runs from cTop at the slice's top to cBot at its bottom
// (light from above). soft > 1 blurs the edge (shadows).
void sector(float cx, float cy, float r0, float r1, float midDeg, float halfDeg, float gap, float corner, Rgb cTop,
            Rgb cBot, float alpha = 1.0f, float soft = 1.0f);
// Thick line with round ends.
void line(float x0, float y0, float x1, float y1, float hw, Rgb c, float alpha = 1.0f);
// Additive light: brightest in the middle, fading to nothing at `radius`.
void glow(float cx, float cy, float radius, Rgb c, float intensity = 1.0f);
// Additive elliptical light (rx, ry radii).
void glowEllipse(float cx, float cy, float rx, float ry, Rgb c, float intensity = 1.0f);
// The same, skipping a holeW x holeH box in the middle that something solid
// covers afterwards (the robot's eyes: smoother screens, 2026-11-27).
void glowEllipseHole(float cx, float cy, float rx, float ry, Rgb c, float intensity, float holeW, float holeH);
// One pixel column from y0 to y1, alpha fading from a0 to a1.
void vfade(int x, int y0, int y1, Rgb c, float a0, float a1);

// Text through M5GFX with a smooth font. alpha < 1 blends towards black (the
// screens are drawn on black). Returns the drawn width.
int text(const char* s, int x, int y, const Font* font, Rgb c, textdatum_t datum = middle_center,
         float alpha = 1.0f);
// Letter-spaced capitals for labels, centred on x.
void spaced(const char* s, int x, int y, const Font* font, Rgb c, int spacing, float alpha = 1.0f);
int textWidth(const char* s, const Font* font);

// Frame passes for partial redraws (see ui::frame): a screen is drawn as
// still elements (drawn once into a settled layer) and moving elements
// (redrawn every frame inside small boxes).
struct Box {
  int x0, y0, x1, y1;
};
enum class Pass : uint8_t { All, Static, Dynamic };
void setPass(Pass p, bool collectBoxes = false);
Pass pass();
// True when a still element should be drawn in this pass.
bool still();
// True when a moving element (within r of x, y, or inside the box) should be
// drawn now; in the collecting pass it records its box instead.
bool moving(float x, float y, float r);
bool movingBox(float x0, float y0, float x1, float y1);
int boxCount();
const Box* boxes();

// The box around everything drawn since trackReset() (for partial redraws).
void trackReset();
bool trackGet(int& x0, int& y0, int& x1, int& y1);

// Easing for animations, t = 0..1.
float easeOut(float t);
float easeInOut(float t);
float clamp01(float t);

}  // namespace fx