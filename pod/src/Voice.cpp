#include "Voice.h"

#include <Arduino.h>
#include <BoardSupport.h>
#include <Logging.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>

#include "Espeak.h"

// The retro SAM voice (lib/SAM) is optional: the public MiniMux repo leaves it
// out (its licence is unclear) and builds with -DMINIMUX_WITH_SAM=0. eSpeak
// stays. Anything built without the flag keeps SAM, as before.
#ifndef MINIMUX_WITH_SAM
#define MINIMUX_WITH_SAM 1
#endif

#if MINIMUX_WITH_SAM
extern "C" {
#include <SamData.h>
#include <reciter.h>
#include <sam.h>
}

// SAM's working memory (the C code reaches it through this global).
SamData* samdata = nullptr;
#endif

namespace voice {

namespace {

constexpr const char* TAG = "VOICE";
constexpr int kSamRate = 22050;
constexpr int kMaxSamples = 30 * kSamRate;        // 30 s at the higher rate
constexpr int kEnvMs = 20;                        // one mouth level per 20 ms

// The "robot" preset used until 2026-11-24 (ESP8266SAM's, a little faster and
// flatter than SAM), resampled to 16 kHz.
Style cur{84, 60, 170, 170, 240, board::kVoiceRate};
int rate = board::kVoiceRate;  // rate of what is in the buffer
int envStep = rate * kEnvMs / 1000;
#if MINIMUX_WITH_SAM
float kStep = static_cast<float>(kSamRate) / rate;  // input samples per output sample
#endif

int16_t* pcm = nullptr;
uint8_t* env = nullptr;
int len = 0;  // samples rendered (written on the network task)
// Streaming: samples that may be played (published after each sentence), and
// whether the last sentence is in. gen changes on stop() so a renderMore()
// still running drops the rest.
std::atomic<int> ready{0};
std::atomic<bool> streamDone{true};
std::atomic<uint32_t> gen{0};
char pending[1024] = "";  // the sentences still to render
int playPos = 0;       // samples handed to the speaker
uint32_t playStart = 0;
std::atomic<bool> playing{false};
// Jitter buffer (2026-11-26, the owner: the Aura voice "breaking up near the end"):
// Aura streams only ~1.5x faster than it plays, so starting on the first
// 60 ms chunk left almost no lead and a hiccup on the phone or Bluetooth ran
// the speaker dry. Start with kStartLeadMs in hand (or the whole answer), and
// after running dry wait for kRefillLeadMs instead of stuttering.
constexpr int kStartLeadMs = 400;
constexpr int kRefillLeadMs = 250;
bool buffering = true;
int leadMs = kStartLeadMs;

bool finish();  // mouth envelope + padding for what is in pcm[0..len)

#if MINIMUX_WITH_SAM
// resampler state (22050 -> 16000, linear)
float tNext = 0;  // next output time, in input samples
int inIndex = 0;
int16_t prev = 0;

void onSample(void*, unsigned char b) {
  // gain 240 = ~94 % of full scale (180, ~70 %, until 2026-11-24).
  const int16_t v = static_cast<int16_t>(std::max(-32767, std::min(32767, (static_cast<int>(b) - 128) * cur.gain)));
  while (tNext <= inIndex && len < kMaxSamples) {
    const float frac = tNext - (inIndex - 1);
    pcm[len++] = static_cast<int16_t>(prev + (v - prev) * frac);
    tNext += kStep;
  }
  prev = v;
  inIndex++;
}

// SAM speaks A-Z, digits, spaces and a few punctuation marks.
void cleanChunk(const char* src, size_t n, char* out, size_t outLen) {
  size_t o = 0;
  for (size_t i = 0; i < n && o + 2 < outLen; i++) {
    const unsigned char c = static_cast<unsigned char>(src[i]);
    if (isalpha(c)) out[o++] = static_cast<char>(toupper(c));
    else if (isdigit(c) || c == ' ' || c == '.' || c == ',' || c == '?' || c == '!' || c == '\'' || c == '-')
      out[o++] = static_cast<char>(c);
    else if (c == '\n' || c == ':' || c == ';') out[o++] = ',';
    else if (c >= 0x80) continue;  // accents etc: SAM is English-only
    else out[o++] = ' ';
  }
  out[o] = 0;
}

bool sayChunk(const char* chunk) {
  char input[256];
  snprintf(input, sizeof(input), "%s", chunk);
  if (!input[0]) return true;
  strncat(input, "[", sizeof(input) - strlen(input) - 1);
  if (!TextToPhonemes(input)) {
    LOG_ERR(TAG, "no phonemes for a chunk");
    return false;
  }
  SetInput(input);
  return SAMMain(onSample, nullptr) != 0;
}
#endif  // MINIMUX_WITH_SAM

// eSpeak's samples peak-normalised to ~97 % of full scale, then
// tanh(drive*x)/tanh(drive): the quiet parts come up, so it sounds louder
// (the owner's pick, 2026-11-24: drive 2).
void loudness(float drive) {
  int peak = 1;
  for (int i = 0; i < len; i++) peak = std::max(peak, abs(static_cast<int>(pcm[i])));
  const float d = std::max(0.0f, drive);
  const float norm = d > 0 ? tanhf(d) : 1.0f;
  for (int i = 0; i < len; i++) {
    float x = static_cast<float>(pcm[i]) / peak;
    if (d > 0) x = tanhf(d * x) / norm;
    pcm[i] = static_cast<int16_t>(x * 31800.0f);
  }
}

bool renderEspeak(const char* text) {
  espk::setParams(cur.wpm, cur.epitch);
  rate = espk::kRate;
  envStep = rate * kEnvMs / 1000;
  len = espk::render(text, pcm, kMaxSamples);
  if (len <= 0) return false;
  loudness(cur.drive);
  return finish();
}

}  // namespace

void feed();  // below

namespace {
void feederTask(void*) {
  for (;;) {
    feed();
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}
}  // namespace

// update() is kept for the main loop's call; the feeder task does the work.
void update() {}

bool begin() {
  // above the main loop (priority 1) on the same core, so drawing never starves it
  xTaskCreatePinnedToCore(feederTask, "voice", 4096, nullptr, 2, nullptr, 1);
  if (!espk::begin()) LOG_WRN(TAG, "eSpeak unavailable, no robot voice");
  pcm = static_cast<int16_t*>(heap_caps_malloc(kMaxSamples * sizeof(int16_t), MALLOC_CAP_SPIRAM));
  env = static_cast<uint8_t*>(heap_caps_malloc(kMaxSamples / (board::kVoiceRate * kEnvMs / 1000) + 1, MALLOC_CAP_SPIRAM));
#if MINIMUX_WITH_SAM
  samdata = static_cast<SamData*>(heap_caps_malloc(sizeof(SamData), MALLOC_CAP_SPIRAM));
  if (!pcm || !env || !samdata) {
#else
  if (!pcm || !env) {
#endif
    LOG_ERR(TAG, "no memory");
    return false;
  }
  return true;
}

void setStyle(const Style& s) {
  cur = s;
  if (cur.rate != kSamRate) cur.rate = board::kVoiceRate;
}

const Style& style() { return cur; }

bool render(const char* text) {
  // The caller stops playback first (render runs on the network task).
  if (!pcm || !text || playing) return false;
  if (espk::ready() && !cur.esam) return renderEspeak(text);
#if !MINIMUX_WITH_SAM
  return false;  // no SAM in this build and eSpeak is not ready: nothing to say
#else
  len = 0;
  tNext = 0;
  inIndex = 0;
  prev = 0;
  rate = cur.rate;
  envStep = rate * kEnvMs / 1000;
  kStep = static_cast<float>(kSamRate) / rate;
  SamSetSpeed(cur.speed);
  SetPitch(cur.pitch);
  SetThroat(cur.throat);
  SetMouth(cur.mouth);
  EnableSingmode(0);

  // SAM takes at most ~250 characters at a time: cut at sentence ends or spaces.
  char clean[1024];
  cleanChunk(text, strlen(text), clean, sizeof(clean));
  const char* p = clean;
  bool ok = true;
  while (*p && len < kMaxSamples) {
    while (*p == ' ') p++;
    size_t n = strlen(p);
    if (n > 200) {
      size_t cut = 0;
      for (size_t i = 0; i < 200; i++)
        if (p[i] == '.' || p[i] == '?' || p[i] == '!' || p[i] == ',') cut = i + 1;
      if (cut < 40)
        for (size_t i = 0; i < 200; i++)
          if (p[i] == ' ') cut = i;
      n = cut ? cut : 200;
    }
    char chunk[256];
    memcpy(chunk, p, n);
    chunk[n] = 0;
    ok &= sayChunk(chunk);
    p += n;
  }
  return finish() && ok;
#endif  // MINIMUX_WITH_SAM
}

int16_t* rawBegin(int r, int& capacity) {
  stop();
  if (!pcm) return nullptr;
  len = 0;
  rate = std::max(8000, std::min(48000, r));
  envStep = rate * kEnvMs / 1000;
  capacity = kMaxSamples;
  return pcm;
}

bool rawEnd(int samples) {
  len = std::max(0, std::min(kMaxSamples, samples));
  return finish();
}

namespace {
bool finish() {
  // loudness envelope for the mouth
  int peakAll = 1;
  const int steps = len / envStep;
  for (int s = 0; s < steps; s++) {
    int pk = 0;
    for (int i = 0; i < envStep; i++) pk = std::max(pk, abs(static_cast<int>(pcm[s * envStep + i])));
    env[s] = static_cast<uint8_t>(std::min(255, pk >> 7));
    peakAll = std::max(peakAll, static_cast<int>(env[s]));
  }
  for (int s = 0; s < steps; s++) env[s] = static_cast<uint8_t>(env[s] * 255 / peakAll);
  // pad to whole speaker chunks
  while (len % board::kVoiceChunk && len < kMaxSamples) pcm[len++] = 0;
  LOG_INF(TAG, "rendered %d ms", len * 1000 / rate);
  ready = len;
  streamDone = true;
  return len > 0;
}

// Length of the first piece worth saying on its own: up to the first
// sentence end after 20 characters, else a comma or space before 160.
size_t firstPiece(const char* s) {
  const size_t n = strlen(s);
  if (n <= 160) {
    for (size_t i = 20; i + 1 < n; i++)
      if ((s[i] == '.' || s[i] == '?' || s[i] == '!') && s[i + 1] == ' ') return i + 1;
    return n;
  }
  for (size_t i = 20; i < 160; i++)
    if ((s[i] == '.' || s[i] == '?' || s[i] == '!') && s[i + 1] == ' ') return i + 1;
  for (size_t i = 159; i > 40; i--)
    if (s[i] == ',' || s[i] == ';') return i + 1;
  for (size_t i = 159; i > 40; i--)
    if (s[i] == ' ') return i;
  return 160;
}

// Renders one piece with eSpeak after what is already there, shapes its
// loudness and mouth levels, and publishes it for playback.
bool appendPiece(const char* piece) {
  if (len >= kMaxSamples - board::kVoiceChunk) return false;
  const int from = len;
  const int n = espk::render(piece, pcm + from, kMaxSamples - from);
  if (n <= 0) return false;
  // loudness, as loudness() but for this piece only
  int peak = 1;
  for (int i = from; i < from + n; i++) peak = std::max(peak, abs(static_cast<int>(pcm[i])));
  const float d = std::max(0.0f, cur.drive);
  const float norm = d > 0 ? tanhf(d) : 1.0f;
  for (int i = from; i < from + n; i++) {
    float x = static_cast<float>(pcm[i]) / peak;
    if (d > 0) x = tanhf(d * x) / norm;
    pcm[i] = static_cast<int16_t>(x * 31800.0f);
  }
  len = from + n;
  // mouth levels: absolute (the samples are normalised), pk >> 7 = 0..248
  for (int s = from / envStep; s < len / envStep; s++) {
    int pk = 0;
    for (int i = 0; i < envStep; i++) pk = std::max(pk, abs(static_cast<int>(pcm[s * envStep + i])));
    env[s] = static_cast<uint8_t>(std::min(255, pk >> 7));
  }
  while (len % board::kVoiceChunk && len < kMaxSamples) pcm[len++] = 0;
  ready = len;
  return true;
}
}  // namespace

bool renderStart(const char* text) {
  if (!pcm || !text || playing) return false;
  pending[0] = 0;
  if (!espk::ready() || cur.esam) return render(text);  // SAM: all at once
  espk::setParams(cur.wpm, cur.epitch);
  rate = espk::kRate;
  envStep = rate * kEnvMs / 1000;
  len = 0;
  ready = 0;
  streamDone = false;
  gen++;
  while (*text == ' ') text++;
  const size_t cut = firstPiece(text);
  char first[256];
  const size_t n = std::min(cut, sizeof(first) - 1);
  memcpy(first, text, n);
  first[n] = 0;
  snprintf(pending, sizeof(pending), "%s", text + n);
  const bool ok = appendPiece(first);
  if (!ok || !pending[0]) {
    pending[0] = 0;
    streamDone = true;
  }
  LOG_INF(TAG, "first piece %d ms", len * 1000 / rate);
  return ok;
}

namespace {
uint32_t streamGen = 0;
int carry = -1;  // an odd byte left from the last write
// Louder (the owner, 2026-11-25: "the volume is too low"): Kokoro peaks at about
// half scale and speaks with a wide range, so a soft limiter lifts the quiet
// parts (~2.4x) and rounds the peaks off instead of clipping them.
// the owner it out (2026-11-25): a lower norm and more drive squeeze the quiet
// syllables up (about +4 dB more than before), while tanh still rounds the
// peaks off below full scale, so nothing clips (clipping is what crackles).
// One more notch (the owner, 2026-11-25: "it sounds good, could be a little
// louder"): about +3 dB more on speech.
constexpr float kStreamNorm = 11000.0f;
constexpr float kStreamDrive = 4.0f;
}  // namespace

bool streamBegin(int r) {
  if (!pcm || playing) return false;
  pending[0] = 0;
  rate = std::max(8000, std::min(48000, r));
  envStep = rate * kEnvMs / 1000;
  len = 0;
  ready = 0;
  carry = -1;
  streamDone = false;
  streamGen = ++gen;
  return true;
}

bool streamWrite(const uint8_t* data, size_t n) {
  if (gen.load() != streamGen) return false;  // stopped: drop the rest
  size_t i = 0;
  auto put = [](int lo, int hi) {
    if (len >= kMaxSamples) return;
    const int v = static_cast<int16_t>(static_cast<uint16_t>(lo | (hi << 8)));
    static const float norm = tanhf(kStreamDrive);
    const float y = tanhf(kStreamDrive * v / kStreamNorm) / norm;  // -1..1 (soft)
    pcm[len++] = static_cast<int16_t>(std::max(-1.0f, std::min(1.0f, y)) * 32000.0f);
  };
  if (carry >= 0 && n > 0) {
    put(carry, data[0]);
    carry = -1;
    i = 1;
  }
  for (; i + 1 < n; i += 2) put(data[i], data[i + 1]);
  if (i < n) carry = data[i];
  // mouth levels for every whole 20 ms step, then publish whole speaker chunks
  for (int s = ready.load() / envStep; s < len / envStep; s++) {
    int pk = 0;
    for (int k = 0; k < envStep; k++) pk = std::max(pk, abs(static_cast<int>(pcm[s * envStep + k])));
    env[s] = static_cast<uint8_t>(std::min(255, pk >> 7));
  }
  ready = len - len % board::kVoiceChunk;
  return true;
}

void streamEnd() {
  if (gen.load() != streamGen) return;
  for (int s = ready.load() / envStep; s < len / envStep; s++) {
    int pk = 0;
    for (int k = 0; k < envStep; k++) pk = std::max(pk, abs(static_cast<int>(pcm[s * envStep + k])));
    env[s] = static_cast<uint8_t>(std::min(255, pk >> 7));
  }
  while (len % board::kVoiceChunk && len < kMaxSamples) pcm[len++] = 0;
  ready = len;
  streamDone = true;
  LOG_INF(TAG, "streamed %d ms", len * 1000 / rate);
}

void streamFallback(const char* text) {
  if (gen.load() != streamGen) return;
  // nothing has played yet (the stream never started): switch to eSpeak
  if (ready.load() == 0 && espk::ready() && !cur.esam && text && text[0]) {
    espk::setParams(cur.wpm, cur.epitch);
    rate = espk::kRate;
    envStep = rate * kEnvMs / 1000;
    len = 0;
    snprintf(pending, sizeof(pending), "%s", text);
    renderMore();  // renders every piece and marks the stream done
    return;
  }
  streamEnd();
}

void renderMore() {
  if (!pending[0]) return;
  const uint32_t g = gen.load();
  char rest[sizeof(pending)];
  snprintf(rest, sizeof(rest), "%s", pending);
  pending[0] = 0;
  const char* p = rest;
  while (*p && gen.load() == g) {
    while (*p == ' ') p++;
    if (!*p) break;
    const size_t cut = firstPiece(p);
    char piece[256];
    const size_t n = std::min(cut, sizeof(piece) - 1);
    memcpy(piece, p, n);
    piece[n] = 0;
    p += n;
    if (!appendPiece(piece)) break;
    delay(1);  // let the idle task run between sentences (task watchdog)
  }
  if (gen.load() == g) streamDone = true;
  LOG_INF(TAG, "rendered %d ms in all", len * 1000 / rate);
}

void play() {
  // a natural-voice stream may still be on its way: play as it arrives
  if (!ready.load() && streamDone.load()) return;
  playPos = 0;
  playing = true;
  playStart = 0;
  buffering = true;
  leadMs = kStartLeadMs;
}

// Feeds the speaker. It runs on its own task every 5 ms (2026-11-25): the
// speaker holds only two chunks (80 ms at the natural voice's 24 kHz), and
// fed once per screen frame (60-100+ ms on the robot screen) it ran dry: the
// voice crackled and cut in and out.
void feed() {
  if (!playing) return;
  const int avail = ready.load();
  const bool done = streamDone.load();
  if (buffering) {
    // wait for a lead, unless everything is already in
    if (!done && avail - playPos < rate * leadMs / 1000) return;
    buffering = false;
  }
  while (playPos < avail && board::voiceCanPlay()) {
    if (!board::voicePlay(pcm + playPos, rate)) break;
    if (!playStart) playStart = millis();
    playPos += board::kVoiceChunk;
  }
  // finished only when the last sentence is in and played; until then a
  // pause just means the next sentence is still being rendered
  if (playPos >= avail && done && board::voiceIdle()) playing = false;
  // ran dry mid-stream: gather a little before going on
  else if (playPos >= avail && !done && board::voiceIdle()) {
    buffering = true;
    leadMs = kRefillLeadMs;
  }
}

void stop() {
  gen++;  // a renderMore() still running drops the rest
  streamDone = true;
  if (playing) board::voiceStop();
  playing = false;
}

bool speaking() { return playing; }

float level() {
  if (!playing || !playStart) return 0;
  const int s = static_cast<int>((millis() - playStart) / kEnvMs);
  if (s < 0 || s >= ready.load() / envStep) return 0;
  return env[s] / 255.0f;
}

uint32_t lengthMs() { return static_cast<uint32_t>(len) * 1000 / rate; }

}  // namespace voice