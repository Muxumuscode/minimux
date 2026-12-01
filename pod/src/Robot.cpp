#include "Robot.h"

#include <Arduino.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "Fonts.h"
#include "Fx.h"

using fx::Rgb;
using ui::RobotMode;

namespace robot {

namespace {

constexpr float CX = 233, CY = 233;
constexpr float kFaceY = 205;  // the eyes' resting height on the full screen
constexpr Rgb kCyan{0, 214, 255};
constexpr Rgb kIce{170, 245, 255};
constexpr Rgb kAmber{255, 170, 40};
constexpr Rgb kViolet{150, 140, 255};
constexpr Rgb kPink{255, 110, 170};
constexpr Rgb kGray{128, 128, 140};
constexpr Rgb kDim{78, 78, 90};
constexpr Rgb kText{236, 236, 242};
constexpr Rgb kRec{255, 60, 80};

constexpr uint32_t kSleepyMs = 120000;   // idle this long: sleepy
constexpr uint32_t kHardThinkMs = 6000;  // thinking this long: thinking hard
constexpr uint32_t kSurpriseMs = 2200;
constexpr uint32_t kGlanceMs = 2200;

// Everything that glides (current values ease toward the targets).
struct Face {
  float y = kFaceY, w = 86, h = 108, gap = 76;
  float gx = 0, gy = 0;    // gaze offset
  float happy = 0;         // 0..1 ^ ^ eyes
  float warm = 0;          // 0..1 amber (error)
  float cool = 0;          // 0..1 violet (thinking)
  float lidL = 0, lidR = 0;  // 0..1 upper lid closed
  float browY = 0;         // brows raised (+) or lowered (-), px
  float tiltL = 0, tiltR = 0;  // degrees, + = inner end down (focused), - = inner end up (worried)
  float raiseL = 0, raiseR = 0;  // one brow up (skeptical)
  float cheeks = 0;        // 0..1 pink glow
  float round = 0;         // 0..1 round eyes (surprise)
  float dim = 0;           // 0..1 darker (sleepy)
};

// One face's animation state (the full screen and the Home slice each own one).
struct State {
  Face cur, tgt;
  uint32_t lastMs = 0;
  uint32_t nextBlink = 0, blinkStart = 0;
  bool wink = false;
  uint32_t nextGaze = 0;
  float idleGx = 0, idleGy = 0;
  float mouthLevel = 0;
};
State full, mini;

uint32_t surpriseAt = 0, glanceAt = 0, pokeAt = 0;
const Look* gLook = nullptr;  // set while drawMini draws the Home face
int glanceDir = 0;

float approach(float c, float t, float k) { return c + (t - c) * k; }
uint32_t rnd(uint32_t lo, uint32_t hi) { return lo + esp_random() % (hi - lo + 1); }
bool within(uint32_t ms, uint32_t at, uint32_t len) { return at && ms - at < len; }

// Where the face sits: full screen (scale 1) or a Home slice.
struct Place {
  float cx, cy, s;
  bool full;
  float x(float lx) const { return cx + lx * s; }  // lx, ly: offsets from the face centre
  float y(float ly) const { return cy + ly * s; }
};

void eye(const Place& P, float lx, float ly, float w, float h, float lid, float round, Rgb c, float happy) {
  const float s = P.s;
  if (happy > 0.5f) {
    // smiling eye: an upturned arc, like ^
    const float k = (happy - 0.5f) * 2;
    fx::glowEllipse(P.x(lx), P.y(ly), w * 0.9f * s, h * 0.55f * s, c, 0.25f * k);
    fx::arc(P.x(lx), P.y(ly + h * 0.18f), w * 0.38f * s, 7.5f * s, 200, 340, c, c, k);
    return;
  }
  const float squash = 1 - happy * 1.2f;  // closes a little before turning into the arc
  h = std::max(8.0f, h * squash);
  // the upper lid comes down: the eye gets shorter from the top
  const float hl = std::max(7.0f, h * (1 - 0.85f * lid));
  const float cy = ly + (h - hl) * 0.5f;
  const float r = std::min(w, hl) * (0.34f + 0.16f * round);
  // the glow around the eye; its middle is covered by the eye itself, so it
  // is not drawn there (smoother screens, 2026-11-27)
  fx::glowEllipseHole(P.x(lx), P.y(cy), w * 0.95f * s, (hl * 0.85f + 12) * s, c, 0.34f, (w - 0.62f * r) * s,
                      (hl - 0.62f * r) * s);
  fx::roundRect(P.x(lx), P.y(cy), w * s, hl * s, r * s, c);
  if (hl > 30) fx::roundRect(P.x(lx - w * 0.2f), P.y(cy - hl * 0.24f), w * 0.2f * s, hl * 0.14f * s, 4 * s, fx::kWhite, 0.28f);
  // a flat dark lid edge when it is half closed (sleepy, squinting)
  if (lid > 0.2f) fx::line(P.x(lx - w * 0.55f), P.y(cy - hl * 0.5f), P.x(lx + w * 0.55f), P.y(cy - hl * 0.5f), 2.2f * s, fx::scale(c, 0.35f));
}

// A brow above an eye. side = -1 (left eye) or +1 (right eye).
void brow(const Place& P, float lx, float eyeTop, float w, float tiltDeg, float raise, Rgb c, int side) {
  const float L = w * 0.46f;
  const float by = eyeTop - 20 - raise;
  const float t = tanf(tiltDeg * 0.0174533f) * L;
  const float ox = lx + side * L, ix = lx - side * L;  // outer end, inner end (toward the middle)
  fx::line(P.x(ox), P.y(by - t), P.x(ix), P.y(by + t), 4.2f * P.s, c, 0.92f);
}

// Mood targets for this frame.
void targets(State& S, const ui::RobotView& v, uint32_t ms, bool fullScreen) {
  const float t = ms / 1000.0f;
  const uint32_t inMode = ms - v.since;
  Face& g = S.tgt;
  g = Face();
  const bool looked = gLook && gLook->on;
  // the Home face stays awake by day (it shows the data); at night it gets
  // sleepy straight away until touched
  const bool sleepy = v.mode == RobotMode::Idle && !within(ms, pokeAt, kSleepyMs) &&
                      (looked ? gLook->night : inMode > kSleepyMs);
  switch (v.mode) {
    case RobotMode::Idle:
      if (ms > S.nextGaze) {
        S.nextGaze = ms + rnd(1400, 4200);
        S.idleGx = static_cast<float>(static_cast<int>(rnd(0, 36)) - 18);
        S.idleGy = static_cast<float>(static_cast<int>(rnd(0, 16)) - 8);
      }
      g.gx = S.idleGx;
      g.gy = S.idleGy;
      g.h = 108 + 3 * sinf(t * 1.6f);  // breathing
      if (sleepy) {
        g.lidL = g.lidR = 0.62f + 0.06f * sinf(t * 0.8f);
        g.browY = -6;
        g.gx = 0;
        g.gy = 10;
        g.dim = 0.45f;
        g.h = 108 + 6 * sinf(t * 0.9f);  // slow, deep breaths
      }
      break;
    case RobotMode::Listening:
      g.w = 94;
      g.h = 120 + v.mic * 16;
      g.y = 196;
      g.browY = 14 + v.mic * 8;
      g.tiltL = g.tiltR = -6;
      break;
    case RobotMode::Thinking:
      g.cool = 1;
      if (inMode < kHardThinkMs) {
        // looks up and to the side, one brow raised: "hmm..."
        g.h = 80;
        g.gx = 20 + 4 * sinf(t * 0.9f);
        g.gy = -16;
        g.lidL = 0.22f;
        g.raiseR = 16;
        g.tiltL = 8;
        g.tiltR = -10;
        // now and then the eyes dart to the other side
        if (fmodf(t, 3.7f) > 3.1f) g.gx = -18;
      } else {
        // thinking hard: squints, brows down, eyes flick side to side
        g.h = 70;
        g.lidL = g.lidR = 0.42f;
        g.browY = -6;
        g.tiltL = g.tiltR = 14;
        g.gx = 16 * sinf(t * 2.6f);
        g.gy = -6;
      }
      g.y = fullScreen ? 228 : kFaceY;  // lower, so the thought bubble fits above
      break;
    case RobotMode::Speaking:
    case RobotMode::Answer:
      if (fullScreen) {
        g.y = 118;
        g.w = 64;
        g.h = 76;
        g.gap = 58;
      }
      g.happy = v.mode == RobotMode::Answer ? 1.0f : 0.0f;
      g.cheeks = v.mode == RobotMode::Answer ? 1.0f : 0.0f;
      g.browY = fullScreen ? (v.mode == RobotMode::Speaking ? v.voice * 8 : 0) : 6;
      break;
    case RobotMode::Error:
      if (fullScreen) {
        g.y = 140;
        g.w = 70;
        g.h = 44;
        g.gap = 60;
      } else {
        g.h = 56;
      }
      g.warm = 1;
      g.gy = 6;
      g.tiltL = g.tiltR = -16;  // worried / sad
      g.browY = -2;
      if (inMode < 1500) g.gx = 4 * sinf(t * 18);  // a little wobble
      break;
  }
  // the data's mood (Home face, idle and awake)
  if (looked && v.mode == RobotMode::Idle && !sleepy) {
    const float w = gLook->worry;
    if (w > 0.01f) {
      g.tiltL = g.tiltR = -15 * w;  // inner ends up: worried
      g.browY = 7 * w;
      g.h -= 8 * w;
    }
    if (gLook->tired) {
      g.lidL = g.lidR = 0.48f;
      g.browY = -4;
      g.gy += 8;
      g.dim = 0.25f;
    }
  }
  // moments on top of an idle face
  if (v.mode == RobotMode::Idle && within(ms, surpriseAt, kSurpriseMs)) {
    const float k = (ms - surpriseAt) / static_cast<float>(kSurpriseMs);
    g.round = 1;
    g.w = g.h = 104;
    g.browY = 24;
    g.lidL = g.lidR = 0;
    g.dim = 0;
    g.gx = g.gy = 0;
    g.y = kFaceY - 12 * fabsf(sinf(k * 3.14159f * 3)) * (1 - k);  // a bounce
  } else if (v.mode == RobotMode::Idle && within(ms, glanceAt, kGlanceMs) && !sleepy) {
    g.gx = 30.0f * glanceDir;
    g.gy = -4;
    g.browY = 6;
  }
}

void ease(State& S, uint32_t ms) {
  const float dt = S.lastMs ? std::min(0.2f, (ms - S.lastMs) / 1000.0f) : 0.0f;
  S.lastMs = ms;
  const float k = 1 - expf(-dt * 9.0f);
  Face& c = S.cur;
  const Face& g = S.tgt;
  c.y = approach(c.y, g.y, k);
  c.w = approach(c.w, g.w, k);
  c.h = approach(c.h, g.h, k);
  c.gap = approach(c.gap, g.gap, k);
  c.gx = approach(c.gx, g.gx, k * 0.8f);
  c.gy = approach(c.gy, g.gy, k * 0.8f);
  c.happy = approach(c.happy, g.happy, k);
  c.warm = approach(c.warm, g.warm, k);
  c.cool = approach(c.cool, g.cool, k);
  c.lidL = approach(c.lidL, g.lidL, k);
  c.lidR = approach(c.lidR, g.lidR, k);
  c.browY = approach(c.browY, g.browY, k);
  c.tiltL = approach(c.tiltL, g.tiltL, k);
  c.tiltR = approach(c.tiltR, g.tiltR, k);
  c.raiseL = approach(c.raiseL, g.raiseL, k);
  c.raiseR = approach(c.raiseR, g.raiseR, k);
  c.cheeks = approach(c.cheeks, g.cheeks, k * 0.7f);
  c.round = approach(c.round, g.round, k * 1.4f);
  c.dim = approach(c.dim, g.dim, k * 0.5f);
}

// Blinks every few seconds (not while listening or surprised); sometimes a
// double blink, and now and then a wink (one eye) when idle.
void blinks(State& S, const ui::RobotView& v, uint32_t ms, float& bl, float& br) {
  bl = br = 1;
  const bool noBlink = v.mode == RobotMode::Listening || within(ms, surpriseAt, kSurpriseMs);
  if (!S.nextBlink) S.nextBlink = ms + rnd(1500, 4000);
  if (ms > S.nextBlink && !noBlink) {
    S.blinkStart = ms;
    S.wink = v.mode == RobotMode::Idle && rnd(0, 9) == 0;
    S.nextBlink = ms + rnd(2400, 6000);
    if (!S.wink && rnd(0, 5) == 0) S.nextBlink = ms + 260;
  }
  const uint32_t len = S.wink ? 420 : 170;
  if (S.blinkStart && ms - S.blinkStart < len) {
    const float b = 1 - 0.92f * sinf(3.14159f * (ms - S.blinkStart) / len);
    if (S.wink) br = b;
    else bl = br = b;
  }
}

Rgb eyeColor(const State& S, const ui::RobotView& v) {
  const Rgb base = gLook && gLook->on && v.mode == RobotMode::Idle ? gLook->tint : kCyan;
  Rgb c = v.mode == RobotMode::Listening ? fx::mix(kCyan, kIce, 0.25f + 0.5f * v.mic) : base;
  c = fx::mix(c, kIce, S.cur.round * 0.6f);
  c = fx::mix(c, kViolet, S.cur.cool * 0.35f);
  c = fx::mix(c, kAmber, S.cur.warm);
  return fx::scale(c, 1 - S.cur.dim * 0.55f);
}

// Eyes, brows, cheeks (and the small idle/thinking/surprise mouths). Returns
// false when the face is outside this pass's boxes.
bool face(State& S, const ui::RobotView& v, uint32_t ms, const Place& P) {
  const Face& c = S.cur;
  float bl, br;
  blinks(S, v, ms, bl, br);
  // the box the face may cover (eyes, glow, brows, mouth, gaze), rounded up
  // to 16 px so it stays the same from frame to frame
  auto up16 = [](float v) { return ceilf(v / 16.0f) * 16.0f; };
  const float reachX = up16((c.gap + std::max(c.w, S.tgt.w) * 0.98f + fabsf(c.gx) + 6) * P.s);
  const float top = up16((std::max(c.h, S.tgt.h) * 0.5f + 62 + std::max(c.browY, 0.0f) + c.raiseR + fabsf(c.gy)) * P.s);
  const float bottom = up16((std::max(c.h, S.tgt.h) * 0.5f + 70 + fabsf(c.gy)) * P.s);
  const float oy = up16((c.y - kFaceY) * P.s);
  if (!fx::movingBox(P.cx - reachX, P.cy + oy - top, P.cx + reachX, P.cy + oy + bottom)) return false;

  const Rgb ec = eyeColor(S, v);
  const float ly = c.y - kFaceY + c.gy;  // eye centre, relative to the face centre
  const float lxL = -c.gap + c.gx, lxR = c.gap + c.gx;
  const float hL = std::max(6.0f, c.h * bl), hR = std::max(6.0f, c.h * br);
  // cheeks under the eyes (happy)
  if (c.cheeks > 0.05f) {
    fx::glowEllipse(P.x(lxL - 8), P.y(ly + c.h * 0.55f), 30 * P.s, 16 * P.s, kPink, 0.45f * c.cheeks);
    fx::glowEllipse(P.x(lxR + 8), P.y(ly + c.h * 0.55f), 30 * P.s, 16 * P.s, kPink, 0.45f * c.cheeks);
  }
  eye(P, lxL, ly, c.w, hL, c.lidL, c.round, ec, c.happy);
  eye(P, lxR, ly, c.w, hR, c.lidR, c.round, ec, c.happy);
  // brows follow the eye tops (not the blink)
  const float eyeTop = ly - c.h * 0.5f;
  brow(P, lxL, eyeTop, c.w, c.tiltL, c.browY + c.raiseL, fx::scale(ec, 0.9f), -1);
  brow(P, lxR, eyeTop, c.w, c.tiltR, c.browY + c.raiseR, fx::scale(ec, 0.9f), +1);

  // small mouths (the speaking equaliser is drawn by draw())
  const float my = ly + c.h * 0.5f + 34;
  const float t = ms / 1000.0f;
  const bool surprised = v.mode == RobotMode::Idle && within(ms, surpriseAt, kSurpriseMs);
  if (surprised) {
    fx::disc(P.x(c.gx), P.y(my + 4), 11 * P.s, ec);
    fx::disc(P.x(c.gx), P.y(my + 4), 6 * P.s, fx::kBlack);
  } else if (v.mode == RobotMode::Idle) {
    if (c.dim > 0.2f) fx::line(P.x(c.gx - 10), P.y(my), P.x(c.gx + 10), P.y(my), 2.2f * P.s, ec);  // sleepy
    else if (gLook && gLook->on && gLook->worry > 0.5f) {
      // worried: a small wavy mouth
      for (int i = 0; i < 3; i++)
        fx::arc(P.x(c.gx * 0.6f - 12 + i * 12), P.y(my + (i % 2 ? -3 : 3)), 6 * P.s, 2.2f * P.s, i % 2 ? 20 : 200,
                i % 2 ? 160 : 340, ec, ec);
    } else fx::arc(P.x(c.gx * 0.6f), P.y(my - 20), 22 * P.s, 2.5f * P.s, 40, 140, ec, ec);       // a small smile
  } else if (v.mode == RobotMode::Thinking) {
    // "hmm": a short line off to one side, wiggling
    const float wob = 2.5f * sinf(t * 5);
    fx::line(P.x(c.gx * 0.5f + 4), P.y(my + wob), P.x(c.gx * 0.5f + 26), P.y(my - 4 - wob), 2.4f * P.s, ec);
  } else if (v.mode == RobotMode::Error && !P.full) {
    fx::arc(P.x(0), P.y(my + 18), 18 * P.s, 2.5f * P.s, 215, 325, ec, ec);
  } else if (v.mode == RobotMode::Answer && !P.full) {
    fx::arc(P.x(0), P.y(my - 18), 20 * P.s, 2.5f * P.s, 35, 145, ec, ec);
  }
  return true;
}

// Word wrap into lines that fit the round screen at each height.
int wrap(const char* s, const fx::Font* font, float y0, float lineH, char lines[][96], int maxLines) {
  int n = 0;
  const char* p = s;
  while (*p && n < maxLines) {
    while (*p == ' ') p++;
    const float y = y0 + n * lineH;
    const float dy = fabsf(y - CY);
    const float maxW = dy < 210 ? 2 * sqrtf(225.0f * 225.0f - dy * dy) - 60 : 120;
    int lastFit = 0, i = 0;
    char buf[96];
    for (;;) {
      // take the next word
      int j = i;
      while (p[j] && p[j] != ' ' && j < 94) j++;
      memcpy(buf, p, j);
      buf[j] = 0;
      if (fx::textWidth(buf, font) > maxW && lastFit > 0) break;
      lastFit = j;
      if (!p[j] || j >= 94) break;
      i = j + 1;
    }
    if (lastFit == 0) lastFit = std::min<int>(94, strlen(p));
    memcpy(lines[n], p, lastFit);
    lines[n][lastFit] = 0;
    n++;
    p += lastFit;
  }
  return n;
}

}  // namespace

void textBlock(const char* s, Rgb c, float yTop, float yBottom, uint32_t sinceMs) {
  static char lines[24][96];
  // body font if it fits, else the small one; scroll when even that overflows
  const fx::Font* font = &pmmfont::body;
  float lh = 27;
  int maxLines = static_cast<int>((yBottom - yTop) / lh);
  int n = wrap(s, font, yTop, lh, lines, 24);
  if (n > maxLines) {
    font = &pmmfont::small;
    lh = 22;
    maxLines = static_cast<int>((yBottom - yTop) / lh);
    n = wrap(s, font, yTop, lh, lines, 24);
  }
  int first = 0;
  if (n > maxLines) {
    const int extra = n - maxLines;
    const int step = static_cast<int>(sinceMs / 2600);  // one line every 2.6 s after a pause
    first = std::min(extra, std::max(0, step - 1));
  }
  for (int i = 0; i < maxLines && first + i < n; i++) {
    fx::text(lines[first + i], static_cast<int>(CX), static_cast<int>(yTop + i * lh + lh / 2), font, c);
  }
}

void enter() {
  full = State();
  pokeAt = millis();
}

void surprise() { surpriseAt = millis(); }

void glance(int dir) {
  glanceDir = dir < 0 ? -1 : 1;
  glanceAt = millis();
}

void poke() { pokeAt = millis(); }

void sleepNow() { pokeAt = 0; }

void drawMini(const ui::RobotView& v, uint32_t ms, float cx, float cy, float scale, const Look* look) {
  gLook = look;
  targets(mini, v, ms, false);
  ease(mini, ms);
  face(mini, v, ms, Place{cx, cy, scale, false});
  gLook = nullptr;
}

void draw(const ui::RobotView& v, uint32_t ms) {
  State& S = full;
  targets(S, v, ms, true);
  ease(S, ms);
  const float t = ms / 1000.0f;
  const uint32_t inMode = ms - v.since;
  const Face& c = S.cur;
  const Place P{CX, kFaceY, 1, true};
  const Rgb ec = eyeColor(S, v);

  // ring effects around the edge
  if (v.mode == RobotMode::Listening && fx::pass() == fx::Pass::All) {
    const float lv = std::min(1.0f, v.mic * 1.4f);
    fx::arc(CX, CY, 222, 2.5f + 8 * lv, 0, 360, kCyan, kCyan, 0.25f + 0.65f * lv);
    fx::glow(CX, CY + 230, 160, fx::scale(kCyan, 0.5f), 0.2f + 0.5f * lv);
  } else if (v.mode == RobotMode::Thinking && inMode >= kHardThinkMs) {
    // thinking hard: dots spin round the edge
    for (int i = 0; i < 3; i++) {
      const float a = (t * 260.0f + i * 120.0f);
      for (int j = 0; j < 7; j++) {
        const float aj = (a - j * 6) * 0.0174532925f;
        const float al = 1.0f - j / 7.0f;
        const float dx = CX + 220 * cosf(aj), dy = CY + 220 * sinf(aj);
        if (fx::moving(dx, dy, 7)) fx::disc(dx, dy, 5.5f - j * 0.5f, ec, al);
      }
      const float ar = a * 0.0174532925f;
      const float gx = CX + 220 * cosf(ar), gy = CY + 220 * sinf(ar);
      if (fx::moving(gx, gy, 27)) fx::glow(gx, gy, 26, ec, 0.5f);
    }
  } else if (v.mode == RobotMode::Thinking) {
    // a thought bubble: three dots up and to the right, filling one by one
    const int lit = static_cast<int>(inMode / 450) % 4;
    const float bx[3] = {CX + 70, CX + 96, CX + 126}, by[3] = {112, 86, 62}, br[3] = {6, 9, 13};
    for (int i = 0; i < 3; i++) {
      if (!fx::moving(bx[i], by[i], br[i] + 14)) continue;
      fx::glow(bx[i], by[i], br[i] + 12, ec, i < lit ? 0.45f : 0.12f);
      fx::disc(bx[i], by[i], br[i], ec, i < lit ? 1.0f : 0.25f);
    }
  } else if (v.mode == RobotMode::Idle && c.dim > 0.2f) {
    // sleepy: z z z floating up
    for (int i = 0; i < 3; i++) {
      const float ph = fmodf(t * 0.35f + i / 3.0f, 1.0f);
      const float zx = CX + 112 + ph * 50, zy = 150 - ph * 90;
      if (fx::moving(zx, zy, 20)) fx::text("z", static_cast<int>(zx), static_cast<int>(zy), i == 1 ? &pmmfont::title : &pmmfont::body, kDim, middle_center, 1 - ph);
    }
  }

  const bool faceDrawn = face(S, v, ms, P);
  (void)faceDrawn;

  // mouth / status by mode
  char b[48];
  switch (v.mode) {
    case RobotMode::Idle:
      if (!fx::still()) break;
      fx::text(c.dim > 0.2f ? "zzz... touch to wake me" : "Hold the screen to talk", static_cast<int>(CX), 352,
               &pmmfont::body, kGray);
      fx::text("or hold the green button", static_cast<int>(CX), 382, &pmmfont::small, kDim);
      break;
    case RobotMode::Listening: {
      if (fx::pass() != fx::Pass::All && !fx::still()) break;
      const float p = 0.5f + 0.5f * sinf(t * 7);
      fx::disc(CX - 62, 336, 6, kRec, 0.5f + 0.5f * p);
      fx::text("Listening", static_cast<int>(CX) - 48, 337, &pmmfont::title, kText, middle_left);
      snprintf(b, sizeof(b), "%d s  ·  release to send", static_cast<int>(v.recordS));
      fx::text(b, static_cast<int>(CX), 374, &pmmfont::small, kGray);
      // live level bars
      for (int i = 0; i < 9; i++) {
        const float ph = sinf(t * 9 + i * 1.7f) * 0.5f + 0.5f;
        const float bh = 6 + v.mic * 44 * (0.35f + 0.65f * ph) * (1 - fabsf(i - 4) / 6.0f);
        fx::roundRect(CX + (i - 4) * 15.0f, 408, 8, bh, 4, kCyan, 0.85f);
      }
      break;
    }
    case RobotMode::Thinking: {
      if (!fx::still()) break;
      fx::text(inMode < kHardThinkMs ? "Hmm, let me think" : "Thinking hard...", static_cast<int>(CX), 352,
               &pmmfont::title, kText);
      if (v.heard && v.heard[0]) {
        snprintf(b, sizeof(b), "\"%.40s\"", v.heard);
        fx::text(b, static_cast<int>(CX), 388, &pmmfont::small, kGray);
      }
      break;
    }
    case RobotMode::Speaking:
    case RobotMode::Answer: {
      // equaliser mouth while speaking, a small smile after
      S.mouthLevel = approach(S.mouthLevel, v.mode == RobotMode::Speaking ? v.voice : 0.0f, 0.5f);
      const bool eyesUp = fabsf(c.y - S.tgt.y) < 10;  // the mouth appears once the eyes moved up
      if (!fx::movingBox(CX - 52, 160, CX + 52, 210) || !eyesUp) {
        // still pass (only the texts below), or the face is still moving
      } else if (v.mode == RobotMode::Speaking || S.mouthLevel > 0.05f) {
        for (int i = 0; i < 7; i++) {
          const float ph = 0.55f + 0.45f * sinf(t * 14 + i * 2.1f);
          const float bh = 5 + S.mouthLevel * 30 * ph * (1 - fabsf(i - 3) / 5.0f);
          fx::roundRect(CX + (i - 3) * 13.0f, 186, 7, bh, 3.5f, ec);
        }
      } else {
        fx::arc(CX, 168, 22, 2.5f, 35, 145, ec, ec);
      }
      if (!fx::still()) break;
      float top = 218;
      if (v.heard && v.heard[0]) {
        snprintf(b, sizeof(b), "\"%.42s%s\"", v.heard, strlen(v.heard) > 42 ? "..." : "");
        fx::text(b, static_cast<int>(CX), 226, &pmmfont::small, kDim);
        top = 244;
      }
      textBlock(v.reply, v.spanish ? Rgb{255, 214, 150} : kText, top, 424, inMode);
      break;
    }
    case RobotMode::Error:
      if (fx::movingBox(CX - 32, 196, CX + 32, 226)) fx::arc(CX, 222, 22, 2.5f, 215, 325, ec, ec);  // a frown
      if (!fx::still()) break;
      textBlock(v.reply, kAmber, 252, 400, inMode);
      fx::text("hold to try again", static_cast<int>(CX), 414, &pmmfont::small, kDim);
      break;
  }
}

bool animating(const ui::RobotView& v, uint32_t ms) {
  (void)ms;
  return v.mode == RobotMode::Listening;
}

uint32_t stillKey(const ui::RobotView& v, uint32_t ms) {
  uint32_t k = static_cast<uint32_t>(v.mode) * 2654435761u;
  k ^= v.since * 40503u;
  k ^= reinterpret_cast<uintptr_t>(v.reply) * 7u ^ (v.reply ? strlen(v.reply) : 0);
  k ^= reinterpret_cast<uintptr_t>(v.heard) * 13u ^ (v.heard ? strlen(v.heard) * 131u : 0);
  if (v.mode == RobotMode::Answer || v.mode == RobotMode::Speaking || v.mode == RobotMode::Error)
    k ^= ((ms - v.since) / 2600) * 977u;  // the long-answer scroll step
  if (v.mode == RobotMode::Thinking) k ^= (ms - v.since >= kHardThinkMs) ? 0x5A5A5A5Au : 0;
  if (v.mode == RobotMode::Idle) k ^= (ms - v.since > kSleepyMs && !within(ms, pokeAt, kSleepyMs)) ? 0x2D2D2D2Du : 0;
  k ^= static_cast<uint32_t>(v.recordS) * 7919u;
  return k;
}

}  // namespace robot