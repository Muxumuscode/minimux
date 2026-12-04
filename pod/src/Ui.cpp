#include "Ui.h"

#include <M5Unified.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "Config.h"
#include "Fonts.h"
#include "Fx.h"
#include "Robot.h"

using fx::Rgb;

namespace ui {

namespace {

constexpr int W = 466;
constexpr float CX = 233, CY = 233;

M5Canvas canvasMain(&M5.Display);
// static background layer of each dashboard screen (risk, solar), kept so a
// screen switch does not redraw the big glows
M5Canvas bgCanvas[3];  // risk, solar, home
bool bgReadyArr[3] = {false, false, false};
uint32_t bgKeyArr[3] = {0, 0, 0};
int bgIdx = 0;
#define canvasBg bgCanvas[bgIdx]
#define bgReady bgReadyArr[bgIdx]
#define bgKey bgKeyArr[bgIdx]
bool ready = false;
uint32_t tCopyUs = 0, tPushUs = 0, tFrameUs = 0;  // last frame's timings
uint32_t tBgUs = 0;  // the last static background render

// Frame pipeline. While a screen animates, every frame is drawn in full.
// Once it settles, everything that stands still is drawn once into
// canvasSettled, and each frame only restores and redraws the small boxes
// around what moves (glows, the sun's rays, stars, the robot's eyes) and
// pushes just those boxes to the display. Much faster, and kinder to the
// battery. The pass logic lives in fx (fx::still(), fx::moving()).
M5Canvas canvasSettled;
bool settledReady = false;
uint32_t settledKey = 0;
using fx::Box;
using fx::Pass;
using fx::moving;
using fx::still;
Box prevBoxes[128];
int nPrev = 0;

// animation clocks
uint32_t enterMs[static_cast<int>(Screen::Count)] = {0};
float riskFrom = 0, riskTo = 0;  // score glide
uint32_t riskMs = 0;
float solarFrom = 0, solarTo = 0;  // ring fraction glide
uint32_t solarMs = 0;

// ---------------------------------------------------------------- colours

constexpr Rgb kGray{128, 128, 140};
constexpr Rgb kDim{78, 78, 90};
constexpr Rgb kFaint{34, 34, 42};
constexpr Rgb kText{236, 236, 242};
constexpr Rgb kAmber{255, 176, 32};
constexpr Rgb kSun{255, 166, 0};
constexpr Rgb kSunHi{255, 222, 90};
constexpr Rgb kGood{70, 220, 130};
constexpr Rgb kBad{255, 86, 96};
constexpr Rgb kCyan{0, 214, 255};

// Band colours by band.i (0 = 80-100 ... 6 = 0-20): hot at the top, cool at
// the bottom, like the dashboard's risk ramp.
Rgb bandColor(int i) {
  switch (i) {
    case 0: return {255, 59, 92};    // 80-100 peak optimism
    case 1: return {255, 107, 61};   // 70-80
    case 2: return {255, 176, 32};   // 58-70
    case 3: return {222, 210, 130};  // 42-58 no clear signal
    case 4: return {79, 195, 247};   // 30-42
    case 5: return {40, 140, 255};   // 20-30
    case 6: return {0, 229, 255};    // 0-20 peak fear
    default: return {150, 150, 150};
  }
}

// The same ramp as a smooth function of the score (gauge gradient).
Rgb ramp(float s) {
  struct Stop {
    float at;
    Rgb c;
  };
  static const Stop stops[] = {{0, {0, 229, 255}},   {25, {40, 140, 255}},  {36, {79, 195, 247}},
                               {50, {222, 210, 130}}, {64, {255, 176, 32}}, {75, {255, 107, 61}},
                               {90, {255, 59, 92}},   {100, {255, 40, 110}}};
  if (s <= 0) return stops[0].c;
  for (size_t i = 1; i < sizeof(stops) / sizeof(stops[0]); i++) {
    if (s <= stops[i].at) return fx::mix(stops[i - 1].c, stops[i].c, (s - stops[i - 1].at) / (stops[i].at - stops[i - 1].at));
  }
  return stops[sizeof(stops) / sizeof(stops[0]) - 1].c;
}

Rgb rampAlongGauge(float t, const void* ctx) { return ramp(t * *static_cast<const float*>(ctx)); }

// Score 0..100 -> gauge angle: 270-degree sweep with the gap at the bottom.
float gaugeAngle(float score) { return 135.0f + 270.0f * score / 100.0f; }

// ---------------------------------------------------------------- helpers

void agoText(char* buf, size_t n, int64_t secs) {
  if (secs < 0) secs = 0;
  if (secs < 90) snprintf(buf, n, "just now");
  else if (secs < 3600) snprintf(buf, n, "%dm ago", static_cast<int>(secs / 60));
  else if (secs < 86400) snprintf(buf, n, "%dh %dm ago", static_cast<int>(secs / 3600), static_cast<int>(secs / 60 % 60));
  else snprintf(buf, n, "%dd ago", static_cast<int>(secs / 86400));
}

void thousands(char* out, size_t n, long v) {
  char raw[16];
  snprintf(raw, sizeof(raw), "%ld", v < 0 ? -v : v);
  const int len = static_cast<int>(strlen(raw));
  size_t o = 0;
  if (v < 0 && o + 1 < n) out[o++] = '-';
  for (int i = 0; i < len && o + 2 < n; i++) {
    out[o++] = raw[i];
    if ((len - i - 1) % 3 == 0 && i < len - 1) out[o++] = ',';
  }
  out[o] = 0;
}

float sinceS(uint32_t ms, uint32_t start) { return (ms - start) / 1000.0f; }

// Battery pill at the top: outline, fill, percentage.
void battery(const Status& st, float cx = CX, float cy = 30) {
  if (st.battery < 0) return;
  const bool low = st.battery <= 15 && !st.usb;
  const Rgb c = low ? kBad : (st.usb ? kGood : kGray);
  const float x = cx - 14, y = cy;
  fx::roundRect(x, y, 30, 15, 4.5f, kDim);
  fx::roundRect(x, y, 26, 11, 3, fx::kBlack);
  const float fw = 22.0f * std::min(100, std::max(0, st.battery)) / 100.0f;
  if (fw > 1) fx::roundRect(x - 11 + fw / 2, y, fw, 7, 2, c);
  fx::roundRect(x + 17, y, 3, 6, 1.2f, kDim);
  char b[8];
  snprintf(b, sizeof(b), "%d%%", st.battery);
  fx::text(b, static_cast<int>(x + 24), static_cast<int>(y) + 1, &pmmfont::small, c, middle_left);
}

// Small link icons (Phase 7b), centred on (x, y).
void phoneIcon(float x, float y, float k, Rgb c, float a = 1.0f) {
  fx::roundRect(x, y, 13 * k, 21 * k, 3 * k, c, a);
  fx::roundRect(x, y - 0.5f * k, 9 * k, 14 * k, 1.5f * k, fx::kBlack, a);
  fx::disc(x, y + 7.6f * k, 1.2f * k, c, a);
}
void wifiIcon(float x, float y, float k, Rgb c, float a = 1.0f) {
  const float by = y + 8 * k;  // the waves' centre sits below the icon
  fx::disc(x, by - 1.6f * k, 1.9f * k, c, a);
  fx::arc(x, by, 7.5f * k, 1.15f * k, 230, 310, c, c, a);
  fx::arc(x, by, 13.5f * k, 1.15f * k, 230, 310, c, c, a);
}
// What carries requests: the phone (cyan), Wi-Fi (white), or nothing (dim, crossed).
void linkIcon(uint8_t link, float x, float y, float a = 1.0f) {
  if (link == 1) {
    phoneIcon(x, y, 0.8f, kCyan, a);
  } else if (link == 2) {
    wifiIcon(x, y, 0.8f, kText, a);
  } else {
    wifiIcon(x, y, 0.8f, kDim, a);
    fx::line(x - 8, y + 7, x + 8, y - 8, 1.0f, kDim, a);
  }
}
// A short banner at the top ("Phone connected").
void toastPill(const char* t) {
  if (!t || !t[0]) return;
  fx::roundRect(CX, 36, 232, 36, 18, Rgb{8, 42, 56});
  fx::text(t, static_cast<int>(CX), 37, &pmmfont::small, kCyan);
}

// Page dots at the bottom: current screen is a wide pill.
void pageDots(Screen s, float alpha) {
  int n = 0;
  for (int i = 0; i < static_cast<int>(Screen::Count); i++) n += pageOn(static_cast<Screen>(i)) ? 1 : 0;
  float x = CX - (n - 1) * 9.0f - 6;
  for (int i = 0; i < static_cast<int>(Screen::Count); i++) {
    if (!pageOn(static_cast<Screen>(i))) continue;
    const bool cur = i == static_cast<int>(s);
    const float w = cur ? 22 : 7;
    fx::roundRect(x + w / 2, 450, w, 7, 3.5f, cur ? kText : kDim, alpha);
    x += w + 11;
  }
}

void footer(const char* s, Rgb c, int y, float alpha) { fx::text(s, static_cast<int>(CX), y, &pmmfont::small, c, middle_center, alpha); }

// Copy the static layer into the frame (or clear it).
void useBackground(bool have) {
  const uint32_t t0 = micros();
  struct Done {
    uint32_t t0;
    ~Done() { tCopyUs = micros() - t0; }
  } done{t0};
  if (have && bgReady) memcpy(canvasMain.getBuffer(), canvasBg.getBuffer(), W * W * 2);
  else canvasMain.fillSprite(TFT_BLACK);
}

// Draws the static layer through `draw` into canvasBg when `key` changed.
template <typename F>
void background(uint32_t key, F draw) {
  if (bgReady && key == bgKey) return;
  if (!canvasBg.getBuffer()) return;
  const uint32_t t0 = micros();
  canvasBg.fillSprite(TFT_BLACK);
  fx::bind(canvasBg);
  draw();
  fx::bind(canvasMain);
  tBgUs = micros() - t0;
  bgKey = key;
  bgReady = true;
}

uint32_t hashMix(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }

int pushOffsetX = 0, pushOffsetY = 0;
int notificationCount = 0;

struct BadgePoint { int x, y; };

BadgePoint badgePoint(Screen screen) {
  switch (screen) {
    case Screen::Solar: return {340, 119};
    case Screen::Risk: return {342, 302};
    case Screen::Home: return {340, 103};
    default: return {345, 65};
  }
}

void notificationBadge(Screen screen = Screen::Count, Rgb accent = kCyan) {
  const auto [x, y] = badgePoint(screen);
  const Rgb ink = notificationCount ? accent : kGray;
  fx::roundRect(x, y, 52, 26, 13, fx::scale(ink, 0.33f));
  fx::roundRect(x, y, 50, 24, 12, Rgb{11, 18, 24});
  fx::disc(x - 13, y - 1, 5, ink);
  fx::roundRect(x - 13, y + 1, 10, 7, 2, ink);
  fx::line(x - 19, y + 4, x - 7, y + 4, 0.8f, ink);
  fx::disc(x - 13, y + 6, 1.2f, ink);
  char count[8];
  snprintf(count, sizeof(count), "%d", notificationCount);
  fx::text(count, x + 8, y, &pmmfont::small, notificationCount ? kText : kGray);
}

void push(bool badge = true) {
  if (badge) notificationBadge();
  const uint32_t t0 = micros();
  // AMOLED burn-in care: the whole picture drifts by up to 3 px, one step
  // every 2 minutes, so the static text does not sit on the same pixels.
  const uint32_t step = millis() / 120000;
  static const int8_t path[8][2] = {{0, 0}, {2, 1}, {3, -1}, {1, -3}, {-2, -2}, {-3, 1}, {-1, 3}, {2, 2}};
  pushOffsetX = path[step % 8][0];
  pushOffsetY = path[step % 8][1];
  canvasMain.pushSprite(pushOffsetX, pushOffsetY);
  tPushUs = micros() - t0;
}

// ---------------------------------------------------------------- risk

void bitcoinCoin(float cx, float cy, float r, Rgb tint);  // the risk look (below)
void marketWeather(int band, uint32_t ms);

void riskBackground(const Snapshot& s) {
  const Rgb bc = s.valid ? bandColor(s.bandIndex) : kGray;
  // a faint haze of the band colour behind the number
  fx::glow(CX, CY - 20, 250, fx::scale(bc, 0.16f));
  fx::glowEllipse(CX, 190, 150, 96, fx::scale(bc, 0.20f));
  // track
  fx::arc(CX, CY, 198, 13, gaugeAngle(0), gaugeAngle(100), kFaint, kFaint);
  // scale ticks every 10 points, bigger at the band edges
  for (int v = 0; v <= 100; v += 5) {
    const bool edge = v == 20 || v == 30 || v == 42 || v == 58 || v == 70 || v == 80 || v == 0 || v == 100;
    const float a = gaugeAngle(static_cast<float>(v)) * 0.0174532925f;
    const float r0 = 220, r1 = edge ? 229 : 224;
    fx::line(CX + r0 * cosf(a), CY + r0 * sinf(a), CX + r1 * cosf(a), CY + r1 * sinf(a), edge ? 1.1f : 0.7f,
             edge ? kDim : kFaint);
  }
  // the bands as thin coloured lines inside the track
  struct Seg {
    int lo, hi, i;
  };
  static const Seg segs[] = {{0, 20, 6}, {20, 30, 5}, {30, 42, 4}, {42, 58, 3}, {58, 70, 2}, {70, 80, 1}, {80, 100, 0}};
  for (const Seg& g : segs) {
    const bool cur = s.valid && g.i == s.bandIndex;
    fx::arc(CX, CY, 177, cur ? 2.0f : 1.2f, gaugeAngle(g.lo) + 1.2f, gaugeAngle(g.hi) - 1.2f, bandColor(g.i),
            bandColor(g.i), cur ? 0.9f : 0.32f);
  }
  if (!s.valid) return;
  // the coin behind the score: it changes only with the band, so it lives in
  // the saved background, not in every frame (smoother screens, 2026-11-27)
  bitcoinCoin(CX, 182, 112, bc);
  // the history line's soft fill does not move: draw it here
}

constexpr float kSparkX0 = 153, kSparkX1 = 313, kSparkTop = 352, kSparkBot = 390;

// Where the history line ends (for the glowing dot).
bool sparkEnd(const Snapshot& s, float& ex, float& ey) {
  if (s.histLen < 2) return false;
  int lo = 100, hi = 0;
  for (int i = 0; i < s.histLen; i++) {
    lo = std::min(lo, s.hist[i]);
    hi = std::max(hi, s.hist[i]);
  }
  if (hi - lo < 10) {
    const int mid = (hi + lo) / 2;
    lo = mid - 5;
    hi = mid + 5;
  }
  ex = kSparkX1;
  ey = kSparkBot - (kSparkBot - kSparkTop) * (s.hist[s.histLen - 1] - lo) / static_cast<float>(hi - lo);
  return true;
}

void sparkDot(const Snapshot& s, float pulse) {
  float ex, ey;
  if (!sparkEnd(s, ex, ey) || !moving(ex, ey, 20)) return;
  const Rgb c = ramp(s.hist[s.histLen - 1]);
  fx::glow(ex, ey, 14 + 4 * pulse, c, 0.5f + 0.3f * pulse);
  fx::disc(ex, ey, 3.2f, fx::kWhite);
}

float reveal0(uint32_t ms) { return fx::easeInOut((sinceS(ms, enterMs[static_cast<int>(Screen::Risk)]) - 0.4f) / 0.9f); }

void sparkline(const Snapshot& s, float reveal, float pulse) {
  if (s.histLen < 2) return;
  const float x0 = kSparkX0, x1 = kSparkX1, yTop = kSparkTop, yBot = kSparkBot;
  int lo = 100, hi = 0;
  for (int i = 0; i < s.histLen; i++) {
    lo = std::min(lo, s.hist[i]);
    hi = std::max(hi, s.hist[i]);
  }
  if (hi - lo < 10) {
    const int mid = (hi + lo) / 2;
    lo = mid - 5;
    hi = mid + 5;
  }
  const int n = s.histLen;
  auto px = [&](int i) { return x0 + (x1 - x0) * i / (n - 1); };
  auto py = [&](int v) { return yBot - (yBot - yTop) * (v - lo) / static_cast<float>(hi - lo); };
  const float xEnd = x0 + (x1 - x0) * reveal;
  // fill under the line
  for (int x = static_cast<int>(x0); x <= static_cast<int>(xEnd); x++) {
    const float f = (x - x0) / (x1 - x0) * (n - 1);
    const int i = std::min(n - 2, static_cast<int>(f));
    const float v = s.hist[i] + (s.hist[i + 1] - s.hist[i]) * (f - i);
    const float y = py(static_cast<int>(lroundf(v)));
    fx::vfade(x, static_cast<int>(y), static_cast<int>(yBot) + 2, ramp(v), 0.22f, 0.0f);
  }
  for (int i = 0; i < n - 1; i++) {
    const float xa = px(i), xb = px(i + 1);
    if (xa > xEnd) break;
    const float t = xb > xEnd ? (xEnd - xa) / (xb - xa) : 1.0f;
    const float ya = py(s.hist[i]), yb = py(s.hist[i + 1]);
    fx::line(xa, ya, xa + (xb - xa) * t, ya + (yb - ya) * t, 1.25f, ramp(s.hist[i + 1]));
  }
  (void)pulse;
  fx::text("30d", static_cast<int>(x0) - 8, static_cast<int>(yBot), &pmmfont::small, kDim, middle_right);
}

void drawRisk(const Snapshot& s, const Status& st, uint32_t ms) {

  const float tEnter = sinceS(ms, enterMs[static_cast<int>(Screen::Risk)]);
  const float breath = 0.5f + 0.5f * sinf(ms / 1000.0f * 2.6f);

  if (still()) {
    // (battery: on Home and in the quick menu; here the gauge ring runs through the top)
    pageDots(Screen::Risk, 1);
  }

  if (!s.valid) {
    // waiting for the first data: a soft light runs round the track
    const float a = gaugeAngle(fmodf(ms / 1000.0f * 45.0f, 100.0f));
    fx::arc(CX, CY, 198, 13, a - 18, a, kFaint, kGray, 0.8f);
    fx::text("--", static_cast<int>(CX), 196, &pmmfont::huge, kDim);
    const char* l1 = st.noNetworks ? "Hold the screen to set up Wi-Fi" : (st.fetching ? "Connecting..." : "No data yet");
    fx::text(l1, static_cast<int>(CX), 292, &pmmfont::body, kGray);
    if (!st.fetching && st.lastError && st.lastError[0]) {
      fx::text(st.lastError, static_cast<int>(CX), 330, &pmmfont::small, kAmber);
      fx::text("retrying every minute", static_cast<int>(CX), 354, &pmmfont::small, kDim);
    }
    // (frame() pushes: a push here sent every frame twice; smoother screens, 2026-11-27)
    return;
  }

  // glide from the previous score (or from 0 on entry)
  const float tGlide = sinceS(ms, std::max(riskMs, enterMs[static_cast<int>(Screen::Risk)]));
  const float e = fx::easeOut(tGlide / 1.2f);
  const float from = riskMs > enterMs[static_cast<int>(Screen::Risk)] ? riskFrom : 0.0f;
  const float shown = from + (s.score - from) * e;
  const Rgb bc = bandColor(s.bandIndex);
  const Rgb numC = fx::mix(bc, fx::kWhite, 0.18f);

  // progress: the risk ramp from 0 up to the score
  if (shown > 0.3f && still()) {
    fx::arc(CX, CY, 198, 13, gaugeAngle(0), gaugeAngle(shown), rampAlongGauge, &shown);
  }
  // knob with a breathing light
  const float a = gaugeAngle(shown) * 0.0174532925f;
  const float kx = CX + 198 * cosf(a), ky = CY + 198 * sinf(a);
  if (moving(kx, ky, 56)) {
    fx::glow(kx, ky, 46 + 8 * breath, ramp(shown), 0.55f + 0.25f * breath);
    fx::disc(kx, ky, 11, fx::kWhite);
    fx::disc(kx, ky, 5.5f, ramp(shown));
  }
  marketWeather(s.bandIndex, ms);
  if (!still()) {
    // only the moving parts below this line
    if (reveal0(ms) >= 1) sparkDot(s, breath);
    return;
  }

  // label or the new-band banner
  const float fade = fx::clamp01((tEnter - 0.15f) / 0.5f);
  // (the coin behind the score is in the saved background: riskBackground)
  if (st.bandChanged) {
    fx::roundRect(CX, 94, 140, 30, 15, bc);
    fx::spaced("NEW BAND", static_cast<int>(CX), 95, &pmmfont::small, fx::kBlack, 2);
  } else {
    fx::spaced("RISK", static_cast<int>(CX), 94, &pmmfont::small, kGray, 5, fade);
  }

  char buf[48];
  snprintf(buf, sizeof(buf), "%d", static_cast<int>(lroundf(shown)));
  fx::text(buf, static_cast<int>(CX) + 3, 189, &pmmfont::huge, fx::kBlack, middle_center, 0.6f);  // shadow
  fx::text(buf, static_cast<int>(CX), 186, &pmmfont::huge, numC);

  fx::text(s.bandName, static_cast<int>(CX), 268, &pmmfont::title, bc, middle_center, fade);
  snprintf(buf, sizeof(buf), "%d - %d", s.bandMin, s.bandMax);
  fx::text(buf, static_cast<int>(CX), 296, &pmmfont::small, kGray, middle_center, fade);

  // BTC price and the 24 h change as a pill
  const float fade2 = fx::clamp01((tEnter - 0.35f) / 0.5f);
  char price[24] = "$";
  thousands(price + 1, sizeof(price) - 1, s.btc);
  if (!std::isnan(s.ch24)) {
    char ch[16];
    snprintf(ch, sizeof(ch), "%+.1f%%", s.ch24);
    const int pw = fx::textWidth(price, &pmmfont::body);
    const int cw = fx::textWidth(ch, &pmmfont::small) + 18;
    const int total = pw + 10 + cw;
    const int x = static_cast<int>(CX) - total / 2;
    fx::text(price, x, 330, &pmmfont::body, kText, middle_left, fade2);
    const Rgb pc = s.ch24 >= 0 ? kGood : kBad;
    fx::roundRect(x + pw + 10 + cw / 2.0f, 330, cw, 24, 12, fx::scale(pc, 0.22f), fade2);
    fx::text(ch, x + pw + 10 + cw / 2, 331, &pmmfont::small, pc, middle_center, fade2);
  } else {
    fx::text(price, static_cast<int>(CX), 330, &pmmfont::body, kText, middle_center, fade2);
  }

  // 30-day history draws itself in
  const float reveal = reveal0(ms);
  if (reveal > 0) sparkline(s, reveal, breath);
  if (reveal >= 1 && fx::pass() == Pass::All) sparkDot(s, breath);

  // footer: data age, Fear & Greed
  if (st.now > 0 && s.chk > 0) {
    const int64_t age = st.now - s.chk;
    if (age > cfg::kRiskStaleS) {
      footer("risk data stale", kAmber, 418, fade2);
    } else {
      char ago[24], f[64];
      agoText(ago, sizeof(ago), age);
      if (s.fng >= 0) snprintf(f, sizeof(f), "%s%s  ·  F&G %d", ago, st.lastFetchOk ? "" : " (offline)", s.fng);
      else snprintf(f, sizeof(f), "checked %s%s", ago, st.lastFetchOk ? "" : " (offline)");
      footer(f, kDim, 418, fade2);
    }
  }
  // (frame() pushes: a push here sent every frame twice; smoother screens, 2026-11-27)
}

// ---------------------------------------------------------------- solar

bool solarNight(const Solar& p) { return !p.on || p.w <= 0; }

void weatherIcon(const Snapshot& s, bool solarNightNow, float cx, float cy, float k = 1.0f);  // below

void solarBackground(const Snapshot& s) {
  const Solar& p = s.solar;
  const bool night = !s.valid || !p.present || solarNight(p);
  if (night) {
    fx::glow(CX, CY + 40, 260, Rgb{14, 16, 48}, 1.0f);
    fx::glow(CX, 70, 160, Rgb{20, 20, 60}, 0.5f);
  } else {
    fx::glow(CX, 110, 260, Rgb{70, 38, 0}, 1.0f);
    fx::glow(CX, CY + 60, 200, Rgb{36, 20, 0}, 0.8f);
  }
  fx::arc(CX, CY, 202, 8, 0, 360, night ? Rgb{22, 24, 46} : Rgb{44, 30, 8}, night ? Rgb{22, 24, 46} : Rgb{44, 30, 8});
  // the big weather icon behind the number: in the saved background (it
  // changes only with the weather), not redrawn every frame
  if (s.valid && p.present) weatherIcon(s, night, CX, 112);
}

void sunIcon(float x, float y, uint32_t ms, float alpha) {
  const float spin = ms / 1000.0f * 18.0f * 0.0174532925f;
  fx::glow(x, y, 46, kSun, 0.55f * alpha);
  for (int i = 0; i < 8; i++) {
    const float a = spin + i * 0.785398f;
    fx::line(x + 19 * cosf(a), y + 19 * sinf(a), x + 26 * cosf(a), y + 26 * sinf(a), 1.8f, kSunHi, alpha);
  }
  fx::disc(x, y, 12.5f, kSunHi, alpha);
}

void moonIcon(float x, float y, float alpha) {
  fx::glow(x, y, 40, Rgb{120, 130, 200}, 0.35f * alpha);
  fx::crescent(x, y, 14, x + 7, y - 5, 12, Rgb{220, 224, 240}, alpha);
}

void stars(uint32_t ms) {
  uint32_t seed = 12345;
  for (int i = 0; i < 46; i++) {
    seed = seed * 1103515245u + 12345u;
    const float ang = (seed >> 8) % 3600 / 10.0f * 0.0174532925f;
    seed = seed * 1103515245u + 12345u;
    const float rad = 60 + (seed >> 8) % 170;
    seed = seed * 1103515245u + 12345u;
    const float ph = (seed >> 8) % 628 / 100.0f;
    const float sp = 0.6f + ((seed >> 4) % 100) / 70.0f;
    const float x = CX + rad * cosf(ang), y = CY + rad * sinf(ang) * 0.92f;
    if (fabsf(x - CX) < 120 && y > 120 && y < 400) continue;  // keep the text area clean
    const float b = 0.25f + 0.75f * (0.5f + 0.5f * sinf(ms / 1000.0f * sp + ph));
    if (moving(x, y, 3)) fx::disc(x, y, i % 7 == 0 ? 1.5f : 1.0f, Rgb{200, 210, 255}, b);
  }
}

// ---- the big weather icon behind the power number (the owner's idea, 2026-11-25)
// Drawn once into the still layer, behind the number, in muted colours so
// the number stays the brightest thing on the screen.

void cloudShape(float cx, float cy, float s, Rgb body, Rgb shade) {
  // a darker copy a little lower gives it depth, then the cloud itself
  for (int pass = 0; pass < 2; pass++) {
    const Rgb c = pass == 0 ? shade : body;
    const float dy = pass == 0 ? 5 * s : 0;
    fx::disc(cx - 36 * s, cy + 8 * s + dy, 24 * s, c);
    fx::disc(cx - 8 * s, cy - 12 * s + dy, 34 * s, c);
    fx::disc(cx + 28 * s, cy + 2 * s + dy, 27 * s, c);
    fx::roundRect(cx - 4 * s, cy + 18 * s + dy, 108 * s, 30 * s, 15 * s, c);
  }
}

void bigSun(float cx, float cy, float r) {
  const float k = r / 40.0f;
  fx::glow(cx, cy, r * 2.6f, Rgb{120, 60, 0}, 0.8f);
  for (int i = 0; i < 12; i++) {
    const float a = i * 0.5235988f + 0.26f;
    fx::line(cx + (r + 10 * k) * cosf(a), cy + (r + 10 * k) * sinf(a), cx + (r + 26 * k) * cosf(a),
             cy + (r + 26 * k) * sinf(a), std::max(1.4f, 3.2f * k), Rgb{176, 112, 18});
  }
  fx::disc(cx, cy, r, Rgb{160, 98, 12});
  fx::disc(cx - r * 0.18f, cy - r * 0.18f, r * 0.72f, Rgb{186, 120, 22}, 0.7f);
}

void bigMoon(float cx, float cy, float r) {
  fx::glow(cx, cy, r * 2.4f, Rgb{40, 44, 100}, 0.9f);
  fx::crescent(cx, cy, r, cx + r * 0.5f, cy - r * 0.35f, r * 0.86f, Rgb{150, 156, 190});
}

const char* weatherWords(const Weather& w) {
  if (!strcmp(w.kind, "clear")) return w.day == 0 ? "Clear" : "Sunny";
  if (!strcmp(w.kind, "partly")) return "Partly cloudy";
  if (!strcmp(w.kind, "cloudy")) return "Cloudy";
  if (!strcmp(w.kind, "fog")) return "Foggy";
  if (!strcmp(w.kind, "rain")) return "Rain";
  if (!strcmp(w.kind, "storm")) return "Storm";
  return "";
}

// The icon for the weather (or, without weather data, sun or moon from the
// inverter), centred on (cx, cy); k = size (1 = the solar screen's).
void weatherIcon(const Snapshot& s, bool solarNightNow, float cx, float cy, float k) {
  const Weather& w = s.wx;
  const bool night = w.present && w.day >= 0 ? w.day == 0 : solarNightNow;
  const char* kind = w.present ? w.kind : "clear";
  const Rgb body = night ? Rgb{58, 62, 84} : Rgb{96, 104, 122};
  const Rgb shade = night ? Rgb{34, 36, 54} : Rgb{58, 64, 80};
  if (!strcmp(kind, "clear")) {
    if (night) bigMoon(cx, cy, 40 * k);
    else bigSun(cx, cy, 40 * k);
  } else if (!strcmp(kind, "partly")) {
    if (night) bigMoon(cx - 34 * k, cy - 20 * k, 32 * k);
    else bigSun(cx - 34 * k, cy - 20 * k, 32 * k);
    cloudShape(cx + 18 * k, cy + 14 * k, 0.78f * k, body, shade);
  } else if (!strcmp(kind, "fog")) {
    for (int i = 0; i < 4; i++)
      fx::roundRect(cx + (i % 2 ? 12 : -12) * k, cy + (-30 + i * 20) * k, (140 - (i % 2) * 30) * k, 10 * k, 5 * k, body,
                    0.85f);
  } else {
    // cloudy, rain, storm: one big cloud (darker for rain and storms)
    const bool wet = !strcmp(kind, "rain") || !strcmp(kind, "storm");
    cloudShape(cx, cy - 6 * k, k, wet ? Rgb{70, 76, 94} : body, shade);
    if (wet) {
      // short drops just under the cloud, clear of the line of text below
      for (int i = 0; i < 6; i++) {
        const float x = cx + (-50 + i * 20) * k, y = cy + (38 + (i % 2) * 6) * k;
        fx::line(x, y, x - 4 * k, y + 12 * k, std::max(1.2f, 2.2f * k), Rgb{70, 130, 200});
      }
    }
    if (!strcmp(kind, "storm")) {
      const Rgb bolt{220, 180, 40};
      const float t = std::max(1.5f, 3.2f * k);
      fx::line(cx + 34 * k, cy + 26 * k, cx + 22 * k, cy + 44 * k, t, bolt);
      fx::line(cx + 22 * k, cy + 44 * k, cx + 36 * k, cy + 42 * k, t, bolt);
      fx::line(cx + 36 * k, cy + 42 * k, cx + 26 * k, cy + 62 * k, t, bolt);
    }
  }
}

// ---- the risk screens' look (the owner, 2026-11-25: "cooler, like the solar
// screen"): a big muted Bitcoin coin behind the score, in the band's colour,
// and around the edge the "market weather": snow falling when the market is
// fearful or cheap, embers rising when it runs hot, calm in between.

void bitcoinCoin(float cx, float cy, float r, Rgb tint) {
  fx::glow(cx, cy, r * 2.2f, fx::scale(tint, 0.30f), 0.9f);
  fx::disc(cx, cy, r, fx::scale(tint, 0.16f));
  fx::arc(cx, cy, r - 3, 2.2f, 0, 360, fx::scale(tint, 0.42f), fx::scale(tint, 0.42f));
  fx::arc(cx, cy, r * 0.84f, 1.0f, 0, 360, fx::scale(tint, 0.26f), fx::scale(tint, 0.26f));
  // the B of bitcoin, with its two strokes through the top and bottom
  const Rgb c = fx::scale(tint, 0.40f);
  const float u = r * 0.92f;           // B height
  const float hw = std::max(1.4f, r * 0.055f);
  const float x0 = cx - u * 0.26f;     // the stem
  const float top = cy - u * 0.5f, bot = cy + u * 0.5f;
  fx::line(x0, top, x0, bot, hw, c);
  fx::line(x0, top, x0 + u * 0.20f, top, hw, c);
  fx::line(x0, cy, x0 + u * 0.24f, cy, hw, c);
  fx::line(x0, bot, x0 + u * 0.24f, bot, hw, c);
  fx::arc(x0 + u * 0.20f, cy - u * 0.25f, u * 0.25f, hw, 270, 450, c, c);
  fx::arc(x0 + u * 0.24f, cy + u * 0.25f, u * 0.25f, hw, 270, 450, c, c);
  for (float tx : {x0 + u * 0.06f, x0 + u * 0.20f}) {
    fx::line(tx, top - u * 0.13f, tx, top, hw, c);
    fx::line(tx, bot, tx, bot + u * 0.13f, hw, c);
  }
}

// Snow (bands 5, 6: under 30), embers (bands 0, 1: 70 and up), else nothing.
// Moving elements around the edge, clear of the text in the middle.
void marketWeather(int band, uint32_t ms) {
  const bool snow = band >= 5, embers = band <= 1;
  if (!snow && !embers) return;
  const float t = ms / 1000.0f;
  uint32_t seed = 777;
  for (int i = 0; i < 80; i++) {
    seed = seed * 1103515245u + 12345u;
    const float lane = (seed >> 8) % 1000 / 1000.0f;  // across the screen
    seed = seed * 1103515245u + 12345u;
    const float ph = (seed >> 8) % 1000 / 1000.0f;
    seed = seed * 1103515245u + 12345u;
    const float sp = 0.035f + ((seed >> 8) % 100) / 2500.0f;  // screens per second
    float f = fmodf(ph + t * sp, 1.0f);
    if (embers) f = 1.0f - f;  // embers rise
    float x = 30 + lane * 406 + sinf(t * 0.9f + ph * 6.28f) * 10;
    const float y = 30 + f * 406;
    const float dx = x - CX, dy = y - CY;
    if (dx * dx + dy * dy > 205.0f * 205.0f) continue;          // inside the gauge
    if (fabsf(dx) < 118 && y > 110 && y < 345) continue;       // not over the score and its words
    const float fade = std::min(1.0f, std::min(f, 1.0f - f) * 6.0f);
    if (!moving(x, y, 4)) continue;
    if (snow) fx::disc(x, y, i % 3 == 0 ? 2.4f : 1.6f, Rgb{215, 238, 255}, 0.9f * fade);
    else fx::disc(x, y, i % 3 == 0 ? 2.3f : 1.6f, Rgb{255, 160, 70}, (0.6f + 0.4f * sinf(t * 9 + i)) * fade);
  }
}

int localSlot(int64_t now) {
  if (now <= 0) return -1;
  const time_t t = static_cast<time_t>(now);
  struct tm lt;
  localtime_r(&t, &lt);
  return lt.tm_hour * 2 + lt.tm_min / 30;
}

void solarCurve(const Solar& p, float reveal, float pulse, int nowSlot, bool night) {
  const int first = 10, last = 40;  // 05:00 .. 20:00
  const float x0 = 128, x1 = 338, yTop = 274, yBot = 330;
  int peak = std::max(1, p.pk);
  for (int i = 0; i < p.curLen; i++) peak = std::max(peak, p.cur[i]);
  auto px = [&](float i) { return x0 + (x1 - x0) * (i - first) / (last - first); };
  auto py = [&](float w) { return yBot - (yBot - yTop) * w / peak; };
  const int lastData = std::min(last, p.curLen - 1);
  const float xEnd = x0 + (x1 - x0) * reveal;
  // baseline + hour marks (6, 12, 18 h)
  fx::line(x0, yBot + 1, x1, yBot + 1, 0.6f, kFaint);
  for (int h : {6, 12, 18}) {
    const float x = px(h * 2.0f);
    fx::line(x, yBot + 3, x, yBot + 7, 0.6f, kDim);
  }
  if (lastData < first) return;
  for (int x = static_cast<int>(x0); x <= static_cast<int>(std::min(xEnd, px(lastData))); x++) {
    const float f = first + (x - x0) / (x1 - x0) * (last - first);
    const int i = std::min(lastData - 1, static_cast<int>(f));
    const float w = p.cur[i] + (p.cur[std::min(i + 1, lastData)] - p.cur[i]) * (f - i);
    const float y = py(w);
    if (w > 0) fx::vfade(x, static_cast<int>(y), static_cast<int>(yBot), night ? Rgb{120, 120, 200} : kSun, 0.38f, 0.02f);
  }
  for (int i = first; i < lastData; i++) {
    const float xa = px(i), xb = px(i + 1);
    if (xa > xEnd) break;
    const float t = xb > xEnd ? (xEnd - xa) / (xb - xa) : 1.0f;
    const float ya = py(p.cur[i]), yb = py(p.cur[i + 1]);
    fx::line(xa, ya, xa + (xb - xa) * t, ya + (yb - ya) * t, 1.3f, night ? Rgb{150, 150, 220} : kSunHi);
  }
  (void)pulse;
  (void)nowSlot;
}

// The glowing "now" dot on today's curve.
void nowDot(const Solar& p, float pulse, int nowSlot, bool night) {
  const int first = 10, last = 40;
  const float x0 = 128, x1 = 338, yTop = 274, yBot = 330;
  if (night || nowSlot < first || nowSlot > last || nowSlot >= p.curLen) return;
  int peak = std::max(1, p.pk);
  for (int i = 0; i < p.curLen; i++) peak = std::max(peak, p.cur[i]);
  const float ex = x0 + (x1 - x0) * (nowSlot - first) / (last - first);
  const float ey = yBot - (yBot - yTop) * p.cur[nowSlot] / peak;
  if (!moving(ex, ey, 22)) return;
  fx::glow(ex, ey, 14 + 5 * pulse, kSun, 0.6f + 0.3f * pulse);
  fx::disc(ex, ey, 3.4f, fx::kWhite);
}

void drawSolar(const Snapshot& s, const Status& st, uint32_t ms) {
  const Solar& p = s.solar;
  const bool have = s.valid && p.present;
  const bool night = !have || solarNight(p);
  const float tEnter = sinceS(ms, enterMs[static_cast<int>(Screen::Solar)]);
  const float pulse = 0.5f + 0.5f * sinf(ms / 1000.0f * 2.4f);
  if (night) stars(ms);
  if (still()) {
    // (battery: on Home and in the quick menu; here the gauge ring runs through the top)
    pageDots(Screen::Solar, 1);
  }

  if (!have) {
    if (!still()) return;
    moonIcon(CX, 100, 1);
    fx::text("--", static_cast<int>(CX), 200, &pmmfont::big, kDim);
    fx::text(s.valid ? "no solar data" : (st.fetching ? "Connecting..." : "No data yet"), static_cast<int>(CX), 270,
             &pmmfont::body, kGray);
    // (frame() pushes: a push here sent every frame twice; smoother screens, 2026-11-27)
    return;
  }

  // ring: today against the best day this month (or yesterday until known)
  float ref = !std::isnan(p.bst) ? p.bst : (!std::isnan(p.yd) ? p.yd : p.kwh);
  if (ref < p.kwh) ref = p.kwh;
  const float frac = ref > 0 ? p.kwh / ref : 0;
  if (solarTo != frac) {
    solarFrom = solarTo;
    solarTo = frac;
    solarMs = ms;
  }
  const float tGlide = sinceS(ms, std::max(solarMs, enterMs[static_cast<int>(Screen::Solar)]));
  const float from = solarMs > enterMs[static_cast<int>(Screen::Solar)] ? solarFrom : 0.0f;
  const float shown = from + (frac - from) * fx::easeOut(tGlide / 1.3f);
  if (shown > 0.003f) {
    const Rgb c0 = night ? Rgb{90, 90, 190} : Rgb{255, 110, 0};
    const Rgb c1 = night ? Rgb{170, 170, 255} : kSunHi;
    if (still()) fx::arc(CX, CY, 202, 8, 270, 270 + 360 * shown, c0, c1);
    const float a = (270 + 360 * shown) * 0.0174532925f;
    const float kx = CX + 202 * cosf(a), ky = CY + 202 * sinf(a);
    if (moving(kx, ky, 46)) {
      fx::glow(kx, ky, 38 + 6 * pulse, c1, 0.5f + 0.2f * pulse);
      fx::disc(kx, ky, 7.5f, fx::kWhite);
    }
  }

  // (the big weather icon behind the number is in the saved background)
  const int slot = localSlot(st.now);
  if (!still()) {
    if (fx::easeInOut((tEnter - 0.35f) / 1.0f) >= 1) nowDot(p, pulse, slot, night);
    return;
  }

  // power now, counting up on entry
  const float e = fx::easeOut(tEnter / 1.0f);
  char buf[48];
  const float w = p.w * e;
  if (p.w >= 1000) snprintf(buf, sizeof(buf), "%.2f", w / 1000.0f);
  else snprintf(buf, sizeof(buf), "%d", static_cast<int>(lroundf(w)));
  // a soft shadow keeps the number readable over the icon
  fx::text(buf, static_cast<int>(CX) + 2, 154, &pmmfont::big, fx::kBlack, middle_center, 0.6f);
  fx::text(buf, static_cast<int>(CX), 152, &pmmfont::big, night ? Rgb{200, 204, 220} : fx::kWhite);
  char unit[64];
  const char* words = s.wx.present ? weatherWords(s.wx) : "";
  if (words[0] && s.wx.temp > -99)
    snprintf(unit, sizeof(unit), "%s  ·  %s %d°", p.w >= 1000 ? "kW now" : "W now", words, s.wx.temp);
  else if (words[0])
    snprintf(unit, sizeof(unit), "%s  ·  %s", p.w >= 1000 ? "kW now" : "W now", words);
  else
    snprintf(unit, sizeof(unit), "%s", p.w >= 1000 ? "kW now" : "W now");
  fx::text(unit, static_cast<int>(CX), 191, &pmmfont::small, night ? kGray : kAmber);

  const float fade = fx::clamp01((tEnter - 0.2f) / 0.5f);
  snprintf(buf, sizeof(buf), "%.1f kWh today", p.kwh);
  fx::text(buf, static_cast<int>(CX), 224, &pmmfont::title, kText, middle_center, fade);
  char sub[64] = "";
  if (!std::isnan(p.bst) && !std::isnan(p.yd)) snprintf(sub, sizeof(sub), "best %.1f  ·  yesterday %.1f", p.bst, p.yd);
  else if (!std::isnan(p.bst)) snprintf(sub, sizeof(sub), "best day %.1f", p.bst);
  else if (!std::isnan(p.yd)) snprintf(sub, sizeof(sub), "yesterday %.1f", p.yd);
  if (sub[0]) fx::text(sub, static_cast<int>(CX), 251, &pmmfont::small, kGray, middle_center, fade);

  const float reveal = fx::easeInOut((tEnter - 0.35f) / 1.0f);
  if (reveal > 0) solarCurve(p, reveal, pulse, slot, night);
  if (reveal >= 1 && fx::pass() == Pass::All) nowDot(p, pulse, slot, night);

  // week / month / year
  const float fade2 = fx::clamp01((tEnter - 0.5f) / 0.5f);
  struct Col {
    float v;
    const char* label;
  };
  const Col cols[] = {{p.wk, "WEEK"}, {p.mo, "MONTH"}, {p.yr, "YEAR"}};
  for (int i = 0; i < 3; i++) {
    const int x = static_cast<int>(CX) + (i - 1) * 74;
    if (std::isnan(cols[i].v)) continue;
    char v[16];
    thousands(v, sizeof(v), lroundf(cols[i].v));
    fx::text(v, x, 354, &pmmfont::body, kText, middle_center, fade2);
    fx::spaced(cols[i].label, x, 374, &pmmfont::small, kDim, 1, fade2);
  }

  if (!p.on) {
    footer("inverter asleep (night)", kDim, 398, fade2);
  } else if (st.now > 0 && st.now - p.t > cfg::kSolarStaleS) {
    footer("solar data stale", kAmber, 398, fade2);
  } else if (st.now > 0) {
    char ago[24], g[40];
    agoText(ago, sizeof(ago), st.now - p.t);
    snprintf(g, sizeof(g), "updated %s", ago);
    footer(g, kDim, 398, fade2);
  }
  // (frame() pushes: a push here sent every frame twice; smoother screens, 2026-11-27)
}

// ---------------------------------------------------------------- home: the robot face ("Halo")
//
// Robot face home (the owner, 2026-11-27: "it's going to be a robot face ... I
// still want the info to be there"). The face fills the middle and the data
// colours its mood (robot::Look); a thin ring carries the numbers: the risk
// score on the left arc, solar today against the best day on the right arc,
// their values at the ring's feet. The weather sits above the eyes and one
// line under the face rotates every few seconds. Tap the left side for risk,
// the right side for solar, the face for the robot.

namespace home {
constexpr float kFaceCY = 200, kFaceScale = 0.8f;
constexpr float kRingR = 216;
constexpr float kRisk0 = 154, kRisk1 = 266;    // the left arc, bottom to top
constexpr float kSolar0 = 386, kSolar1 = 274;  // the right arc, bottom to top
constexpr uint32_t kRotateMs = 4000;           // the line under the face
}  // namespace home

Rgb homeTint(int i, const Snapshot& s) {
  if (i == 0) return s.valid ? bandColor(s.bandIndex) : kGray;
  if (i == 1) return kSun;
  return Rgb{0, 214, 255};
}

// The settled background: the ring's empty tracks.
void homeBackground(const Snapshot& s) {
  (void)s;
  using namespace home;
  const Rgb track = fx::scale(kGray, 0.28f);
  if (pageOn(Screen::Risk)) fx::arc(CX, CY, kRingR, 3, kRisk0, kRisk1, track, track);
  if (pageOn(Screen::Solar)) fx::arc(CX, CY, kRingR, 3, kSolar1, kSolar0, track, track);
}

// A pressed part lights its arc (drawn as a moving element, so pressing does
// not rebuild the settled layer).
void homePressedEdge(int i, const Snapshot& s) {
  if (i < 0) return;
  using namespace home;
  const float a0 = i == 0 ? kRisk0 : i == 1 ? kSolar1 : 40, a1 = i == 0 ? kRisk1 : i == 1 ? kSolar0 : 140;
  float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
  for (int k = 0; k <= 12; k++) {
    const float a = (a0 + (a1 - a0) * k / 12.0f) * 0.0174533f;
    const float x = CX + 226 * cosf(a), y = CY + 226 * sinf(a);
    x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
  }
  if (!fx::movingBox(x0 - 8, y0 - 8, x1 + 8, y1 + 8)) return;
  const Rgb c = fx::mix(homeTint(i, s), fx::kWhite, 0.35f);
  fx::arc(CX, CY, 226, 4.5f, a0, a1, c, c, 0.95f);
}

// How the data colours the face.
robot::Look homeLook(const Snapshot& s, const Status& st) {
  robot::Look L;
  if (!s.valid) return L;
  L.on = true;
  L.tint = fx::mix(bandColor(s.bandIndex), fx::kWhite, 0.12f);
  // high score = peak optimism = the risky end: worried
  L.worry = s.bandIndex == 0 ? 1.0f : s.bandIndex == 1 ? 0.7f : s.bandIndex == 2 ? 0.35f : 0.0f;
  L.night = s.solar.present && solarNight(s.solar);
  L.tired = st.battery >= 0 && st.battery < 15 && !st.usb;
  return L;
}

// The rotating line: which item shows now (the ones with data, in turn).
int homeLine(const Snapshot& s, const Status& st, uint32_t ms, char* buf, size_t n) {
  char items[3][48];
  int k = 0;
  if (!cfg::kHasFeed) {
    // no dashboard feed: the clock (time and date)
    if (st.now <= 0) {
      buf[0] = 0;
      return -1;
    }
    const time_t t = static_cast<time_t>(st.now);
    struct tm lt;
    localtime_r(&t, &lt);
    strftime(buf, n, "%l:%M %p  \xC2\xB7  %a %d %b", &lt);
    const char* p = buf;
    while (*p == ' ') p++;
    memmove(buf, p, strlen(p) + 1);
    return 0;
  }
  if (s.valid) {
    snprintf(items[k++], 48, "Risk %d  ·  %s", s.score, s.bandName);
    if (s.btc > 0) {
      char price[24];
      thousands(price, sizeof(price), s.btc);
      if (!std::isnan(s.ch24)) snprintf(items[k++], 48, "BTC $%s  %+.1f%%", price, s.ch24);
      else snprintf(items[k++], 48, "BTC $%s", price);
    }
    const Solar& p = s.solar;
    if (p.present) {
      if (solarNight(p)) snprintf(items[k++], 48, "Solar today %.1f kWh", p.kwh);
      else if (p.w >= 1000) snprintf(items[k++], 48, "Solar %.1f kW  ·  %.1f kWh", p.w / 1000.0f, p.kwh);
      else snprintf(items[k++], 48, "Solar %d W  ·  %.1f kWh", p.w, p.kwh);
    }
  }
  if (!k) {
    buf[0] = 0;
    return -1;
  }
  const int i = static_cast<int>((ms / home::kRotateMs) % k);
  snprintf(buf, n, "%s", items[i]);
  return i;
}

void drawHome(const Snapshot& s, const Status& st, const RobotView& rv, uint32_t ms) {
  using namespace home;
  char buf[48];
  if (fx::still()) {
    const Solar& p = s.solar;
    // --- the weather above the eyes
    if (s.valid && s.wx.present) weatherIcon(s, p.present && solarNight(p), CX, 66, 0.42f);

    // --- the ring: risk (left), solar (right)
    if (!pageOn(Screen::Risk)) {
      // no risk page: nothing on the left
    } else if (s.valid) {
      const Rgb bc = bandColor(s.bandIndex);
      const float score = static_cast<float>(s.score);
      fx::arc(CX, CY, kRingR, 3, kRisk0, kRisk0 + (kRisk1 - kRisk0) * std::min(100.0f, score) / 100.0f,
              rampAlongGauge, &score);
      snprintf(buf, sizeof(buf), "%d", s.score);
      fx::text(buf, 84, 352, &pmmfont::title, fx::mix(bc, kText, 0.2f));
      fx::text("risk", 84, 378, &pmmfont::small, kDim);
    } else {
      fx::text("--", 84, 352, &pmmfont::title, kDim);
    }
    if (!pageOn(Screen::Solar)) {
      // no solar page: nothing on the right
    } else if (s.valid && p.present) {
      float best = !std::isnan(p.bst) && p.bst > 0 ? p.bst : (!std::isnan(p.yd) && p.yd > 0 ? p.yd : 0);
      best = std::max(best, std::max(p.kwh, 1.0f));
      const float f = std::min(1.0f, p.kwh / best);
      if (f > 0.01f) fx::arc(CX, CY, kRingR, 3, kSolar0 - (kSolar0 - kSolar1) * f, kSolar0, kSunHi, kSun);
      const bool night = solarNight(p);
      if (night) snprintf(buf, sizeof(buf), "%.1f", p.kwh);
      else if (p.w >= 1000) snprintf(buf, sizeof(buf), "%.1f", p.w / 1000.0f);
      else snprintf(buf, sizeof(buf), "%d", p.w);
      fx::text(buf, 382, 352, &pmmfont::title, night ? Rgb{200, 204, 220} : kSunHi);
      fx::text(night ? "kWh today" : p.w >= 1000 ? "kW now" : "W now", 382, 378, &pmmfont::small, kDim);
    } else {
      fx::text("--", 382, 352, &pmmfont::title, kDim);
    }


    // --- the foot: a hint, the link and the battery
    if (rv.mode == RobotMode::Idle) fx::text("hold green to ask", static_cast<int>(CX), 392, &pmmfont::small, kDim);
    linkIcon(st.link, CX - 46, 421);
    battery(st, CX + 10, 422);
  }
  // --- the rotating line under the face: drawn as a moving element in its
  // own strip, so turning it does not rebuild the whole screen (that was a
  // 0.1 s hitch every 4 s; smoother screens, 2026-11-27)
  if (fx::movingBox(CX - 190, 302, CX + 190, 334)) {
    if (homeLine(s, st, ms, buf, sizeof(buf)) >= 0) {
      fx::text(buf, static_cast<int>(CX), 318, &pmmfont::body, kText);
    } else {
      fx::text(st.fetching ? "updating..." : "no data yet", static_cast<int>(CX), 318, &pmmfont::body, kGray);
    }
  }
  homePressedEdge(st.homePressed, s);
  const robot::Look look = homeLook(s, st);
  robot::drawMini(rv, ms, CX, kFaceCY, kFaceScale, &look);
}

// Which part a touch is on: the face (and the foot) open the robot, the left
// side risk, the right side solar.
int homeHitSlice(int x, int y) {
  const float dx = x - CX, dy = y - home::kFaceCY;
  if (y > 395 || (fabsf(dx) < 120 && dy > -150 && dy < 110)) return 2;  // robot
  if (dx < 0) return pageOn(Screen::Risk) ? 0 : 2;
  return pageOn(Screen::Solar) ? 1 : 2;
}

}  // namespace

// ---------------------------------------------------------------- public

void setNotificationCount(int count) { notificationCount = count; }

bool notificationBadgeHit(Screen screen, int x, int y) {
  const auto center = badgePoint(screen);
  return abs(x - center.x - pushOffsetX) <= 31 && abs(y - center.y - pushOffsetY) <= 19;
}

void begin() {
  M5.Display.setRotation(0);
  canvasMain.setColorDepth(16);
  canvasMain.setPsram(true);
  ready = canvasMain.createSprite(W, W) != nullptr;
  for (M5Canvas& c : bgCanvas) {
    c.setColorDepth(16);
    c.setPsram(true);
    c.createSprite(W, W);
  }
  canvasSettled.setColorDepth(16);
  canvasSettled.setPsram(true);
  canvasSettled.createSprite(W, W);
  pmmfont::begin();
  fx::bind(canvasMain);
  // the big rings' tables (risk gauge and bands, the Home ring): built once
  // here instead of on each screen's first frame
  fx::warmRing(CX, CY, 198, 13);
  fx::warmRing(CX, CY, 177, 2.0f);
  fx::warmRing(CX, CY, 177, 1.2f);
  fx::warmRing(CX, CY, home::kRingR, 3);
  fx::warmRing(CX, CY, 202, 8);  // the solar ring
  const uint32_t now = millis();
  for (auto& e : enterMs) e = now;
}

M5Canvas& canvas() { return canvasMain; }

int homeHit(int x, int y) { return homeHitSlice(x, y); }

bool pageOn(Screen s) {
  switch (s) {
    case Screen::Risk: return cfg::kHasFeed && cfg::kPageRisk;
    case Screen::Solar: return cfg::kHasFeed && cfg::kPageSolar;
    default: return true;
  }
}

uint32_t backgroundUs() { return tBgUs; }

void timings(uint32_t& frameUs, uint32_t& copyUs, uint32_t& pushUs) {
  frameUs = tFrameUs;
  copyUs = tCopyUs;
  pushUs = tPushUs;
}

void enter(Screen s) {
  enterMs[static_cast<int>(s)] = millis();
  robot::enter();
}

void dataArrived(const Snapshot& before, const Snapshot& after) {
  if (before.valid && after.valid && before.score != after.score) {
    riskFrom = static_cast<float>(before.score);
    riskTo = static_cast<float>(after.score);
    riskMs = millis();
  }
}

void frame(Screen s, const Snapshot& snap, const Status& st, const RobotView& rv) {
  if (!ready) return;
  fx::bind(canvasMain);
  const uint32_t ms = millis();
  const uint32_t t0 = micros();
  struct Done {
    uint32_t t0;
    ~Done() { tFrameUs = micros() - t0; }
  } done{t0};
  // the static background of this screen (the robot's is plain black)
  const int si = static_cast<int>(s);
  if (s == Screen::Home) {
    bgIdx = 2;
    background(hashMix(0x484F4D45u, snap.valid ? static_cast<uint32_t>(snap.bandIndex + 7) : 0),
               [&] { homeBackground(snap); });
  } else if (s == Screen::Risk) {
    bgIdx = 0;
    background(hashMix(hashMix(0x52495348u, snap.valid ? 1 : 0), static_cast<uint32_t>(snap.bandIndex + 7)),
               [&] { riskBackground(snap); });
  } else if (s == Screen::Solar) {
    bgIdx = 1;
    const bool night = !snap.valid || !snap.solar.present || solarNight(snap.solar);
    const uint32_t wxKey = static_cast<uint32_t>(snap.wx.code * 131 + snap.wx.day * 7 + (snap.wx.present ? 3 : 0)) ^
                           (static_cast<uint32_t>(snap.wx.kind[0]) << 24);
    background(hashMix(hashMix(0x534F4C41u, night ? 1 : 2), wxKey), [&] { solarBackground(snap); });
  }
  auto drawIt = [&] {
    if (s == Screen::Home) drawHome(snap, st, rv, ms);
    else if (s == Screen::Risk) drawRisk(snap, st, ms);
    else if (s == Screen::Solar) drawSolar(snap, st, ms);
    else {
      robot::draw(rv, ms);
      if (still()) {
        linkIcon(st.link, CX - 46, 29);
        battery(st, CX + 10);
        pageDots(Screen::Robot, rv.mode == RobotMode::Idle ? 1.0f : 0.35f);
      }
    }
    if (still()) {
      toastPill(st.toast);
      // Keep the full badge inside each gauge and out of the graph and readouts.
      notificationBadge(s, s == Screen::Solar && !solarNight(snap.solar) ? kAmber : kCyan);
    }
  };
  auto copyBg = [&](M5Canvas& dst) {
    if (s == Screen::Robot || !bgReady) memset(dst.getBuffer(), 0, W * W * 2);
    else memcpy(dst.getBuffer(), canvasBg.getBuffer(), W * W * 2);
  };
  const float tEnter = sinceS(ms, enterMs[si]);
  bool anim;
  if (s == Screen::Home) anim = false;
  else if (s == Screen::Risk) anim = !snap.valid || tEnter < 1.45f || sinceS(ms, riskMs) < 1.3f;
  else if (s == Screen::Solar) anim = tEnter < 1.5f || sinceS(ms, solarMs) < 1.4f;
  else anim = robot::animating(rv, ms);
  // what the settled layer depends on
  uint32_t key = hashMix(0x9E3779B9u, static_cast<uint32_t>(s));
  if (s == Screen::Robot) {
    key = hashMix(key, robot::stillKey(rv, ms));
  } else {
    if (s == Screen::Home) {
      key = hashMix(key, static_cast<uint32_t>(rv.mode) + 101u);
    }
    key = hashMix(key, static_cast<uint32_t>(snap.chk));
    key = hashMix(key, static_cast<uint32_t>(snap.score));
    key = hashMix(key, static_cast<uint32_t>(snap.solar.t));
    key = hashMix(key, static_cast<uint32_t>(snap.solar.w));
    // the weather icon is in the still layer: a change of weather redraws it
    key = hashMix(key, static_cast<uint32_t>(snap.wx.code * 131 + snap.wx.day * 7 + snap.wx.temp) ^
                           (static_cast<uint32_t>(snap.wx.kind[0]) << 24));
    key = hashMix(key, static_cast<uint32_t>(st.now / 60));
    key = hashMix(key, bgKey);
  }
  key = hashMix(key, static_cast<uint32_t>(st.battery) | (st.usb ? 0x1000 : 0) | (st.bandChanged ? 0x2000 : 0) |
                         (st.fetching ? 0x4000 : 0) | (st.lastFetchOk ? 0x8000 : 0) |
                         (static_cast<uint32_t>(st.link) << 16));
  for (const char* t = st.toast; t && *t; t++) key = hashMix(key, static_cast<uint8_t>(*t));
  key = hashMix(key, static_cast<uint32_t>(notificationCount));
  const uint32_t shift = millis() / 120000;
  static uint32_t lastShift = 0;
  const bool shiftMoved = shift != lastShift;
  lastShift = shift;

  if (anim || !canvasSettled.getBuffer()) {
    fx::setPass(Pass::All);
    if (s == Screen::Robot) canvasMain.fillSprite(TFT_BLACK);
    else useBackground(true);
    drawIt();
    push(false);
    settledReady = false;
    nPrev = 0;
  } else if (!settledReady || key != settledKey || shiftMoved) {
    // build the settled layer, then a full frame on top of it
    copyBg(canvasSettled);
    fx::bind(canvasSettled);
    fx::setPass(Pass::Static);
    drawIt();
    fx::bind(canvasMain);
    memcpy(canvasMain.getBuffer(), canvasSettled.getBuffer(), W * W * 2);
    fx::setPass(Pass::Dynamic, true);  // record this frame's boxes for the next one
    drawIt();
    nPrev = fx::boxCount();
    memcpy(prevBoxes, fx::boxes(), nPrev * sizeof(Box));
    fx::setPass(Pass::Dynamic);
    drawIt();
    push(false);
    settledReady = true;
    settledKey = key;
  } else {
    // steady: restore last frame's and this frame's moving boxes, redraw, push
    fx::setPass(Pass::Dynamic, true);
    drawIt();
    const int nCur = fx::boxCount();
    Box all[256];
    memcpy(all, fx::boxes(), nCur * sizeof(Box));
    int nAll = nCur;
    // last frame's boxes, unless this frame covers them anyway
    for (int i = 0; i < nPrev; i++) {
      const Box& p = prevBoxes[i];
      bool covered = false;
      for (int j = 0; j < nCur && !covered; j++)
        covered = p.x0 >= all[j].x0 && p.y0 >= all[j].y0 && p.x1 <= all[j].x1 && p.y1 <= all[j].y1;
      if (!covered) all[nAll++] = p;
    }
    uint16_t* dst = static_cast<uint16_t*>(canvasMain.getBuffer());
    const uint16_t* src = static_cast<const uint16_t*>(canvasSettled.getBuffer());
    for (int i = 0; i < nAll; i++) {
      const Box& b = all[i];
      for (int y = b.y0; y <= b.y1; y++) memcpy(dst + y * W + b.x0, src + y * W + b.x0, (b.x1 - b.x0 + 1) * 2);
    }
    fx::setPass(Pass::Dynamic);
    drawIt();
    const uint32_t t0 = micros();
    for (int i = 0; i < nAll; i++) {
      const Box& b = all[i];
      M5.Display.setClipRect(b.x0 + pushOffsetX, b.y0 + pushOffsetY, b.x1 - b.x0 + 1, b.y1 - b.y0 + 1);
      canvasMain.pushSprite(pushOffsetX, pushOffsetY);
    }
    M5.Display.clearClipRect();
    tPushUs = micros() - t0;
    nPrev = nCur;
    memcpy(prevBoxes, all, nCur * sizeof(Box));
  }
  fx::setPass(Pass::All);
}

void drawSetup(const char* hotspotName, const char* password, int stations, uint32_t hits) {
  if (!ready) return;
  fx::bind(canvasMain);
  canvasMain.fillSprite(TFT_BLACK);
  fx::glow(CX, 160, 200, Rgb{0, 40, 60}, 1);
  fx::spaced("WI-FI SETUP", static_cast<int>(CX), 58, &pmmfont::small, kCyan, 3);
  char qr[96];
  snprintf(qr, sizeof(qr), "WIFI:T:WPA;S:%s;P:%s;;", hotspotName, password);
  fx::roundRect(CX, 166, 172, 172, 18, fx::kWhite);
  canvasMain.qrcode(qr, static_cast<int>(CX) - 76, 90, 152);
  fx::text("Scan with your phone camera, or join", static_cast<int>(CX), 272, &pmmfont::small, kGray);
  fx::text(hotspotName, static_cast<int>(CX), 300, &pmmfont::title, kText);
  char b[48];
  snprintf(b, sizeof(b), "password  %s", password);
  fx::text(b, static_cast<int>(CX), 332, &pmmfont::body, kCyan);
  fx::text("mobile data OFF, then open 192.168.4.1", static_cast<int>(CX), 362, &pmmfont::small, kGray);
  snprintf(b, sizeof(b), "phones joined %d  ·  page visits %lu", stations, static_cast<unsigned long>(hits));
  fx::text(b, static_cast<int>(CX), 388, &pmmfont::small, stations > 0 ? kGood : kDim);
  fx::text("blue = cancel", static_cast<int>(CX), 414, &pmmfont::small, kDim);
  push();
}

namespace {
constexpr int kSettingsTop = 121, kSettingsStep = 74, kSettingsWidth = 300;

void menuCard(const char* title, const char* value, int y, Rgb accent, bool pressed) {
  fx::glow(CX, y, 130, accent, pressed ? 0.85f : 0.40f);
  fx::roundRect(CX, y, kSettingsWidth, 64, 26, pressed ? Rgb{36, 49, 63} : Rgb{15, 22, 31});
  fx::disc(CX - 123, y, 3.5f, accent);
  fx::text(title, static_cast<int>(CX), y - (value ? 10 : 0), &pmmfont::title, kText);
  if (value) fx::text(value, static_cast<int>(CX), y + 17, &pmmfont::small, kGray);
}

void menuCanvas(const char* heading) {
  fx::bind(canvasMain);
  canvasMain.fillSprite(TFT_BLACK);
  fx::spaced(heading, static_cast<int>(CX), 57, &pmmfont::small, kGray, 3);
}

void menuFooter(const char* label = "Blue = back") {
  fx::text(label, static_cast<int>(CX), 418, &pmmfont::small, kDim);
  push();
}

constexpr MenuItem kMainMenu[] = {MenuItem::Notifications, MenuItem::Settings, MenuItem::Spending, MenuItem::PlayTrivia};
}  // namespace

int settingsHit(int x, int y, int count) {
  if (fabsf(x - CX) > kSettingsWidth / 2) return -1;
  for (int i = 0; i < count; ++i) {
    if (abs(y - (kSettingsTop + i * kSettingsStep)) <= 32) return i;
  }
  return -1;
}

void drawSettings(const char* heading, const char* const* labels, const char* const* values, int count, int pressed) {
  if (!ready) return;
  menuCanvas(heading);
  const Rgb accents[] = {kCyan, kAmber, kGood, Rgb{143, 125, 239}};
  for (int i = 0; i < count; ++i) {
    menuCard(labels[i], values ? values[i] : nullptr, kSettingsTop + i * kSettingsStep, accents[i % 4], pressed == i);
  }
  menuFooter();
}

void drawMenu(bool dualBoot, MenuItem pressed, int notificationCount) {
  char unread[28];
  snprintf(unread, sizeof(unread), "%d saved", notificationCount);
  const char* labels[] = {"Notifications", "Settings", "Robot spending", "Play Trivia"};
  const char* values[] = {unread, "alerts, display, connections", "today and all time", dualBoot ? "switch to TriviaPOD" : "Unavailable"};
  int row = -1;
  for (int i = 0; i < 4; ++i) if (pressed == kMainMenu[i]) row = i;
  drawSettings("MENU", labels, values, 4, row);
}

MenuItem menuHit(int x, int y) {
  const int row = settingsHit(x, y, 4);
  return row < 0 ? MenuItem::None : kMainMenu[row];
}

namespace {
constexpr int kInboxNavY = 323;
constexpr int kInboxNavDx = 102;
constexpr int kInboxClearY = 380;
constexpr int kInboxClearWidth = 230, kInboxClearHeight = 60;

enum class AlertTheme { Bitcoin, Market, Weather, Quake, Security, General };

AlertTheme alertTheme(const DashboardAlert& alert) {
  char words[160];
  snprintf(words, sizeof(words), "%s %s %s", alert.category, alert.title, alert.text);
  for (char* p = words; *p; ++p) if (*p >= 'A' && *p <= 'Z') *p += 'a' - 'A';
  if (strstr(words, "quake") || strstr(words, "tsunami")) return AlertTheme::Quake;
  if (strstr(words, "storm") || strstr(words, "flood") || strstr(words, "gust") || strstr(words, "high wind")) return AlertTheme::Weather;
  if (strstr(words, "btc") || strstr(words, "bitcoin")) return AlertTheme::Bitcoin;
  if (strstr(words, "risk")) return AlertTheme::Market;
  if (strstr(words, "security") || strstr(words, "protocol")) return AlertTheme::Security;
  return AlertTheme::General;
}

Rgb alertAccent(const DashboardAlert& alert) {
  switch (alertTheme(alert)) {
    case AlertTheme::Bitcoin: return kAmber;
    case AlertTheme::Market: return Rgb{254, 132, 92};
    case AlertTheme::Weather: return kCyan;
    case AlertTheme::Quake: return Rgb{245, 83, 81};
    case AlertTheme::Security: return Rgb{181, 131, 254};
    default: return alert.urgent ? Rgb{245, 83, 81} : kCyan;
  }
}

void alertArt(const DashboardAlert& alert, float y, float scale, float pulse) {
  const auto theme = alertTheme(alert);
  const auto ink = alertAccent(alert);
  const Rgb dark{16, 25, 36};
  const auto xAt = [=](float x) { return CX + x * scale; };
  const auto yAt = [=](float py) { return y + py * scale; };
  const auto stroke = [&](float x1, float y1, float x2, float y2, float width = 2.0f, float alpha = 1.0f) {
    fx::line(xAt(x1), yAt(y1), xAt(x2), yAt(y2), width * scale, ink, alpha);
  };
  const auto dot = [&](float x, float py, float r, Rgb color) {
    fx::disc(xAt(x), yAt(py), r * scale, color);
  };
  const auto orbit = [&](float radius, float from, float to, float alpha) {
    fx::arc(CX, y, radius * scale, 1.0f * scale, from, to, ink, ink, alpha);
  };

  fx::glow(CX, y, 150 * scale, ink, 0.45f + pulse * 0.45f);
  orbit(63, 18, 159, 0.36f);
  orbit(63, 198, 339, 0.36f);
  orbit(73, 120, 154, 0.26f);
  orbit(73, 300, 334, 0.26f);
  for (int side : {-1, 1}) {
    stroke(79 * side, 0, 127 * side, 0, 0.8f, 0.4f);
    dot(134 * side, 0, 2.3f, ink);
    stroke(105 * side, -16, 115 * side, -16, 0.8f, 0.4f);
    stroke(105 * side, 16, 115 * side, 16, 0.8f, 0.4f);
  }

  switch (theme) {
    case AlertTheme::Bitcoin: {
      bitcoinCoin(xAt(-26), yAt(-7), 33 * scale, ink);
      const float direction = strstr(alert.id, ":up:") ? -1.0f : 1.0f;
      stroke(12, -13 * direction, 24, -3 * direction);
      stroke(24, -3 * direction, 36, -8 * direction);
      stroke(36, -8 * direction, 59, 19 * direction);
      stroke(46, 19 * direction, 59, 19 * direction);
      stroke(59, 6 * direction, 59, 19 * direction);
      break;
    }
    case AlertTheme::Market:
      for (int i = 0; i < 4; ++i) {
        const float x = -45.0f + 23.0f * i, height = 12.0f + i * 9.0f;
        fx::roundRect(xAt(x), yAt(29 - height / 2), 14 * scale, height * scale, 3 * scale, ink, 0.5f);
      }
      stroke(-54, 9, -29, -4);
      stroke(-29, -4, -9, 3);
      stroke(-9, 3, 33, -36);
      stroke(19, -36, 33, -36);
      stroke(33, -36, 33, -22);
      break;
    case AlertTheme::Weather:
      dot(-29, -8, 19, ink);
      dot(-5, -21, 27, ink);
      dot(24, -9, 20, ink);
      fx::roundRect(CX, yAt(-4), 88 * scale, 26 * scale, 13 * scale, ink);
      for (int x : {-34, 27, 43}) stroke(x, 17, x - 10, 33, 1.6f, 0.8f);
      stroke(6, 9, -12, 28, 2.8f);
      stroke(-12, 28, 5, 28, 2.8f);
      stroke(5, 28, -7, 46, 2.8f);
      break;
    case AlertTheme::Quake: {
      const float pts[][2] = {{-61, 3}, {-44, 3}, {-33, -9}, {-22, 14}, {-8, -36},
                              {4, 38}, {18, -19}, {31, 11}, {42, 3}, {61, 3}};
      for (int i = 1; i < 10; ++i) stroke(pts[i-1][0], pts[i-1][1], pts[i][0], pts[i][1], 2.4f);
      stroke(-52, 26, 53, 26, 0.6f, 0.28f);
      stroke(-52, -21, 53, -21, 0.6f, 0.28f);
      break;
    }
    case AlertTheme::Security: {
      const float pts[][2] = {{0,-45},{36,-30},{33,10},{20,30},{0,43},{-20,30},{-33,10},{-36,-30},{0,-45}};
      for (int i = 1; i < 9; ++i) stroke(pts[i-1][0], pts[i-1][1], pts[i][0], pts[i][1], 2.0f);
      fx::arc(CX, yAt(-6), 11 * scale, 2 * scale, 180, 360, ink, ink);
      fx::roundRect(CX, yAt(9), 32 * scale, 23 * scale, 5 * scale, ink);
      dot(0, 8, 3.2f, dark);
      break;
    }
    case AlertTheme::General:
      fx::roundRect(CX, y, 105 * scale, 62 * scale, 28 * scale, dark);
      fx::roundRect(xAt(-21), yAt(-5), 14 * scale, 22 * scale, 6 * scale, ink);
      fx::roundRect(xAt(21), yAt(-5), 14 * scale, 22 * scale, 6 * scale, ink);
      stroke(-10, 15, 10, 15, 2.1f);
      break;
  }
}

void alertText(const char* start, int y, int maxRows, size_t columns, Rgb color) {
  for (int row = 0; *start && row < maxRows; ++row) {
    size_t n = std::min(strlen(start), columns);
    if (start[n]) {
      size_t split = n;
      while (split && start[split] != ' ') --split;
      if (split >= columns / 2) n = split;
      while (n && (static_cast<uint8_t>(start[n]) & 0xc0) == 0x80) --n;
    }
    if (!n) break;
    char line[46];
    snprintf(line, sizeof(line), "%.*s%s", static_cast<int>(n), start,
             row + 1 == maxRows && start[n] ? "..." : "");
    fx::text(line, static_cast<int>(CX), y + row * 25, &pmmfont::small, color);
    start += n;
    while (*start == ' ') ++start;
  }
}
}

const char* alertType(const DashboardAlert& alert) {
  switch (alertTheme(alert)) {
    case AlertTheme::Market: return strstr(alert.id, "btc:") ? "Bitcoin alert" : "Market alert";
    case AlertTheme::Weather: return "Weather alert";
    case AlertTheme::Quake: return "Earthquake alert";
    case AlertTheme::Security: return "Security alert";
    default: return "New notification";
  }
}

void drawIncomingAlert(const DashboardAlert& alert, int additional, uint32_t elapsedMs) {
  if (!ready) return;
  menuCanvas(alert.urgent ? "ALERT" : "NOTIFICATION");
  const Rgb accent = alertAccent(alert);
  const float pulse = 1.0f - std::min(1.0f, elapsedMs / 450.0f);
  alertArt(alert, 151, 1.22f, pulse);
  fx::text(alert.title[0] ? alert.title : alertType(alert), static_cast<int>(CX), 238, &pmmfont::title, accent);
  alertText(alert.text, 273, 4, 35, kText);
  char more[28];
  if (additional > 0) {
    snprintf(more, sizeof(more), "+%d more in Notifications", additional);
    fx::text(more, static_cast<int>(CX), 374, &pmmfont::small, kGray);
  }
  menuFooter("Blue = close");
}

int inboxListHit(int x, int y, int first, int total) {
  const int row = settingsHit(x, y, std::min(3, total - first));
  if (row >= 0) return first + row;
  if (abs(y - 353) > 23) return -1;
  if (first > 0 && abs(x - (CX - 91)) <= 54) return -2;
  if (first + 3 < total && abs(x - (CX + 91)) <= 54) return -3;
  return -1;
}

void drawInboxList(const DashboardAlert* const* alerts, int first, int total, int pressed) {
  if (!ready) return;
  menuCanvas("NOTIFICATIONS");
  if (!total) fx::text("No notifications", static_cast<int>(CX), 221, &pmmfont::title, kText);
  for (int i = 0; i < 3 && alerts[i]; ++i) {
    const auto& alert = *alerts[i];
    char preview[35];
    snprintf(preview, sizeof(preview), "%.29s%s", alert.text, strlen(alert.text) > 29 ? "..." : "");
    menuCard(alert.title[0] ? alert.title : alertType(alert), preview, kSettingsTop + i * kSettingsStep,
             alertAccent(alert), pressed == first + i);
  }
  if (first > 0) fx::text("Newer", static_cast<int>(CX - 91), 353, &pmmfont::small, kCyan);
  if (first + 3 < total) fx::text("Older", static_cast<int>(CX + 91), 353, &pmmfont::small, kCyan);
  menuFooter();
}

InboxItem inboxHit(int x, int y, int index, int count) {
  if (!count) return InboxItem::None;
  if (abs(y - kInboxClearY) <= kInboxClearHeight / 2 && abs(x - CX) <= kInboxClearWidth / 2) return InboxItem::Clear;
  if (abs(y - kInboxNavY) > 23) return InboxItem::None;
  if (index > 0 && abs(x - (CX - kInboxNavDx)) <= 57) return InboxItem::Previous;
  if (index + 1 < count && abs(x - (CX + kInboxNavDx)) <= 57) return InboxItem::Next;
  return InboxItem::None;
}

void drawNotifications(const DashboardAlert* alert, int index, int count, InboxItem pressed) {
  if (!ready) return;
  fx::bind(canvasMain);
  canvasMain.fillSprite(TFT_BLACK);
  fx::spaced("NOTIFICATIONS", static_cast<int>(CX), 70, &pmmfont::small, kGray, 3);
  if (!alert) {
    fx::text("No notifications", static_cast<int>(CX), 222, &pmmfont::title, kText);
  } else {
    char position[32];
    snprintf(position, sizeof(position), "%d of %d", index + 1, count);
    fx::text(position, static_cast<int>(CX), 89, &pmmfont::small, kDim);
    alertArt(*alert, 139, 0.62f, 0);
    fx::text(alert->title[0] ? alert->title : alertType(*alert), static_cast<int>(CX), 194, &pmmfont::title, alertAccent(*alert));
    alertText(alert->text, 222, 4, 34, kText);
    auto button = [&](InboxItem item, const char* label, int x, int y, int width) {
      fx::roundRect(x, y, width, 42, 19, pressed == item ? Rgb{39, 61, 74} : Rgb{18, 31, 43});
      fx::text(label, x, y, &pmmfont::small, kText);
    };
    if (index > 0) button(InboxItem::Previous, "Newer", CX - kInboxNavDx, kInboxNavY, 104);
    if (index + 1 < count) button(InboxItem::Next, "Older", CX + kInboxNavDx, kInboxNavY, 104);
    fx::roundRect(CX, kInboxClearY, kInboxClearWidth, kInboxClearHeight, 27,
                  pressed == InboxItem::Clear ? Rgb{67, 103, 119} : Rgb{23, 57, 71});
    fx::text("Clear", static_cast<int>(CX), kInboxClearY, &pmmfont::body, kText);
  }
  fx::text("Blue = back", static_cast<int>(CX), 426, &pmmfont::small, kDim);
  push();
}

// ---------------------------------------------------------------- Connections (Phase 7b)

namespace conn {
constexpr float kRowPhoneY = 108, kRowWifiY = 150;
constexpr float kPillY = 226, kPillDx = 124, kPillW = 112, kPillH = 56;
constexpr float kBtnY = 338, kBtnDx = 86, kBtnW = 160, kBtnH = 64;
constexpr float kMargin = 12;
constexpr Rgb kOff{14, 24, 30}, kOn{20, 56, 72}, kPress{36, 84, 104};
// pill order on screen: Phone, Both, Wi-Fi (route codes 1, 0, 2)
constexpr int kPillRoute[3] = {1, 0, 2};
const char* const kPillName[3] = {"Phone", "Both", "Wi-Fi"};
}  // namespace conn

void drawConnections(const ConnView& v, ConnItem pressed) {
  if (!ready) return;
  using namespace conn;
  fx::bind(canvasMain);
  canvasMain.fillSprite(TFT_BLACK);
  fx::glow(CX, 120, 220, Rgb{0, 30, 50});
  fx::spaced("CONNECTIONS", static_cast<int>(CX), 54, &pmmfont::small, kGray, 3);

  // the phone row
  char b[48];
  Rgb pc = kGray;
  bool phoneUp = false;
  if (v.route == 2) {
    snprintf(b, sizeof(b), "off (Wi-Fi only)");
    pc = kDim;
  } else if (!v.paired) {
    snprintf(b, sizeof(b), "not paired");
  } else if (!v.connected) {
    snprintf(b, sizeof(b), "not connected");
    pc = kAmber;
  } else if (!v.secure) {
    snprintf(b, sizeof(b), "connecting...");
  } else if (!v.phoneOnline) {
    snprintf(b, sizeof(b), "no internet");
    pc = kAmber;
  } else {
    if (v.phoneBattery >= 0) snprintf(b, sizeof(b), "connected  ·  %d%%", v.phoneBattery);
    else snprintf(b, sizeof(b), "connected");
    pc = kGood;
    phoneUp = true;
  }
  phoneIcon(84, kRowPhoneY, 0.9f, phoneUp ? kCyan : kDim);
  fx::text("Phone", 104, static_cast<int>(kRowPhoneY), &pmmfont::body, kText, middle_left);
  fx::text(b, 384, static_cast<int>(kRowPhoneY), &pmmfont::small, pc, middle_right);

  // the Wi-Fi row
  Rgb wc = kGray;
  bool wifiUp = false;
  if (v.route == 1) {
    snprintf(b, sizeof(b), "off (phone only)");
    wc = kDim;
  } else if (v.wifiName && v.wifiName[0]) {
    snprintf(b, sizeof(b), "%.18s", v.wifiName);
    wc = kGood;
    wifiUp = true;
  } else if (v.wifiSaved == 0) {
    snprintf(b, sizeof(b), "none saved");
  } else if (v.route == 0 && phoneUp) {
    snprintf(b, sizeof(b), "standby (phone first)");
  } else {
    snprintf(b, sizeof(b), "on when needed");
  }
  wifiIcon(84, kRowWifiY, 0.9f, wifiUp ? kText : kDim);
  fx::text("Wi-Fi", 104, static_cast<int>(kRowWifiY), &pmmfont::body, kText, middle_left);
  fx::text(b, 384, static_cast<int>(kRowWifiY), &pmmfont::small, wc, middle_right);

  // the mode: Phone / Both / Wi-Fi
  fx::text("use", static_cast<int>(CX), static_cast<int>(kPillY) - 44, &pmmfont::small, kGray);
  for (int i = 0; i < 3; i++) {
    const float x = CX + (i - 1) * kPillDx;
    const bool sel = v.route == kPillRoute[i];
    const bool pr = pressed == (i == 0 ? ConnItem::RoutePhone : i == 1 ? ConnItem::RouteBoth : ConnItem::RouteWifi);
    fx::roundRect(x, kPillY, kPillW, kPillH, 24, pr ? kPress : sel ? kOn : kOff);
    if (i == 0) phoneIcon(x - 32, kPillY, 0.7f, sel ? kCyan : kDim);
    else if (i == 2) wifiIcon(x - 32, kPillY, 0.7f, sel ? kCyan : kDim);
    fx::text(kPillName[i], static_cast<int>(x) + (i == 1 ? 0 : 10), static_cast<int>(kPillY), &pmmfont::body,
             sel ? kCyan : kGray);
  }
  const char* explain = v.route == 1   ? "Wi-Fi stays off: best battery"
                        : v.route == 2 ? "Bluetooth off: the phone is not used"
                                       : "the phone first, Wi-Fi as backup";
  fx::text(explain, static_cast<int>(CX), static_cast<int>(kPillY) + 46, &pmmfont::small, kGray);

  // Pair a new phone
  const float px = CX - kBtnDx, qx = CX + kBtnDx;
  const bool pairOpen = v.pairLeftS > 0;
  const bool pairOk = v.route != 2;
  fx::roundRect(px, kBtnY, kBtnW, kBtnH, 26,
                pressed == ConnItem::Pair && pairOk ? kPress : pairOpen ? kOn : kOff, pairOk ? 1.0f : 0.45f);
  if (pairOpen) {
    snprintf(b, sizeof(b), "open  %lu:%02lu", static_cast<unsigned long>(v.pairLeftS / 60),
             static_cast<unsigned long>(v.pairLeftS % 60));
    fx::text("Pairing", static_cast<int>(px), static_cast<int>(kBtnY) - 11, &pmmfont::body, kCyan);
    fx::text(b, static_cast<int>(px), static_cast<int>(kBtnY) + 15, &pmmfont::small, kGray);
  } else {
    fx::text("Pair a phone", static_cast<int>(px), static_cast<int>(kBtnY) - 11, &pmmfont::body,
             pairOk ? kText : kDim);
    fx::text(pairOk ? "2 minutes to pair" : "not in Wi-Fi only", static_cast<int>(px), static_cast<int>(kBtnY) + 15,
             &pmmfont::small, kDim);
  }

  // Forget phone (tap twice)
  const Rgb fbg = v.forgetArmed ? Rgb{96, 22, 30} : pressed == ConnItem::Forget && v.paired ? kPress : kOff;
  fx::roundRect(qx, kBtnY, kBtnW, kBtnH, 26, fbg, v.paired ? 1.0f : 0.45f);
  fx::text(v.forgetArmed ? "Tap again" : "Forget phone", static_cast<int>(qx), static_cast<int>(kBtnY) - 11,
           &pmmfont::body, v.forgetArmed || v.paired ? kText : kDim);
  fx::text(v.forgetArmed ? "to forget it" : v.paired ? "unpair it" : "none paired", static_cast<int>(qx),
           static_cast<int>(kBtnY) + 15, &pmmfont::small, v.forgetArmed ? kText : kDim);

  if (pairOpen) fx::text("open MiniMux Link on the phone", static_cast<int>(CX), 398, &pmmfont::small, kCyan);
  fx::text("swipe down or blue = back", static_cast<int>(CX), 426, &pmmfont::small, kDim);
  push();
}

ConnItem connHit(int x, int y) {
  using namespace conn;
  if (fabsf(y - kPillY) <= kPillH / 2 + kMargin) {
    for (int i = 0; i < 3; i++)
      if (fabsf(x - (CX + (i - 1) * kPillDx)) <= kPillW / 2 + kMargin / 2)
        return i == 0 ? ConnItem::RoutePhone : i == 1 ? ConnItem::RouteBoth : ConnItem::RouteWifi;
  }
  if (fabsf(y - kBtnY) <= kBtnH / 2 + kMargin) {
    if (fabsf(x - (CX - kBtnDx)) <= kBtnW / 2 + kMargin / 2) return ConnItem::Pair;
    if (fabsf(x - (CX + kBtnDx)) <= kBtnW / 2 + kMargin / 2) return ConnItem::Forget;
  }
  return ConnItem::None;
}

// ---------------------------------------------------------------- Wi-Fi on the pod

namespace wifiui {
constexpr float kRowY0 = 128, kRowDy = 70, kRowW = 340, kRowH = 58;
}  // namespace wifiui

void drawWifiList(const WifiRow* rows, int n, int first, int pressed, const char* status) {
  if (!ready) return;
  using namespace wifiui;
  fx::bind(canvasMain);
  canvasMain.fillSprite(TFT_BLACK);
  fx::glow(CX, CY, 200, Rgb{0, 30, 46}, 1);
  fx::spaced("WI-FI", static_cast<int>(CX), 58, &pmmfont::small, kCyan, 3);
  if (status && status[0]) fx::text(status, static_cast<int>(CX), 84, &pmmfont::small, kGray);
  for (int k = 0; k < kWifiRowsVisible && first + k < n; k++) {
    const int i = first + k;
    const WifiRow& r = rows[i];
    const float y = kRowY0 + k * kRowDy;
    const bool action = r.bars < 0;
    fx::roundRect(CX, y, kRowW, kRowH, 24,
                  i == pressed ? Rgb{36, 84, 104} : action ? Rgb{20, 30, 24} : Rgb{14, 24, 30});
    if (action) {
      fx::text(r.name, static_cast<int>(CX), static_cast<int>(y), &pmmfont::body, kGood);
      continue;
    }
    // name (cut to fit), lock, signal bars
    char nm[24];
    snprintf(nm, sizeof(nm), "%s", r.name[0] ? r.name : "(hidden)");
    if (strlen(r.name) > 17) strcpy(nm + 15, "..");
    fx::text(nm, static_cast<int>(CX - kRowW / 2 + 26), static_cast<int>(y), &pmmfont::body, kText, middle_left);
    const float bx = CX + kRowW / 2 - 70;
    for (int b = 0; b < 4; b++) {
      const float h = 8 + b * 6;
      fx::roundRect(bx + b * 11, y + 12 - h / 2, 7, h, 2, b < r.bars ? kCyan : Rgb{40, 48, 56});
    }
    if (r.lock) {  // a small padlock
      const float lx = bx + 52, ly = y + 4;
      fx::roundRect(lx, ly, 14, 11, 2.5f, kGray);
      fx::line(lx - 4, ly - 5, lx - 4, ly - 10, 1.4f, kGray);
      fx::line(lx + 4, ly - 5, lx + 4, ly - 10, 1.4f, kGray);
      fx::line(lx - 4, ly - 10, lx + 4, ly - 10, 1.4f, kGray);
    }
  }
  // scroll hints
  if (first + kWifiRowsVisible < n)
    fx::text("swipe up for more", static_cast<int>(CX), static_cast<int>(kRowY0 + kWifiRowsVisible * kRowDy) - 18,
             &pmmfont::small, kDim);
  fx::text("blue = back", static_cast<int>(CX), 424, &pmmfont::small, kDim);
  push();
}

int wifiListHit(int x, int y, int first, int n) {
  using namespace wifiui;
  if (fabsf(x - CX) > kRowW / 2 + 10) return -1;
  for (int k = 0; k < kWifiRowsVisible && first + k < n; k++)
    if (fabsf(y - (kRowY0 + k * kRowDy)) <= kRowH / 2 + 5) return first + k;
  return -1;
}

namespace kb {
constexpr float kRingR = 205;    // key centres
constexpr float kCenterR = 150;  // inside this = the middle (show/hide)
constexpr const char* kSym = "!@#$%&*-_.?/+=:";            // 15, on the digits page
constexpr const char* kSym2 = ",;'\"()~^<>[]{}|\\`";       // 17, on the symbols page

// The keys of a page, in ring order (clockwise from the top).
int keys(KbPage page, int* out) {
  int n = 0;
  switch (page) {
    case KbPage::Lower:
    case KbPage::Upper:
      for (char c = 'a'; c <= 'z'; c++) out[n++] = page == KbPage::Upper ? c - 32 : c;
      out[n++] = kKeyShift;
      out[n++] = kKeyDigits;
      break;
    case KbPage::Digits:
      for (char c = '1'; c <= '9'; c++) out[n++] = c;
      out[n++] = '0';
      for (const char* s = kSym; *s; s++) out[n++] = *s;
      out[n++] = ' ';
      out[n++] = kKeySymbols;
      out[n++] = kKeyLetters;
      break;
    case KbPage::Symbols:
      for (const char* s = kSym2; *s; s++) out[n++] = *s;
      out[n++] = ' ';
      out[n++] = kKeyDigits;
      out[n++] = kKeyLetters;
      break;
  }
  return n;
}

void keyPos(int i, int n, float& x, float& y) {
  const float a = (-90.0f + (i + 0.5f) * 360.0f / n) * static_cast<float>(M_PI) / 180.0f;
  x = CX + kRingR * cosf(a);
  y = CY + kRingR * sinf(a);
}

const char* label(int code, char* buf) {
  switch (code) {
    case kKeyShift: return "aA";
    case kKeyDigits: return "123";
    case kKeyLetters: return "abc";
    case kKeySymbols: return "#+";
    case ' ': return "spc";
    default:
      buf[0] = static_cast<char>(code);
      buf[1] = 0;
      return buf;
  }
}
}  // namespace kb

void drawKeyboard(const char* ssid, const char* password, bool show, KbPage page, int pressedKey) {
  if (!ready) return;
  fx::bind(canvasMain);
  canvasMain.fillSprite(TFT_BLACK);
  int codes[32];
  const int n = kb::keys(page, codes);
  const float keyR = std::min(22.0f, static_cast<float>(M_PI) * kb::kRingR / n - 2.0f);
  for (int i = 0; i < n; i++) {
    float x, y;
    kb::keyPos(i, n, x, y);
    const bool special = codes[i] < 32 || codes[i] == ' ';
    const bool pr = codes[i] == pressedKey;
    const bool shiftOn = codes[i] == kKeyShift && page == KbPage::Upper;
    fx::disc(x, y, pr ? keyR * 1.35f : keyR, pr ? Rgb{40, 110, 140} : shiftOn ? Rgb{20, 56, 72} : special ? Rgb{20, 30, 24} : Rgb{18, 26, 34});
    char b[2];
    fx::text(kb::label(codes[i], b), static_cast<int>(x), static_cast<int>(y), special ? &pmmfont::small : &pmmfont::body,
             special ? kGood : kText);
  }
  // the middle: network, password, hints
  char nm[24];
  snprintf(nm, sizeof(nm), "%s", ssid);
  if (strlen(ssid) > 18) strcpy(nm + 16, "..");
  fx::text(nm, static_cast<int>(CX), 150, &pmmfont::small, kCyan);
  const size_t len = strlen(password);
  char shown[24];
  const size_t maxShow = 14;
  const size_t from = len > maxShow ? len - maxShow : 0;
  size_t o = 0;
  if (from) {
    shown[o++] = '.';
    shown[o++] = '.';
  }
  for (size_t i = from; i < len && o < sizeof(shown) - 1; i++) shown[o++] = show ? password[i] : '*';
  shown[o] = 0;
  fx::roundRect(CX, 200, 270, 50, 18, Rgb{14, 24, 30});
  fx::text(len ? shown : "type the password", static_cast<int>(CX), 200, len ? &pmmfont::body : &pmmfont::small,
           len ? kText : kDim);
  char cnt[32];
  snprintf(cnt, sizeof(cnt), "%u / 63  ·  tap to %s", static_cast<unsigned>(len), show ? "hide" : "show");
  fx::text(cnt, static_cast<int>(CX), 240, &pmmfont::small, pressedKey == kKeyCenter ? kText : kGray);
  fx::text("blue = delete", static_cast<int>(CX), 280, &pmmfont::small, kGray);
  fx::text("green = connect", static_cast<int>(CX), 304, &pmmfont::small, kGood);
  fx::text("swipe down = back", static_cast<int>(CX), 328, &pmmfont::small, kDim);
  push();
}

int keyboardHit(int x, int y, KbPage page) {
  const float dx = x - CX, dy = y - CY;
  const float r = sqrtf(dx * dx + dy * dy);
  if (r < kb::kCenterR) return kKeyCenter;
  int codes[32];
  const int n = kb::keys(page, codes);
  // nearest key by angle (clockwise from the top)
  float a = atan2f(dy, dx) * 180.0f / static_cast<float>(M_PI) + 90.0f;
  if (a < 0) a += 360.0f;
  const int i = static_cast<int>(a / (360.0f / n)) % n;
  return codes[i];
}

// ---------------------------------------------------------------- details (Phase 8)

namespace {

// label left, value right, on one row
void detailRow(const char* label, const char* value, float y, Rgb vc, float x0 = 92, float x1 = 374) {
  fx::text(label, static_cast<int>(x0), static_cast<int>(y), &pmmfont::small, kGray, middle_left);
  fx::text(value, static_cast<int>(x1), static_cast<int>(y), &pmmfont::body, vc, middle_right);
}

void kwh(char* b, size_t n, float v) {
  if (std::isnan(v)) snprintf(b, n, "--");
  else if (v >= 1000) snprintf(b, n, "%.1f MWh", v / 1000);
  else snprintf(b, n, "%.1f kWh", v);
}

void riskDetail(const Snapshot& s, const Status& st) {
  const Rgb bc = s.valid ? bandColor(s.bandIndex) : kGray;
  fx::glow(CX, 120, 220, fx::scale(bc, 0.14f));
  fx::spaced("RISK DETAILS", static_cast<int>(CX), 52, &pmmfont::small, bc, 3);
  if (!s.valid) {
    fx::text("No data yet", static_cast<int>(CX), 220, &pmmfont::title, kText);
    return;
  }
  char b[48], price[24];
  snprintf(b, sizeof(b), "%d  ·  %s", s.score, s.bandName);
  fx::text(b, static_cast<int>(CX), 86, &pmmfont::title, bc);
  // drivers
  // drivers: name on one line, state and value under it
  float y = 116;
  for (int i = 0; i < s.driverCount; i++, y += 42) {
    const Driver& d = s.drivers[i];
    fx::text(d.label, 84, static_cast<int>(y), &pmmfont::small, kGray, middle_left);
    fx::text(d.state, 84, static_cast<int>(y) + 19, &pmmfont::body, kText, middle_left);
    snprintf(b, sizeof(b), "%d", d.value);
    fx::text(b, 382, static_cast<int>(y) + 10, &pmmfont::title, bc, middle_right);
  }
  y += 2;
  // bitcoin and fear & greed
  y += 6;
  fx::line(74, y - 14, 392, y - 14, 0.6f, fx::scale(bc, 0.4f));
  if (s.btc > 0) {
    thousands(price, sizeof(price), s.btc);
    snprintf(b, sizeof(b), "$%s", price);
    detailRow("Bitcoin", b, y + 6, kText, 74, 392);
    if (!std::isnan(s.ch24)) {
      snprintf(b, sizeof(b), "%s%.2f%%", s.ch24 >= 0 ? "+" : "", s.ch24);
      detailRow("24 hours", b, y + 34, s.ch24 >= 0 ? kGood : kBad, 74, 392);
    }
  }
  if (s.fng >= 0) {
    snprintf(b, sizeof(b), "%d  %s", s.fng, s.fng < 25 ? "extreme fear" : s.fng < 45 ? "fear" : s.fng <= 55 ? "neutral" : s.fng < 75 ? "greed" : "extreme greed");
    detailRow("Fear and Greed", b, y + 62, s.fng < 45 ? kCyan : s.fng <= 55 ? kText : kAmber, 74, 392);
  }
  // 30 days, bigger, coloured by the band ramp
  const float x0 = 110, x1 = 356, yTop = y + 84, yBot = std::min(y + 128, 396.0f);
  if (s.histLen >= 2) {
    int lo = 100, hi = 0;
    for (int i = 0; i < s.histLen; i++) lo = std::min(lo, s.hist[i]), hi = std::max(hi, s.hist[i]);
    lo = std::max(0, lo - 5), hi = std::min(100, hi + 5);
    const float span = std::max(1, hi - lo);
    auto px = [&](int i) { return x0 + (x1 - x0) * i / (s.histLen - 1); };
    auto py = [&](int v) { return yBot - (yBot - yTop) * (v - lo) / span; };
    for (int i = 1; i < s.histLen; i++)
      fx::line(px(i - 1), py(s.hist[i - 1]), px(i), py(s.hist[i]), 1.6f, ramp(static_cast<float>(s.hist[i])));
    fx::disc(px(s.histLen - 1), py(s.hist[s.histLen - 1]), 4, bc);
    snprintf(b, sizeof(b), "%d days: %d to %d", s.histLen, s.hist[0], s.hist[s.histLen - 1]);
    fx::text(b, static_cast<int>(CX), static_cast<int>(yBot) + 18, &pmmfont::small, kDim);
  }
  (void)st;
}

void solarDetail(const Snapshot& s) {
  fx::glow(CX, 110, 220, fx::scale(kSun, 0.14f));
  fx::spaced("SOLAR DETAILS", static_cast<int>(CX), 52, &pmmfont::small, kSun, 3);
  const Solar& p = s.solar;
  if (!s.valid || !p.present) {
    fx::text("No solar data", static_cast<int>(CX), 220, &pmmfont::title, kText);
    return;
  }
  char b[40];
  const bool night = solarNight(p);
  snprintf(b, sizeof(b), night ? "Inverter off" : "%d W now", p.w);
  fx::text(b, static_cast<int>(CX), 86, &pmmfont::title, night ? kGray : kSunHi);
  struct Row {
    const char* label;
    float v;
  } rows[] = {{"Today", p.kwh}, {"Yesterday", p.yd}, {"Best day this month", p.bst}, {"This week", p.wk},
              {"This month", p.mo}, {"This year", p.yr}, {"Lifetime", p.tot}};
  float y = 122;
  for (const Row& r : rows) {
    if (std::isnan(r.v)) continue;  // not reported today
    kwh(b, sizeof(b), r.v);
    detailRow(r.label, b, y, r.label[0] == 'T' && r.label[1] == 'o' ? kSunHi : kText, 70, 396);
    y += 26;
  }
  if (p.pk > 0) {
    char when[16] = "";
    if (p.pkt > 0) {
      const time_t tt = static_cast<time_t>(p.pkt);
      struct tm lt;
      localtime_r(&tt, &lt);
      strftime(when, sizeof(when), " at %H:%M", &lt);
    }
    snprintf(b, sizeof(b), "%d W%s", p.pk, when);
    detailRow("Peak today", b, y, kText, 70, 396);
    y += 26;
  }
  // today's curve, bigger (48 half hours)
  if (p.curLen >= 2) {
    const float x0 = 96, x1 = 370, yTop = y + 8, yBot = std::min(408.0f, y + 70);
    int peak = 1;
    for (int i = 0; i < p.curLen; i++) peak = std::max(peak, p.cur[i]);
    auto px = [&](int i) { return x0 + (x1 - x0) * i / 47.0f; };
    auto py = [&](int v) { return yBot - (yBot - yTop) * v / static_cast<float>(peak); };
    for (int i = 0; i < p.curLen; i++) fx::line(px(i), yBot, px(i), py(p.cur[i]), 2.2f, fx::scale(kSun, 0.55f));
    for (int i = 1; i < p.curLen; i++) fx::line(px(i - 1), py(p.cur[i - 1]), px(i), py(p.cur[i]), 1.4f, kSunHi);
  }
}

void robotDetail(const RobotInfo& ri, uint32_t sinceMs) {
  fx::glow(CX, 110, 220, Rgb{0, 40, 60});
  fx::spaced("LAST QUESTION", static_cast<int>(CX), 52, &pmmfont::small, kCyan, 3);
  if (!ri.reply || !ri.reply[0]) {
    fx::text("Nothing asked yet", static_cast<int>(CX), 210, &pmmfont::title, kText);
    fx::text("hold green and ask me anything", static_cast<int>(CX), 246, &pmmfont::small, kGray);
    return;
  }
  char b[96];
  if (ri.heard && ri.heard[0]) {
    snprintf(b, sizeof(b), "\"%.46s%s\"", ri.heard, strlen(ri.heard) > 46 ? "..." : "");
    fx::text(b, static_cast<int>(CX), 84, &pmmfont::small, kGray);
  }
  robot::textBlock(ri.reply, kText, 100, 318, sinceMs);
  fx::line(90, 330, 376, 330, 0.6f, Rgb{20, 60, 80});
  const bool web = ri.model && strstr(ri.model, "+web");
  char m[48];
  snprintf(m, sizeof(m), "%s", ri.model ? ri.model : "");
  if (char* slash = strchr(m, '/')) memmove(m, slash + 1, strlen(slash));  // drop the vendor
  if (char* sp = strstr(m, " +web")) *sp = 0;
  if (strlen(m) > 24) strcpy(m + 22, "..");
  detailRow("Model", m, 350, kText, 92, 374);
  if (ri.cost >= 0) snprintf(b, sizeof(b), "%s$%.5f", web ? "web search  " : "", ri.cost);
  else snprintf(b, sizeof(b), "--");
  detailRow("This answer", b, 376, ri.cost > 0 ? kAmber : kGood, 92, 374);
  if (ri.todayUsd >= 0) {
    snprintf(b, sizeof(b), "$%.4f%s", ri.todayUsd, ri.asksToday >= 0 ? "" : "");
    detailRow("Today", b, 402, kText, 92, 374);
  }
}

}  // namespace

void drawDetail(Screen s, const Snapshot& snap, const Status& st, const RobotInfo& ri, uint32_t sinceMs) {
  if (!ready) return;
  fx::bind(canvasMain);
  canvasMain.fillSprite(TFT_BLACK);
  if (s == Screen::Risk) riskDetail(snap, st);
  else if (s == Screen::Solar) solarDetail(snap);
  else robotDetail(ri, sinceMs);
  if (s != Screen::Robot && st.via) {
    // how the numbers arrived (Phase 7b)
    linkIcon(st.via, CX - 42, 25, 0.8f);
    fx::text(st.via == 1 ? "via phone" : "via Wi-Fi", static_cast<int>(CX) - 28, 26, &pmmfont::small, kDim,
             middle_left);
  }
  fx::text("tap, swipe down or blue = back", static_cast<int>(CX), 432, &pmmfont::small, kDim);
  push();
}

void drawSpending(const net::Totals& t, int64_t agoS) {
  if (!ready) return;
  fx::bind(canvasMain);
  canvasMain.fillSprite(TFT_BLACK);
  fx::glow(CX, CY, 210, Rgb{0, 30, 16}, 1);
  fx::spaced("ROBOT SPENDING", static_cast<int>(CX), 58, &pmmfont::small, kGray, 3);
  if (!t.valid) {
    fx::text("No numbers yet", static_cast<int>(CX), 210, &pmmfont::title, kText);
    fx::text("ask the robot a question first", static_cast<int>(CX), 250, &pmmfont::small, kGray);
  } else {
    struct Row {
      const char* label;
      const net::Spend& s;
    } rows[] = {{"Today", t.day}, {"This week", t.week}, {"This month", t.month}, {"This year", t.year},
                {"All time", t.total}};
    float y = 108;
    for (const Row& r : rows) {
      fx::text(r.label, 80, static_cast<int>(y), &pmmfont::body, kText, middle_left);
      char b[40];
      snprintf(b, sizeof(b), "$%.4f", r.s.usd);
      fx::text(b, 386, static_cast<int>(y), &pmmfont::body, r.s.usd > 0 ? kAmber : kGood, middle_right);
      snprintf(b, sizeof(b), "%d answer%s  ·  %d free", r.s.asks, r.s.asks == 1 ? "" : "s", r.s.free);
      fx::text(b, 80, static_cast<int>(y) + 24, &pmmfont::small, kGray, middle_left);
      y += 58;
    }
    if (agoS >= 0) {
      char ago[24], b[48];
      agoText(ago, sizeof(ago), agoS);
      snprintf(b, sizeof(b), "as of the last question, %s", ago);
      fx::text(b, static_cast<int>(CX), 396, &pmmfont::small, kDim);
    }
  }
  fx::text("swipe down or blue = back", static_cast<int>(CX), 422, &pmmfont::small, kDim);
  push();
}

// Quick menu layout (y of each row's centre). Hit areas = drawn shapes plus a
// margin.
namespace quick {
constexpr float kRouteY = 92, kRouteW = 260, kRouteH = 58;
constexpr float kVolY = 212, kVolDx = 116, kVolR = 30;
constexpr float kBriY = 292, kBriDx = 106, kBriW = 96, kBriH = 50;
constexpr float kTogY = 368, kTogDx = 90, kTogW = 168, kTogH = 60;
constexpr float kMargin = 12;
constexpr Rgb kOff{14, 24, 30}, kOn{20, 56, 72}, kPress{36, 84, 104};
const char* const kBriNames[kBrightSteps] = {"Low", "Mid", "High"};
}  // namespace quick

void drawQuick(const QuickView& v, QuickItem pressed, float slide) {
  if (!ready) return;
  using namespace quick;
  fx::bind(canvasMain);
  canvasMain.fillSprite(TFT_BLACK);
  // ease out: fast at first, settling at the end
  const float s = std::min(1.0f, std::max(0.0f, slide));
  const float e = 1 - (1 - s) * (1 - s) * (1 - s);
  const float dy = -(1 - e) * W;
  const int iy = static_cast<int>(dy);
  const float a = e;  // fade in with the slide

  fx::spaced("SETTINGS", static_cast<int>(CX), 46 + iy, &pmmfont::small, kGray, 3);

  // the connection pill (Phase 7b): what carries requests; a tap switches the mode
  {
    const float ry = kRouteY + dy;
    fx::roundRect(CX, ry, kRouteW, kRouteH, 24, pressed == QuickItem::Route ? kPress : Rgb{18, 34, 44}, a);
    char r[40];
    Rgb rc = kGray;
    if (v.routeFlash && v.routeFlash[0]) {
      snprintf(r, sizeof(r), "%s", v.routeFlash);
      rc = kCyan;
    } else if (v.link == 1) {
      if (v.phoneBattery >= 0) snprintf(r, sizeof(r), "Phone %d%%", v.phoneBattery);
      else snprintf(r, sizeof(r), "Phone");
      rc = kCyan;
    } else if (v.link == 2) {
      snprintf(r, sizeof(r), "Wi-Fi");
      rc = kText;
    } else {
      snprintf(r, sizeof(r), "Offline");
    }
    char mode[40];
    snprintf(mode, sizeof(mode), "%s  ·  tap to change",
             v.route == 1 ? "phone only" : v.route == 2 ? "Wi-Fi only" : "phone + Wi-Fi");
    // the icon sits beside the top line; the mode line is centred under both
    const int tw = fx::textWidth(r, &pmmfont::body);
    linkIcon(v.link, CX - tw / 2.0f - 6, ry - 12, a);
    fx::text(r, static_cast<int>(CX) + 12, static_cast<int>(ry) - 11, &pmmfont::body, rc, middle_center, a);
    fx::text(mode, static_cast<int>(CX), static_cast<int>(ry) + 14, &pmmfont::small, kGray, middle_center, a);
  }

  // status row: battery · last update · today's spend
  char st[96], part[32];
  st[0] = 0;
  if (v.battery >= 0) {
    snprintf(part, sizeof(part), "pod %d%%%s", v.battery, v.usb ? " charging" : "");
    strncat(st, part, sizeof(st) - strlen(st) - 1);
  }
  if (v.updatedAgoS >= 0) {
    char ago[24];
    agoText(ago, sizeof(ago), v.updatedAgoS);
    snprintf(part, sizeof(part), "%supdated %s", st[0] ? "  ·  " : "", ago);
  } else {
    snprintf(part, sizeof(part), "%snot updated yet", st[0] ? "  ·  " : "");
  }
  strncat(st, part, sizeof(st) - strlen(st) - 1);
  // two short lines: one long line ran past the round edge
  fx::text(st, static_cast<int>(CX), 141 + iy, &pmmfont::small, kGray, middle_center, a);
  if (v.todayUsd >= 0) {
    snprintf(part, sizeof(part), "robot today $%.4f", v.todayUsd);
    fx::text(part, static_cast<int>(CX), 160 + iy, &pmmfont::small, kDim, middle_center, a);
  }

  // Volume: − [bars] +
  const float vy = kVolY + dy;
  fx::disc(CX - kVolDx, vy, kVolR, pressed == QuickItem::VolumeDown ? kPress : kOff);
  fx::disc(CX + kVolDx, vy, kVolR, pressed == QuickItem::VolumeUp ? kPress : kOff);
  fx::line(CX - kVolDx - 11, vy, CX - kVolDx + 11, vy, 2.5f, kCyan);
  fx::line(CX + kVolDx - 11, vy, CX + kVolDx + 11, vy, 2.5f, kCyan);
  fx::line(CX + kVolDx, vy - 11, CX + kVolDx, vy + 11, 2.5f, kCyan);
  for (int i = 0; i < kVolumeSteps; i++) {
    const float bx = CX - 48 + i * 24, bh = 10 + i * 6;
    fx::roundRect(bx, vy + 14 - bh / 2, 14, bh, 4, i < v.volume ? kCyan : Rgb{30, 38, 44});
  }
  fx::text(v.volume == 0 ? "sound off" : "volume", static_cast<int>(CX), static_cast<int>(vy) - 30, &pmmfont::small,
           kGray);

  // Brightness: Low / Mid / High
  const float by = kBriY + dy;
  fx::text("brightness", static_cast<int>(CX), static_cast<int>(by) - 44, &pmmfont::small, kGray);
  for (int i = 0; i < kBrightSteps; i++) {
    const float bx = CX + (i - 1) * kBriDx;
    const bool sel = i == v.bright;
    const bool pr = pressed == static_cast<QuickItem>(static_cast<int>(QuickItem::Bright0) + i);
    fx::roundRect(bx, by, kBriW, kBriH, 22, pr ? kPress : sel ? kOn : kOff);
    fx::text(kBriNames[i], static_cast<int>(bx), static_cast<int>(by), &pmmfont::body, sel ? kCyan : kGray);
  }

  // Toggles: Vibration, Voice
  const float ty = kTogY + dy;
  struct Tog {
    const char* name;
    bool on;
    QuickItem item;
    float x;
  } togs[2] = {{"Vibration", v.vibration, QuickItem::Vibration, CX - kTogDx},
               {"Voice", v.voice, QuickItem::Voice, CX + kTogDx}};
  for (const Tog& t : togs) {
    fx::roundRect(t.x, ty, kTogW, kTogH, 28, pressed == t.item ? kPress : t.on ? kOn : kOff);
    fx::text(t.name, static_cast<int>(t.x), static_cast<int>(ty) - 11, &pmmfont::body, t.on ? kText : kGray);
    fx::text(t.on ? "on" : "off", static_cast<int>(t.x), static_cast<int>(ty) + 15, &pmmfont::small,
             t.on ? kGood : kDim);
  }
  fx::text("swipe up or blue = close", static_cast<int>(CX), 432 + iy, &pmmfont::small, kDim);
  push();
}

QuickItem quickHit(int x, int y) {
  using namespace quick;
  if (fabsf(y - kRouteY) <= kRouteH / 2 + kMargin && fabsf(x - CX) <= kRouteW / 2 + kMargin) return QuickItem::Route;
  if (fabsf(y - kVolY) <= kVolR + kMargin + 6) {
    if (fabsf(x - (CX - kVolDx)) <= kVolR + kMargin + 10) return QuickItem::VolumeDown;
    if (fabsf(x - (CX + kVolDx)) <= kVolR + kMargin + 10) return QuickItem::VolumeUp;
  }
  if (fabsf(y - kBriY) <= kBriH / 2 + kMargin) {
    for (int i = 0; i < kBrightSteps; i++)
      if (fabsf(x - (CX + (i - 1) * kBriDx)) <= kBriW / 2 + kMargin / 2)
        return static_cast<QuickItem>(static_cast<int>(QuickItem::Bright0) + i);
  }
  if (fabsf(y - kTogY) <= kTogH / 2 + kMargin) {
    if (fabsf(x - (CX - kTogDx)) <= kTogW / 2 + kMargin / 2) return QuickItem::Vibration;
    if (fabsf(x - (CX + kTogDx)) <= kTogW / 2 + kMargin / 2) return QuickItem::Voice;
  }
  return QuickItem::None;
}

// Phase 2b: a reminder from Pocket's memory (the design notes).
// A small bell that rings for the first two seconds, the text, and what the
// gestures do.
void drawReminder(const char* text, uint32_t sinceMs) {
  if (!ready) return;
  fx::bind(canvasMain);
  canvasMain.fillSprite(TFT_BLACK);
  fx::glow(CX, CY, 215, Rgb{44, 28, 0}, 1);
  const float swing = sinceMs < 2000 ? sinf(sinceMs / 60.0f) * 9.0f * (1.0f - sinceMs / 2000.0f) : 0;
  const float bx = CX + swing, by = 104;
  fx::arc(bx, by + 2, 20, 9, 180, 360, kAmber, kAmber);            // the dome
  fx::roundRect(bx, by + 10, 40, 16, 3, kAmber);                    // the body
  fx::roundRect(bx, by + 21, 54, 6, 3, kAmber);                     // the rim
  fx::disc(bx + swing * 0.6f, by + 30, 5, kAmber);                  // the clapper
  fx::disc(CX, by - 22, 3.5f, kAmber);                              // the hook
  fx::spaced("REMINDER", static_cast<int>(CX), 160, &pmmfont::small, kAmber, 3);
  robot::textBlock(text, kText, 190, 318, sinceMs);
  fx::text("tap = done", static_cast<int>(CX), 352, &pmmfont::body, kGood);
  fx::text("swipe = again in 1 hour", static_cast<int>(CX), 384, &pmmfont::small, kGray);
  fx::text("blue = close", static_cast<int>(CX), 410, &pmmfont::small, kDim);
  push();
}

void drawMessage(const char* title, const char* line1, const char* line2) {
  if (!ready) return;
  fx::bind(canvasMain);
  canvasMain.fillSprite(TFT_BLACK);
  fx::glow(CX, CY, 200, Rgb{0, 34, 48}, 1);
  fx::text(title, static_cast<int>(CX), 196, &pmmfont::title, kCyan);
  fx::text(line1, static_cast<int>(CX), 240, &pmmfont::body, kText);
  if (line2) fx::text(line2, static_cast<int>(CX), 274, &pmmfont::small, kGray);
  push();
}

}  // namespace ui