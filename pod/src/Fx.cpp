// The per-pixel shapes run from internal RAM (IRAM_ATTR): from flash their
// loops waited on the code cache (smoother screens, 2026-11-27).
#include "Fx.h"

#include <Arduino.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include <esp_heap_caps.h>

// The per-pixel loops: optimised for speed (the rest of the firmware is built
// for size, see platformio.ini).
#pragma GCC optimize("O2")

namespace fx {

uint32_t gProf[8] = {0};  // pod-dev profiling: us per drawing kind (glow, rrect, disc, arc, line, text, crescent, vfade)
#ifdef POD_DEV
struct ProfT {
  int k;
  uint32_t t0;
  explicit ProfT(int kind) : k(kind), t0(micros()) {}
  ~ProfT() { gProf[k] += micros() - t0; }
};
#else
struct ProfT {  // the release build does not time its drawing
  explicit ProfT(int) {}
};
#endif

namespace {

M5Canvas* cv = nullptr;
uint16_t* buf = nullptr;  // M5GFX keeps 16-bit sprite pixels byte-swapped (RGB565 big-endian)
int W = 0, H = 0;

inline uint16_t pack(int r, int g, int b) {
  const uint16_t v = static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
  return static_cast<uint16_t>((v >> 8) | (v << 8));
}

inline void unpack(uint16_t raw, int& r, int& g, int& b) {
  const uint16_t v = static_cast<uint16_t>((raw >> 8) | (raw << 8));
  r = (v >> 8) & 0xF8;
  r |= r >> 5;
  g = (v >> 3) & 0xFC;
  g |= g >> 6;
  b = (v << 3) & 0xF8;
  b |= b >> 5;
}

// a = 0..256
inline void blendPx(int x, int y, Rgb c, int a) {
  if (static_cast<unsigned>(x) >= static_cast<unsigned>(W) || static_cast<unsigned>(y) >= static_cast<unsigned>(H)) return;
  uint16_t& p = buf[y * W + x];
  if (a >= 256) {
    p = pack(c.r, c.g, c.b);
    return;
  }
  int r, g, b;
  unpack(p, r, g, b);
  r += ((c.r - r) * a) >> 8;
  g += ((c.g - g) * a) >> 8;
  b += ((c.b - b) * a) >> 8;
  p = pack(r, g, b);
}

// 4x4 ordered dither, so dark glows do not show 16-bit colour rings
constexpr uint8_t kBayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

inline void addPx(int x, int y, Rgb c, int a) {
  if (static_cast<unsigned>(x) >= static_cast<unsigned>(W) || static_cast<unsigned>(y) >= static_cast<unsigned>(H)) return;
  uint16_t& p = buf[y * W + x];
  int r, g, b;
  unpack(p, r, g, b);
  const int d = kBayer[((y & 3) << 2) | (x & 3)];  // 0..15
  r = std::min(255, r + ((c.r * a) >> 8) + (d >> 1));
  g = std::min(255, g + ((c.g * a) >> 8) + (d >> 2));
  b = std::min(255, b + ((c.b * a) >> 8) + (d >> 1));
  p = pack(r, g, b);
}

// addPx on a pixel the caller has already checked and found
inline void addRaw(uint16_t& p, int x, int y, Rgb c, int a) {
  int r, g, b;
  unpack(p, r, g, b);
  const int d = kBayer[((y & 3) << 2) | (x & 3)];  // 0..15
  r = std::min(255, r + ((c.r * a) >> 8) + (d >> 1));
  g = std::min(255, g + ((c.g * a) >> 8) + (d >> 2));
  b = std::min(255, b + ((c.b * a) >> 8) + (d >> 1));
  p = pack(r, g, b);
}

int tx0 = 1 << 20, ty0 = 1 << 20, tx1 = -1, ty1 = -1;
inline void track(float x0, float y0, float x1, float y1) {
  tx0 = std::min(tx0, static_cast<int>(x0) - 1);
  ty0 = std::min(ty0, static_cast<int>(y0) - 1);
  tx1 = std::max(tx1, static_cast<int>(x1) + 1);
  ty1 = std::max(ty1, static_cast<int>(y1) + 1);
}

inline int alpha256(float cov) { return cov >= 1.0f ? 256 : static_cast<int>(cov * 256.0f); }

// atan2 in degrees 0..360, about 0.01 degree error: plenty for pixels.
inline float atanDeg(float y, float x) {
  const float ax = fabsf(x), ay = fabsf(y);
  const float mx = std::max(ax, ay);
  if (mx == 0) return 0;
  const float a = std::min(ax, ay) / mx;
  const float s = a * a;
  float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
  if (ay > ax) r = 1.57079637f - r;
  if (x < 0) r = 3.14159274f - r;
  if (y < 0) r = -r;
  float d = r * 57.2957795f;
  if (d < 0) d += 360.0f;
  return d;
}

struct TwoStops {
  Rgb a, b;
};
Rgb twoStops(float t, const void* ctx) {
  const TwoStops* s = static_cast<const TwoStops*>(ctx);
  return mix(s->a, s->b, t);
}

}  // namespace

Rgb mix(Rgb a, Rgb b, float t) {
  t = clamp01(t);
  return Rgb{static_cast<uint8_t>(a.r + (b.r - a.r) * t), static_cast<uint8_t>(a.g + (b.g - a.g) * t),
             static_cast<uint8_t>(a.b + (b.b - a.b) * t)};
}

Rgb scale(Rgb c, float k) {
  k = clamp01(k);
  return Rgb{static_cast<uint8_t>(c.r * k), static_cast<uint8_t>(c.g * k), static_cast<uint8_t>(c.b * k)};
}

uint32_t to888(Rgb c) { return (static_cast<uint32_t>(c.r) << 16) | (c.g << 8) | c.b; }

void bind(M5Canvas& canvas) {
  cv = &canvas;
  buf = static_cast<uint16_t*>(canvas.getBuffer());
  W = canvas.width();
  H = canvas.height();
}

void arc(float cx, float cy, float rMid, float hw, float deg0, float deg1, Rgb c0, Rgb c1, float alpha) {
  ProfT prof_(3);
  const TwoStops s{c0, c1};
  arc(cx, cy, rMid, hw, deg0, deg1, twoStops, &s, alpha);
}

// Ring lookup tables: the geometry of a ring (which pixels, their angle and
// distance from the centre line) is computed once and reused every frame, so
// drawing an arc costs no square roots or arctangents.
struct RingLut {
  float cx = 0, cy = 0, rMid = 0, hw = 0;
  int n = 0;
  uint16_t* x = nullptr;
  uint16_t* y = nullptr;
  uint16_t* ang = nullptr;  // degrees * 100
  uint8_t* dr = nullptr;    // |r - rMid| in 1/16 px
  uint32_t used = 0;
};
RingLut luts[8];
uint32_t lutClock = 0;

RingLut* ringLut(float cx, float cy, float rMid, float hw) {
  for (RingLut& l : luts)
    if (l.n && l.cx == cx && l.cy == cy && l.rMid == rMid && l.hw == hw) {
      l.used = ++lutClock;
      return &l;
    }
  if ((hw + 1.0f) * 16.0f > 255.0f) return nullptr;
  RingLut* v = &luts[0];
  for (RingLut& l : luts)
    if (l.used < v->used) v = &l;
  free(v->x);
  free(v->y);
  free(v->ang);
  free(v->dr);
  *v = RingLut();
  const float ro = rMid + hw + 1.0f, ri = std::max(0.0f, rMid - hw - 1.0f);
  const int cap = static_cast<int>(3.2f * (ro * ro - ri * ri)) + 64;
  v->x = static_cast<uint16_t*>(heap_caps_malloc(cap * 2, MALLOC_CAP_SPIRAM));
  v->y = static_cast<uint16_t*>(heap_caps_malloc(cap * 2, MALLOC_CAP_SPIRAM));
  v->ang = static_cast<uint16_t*>(heap_caps_malloc(cap * 2, MALLOC_CAP_SPIRAM));
  v->dr = static_cast<uint8_t*>(heap_caps_malloc(cap, MALLOC_CAP_SPIRAM));
  if (!v->x || !v->y || !v->ang || !v->dr) return nullptr;
  int n = 0;
  const int y0 = std::max(0, static_cast<int>(cy - ro)), y1 = std::min(H - 1, static_cast<int>(cy + ro) + 1);
  const int x0 = std::max(0, static_cast<int>(cx - ro)), x1 = std::min(W - 1, static_cast<int>(cx + ro) + 1);
  for (int y = y0; y <= y1 && n < cap; y++) {
    for (int x = x0; x <= x1 && n < cap; x++) {
      const float dx = x - cx, dy = y - cy;
      const float r = sqrtf(dx * dx + dy * dy);
      const float d = fabsf(r - rMid);
      if (d > hw + 1.0f) continue;
      v->x[n] = static_cast<uint16_t>(x);
      v->y[n] = static_cast<uint16_t>(y);
      v->ang[n] = static_cast<uint16_t>(atanDeg(dy, dx) * 100.0f);
      v->dr[n] = static_cast<uint8_t>(d * 16.0f);
      n++;
    }
  }
  v->cx = cx;
  v->cy = cy;
  v->rMid = rMid;
  v->hw = hw;
  v->n = n;
  v->used = ++lutClock;
  return v;
}

void warmRing(float cx, float cy, float rMid, float hw) {
  if (buf) ringLut(cx, cy, rMid, hw);
}

IRAM_ATTR void arc(float cx, float cy, float rMid, float hw, float deg0, float deg1, Grad grad, const void* ctx, float alpha) {
  ProfT prof_(3);
  if (!buf || alpha <= 0) return;
  float span = deg1 - deg0;
  if (span <= 0) return;
  const bool full = span >= 360.0f;
  if (full) span = 360.0f;
  deg0 = fmodf(deg0, 360.0f);
  if (deg0 < 0) deg0 += 360.0f;
  const float r0 = deg0 * 0.0174532925f, r1 = (deg0 + span) * 0.0174532925f;
  const float cap0x = cx + rMid * cosf(r0), cap0y = cy + rMid * sinf(r0);
  const float cap1x = cx + rMid * cosf(r1), cap1y = cy + rMid * sinf(r1);
  track(cx - rMid - hw - 1, cy - rMid - hw - 1, cx + rMid + hw + 1, cy + rMid + hw + 1);
  const Rgb end0 = grad(0, ctx), end1 = grad(1, ctx);
  const bool flat = grad == twoStops && end0.r == end1.r && end0.g == end1.g && end0.b == end1.b;
  const float capMargin = (hw + 1.5f) / std::max(1.0f, rMid) * 57.2957795f;  // degrees

  if (full && flat) {
    // plain ring in one colour: scan the annulus row by row, no table needed
    const float ro = rMid + hw + 1.0f, ri = std::max(0.0f, rMid - hw - 1.0f);
    const int y0 = std::max(0, static_cast<int>(cy - ro)), y1 = std::min(H - 1, static_cast<int>(cy + ro) + 1);
    for (int y = y0; y <= y1; y++) {
      const float dy = y - cy;
      const float xo2 = ro * ro - dy * dy;
      if (xo2 <= 0) continue;
      const float xo = sqrtf(xo2);
      const float xi2 = ri * ri - dy * dy;
      const float xi = xi2 > 0 ? sqrtf(xi2) : 0.0f;
      // spans of this row: [cx-xo, cx-xi] and [cx+xi, cx+xo], or one span when the row misses the hole
      int spans[2][2];
      int ns;
      if (xi2 <= 0) {
        spans[0][0] = static_cast<int>(cx - xo) - 1;
        spans[0][1] = static_cast<int>(cx + xo) + 1;
        ns = 1;
      } else {
        spans[0][0] = static_cast<int>(cx - xo) - 1;
        spans[0][1] = static_cast<int>(cx - xi) + 1;
        spans[1][0] = static_cast<int>(cx + xi) - 1;
        spans[1][1] = static_cast<int>(cx + xo) + 1;
        ns = 2;
      }
      for (int k = 0; k < ns; k++) {
        const int lo = std::max(0, spans[k][0]), hi = std::min(W - 1, spans[k][1]);
        for (int x = lo; x <= hi; x++) {
          const float dx = x - cx;
          const float cov = hw + 0.5f - fabsf(sqrtf(dx * dx + dy * dy) - rMid);
          if (cov > 0) blendPx(x, y, end0, alpha256(std::min(1.0f, cov) * alpha));
        }
      }
    }
    return;
  }

  // Small arcs (the face's mouths, icons) move from frame to frame: building
  // a table for each new position cost more than it saved and pushed the big
  // rings' tables out (a 0.2 s hitch each time a ring was redrawn). They are
  // scanned directly over the ring's rows (smoother screens, 2026-11-27).
  if (rMid < 60) {
    const float ro = rMid + hw + 1.0f, ri = std::max(0.0f, rMid - hw - 1.0f);
    // the box the arc can reach: its ends, and the sides it passes (a smile
    // only touches the bottom of its circle)
    float bx0 = std::min(cap0x, cap1x), bx1 = std::max(cap0x, cap1x);
    float by0 = std::min(cap0y, cap1y), by1 = std::max(cap0y, cap1y);
    for (int q = 0; q < 8; q++) {
      const float qa = q * 90.0f;
      float rel = qa - deg0;
      while (rel < 0) rel += 360.0f;
      if (full || rel <= span) {
        const float qx = cx + rMid * cosf(qa * 0.0174532925f), qy = cy + rMid * sinf(qa * 0.0174532925f);
        bx0 = std::min(bx0, qx), bx1 = std::max(bx1, qx), by0 = std::min(by0, qy), by1 = std::max(by1, qy);
      }
    }
    const float pad = hw + 2.0f;
    const int y0 = std::max({0, static_cast<int>(cy - ro), static_cast<int>(by0 - pad)});
    const int y1 = std::min({H - 1, static_cast<int>(cy + ro) + 1, static_cast<int>(by1 + pad) + 1});
    const int bxa = static_cast<int>(bx0 - pad), bxb = static_cast<int>(bx1 + pad) + 1;
    const float hwc = hw + 0.5f;
    Rgb steps[65];
    if (!flat)
      for (int i = 0; i <= 64; i++) steps[i] = grad(i / 64.0f, ctx);
    const float a0 = deg0, aSpanF = span;
    for (int y = y0; y <= y1; y++) {
      const float dy = y - cy;
      const float xo2 = ro * ro - dy * dy;
      if (xo2 <= 0) continue;
      const float xo = sqrtf(xo2);
      const int lo = std::max({0, static_cast<int>(cx - xo) - 1, bxa}),
                hi = std::min({W - 1, static_cast<int>(cx + xo) + 1, bxb});
      const float xi2 = ri * ri - dy * dy;
      const float xi = xi2 > 0 ? sqrtf(xi2) : -1.0f;
      for (int x = lo; x <= hi; x++) {
        const float dx = x - cx;
        if (xi > 0 && fabsf(dx) < xi - 1) continue;  // the hole
        const float r = sqrtf(dx * dx + dy * dy);
        float dist = fabsf(r - rMid);
        if (dist > hw + 1.0f) continue;
        float a = atanDeg(dy, dx) - a0;
        if (a < 0) a += 360.0f;
        Rgb c = end0;
        if (!full && a > aSpanF) {
          const float past = a - aSpanF, before = 360.0f - a;
          if (past > capMargin && before > capMargin) continue;
          if (before < past) {
            dist = sqrtf((x - cap0x) * (x - cap0x) + (y - cap0y) * (y - cap0y));
          } else {
            dist = sqrtf((x - cap1x) * (x - cap1x) + (y - cap1y) * (y - cap1y));
            c = end1;
          }
        } else if (!flat) {
          c = steps[std::min(64, static_cast<int>(a / aSpanF * 64.0f))];
        }
        const float cov = hwc - dist;
        if (cov <= 0) continue;
        blendPx(x, y, c, alpha256(std::min(1.0f, cov) * alpha));
      }
    }
    return;
  }

  RingLut* lut = ringLut(cx, cy, rMid, hw);
  if (!lut) return;
  const int aStart = static_cast<int>(deg0 * 100.0f);
  const int aSpan = static_cast<int>(span * 100.0f);
  const int aMargin = static_cast<int>(capMargin * 100.0f) + 1;
  const float invSpan = 1.0f / aSpan;
  const float hwc = hw + 0.5f;
  // colour steps along the arc: compute the gradient 64 times, not per pixel
  Rgb steps[65];
  if (!flat)
    for (int i = 0; i <= 64; i++) steps[i] = grad(i / 64.0f, ctx);
  for (int i = 0; i < lut->n; i++) {
    float dist;
    int a = lut->ang[i] - aStart;
    if (a < 0) a += 36000;
    Rgb c = end0;
    if (full || a <= aSpan) {
      dist = lut->dr[i] * 0.0625f;
      if (!flat) c = steps[static_cast<int>(a * invSpan * 64.0f)];
    } else {
      // outside the arc: only the round caps
      const int past = a - aSpan, before = 36000 - a;
      if (past > aMargin && before > aMargin) continue;
      const float x = lut->x[i], y = lut->y[i];
      if (before < past) {
        dist = sqrtf((x - cap0x) * (x - cap0x) + (y - cap0y) * (y - cap0y));
        c = end0;
      } else {
        dist = sqrtf((x - cap1x) * (x - cap1x) + (y - cap1y) * (y - cap1y));
        c = end1;
      }
    }
    const float cov = hwc - dist;
    if (cov <= 0) continue;
    blendPx(lut->x[i], lut->y[i], c, alpha256(std::min(1.0f, cov) * alpha));
  }
}

IRAM_ATTR void disc(float cx, float cy, float r, Rgb c, float alpha) {
  ProfT prof_(2);
  if (!buf || r <= 0 || alpha <= 0) return;
  track(cx - r - 1, cy - r - 1, cx + r + 1, cy + r + 1);
  const int x0 = std::max(0, static_cast<int>(cx - r - 1)), x1 = std::min(W - 1, static_cast<int>(cx + r + 1));
  const int y0 = std::max(0, static_cast<int>(cy - r - 1)), y1 = std::min(H - 1, static_cast<int>(cy + r + 1));
  const float lim = (r + 0.5f) * (r + 0.5f);
  for (int y = y0; y <= y1; y++) {
    const float dy = y - cy;
    for (int x = x0; x <= x1; x++) {
      const float dx = x - cx;
      const float d2 = dx * dx + dy * dy;
      if (d2 >= lim) continue;
      const float cov = r + 0.5f - sqrtf(d2);
      blendPx(x, y, c, alpha256(std::min(1.0f, cov) * alpha));
    }
  }
}

void crescent(float cx, float cy, float r, float bx, float by, float br, Rgb c, float alpha) {
  ProfT prof_(6);
  if (!buf || r <= 0 || alpha <= 0) return;
  track(cx - r - 1, cy - r - 1, cx + r + 1, cy + r + 1);
  const int x0 = std::max(0, static_cast<int>(cx - r - 1)), x1 = std::min(W - 1, static_cast<int>(cx + r + 1));
  const int y0 = std::max(0, static_cast<int>(cy - r - 1)), y1 = std::min(H - 1, static_cast<int>(cy + r + 1));
  for (int y = y0; y <= y1; y++) {
    for (int x = x0; x <= x1; x++) {
      const float in = r + 0.5f - sqrtf((x - cx) * (x - cx) + (y - cy) * (y - cy));
      if (in <= 0) continue;
      const float out = sqrtf((x - bx) * (x - bx) + (y - by) * (y - by)) - br + 0.5f;
      if (out <= 0) continue;
      blendPx(x, y, c, alpha256(std::min(1.0f, std::min(in, out)) * alpha));
    }
  }
}

IRAM_ATTR void roundRect(float cx, float cy, float w, float h, float radius, Rgb c, float alpha) {
  ProfT prof_(1);
  if (!buf || w <= 0 || h <= 0 || alpha <= 0) return;
  radius = std::min(radius, std::min(w, h) * 0.5f);
  track(cx - w / 2 - 1, cy - h / 2 - 1, cx + w / 2 + 1, cy + h / 2 + 1);
  const float hx = w * 0.5f - radius, hy = h * 0.5f - radius;  // inner box half size
  const int x0 = std::max(0, static_cast<int>(cx - w * 0.5f - 1)), x1 = std::min(W - 1, static_cast<int>(cx + w * 0.5f + 1));
  const int y0 = std::max(0, static_cast<int>(cy - h * 0.5f - 1)), y1 = std::min(H - 1, static_cast<int>(cy + h * 0.5f + 1));
  // Per row: the part that is fully covered is filled in one go, only the
  // anti-aliased edge pixels are worked out one by one (the robot's eyes are
  // mostly rounded corners; smoother screens, 2026-11-27).
  const float rIn = radius - 0.5f, rOut = radius + 0.5f;
  for (int y = y0; y <= y1; y++) {
    const float qy = std::max(0.0f, fabsf(y - cy) - hy);
    if (qy >= rOut) continue;
    // reach beyond the straight part: full coverage up to qIn, some up to qOut
    const float qOut = sqrtf(std::max(0.0f, rOut * rOut - qy * qy));
    const float qIn = qy < rIn ? sqrtf(std::max(0.0f, rIn * rIn - qy * qy)) : -1.0f;
    const int ox0 = std::max(x0, static_cast<int>(floorf(cx - hx - qOut))),
              ox1 = std::min(x1, static_cast<int>(ceilf(cx + hx + qOut)));
    int ix0 = 1 << 20, ix1 = -1;
    if (qIn >= 0) {
      ix0 = std::max(x0, static_cast<int>(ceilf(cx - hx - qIn)));
      ix1 = std::min(x1, static_cast<int>(floorf(cx + hx + qIn)));
    }
    if (ix1 >= ix0) {
      const int a = alpha256(alpha);
      if (a >= 256) {
        const uint16_t px = pack(c.r, c.g, c.b);
        uint16_t* row = buf + y * W;
        for (int x = ix0; x <= ix1; x++) row[x] = px;
      } else {
        for (int x = ix0; x <= ix1; x++) blendPx(x, y, c, a);
      }
    }
    for (int x = ox0; x <= ox1; x++) {
      if (x == ix0 && ix1 >= ix0) {
        x = ix1;
        continue;
      }
      const float qx = std::max(0.0f, fabsf(x - cx) - hx);
      const float d = (qx == 0 || qy == 0) ? std::max(qx, qy) : sqrtf(qx * qx + qy * qy);
      const float cov = rOut - d;
      if (cov <= 0) continue;
      blendPx(x, y, c, alpha256(std::min(1.0f, cov) * alpha));
    }
  }
}

void sector(float cx, float cy, float r0, float r1, float midDeg, float halfDeg, float gap, float corner, Rgb cTop,
            Rgb cBot, float alpha, float soft) {
  if (!buf || alpha <= 0 || r1 <= r0) return;
  soft = std::max(1.0f, soft);
  const float m = midDeg * 0.0174532925f, ha = halfDeg * 0.0174532925f;
  const float cm = cosf(m), sm = sinf(m), ca = cosf(ha), sa = sinf(ha);
  // bounding box from points along the slice's outline
  float bx0 = cx, by0 = cy, bx1 = cx, by1 = cy;
  for (int i = 0; i <= 24; i++) {
    const float a = (midDeg - halfDeg + 2 * halfDeg * i / 24.0f) * 0.0174532925f;
    for (const float r : {r0, r1}) {
      const float x = cx + r * cosf(a), y = cy + r * sinf(a);
      bx0 = std::min(bx0, x), by0 = std::min(by0, y), bx1 = std::max(bx1, x), by1 = std::max(by1, y);
    }
  }
  const float pad = soft + 2;
  const int x0 = std::max(0, static_cast<int>(bx0 - pad)), x1 = std::min(W - 1, static_cast<int>(bx1 + pad));
  const int y0 = std::max(0, static_cast<int>(by0 - pad)), y1 = std::min(H - 1, static_cast<int>(by1 + pad));
  track(static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(x1), static_cast<float>(y1));
  const float c = std::max(0.0f, corner);
  for (int y = y0; y <= y1; y++) {
    const float py = y - cy;
    const float gt = (y1 > y0) ? static_cast<float>(y - y0) / (y1 - y0) : 0.0f;
    const Rgb col = mix(cTop, cBot, gt);
    for (int x = x0; x <= x1; x++) {
      const float px = x - cx;
      // rotate so the slice points along +x, then fold it onto its upper half
      const float qx = px * cm + py * sm;
      const float qy = fabsf(-px * sm + py * cm);
      const float len = sqrtf(px * px + py * py);
      const float dAng = -qx * sa + qy * ca + gap * 0.5f;     // past the straight side
      const float dRad = std::max(r0 - len, len - r1);       // inside the hole or past the rim
      // rounded corners: shrink by c, measure, grow back by c
      const float a = dAng + c, b = dRad + c;
      const float outside = sqrtf(std::max(a, 0.0f) * std::max(a, 0.0f) + std::max(b, 0.0f) * std::max(b, 0.0f));
      const float d = outside + std::min(std::max(a, b), 0.0f) - c;
      const float cov = 0.5f - d / soft;
      if (cov <= 0) continue;
      blendPx(x, y, col, alpha256(std::min(1.0f, cov) * alpha));
    }
  }
}

IRAM_ATTR void line(float x0, float y0, float x1, float y1, float hw, Rgb c, float alpha) {
  ProfT prof_(4);
  if (!buf || alpha <= 0) return;
  const int bx0 = std::max(0, static_cast<int>(std::min(x0, x1) - hw - 1));
  const int bx1 = std::min(W - 1, static_cast<int>(std::max(x0, x1) + hw + 1));
  const int by0 = std::max(0, static_cast<int>(std::min(y0, y1) - hw - 1));
  const int by1 = std::min(H - 1, static_cast<int>(std::max(y0, y1) + hw + 1));
  track(bx0, by0, bx1, by1);
  const float vx = x1 - x0, vy = y1 - y0;
  const float len2 = vx * vx + vy * vy;
  for (int y = by0; y <= by1; y++) {
    for (int x = bx0; x <= bx1; x++) {
      const float px = x - x0, py = y - y0;
      float t = len2 > 0 ? (px * vx + py * vy) / len2 : 0;
      t = clamp01(t);
      const float ex = px - vx * t, ey = py - vy * t;
      const float cov = hw + 0.5f - sqrtf(ex * ex + ey * ey);
      if (cov <= 0) continue;
      blendPx(x, y, c, alpha256(std::min(1.0f, cov) * alpha));
    }
  }
}

void glow(float cx, float cy, float radius, Rgb c, float intensity) { glowEllipse(cx, cy, radius, radius, c, intensity); }

void glowEllipse(float cx, float cy, float rx, float ry, Rgb c, float intensity) {
  glowEllipseHole(cx, cy, rx, ry, c, intensity, 0, 0);
}

IRAM_ATTR void glowEllipseHole(float cx, float cy, float rx, float ry, Rgb c, float intensity, float holeW, float holeH) {
  ProfT prof_(0);
  if (!buf || rx <= 0 || ry <= 0 || intensity <= 0) return;
  track(cx - rx, cy - ry, cx + rx, cy + ry);
  // A glow is the same in all four quarters: each value is worked out once
  // and added to four pixels, around the nearest whole-pixel centre (a soft
  // glow shows no difference). About four times less arithmetic (smoother
  // screens, 2026-11-27).
  const int icx = static_cast<int>(lroundf(cx)), icy = static_cast<int>(lroundf(cy));
  const float irx2 = 1.0f / (rx * rx), iry2 = 1.0f / (ry * ry);
  const float k = intensity * 256.0f;
  // light below 1/256 is invisible: only visit pixels with f < fMax
  const float fMax = 1.0f - 1.0f / sqrtf(std::max(1.0f, k));
  const int hw2 = holeW > 0 ? static_cast<int>(ceilf(holeW * 0.5f)) : 0;
  const float hh2 = holeH * 0.5f;
  for (int dy = 0;; dy++) {
    const float fy = dy * dy * iry2;
    if (fy >= fMax) break;
    const int yA = icy - dy, yB = icy + dy;
    const bool okA = static_cast<unsigned>(yA) < static_cast<unsigned>(H);
    const bool okB = dy > 0 && static_cast<unsigned>(yB) < static_cast<unsigned>(H);
    if (!okA && !okB) {
      if (yA < 0 && yB >= H) break;
      continue;
    }
    uint16_t* rowA = buf + yA * W;
    uint16_t* rowB = buf + yB * W;
    const int dx0 = (hw2 > 0 && dy < hh2) ? hw2 : 0;  // skip the hole
    const float A = 1.0f - fy;
    for (int dx = dx0;; dx++) {
      const float v = A - dx * dx * irx2;
      if (v <= 0) break;
      int a = static_cast<int>(v * v * k);
      if (a <= 0) break;  // only darker further out
      if (a > 256) a = 256;
      const int xL = icx - dx, xR = icx + dx;
      const bool okL = static_cast<unsigned>(xL) < static_cast<unsigned>(W);
      const bool okR = dx > 0 && static_cast<unsigned>(xR) < static_cast<unsigned>(W);
      if (okA) {
        if (okL) addRaw(rowA[xL], xL, yA, c, a);
        if (okR) addRaw(rowA[xR], xR, yA, c, a);
      }
      if (okB) {
        if (okL) addRaw(rowB[xL], xL, yB, c, a);
        if (okR) addRaw(rowB[xR], xR, yB, c, a);
      }
    }
  }
}

void vfade(int x, int y0, int y1, Rgb c, float a0, float a1) {
  ProfT prof_(7);
  if (!buf || y1 < y0) return;
  track(x, y0, x, y1);
  const int n = y1 - y0;
  for (int y = y0; y <= y1; y++) {
    const float t = n > 0 ? static_cast<float>(y - y0) / n : 0;
    const float a = a0 + (a1 - a0) * t;
    if (a > 0) blendPx(x, y, c, alpha256(a));
  }
}

// ---- fonts

namespace {
uint32_t be32(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) | (static_cast<uint32_t>(p[2]) << 8) | p[3];
}

// Next code point of a UTF-8 string (advances s). 0 at the end.
uint32_t nextCp(const char*& s) {
  const uint8_t c = static_cast<uint8_t>(*s);
  if (!c) return 0;
  s++;
  if (c < 0x80) return c;
  int extra = (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 0;
  uint32_t cp = c & (0x3F >> extra);
  while (extra-- > 0 && (static_cast<uint8_t>(*s) & 0xC0) == 0x80) cp = (cp << 6) | (static_cast<uint8_t>(*s++) & 0x3F);
  return cp;
}
}  // namespace

bool Font::load(const uint8_t* vlw) {
  data = vlw;
  count = static_cast<int>(be32(vlw));
  if (count <= 0 || count > 1000) return false;
  code = static_cast<uint32_t*>(heap_caps_malloc(count * 4, MALLOC_CAP_SPIRAM));
  off = static_cast<uint32_t*>(heap_caps_malloc(count * 4, MALLOC_CAP_SPIRAM));
  w = static_cast<uint8_t*>(heap_caps_malloc(count, MALLOC_CAP_SPIRAM));
  h = static_cast<uint8_t*>(heap_caps_malloc(count, MALLOC_CAP_SPIRAM));
  adv = static_cast<uint8_t*>(heap_caps_malloc(count, MALLOC_CAP_SPIRAM));
  dx = static_cast<int16_t*>(heap_caps_malloc(count * 2, MALLOC_CAP_SPIRAM));
  dy = static_cast<int16_t*>(heap_caps_malloc(count * 2, MALLOC_CAP_SPIRAM));
  if (!code || !off || !w || !h || !adv || !dx || !dy) return false;
  uint32_t bitmap = 24 + static_cast<uint32_t>(count) * 28;
  int maxAsc = static_cast<int>(be32(vlw + 16)), maxDesc = static_cast<int>(be32(vlw + 20));
  for (int i = 0; i < count; i++) {
    const uint8_t* g = vlw + 24 + i * 28;
    code[i] = be32(g);
    h[i] = static_cast<uint8_t>(be32(g + 4));
    w[i] = static_cast<uint8_t>(be32(g + 8));
    adv[i] = static_cast<uint8_t>(be32(g + 12));
    dy[i] = static_cast<int16_t>(static_cast<int32_t>(be32(g + 16)));
    dx[i] = static_cast<int16_t>(static_cast<int32_t>(be32(g + 20)));
    off[i] = bitmap;
    bitmap += static_cast<uint32_t>(w[i]) * h[i];
    // the same rule M5GFX uses for the line height
    const uint32_t u = code[i];
    if (u > 0xFF || (u > 0x20 && u < 0xA0 && u != 0x7F)) {
      maxAsc = std::max(maxAsc, static_cast<int>(dy[i]));
      maxDesc = std::max(maxDesc, h[i] - dy[i]);
    }
  }
  ascent = maxAsc;
  descent = maxDesc;
  return true;
}

int Font::find(uint32_t cp) const {
  int lo = 0, hi = count - 1;
  while (lo <= hi) {
    const int mid = (lo + hi) / 2;
    if (code[mid] == cp) return mid;
    if (code[mid] < cp) lo = mid + 1;
    else hi = mid - 1;
  }
  return -1;
}

int textWidth(const char* s, const Font* font) {
  if (!s || !font || !font->count) return 0;
  int wsum = 0;
  while (uint32_t cp = nextCp(s)) {
    const int i = font->find(cp);
    wsum += i >= 0 ? font->adv[i] : (font->ascent + font->descent) / 4;
  }
  return wsum;
}

namespace {
void drawGlyphs(const char* s, int x, int baseline, const Font* f, Rgb c, int alphaMul, int spacing) {
  while (uint32_t cp = nextCp(s)) {
    const int i = f->find(cp);
    if (i < 0) {
      x += (f->ascent + f->descent) / 4 + spacing;
      continue;
    }
    const int gw = f->w[i], gh = f->h[i];
    const int gx = x + f->dx[i], gy = baseline - f->dy[i];
    const uint8_t* bm = f->data + f->off[i];
    for (int r = 0; r < gh; r++) {
      const int py = gy + r;
      if (py < 0 || py >= H) continue;
      const uint8_t* row = bm + r * gw;
      for (int col = 0; col < gw; col++) {
        const int a = row[col];
        if (!a) continue;
        blendPx(gx + col, py, c, ((a + (a >> 7)) * alphaMul) >> 8);
      }
    }
    x += f->adv[i] + spacing;
  }
}
}  // namespace

int text(const char* s, int x, int y, const Font* font, Rgb c, textdatum_t datum, float alpha) {
  ProfT prof_(5);
  if (!buf || !s || !s[0] || !font || !font->count || alpha <= 0) return 0;
  const int tw = textWidth(s, font);
  const int hx = datum & 3;   // 0 left, 1 centre, 2 right
  const int vy = datum & ~3;  // top, middle, bottom, baseline
  const int left = hx == 1 ? x - tw / 2 : (hx == 2 ? x - tw : x);
  const int lineH = font->ascent + font->descent;
  int top;
  if (vy == middle_left) top = y - lineH / 2;
  else if (vy == bottom_left) top = y - lineH;
  else if (vy == baseline_left) top = y - font->ascent;
  else top = y;
  track(left - 4, top, left + tw + 4, top + lineH);
  drawGlyphs(s, left, top + font->ascent, font, c, alpha256(alpha), 0);
  return tw;
}

void spaced(const char* s, int x, int y, const Font* font, Rgb c, int spacing, float alpha) {
  if (!buf || !s || !font || !font->count || alpha <= 0) return;
  int n = 0;
  for (const char* p = s; nextCp(p);) n++;
  const int tw = textWidth(s, font) + spacing * (n - 1);
  const int lineH = font->ascent + font->descent;
  track(x - tw / 2 - 4, y - lineH / 2, x + tw / 2 + 4, y + lineH / 2);
  drawGlyphs(s, x - tw / 2, y - lineH / 2 + font->ascent, font, c, alpha256(alpha), spacing);
}

namespace {
Pass curPass = Pass::All;
bool collecting = false;
Box boxList[128];
int nBox = 0;
}  // namespace

void setPass(Pass p, bool collectBoxes) {
  curPass = p;
  collecting = collectBoxes;
  if (collectBoxes) nBox = 0;
}
Pass pass() { return curPass; }
bool still() { return curPass != Pass::Dynamic && !collecting; }
bool movingBox(float x0, float y0, float x1, float y1) {
  if (curPass == Pass::Static) return false;
  if (collecting) {
    if (nBox < 128) {
      Box& b = boxList[nBox++];
      b.x0 = std::max(0, static_cast<int>(x0) - 1);
      b.y0 = std::max(0, static_cast<int>(y0) - 1);
      b.x1 = std::min(W - 1, static_cast<int>(x1) + 1);
      b.y1 = std::min(H - 1, static_cast<int>(y1) + 1);
    }
    return false;
  }
  return true;
}
bool moving(float x, float y, float r) { return movingBox(x - r, y - r, x + r, y + r); }
int boxCount() { return nBox; }
const Box* boxes() { return boxList; }

void trackReset() {
  tx0 = ty0 = 1 << 20;
  tx1 = ty1 = -1;
}

bool trackGet(int& x0, int& y0, int& x1, int& y1) {
  if (tx1 < tx0) return false;
  x0 = std::max(0, tx0);
  y0 = std::max(0, ty0);
  x1 = std::min(W - 1, tx1);
  y1 = std::min(H - 1, ty1);
  return x1 >= x0 && y1 >= y0;
}

float clamp01(float t) { return t < 0 ? 0 : (t > 1 ? 1 : t); }
float easeOut(float t) {
  t = clamp01(t);
  const float u = 1 - t;
  return 1 - u * u * u;
}
float easeInOut(float t) {
  t = clamp01(t);
  return t < 0.5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2;
}

}  // namespace fx