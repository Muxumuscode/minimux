#include "Net.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <BoardSupport.h>
#include <HTTPClient.h>
#include <Logging.h>
#include <NetworkClientSecure.h>
#include <WiFi.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <atomic>
#include <cstring>

#include "Config.h"
#include "Link.h"
#include "Networks.h"
#include "Voice.h"

#if __has_include("Secrets.h")
#include "Secrets.h"  // gitignored: #define POD_TOKEN "..." (see pod/README.md)
#endif
#ifndef POD_TOKEN
#define POD_TOKEN ""
#endif

namespace net {

namespace {

constexpr const char* TAG = "NET";

enum class Job : uint8_t { None, Fetch, Ask, AskLive };

std::atomic<State> st{State::Idle};
std::atomic<Job> job{Job::None};
std::atomic<uint32_t> keepUntil{0};
std::atomic<bool> isOnline{false};
std::atomic<bool> warm{false};  // connect ahead of a question
// The setup page owns the radio: the task must not connect or switch it off.
// (Before 2026-11-24 the task could shut the radio down in the middle of the
// setup page's network scan, which froze "Wi-Fi setup".)
std::atomic<bool> paused{false};
std::atomic<bool> radioBusy{false};  // the task is using the radio right now
bool devKeep = false;
std::atomic<Route> routeNow{Route::Both};
std::atomic<Via> via{Via::None};

bool phoneUsable() { return routeNow.load() != Route::WifiOnly && phone::ready(); }

// Phase 2b: reminders picked up over Wi-Fi (net task -> main), and one
// Done / Snooze waiting to go out (main -> net task).
portMUX_TYPE remMux = portMUX_INITIALIZER_UNLOCKED;
struct Rem {
  int id;
  char text[124];
};
Rem remQ[4];
int remN = 0;
std::atomic<int> todoId{0};
std::atomic<bool> todoDone{true};
std::atomic<bool> todoNew{false};  // set by main; the net task resets its counters
// only the net task touches these
int todoTries = 0;  // answers that were errors (5xx, 401...); being offline does not count
uint32_t todoNextTry = 0;
bool ntpTried = false;

Snapshot snap;
bool fetchGood = false;
char why[96] = "";
AskResult askRes;

const int16_t* askSamples = nullptr;
size_t askCount = 0;
char askTyped[300] = "";

bool connectSaved() {
  if (board::wifi::connected()) return true;
  const int n = networks::count();
  if (n == 0) {
    snprintf(why, sizeof(why), "no Wi-Fi saved: hold the screen > Wi-Fi setup");
    return false;
  }
  for (int i = 0; i < n; i++) {
    char ssid[33], pw[65];
    if (!networks::get(i, ssid, sizeof(ssid), pw, sizeof(pw))) continue;
    LOG_INF(TAG, "connecting (network %d)", i);
    if (!board::wifi::startConnect(ssid, pw)) continue;
    const uint32_t t0 = millis();
    while (millis() - t0 < cfg::kConnectMs) {
      if (board::wifi::connected()) {
        if (devKeep) board::wifi::setPowerSave(false);
        return true;
      }
      if (paused) {
        snprintf(why, sizeof(why), "Wi-Fi setup started");
        board::wifi::shutdown();
        return false;
      }
      delay(50);
    }
  }
  // Explain the newest network's failure in plain words. Name the network and
  // the saved password's LENGTH (never the password) so a typo shows.
  const wl_status_t ws = WiFi.status();
  char ssid[33] = "", pw[65] = "";
  networks::get(0, ssid, sizeof(ssid), pw, sizeof(pw));
  const int pwLen = static_cast<int>(strlen(pw));
  if (ws == WL_NO_SSID_AVAIL) snprintf(why, sizeof(why), "'%.20s' not found (5 GHz only?)", ssid);
  else if (ws == WL_CONNECT_FAILED || ws == WL_DISCONNECTED)
    snprintf(why, sizeof(why), "'%.20s' refused: password? (%d chars)", ssid, pwLen);
  else snprintf(why, sizeof(why), "could not join '%.20s' (status %d)", ssid, static_cast<int>(ws));
  board::wifi::shutdown();
  return false;
}

void syncTimeOnce() {
  if (board::clockValid() || ntpTried) return;
  ntpTried = true;
  board::startNtp();
  const uint32_t t0 = millis();
  while (!board::ntpDone() && millis() - t0 < 6000) delay(50);
}

// One small HTTPS call to the brain over Wi-Fi (Phase 2b). body = nullptr: GET.
int wifiCall(const char* url, const char* body, String* out) {
  if (!board::clockValid()) return -1;  // the certificate check needs the date
  NetworkClientSecure c;
  c.useBuiltinCACertBundle();
  HTTPClient http;
  http.setTimeout(10000);
  http.setConnectTimeout(8000);
  if (!http.begin(c, url)) return -1;
  http.addHeader("x-pod-token", POD_TOKEN);
  int code;
  if (body) {
    http.addHeader("Content-Type", "application/json");
    code = http.POST(body);
  } else {
    code = http.GET();
  }
  if (out && code > 0) *out = http.getString();
  http.end();
  c.stop();
  return code;
}

void pushReminder(int id, const char* text) {
  if (id <= 0) return;
  portENTER_CRITICAL(&remMux);
  bool have = false;
  for (int i = 0; i < remN; i++) have |= remQ[i].id == id;
  if (!have && remN < 4) {
    remQ[remN].id = id;
    snprintf(remQ[remN].text, sizeof(remQ[remN].text), "%s", text);
    remN++;
  }
  portEXIT_CRITICAL(&remMux);
}

// Reminders due now, over Wi-Fi (the phone is not carrying requests).
void fetchDueWifi() {
  char url[96];
  snprintf(url, sizeof(url), "%sdue?take=1", cfg::kTodosUrl);
  String body;
  const int code = wifiCall(url, nullptr, &body);
  if (code != 200) {
    LOG_WRN(TAG, "reminders: HTTP %d", code);
    return;
  }
  JsonDocument d;
  if (deserializeJson(d, body)) return;
  for (JsonObject x : d["due"].as<JsonArray>()) pushReminder(x["id"] | 0, x["text"] | "Reminder");
}

// The waiting Done / Snooze, if any. Gives up after 5 tries.
void runTodoAction(bool viaPhone) {
  int id = todoId.load();
  if (!id) return;
  const bool done = todoDone.load();
  const char* body = done ? "{}" : "{\"minutes\":60}";
  int code;
  if (viaPhone) {
    char w[40];
    snprintf(w, sizeof(w), "todo/%d/%s", id, done ? "done" : "snooze");
    char* out = nullptr;
    size_t n = 0;
    code = phone::request(w, "application/json", reinterpret_cast<const uint8_t*>(body), strlen(body), 15000, &out, &n);
    free(out);
  } else {
    char url[96];
    snprintf(url, sizeof(url), "%s%d/%s", cfg::kTodosUrl, id, done ? "done" : "snooze");
    code = wifiCall(url, body, nullptr);
  }
  LOG_INF(TAG, "to-do %d %s: HTTP %d", id, done ? "done" : "snooze", code);
  // no answer at all (-1): offline, keep it; an error answer: 5 tries
  if (code == 200 || code == 404 || (code > 0 && ++todoTries >= 5)) {
    todoId.compare_exchange_strong(id, 0);
    todoTries = 0;
  } else {
    todoNextTry = millis() + 30000;
  }
}

void doFetch(bool viaPhone) {
  Snapshot next;
  if (!cfg::kHasFeed) {
    // A stock MiniMux can receive private alerts without a dashboard feed.
    fetchGood = true;
    if (!viaPhone) fetchDueWifi();
  } else if (viaPhone) {
    char* body = nullptr;
    size_t n = 0;
    const int code = phone::request("device", "", nullptr, 0, 20000, &body, &n);
    if (code == 200 && body) fetchGood = data::parse(body, next, why, sizeof(why));
    else snprintf(why, sizeof(why), code < 0 ? "the phone did not answer" : "server answered HTTP %d", code);
    free(body);
  } else {
    fetchGood = data::fetch(next, why, sizeof(why));
    // Phase 2b: without the phone, the pod asks for due reminders itself
    if (fetchGood) fetchDueWifi();
  }
  if (fetchGood) {
    if (board::light() != board::Light::Off) {
      if (viaPhone) {
        char* body = nullptr;
        size_t n = 0;
        const int code = phone::request("alerts", "", nullptr, 0, 5000, &body, &n);
        if (code == 200 && body) {
          next.sharedAlerts = data::appendAlerts(body, next);
        }
        LOG_INF(TAG, "private alerts via phone: HTTP %d, %d events", code, next.alertCount);
        free(body);
      } else {
        String body;
        const int code = wifiCall(cfg::kBrainUrlAlerts, nullptr, &body);
        if (code == 200) {
          next.sharedAlerts = data::appendAlerts(body.c_str(), next);
        }
        LOG_INF(TAG, "private alerts via Wi-Fi: HTTP %d, %d events", code, next.alertCount);
      }
    }
    fetchGood = cfg::kHasFeed || next.sharedAlerts;
    if (fetchGood) {
      snap = next;
      why[0] = 0;
      via = viaPhone ? Via::Phone : Via::Wifi;
    } else {
      snprintf(why, sizeof(why), "private alert feed unavailable");
    }
  }
}

void putLE(uint8_t* p, uint32_t v, int n) {
  for (int i = 0; i < n; i++) p[i] = static_cast<uint8_t>(v >> (8 * i));
}

// IMA ADPCM, 4 bits per sample (Phase 7: the recording over Bluetooth is 4
// times smaller; the phone app turns it back into 16-bit WAV). Layout: the
// first sample (int16 LE), the step index, a 0 byte, then the nibbles of the
// other samples, low nibble first.
const int16_t kStep[89] = {7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,
                           25,    28,    31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,
                           88,    97,    107,   118,   130,   143,   157,   173,   190,   209,   230,   253,   279,
                           307,   337,   371,   408,   449,   494,   544,   598,   658,   724,   796,   876,   963,
                           1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,  2272,  2499,  2749,  3024,  3327,
                           3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,  9493,  10442, 11487,
                           12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
const int8_t kIndex[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

size_t adpcmEncode(const int16_t* s, size_t n, uint8_t* out) {
  if (!n) return 0;
  int pred = s[0], idx = 0;
  out[0] = static_cast<uint8_t>(pred & 0xFF);
  out[1] = static_cast<uint8_t>((pred >> 8) & 0xFF);
  out[2] = 0;
  out[3] = 0;
  size_t o = 4;
  for (size_t i = 1; i < n; i++) {
    const int step = kStep[idx];
    int diff = s[i] - pred;
    int code = 0;
    if (diff < 0) {
      code = 8;
      diff = -diff;
    }
    int delta = step >> 3;
    if (diff >= step) { code |= 4; diff -= step; delta += step; }
    if (diff >= step >> 1) { code |= 2; diff -= step >> 1; delta += step >> 1; }
    if (diff >= step >> 2) { code |= 1; delta += step >> 2; }
    pred += (code & 8) ? -delta : delta;
    pred = std::max(-32768, std::min(32767, pred));
    idx = std::max(0, std::min(88, idx + kIndex[code]));
    if ((i - 1) % 2 == 0) out[o] = static_cast<uint8_t>(code);
    else out[o++] |= static_cast<uint8_t>(code << 4);
  }
  if ((n - 1) % 2) o++;  // a half-filled last byte
  return o;
}

// voiceRate: 0 = robot voice; else the natural voice's sample rate (24000
// over Wi-Fi as the Worker sends it, 16000 through the phone).
void parseAsk(int code, const char* resp, AskResult& r, int voiceRate = 0);

// One HTTPS connection for a question and then its voice (2026-11-25): the
// voice request reuses it, so it skips a second TLS handshake (about a
// second on this chip) before the robot starts talking.
NetworkClientSecure wifiTls;
HTTPClient wifiHttp;

// The natural voice (Wi-Fi): parseAsk() leaves the answer here and the task
// fetches it after handing the answer over, so the text shows at once and
// the voice plays as it streams in.
char speakText[720] = "";
char speakLang[4] = "en";
char speakRobot[720] = "";  // the robot-voice version, if the stream fails
bool speakViaPhone = false;

// One 16 kHz IMA ADPCM block from the phone (the voice, protocol v3): the
// first sample (int16 LE), the step index, a 0 byte, then one nibble per
// further sample, low nibble first (the same layout as our recordings).
// Runs on the Bluetooth task.
void onVoiceBlock(const uint8_t* b, size_t n) {
  if (n < 4) return;
  static const int kStepT[89] = {
      7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80,
      88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598,
      658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327,
      3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289,
      16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
  static const int kIndexT[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
  static uint8_t pcmBytes[2 * (1 + 2 * 512)];
  int pred = static_cast<int16_t>(static_cast<uint16_t>(b[0] | (b[1] << 8)));
  int idx = std::min(88, static_cast<int>(b[2]));
  size_t o = 0;
  auto out = [&](int v) {
    pcmBytes[o++] = static_cast<uint8_t>(v & 0xFF);
    pcmBytes[o++] = static_cast<uint8_t>((v >> 8) & 0xFF);
  };
  out(pred);
  const size_t nibbles = std::min<size_t>((n - 4) * 2, 2 * 512);
  for (size_t i = 0; i < nibbles; i++) {
    const int byte = b[4 + i / 2];
    const int code = (i % 2 == 0) ? (byte & 0x0F) : (byte >> 4);
    const int step = kStepT[idx];
    int delta = step >> 3;
    if (code & 4) delta += step;
    if (code & 2) delta += step >> 1;
    if (code & 1) delta += step >> 2;
    pred += (code & 8) ? -delta : delta;
    pred = std::max(-32768, std::min(32767, pred));
    idx = std::max(0, std::min(88, idx + kIndexT[code]));
    out(pred);
  }
  voice::streamWrite(pcmBytes, o);
}

// Copies the streamed voice into the voice buffer, decoding HTTP's chunked
// transfer. Every wait sleeps (delay), so the idle task always gets a turn.
// (2026-11-25: HTTPClient::writeToStream -> Stream::readBytes busy-waits
// while the Worker pauses between bursts of audio; a 5 s pause tripped the
// task watchdog and the pod restarted halfway through an answer.)
long pumpVoice(NetworkClient* s, bool chunked, long size) {
  constexpr uint32_t kIdleMs = 10000;  // give up after 10 s without data
  uint8_t buf[1024];
  long total = 0;
  auto waitData = [&]() {
    const uint32_t t0 = millis();
    while (!s->available()) {
      if (!s->connected() || millis() - t0 > kIdleMs) return false;
      delay(3);
    }
    return true;
  };
  // copies n bytes (or to the end when n < 0); false when the voice stopped
  auto copy = [&](long n) {
    while (n != 0) {
      if (!waitData()) return n < 0;  // end of a non-chunked body is fine
      const int a = s->available();
      const int want = static_cast<int>(std::min<long>(n < 0 ? static_cast<long>(sizeof(buf)) : n, std::min(a, static_cast<int>(sizeof(buf)))));
      const int got = s->read(buf, want);
      if (got <= 0) {
        delay(2);
        continue;
      }
      if (!voice::streamWrite(buf, got)) return false;
      total += got;
      if (n > 0) n -= got;
    }
    return true;
  };
  auto readLine = [&](char* line, size_t cap) {
    size_t o = 0;
    for (;;) {
      if (!waitData()) return false;
      const int c = s->read();
      if (c < 0) continue;
      if (c == '\n') break;
      if (c != '\r' && o + 1 < cap) line[o++] = static_cast<char>(c);
    }
    line[o] = 0;
    return true;
  };
  if (!chunked) {
    copy(size >= 0 ? size : -1);
    return total;
  }
  char line[24];
  for (;;) {
    if (!readLine(line, sizeof(line))) break;
    const long n = strtol(line, nullptr, 16);
    if (n <= 0) break;  // the last chunk
    if (!copy(n)) break;
    readLine(line, sizeof(line));  // the CRLF after each chunk
  }
  return total;
}

void speakNow() {
  if (!speakText[0]) return;
  const uint32_t t0 = millis();
  bool ok = false;
  if (speakViaPhone) {
    // through the phone: the app fetches the voice and streams it as ADPCM
    JsonDocument q;
    q["text"] = speakText;
    q["lang"] = speakLang;
    String body;
    serializeJson(q, body);
    const int code = phone::requestStream("speak", "application/json", reinterpret_cast<const uint8_t*>(body.c_str()),
                                          body.length(), 40000, onVoiceBlock);
    ok = code == 200;
    LOG_INF(TAG, "voice via phone: HTTP %d in %lu ms", code, static_cast<unsigned long>(millis() - t0));
  } else {
    // the question's connection, still open (or a new one if it closed)
    NetworkClientSecure& client = wifiTls;
    HTTPClient& http = wifiHttp;
    http.setReuse(false);
    http.setTimeout(15000);
    http.setConnectTimeout(8000);
    if (http.begin(client, cfg::kSpeakUrl)) {
      http.addHeader("x-pod-token", POD_TOKEN);
      http.addHeader("Content-Type", "application/json");
      JsonDocument q;
      q["text"] = speakText;
      q["lang"] = speakLang;
      String body;
      serializeJson(q, body);
      const char* keys[] = {"Transfer-Encoding"};
      http.collectHeaders(keys, 1);
      const int code = http.POST(body);
      if (code == 200) {
        const bool chunked = http.header("Transfer-Encoding").equalsIgnoreCase("chunked");
        const long n = pumpVoice(http.getStreamPtr(), chunked, http.getSize());
        ok = n > 0;
        LOG_INF(TAG, "voice: %ld bytes in %lu ms", n, static_cast<unsigned long>(millis() - t0));
      } else {
        LOG_ERR(TAG, "voice HTTP %d", code);
      }
      http.end();
    }
    client.stop();
  }
  if (ok) voice::streamEnd();
  else voice::streamFallback(speakLang[0] == 'e' && speakLang[1] == 's' ? "" : speakRobot);
  speakText[0] = 0;
}

// ---- the live question (recording sent while he talks)
std::atomic<bool> liveFinish{false}, liveSend{false};
const int16_t* liveSamples = nullptr;
const std::atomic<size_t>* liveCount = nullptr;
uint8_t* liveBody = nullptr;
size_t liveCap = 0, liveDone = 0, liveOut = 0;  // samples encoded, bytes written
int livePred = 0, liveIdx = 0;

// Encodes the samples recorded since the last call, in the same IMA ADPCM
// layout as adpcmEncode() (the app cannot tell the difference).
void liveEncode() {
  const size_t n = liveCount->load();
  for (size_t i = liveDone; i < n && liveOut + 2 < liveCap; i++) {
    const int s = liveSamples[i];
    if (i == 0) {
      livePred = s;
      liveIdx = 0;
      liveBody[0] = static_cast<uint8_t>(s & 0xFF);
      liveBody[1] = static_cast<uint8_t>((s >> 8) & 0xFF);
      liveBody[2] = 0;
      liveBody[3] = 0;
      liveOut = 4;
      liveDone = 1;
      continue;
    }
    const int step = kStep[liveIdx];
    int diff = s - livePred;
    int code = 0;
    if (diff < 0) {
      code = 8;
      diff = -diff;
    }
    int delta = step >> 3;
    if (diff >= step) { code |= 4; diff -= step; delta += step; }
    if (diff >= step >> 1) { code |= 2; diff -= step >> 1; delta += step >> 1; }
    if (diff >= step >> 2) { code |= 1; delta += step >> 2; }
    livePred += (code & 8) ? -delta : delta;
    livePred = std::max(-32768, std::min(32767, livePred));
    liveIdx = std::max(0, std::min(88, liveIdx + kIndex[code]));
    if ((i - 1) % 2 == 0) liveBody[liveOut] = static_cast<uint8_t>(code);
    else liveBody[liveOut++] |= static_cast<uint8_t>(code << 4);
    liveDone = i + 1;
  }
}

phone::LiveBody liveSource() {
  liveEncode();
  const bool finished = liveFinish.load();
  const bool all = finished && liveDone >= liveCount->load();
  // a half-filled last byte goes out only at the very end
  const bool half = liveDone > 1 && (liveDone - 1) % 2 == 1;
  return {liveBody, liveOut + (all && half ? 1 : 0), all && liveSend.load(), finished && !liveSend.load()};
}

void doAskPhone();

void doAskLive() {
  AskResult r;
  char* resp = nullptr;
  size_t n = 0;
  const uint32_t t0 = millis();
  const int code = phone::requestLive("ask", "audio/adpcm", liveSource, 45000, &resp, &n);
  while (!liveFinish.load()) delay(10);  // a failure early on still waits for his release
  if (!liveSend.load()) {  // dropped (too short, or cancelled)
    free(resp);
    askRes = r;
    why[0] = 0;
    return;
  }
  if (code < 0) {
    // the link failed part way: send the whole recording the usual way
    free(resp);
    LOG_WRN(TAG, "live question failed, sending it again whole");
    askSamples = liveSamples;
    askCount = liveCount->load();
    if (phoneUsable()) doAskPhone();
    else {
      snprintf(why, sizeof(why), "the phone did not answer");
      askRes = r;
    }
    return;
  }
  LOG_INF(TAG, "live question: HTTP %d, %u bytes, %lu ms from the first word", code, static_cast<unsigned>(liveOut),
          static_cast<unsigned long>(millis() - t0));
  parseAsk(code, resp ? resp : "", r, cfg::kNaturalVoice ? 16000 : 0);
  free(resp);
  askRes = r;
}

// The question through the phone: the recording as ADPCM, or typed JSON.
void doAskPhone() {
  AskResult r;
  const bool audio = askSamples && askCount;
  uint8_t* body = nullptr;
  size_t len = 0;
  String json;
  if (audio) {
    body = static_cast<uint8_t*>(heap_caps_malloc(askCount / 2 + 8, MALLOC_CAP_SPIRAM));
    if (!body) {
      snprintf(why, sizeof(why), "not enough memory for the recording");
      askRes = r;
      return;
    }
    len = adpcmEncode(askSamples, askCount, body);
  } else {
    JsonDocument q;
    q["text"] = askTyped;
    serializeJson(q, json);
  }
  char* resp = nullptr;
  size_t n = 0;
  const int code = audio ? phone::request("ask", "audio/adpcm", body, len, 45000, &resp, &n)
                         : phone::request("ask", "application/json", reinterpret_cast<const uint8_t*>(json.c_str()),
                                          json.length(), 45000, &resp, &n);
  free(body);
  if (code < 0) {
    snprintf(why, sizeof(why), "the phone did not answer");
    free(resp);
    askRes = r;
    return;
  }
  parseAsk(code, resp ? resp : "", r, cfg::kNaturalVoice ? 16000 : 0);
  free(resp);
  askRes = r;
}

void doAsk() {
  AskResult r;
  uint8_t* body = nullptr;
  size_t bodyLen = 0;
  String json;
  const bool audio = askSamples && askCount;
  if (audio) {
    // 16-bit mono WAV
    const uint32_t dataLen = static_cast<uint32_t>(askCount * 2);
    bodyLen = 44 + dataLen;
    body = static_cast<uint8_t*>(heap_caps_malloc(bodyLen, MALLOC_CAP_SPIRAM));
    if (!body) {
      snprintf(why, sizeof(why), "not enough memory for the recording");
      askRes = r;
      return;
    }
    memcpy(body, "RIFF", 4);
    putLE(body + 4, 36 + dataLen, 4);
    memcpy(body + 8, "WAVEfmt ", 8);
    putLE(body + 16, 16, 4);
    putLE(body + 20, 1, 2);  // PCM
    putLE(body + 22, 1, 2);  // mono
    putLE(body + 24, board::kVoiceRate, 4);
    putLE(body + 28, board::kVoiceRate * 2, 4);
    putLE(body + 32, 2, 2);
    putLE(body + 34, 16, 2);
    memcpy(body + 36, "data", 4);
    putLE(body + 40, dataLen, 4);
    memcpy(body + 44, askSamples, dataLen);
  } else {
    JsonDocument q;
    q["text"] = askTyped;
    serializeJson(q, json);
  }

  // The certificate is checked against the built-in list of trusted
  // authorities, so the device token only ever goes to the real Worker (no
  // pinning: Cloudflare rotates the CAs of workers.dev). The check needs the
  // date, so without a set clock the question is not sent at all (2026-11-25
  // audit; before, any certificate was accepted).
  for (int i = 0; i < 40 && !board::clockValid(); i++) delay(100);  // just connected: give NTP a moment
  if (!board::clockValid()) {
    snprintf(why, sizeof(why), "my clock is not set yet, try again in a moment");
    free(body);
    askRes = r;
    return;
  }
  NetworkClientSecure& client = wifiTls;
  client.stop();  // each question starts on a fresh connection
  client.useBuiltinCACertBundle();
  HTTPClient& http = wifiHttp;
  http.setReuse(true);  // kept open for the voice request that follows
  http.setTimeout(45000);
  http.setConnectTimeout(10000);
  if (!http.begin(client, cfg::kAskUrl)) {
    snprintf(why, sizeof(why), "could not start the web request");
    free(body);
    askRes = r;
    return;
  }
  http.addHeader("x-pod-token", POD_TOKEN);
  http.addHeader("Content-Type", audio ? "audio/wav" : "application/json");
  const uint32_t t0 = millis();
  const int code = audio ? http.POST(body, bodyLen) : http.POST(json);
  free(body);
  const String resp = code > 0 ? http.getString() : String();
  http.end();
  LOG_INF(TAG, "ask HTTP %d in %lu ms", code, static_cast<unsigned long>(millis() - t0));
  if (code < 0) {
    snprintf(why, sizeof(why), "no answer from the brain (%s)", HTTPClient::errorToString(code).c_str());
    askRes = r;
    return;
  }
  parseAsk(code, resp.c_str(), r, cfg::kNaturalVoice ? 24000 : 0);
  askRes = r;
}

// The Worker's /ask answer (over Wi-Fi or through the phone) into r and why.
void parseAsk(int code, const char* resp, AskResult& r, int voiceRate) {
  JsonDocument doc;
  const bool parsed = resp[0] && !deserializeJson(doc, resp);
  if (parsed && doc["totals"].is<JsonObject>()) {
    JsonObject t = doc["totals"];
    auto get = [&](const char* k, Spend& s) {
      s.asks = t[k]["asks"] | 0;
      s.free = t[k]["free"] | 0;
      s.usd = t[k]["usd"] | 0.0f;
    };
    get("day", r.totals.day);
    get("week", r.totals.week);
    get("month", r.totals.month);
    get("year", r.totals.year);
    get("total", r.totals.total);
    r.totals.valid = true;
  }
  if (code != 200) {
    if (parsed && doc["error"].is<const char*>()) snprintf(why, sizeof(why), "%s", doc["error"].as<const char*>());
    else snprintf(why, sizeof(why), "the brain answered HTTP %d", code);
    return;
  }
  if (!parsed) {
    snprintf(why, sizeof(why), "the brain sent bad data");
    return;
  }
  snprintf(r.reply, sizeof(r.reply), "%s", doc["text"] | "");
  snprintf(r.heard, sizeof(r.heard), "%s", doc["heard"] | "");
  snprintf(r.lang, sizeof(r.lang), "%s", doc["lang"] | "en");
  snprintf(r.model, sizeof(r.model), "%s", doc["model"] | "");
  r.cost = doc["cost"] | 0.0f;
  r.ok = r.reply[0] != 0;
  if (!r.ok) snprintf(why, sizeof(why), "the brain had nothing to say");
  // Speak English answers. SAM cannot pronounce Spanish: those stay text.
  // Only the first sentence now; the rest after the answer is handed over
  // (renderMore below), while the robot already speaks (assistant Phase 1).
  // Natural voice (Wi-Fi): both languages, fetched right after the answer
  // is handed over (speakNow). Else the robot voice, English only.
  if (r.ok && voiceRate && voice::streamBegin(voiceRate)) {
    speakViaPhone = voiceRate == 16000;
    snprintf(speakText, sizeof(speakText), "%s", r.reply);
    snprintf(speakLang, sizeof(speakLang), "%s", r.lang);
    snprintf(speakRobot, sizeof(speakRobot), "%s", doc["speech"] | r.reply);
    r.spoken = true;
  } else if (r.ok && strcmp(r.lang, "es") != 0) {
    r.spoken = voice::renderStart(doc["speech"] | r.reply);
  }
  why[0] = r.ok ? 0 : why[0];
}

void task(void*) {
  for (;;) {
    const Job j = job.load();
    if (j != Job::None) {
      radioBusy = true;
      why[0] = 0;
      fetchGood = false;
      if (j == Job::AskLive) {
        isOnline = true;
        doAskLive();
      } else if (paused) {
        snprintf(why, sizeof(why), "Wi-Fi setup is running");
        if (j == Job::Ask) askRes = AskResult();
      } else if (phoneUsable()) {
        // Phase 7: the paired phone carries it, Wi-Fi stays off
        if (board::wifi::connected() && !devKeep) board::wifi::shutdown();  // pod-dev: its dev server needs Wi-Fi
        isOnline = true;
        if (j == Job::Fetch) doFetch(true);
        else doAskPhone();
      } else if (routeNow.load() == Route::PhoneOnly) {
        // Phase 7b: Wi-Fi stays off in "phone only"
        if (!phone::bonded()) snprintf(why, sizeof(why), "set to phone only, and no phone is paired");
        else if (phone::secure()) snprintf(why, sizeof(why), "your phone has no internet right now");
        else snprintf(why, sizeof(why), "set to phone only, and your phone isn't connected");
        if (j == Job::Ask) askRes = AskResult();
      } else if (connectSaved()) {
        isOnline = true;
        syncTimeOnce();
        if (j == Job::Fetch) doFetch(false);
        else doAsk();
      } else if (j == Job::Ask) {
        askRes = AskResult();
      }
      job = Job::None;
      st = State::Done;
      voice::renderMore();  // the rest of a spoken answer, while it plays
      speakNow();           // or the natural voice, streamed while it plays
      radioBusy = false;
    }
    if (paused) {
      isOnline = false;
      delay(40);
      continue;
    }
    radioBusy = true;
    // Phase 2b: a Done / Snooze from the reminder card. It waits (in memory)
    // until the phone or Wi-Fi can carry it, however long that takes.
    if (todoNew.exchange(false)) {
      todoTries = 0;
      todoNextTry = 0;
    }
    if (todoId.load() && static_cast<int32_t>(millis() - todoNextTry) >= 0) {
      if (phoneUsable()) {
        runTodoAction(true);
      } else {
        // connectSaved() writes `why`, which main may be showing: keep it
        char keep[sizeof(why)];
        memcpy(keep, why, sizeof(why));
        const bool wifi = routeNow.load() != Route::PhoneOnly && networks::count() > 0 && connectSaved();
        memcpy(why, keep, sizeof(why));
        if (wifi) {
          syncTimeOnce();
          runTodoAction(false);
        } else {
          todoNextTry = millis() + 120000;  // no network: try again in 2 minutes (battery)
        }
      }
    }
    const uint32_t ku = keepUntil.load();
    // with the phone link up, the robot needs no Wi-Fi waiting
    // pod-dev keeps Wi-Fi up in every mode (its dev server needs it)
    const bool hold = devKeep || (routeNow.load() != Route::PhoneOnly && ku &&
                                  static_cast<int32_t>(ku - millis()) > 0 && !phoneUsable());
    if (hold && (warm.exchange(false) || devKeep) && !board::wifi::connected()) connectSaved();
    // Only the station radio: the setup hotspot (AP mode) belongs to the setup page.
    if (!hold && !paused && WiFi.getMode() == WIFI_STA) board::wifi::shutdown();
    isOnline = board::wifi::connected() || phoneUsable();
    radioBusy = false;
    // screen off: rest longer between passes (battery sleep, 2026-11-29)
    delay(board::light() == board::Light::Off ? 250 : 40);
  }
}

}  // namespace

void begin(bool devKeepWifi) {
  devKeep = devKeepWifi;
  // TLS handshakes and JSON parsing need a deep stack.
  xTaskCreatePinnedToCore(task, "net", 24576, nullptr, 1, nullptr, 0);
}

State state() { return st.load(); }

void setRoute(Route r) { routeNow = r; }
Route route() { return routeNow.load(); }
const char* routeKey(Route r) { return r == Route::PhoneOnly ? "phone" : r == Route::WifiOnly ? "wifi" : "both"; }
Via now() {
  if (phoneUsable()) return Via::Phone;
  if (board::wifi::connected()) return Via::Wifi;
  return Via::None;
}
Via lastVia() { return via.load(); }
bool online() { return isOnline.load(); }

bool startFetch() {
  if (st.load() != State::Idle) return false;
  st = State::Busy;
  job = Job::Fetch;
  return true;
}
bool fetchOk() { return fetchGood; }
const Snapshot& snapshot() { return snap; }
const char* error() { return why; }

bool startAsk(const int16_t* samples, size_t count, const char* typed) {
  if (st.load() != State::Idle) return false;
  askSamples = samples;
  askCount = count;
  snprintf(askTyped, sizeof(askTyped), "%s", typed ? typed : "");
  st = State::Busy;
  job = Job::Ask;
  return true;
}
bool startLiveAsk(const int16_t* samples, const std::atomic<size_t>* count) {
  if (st.load() != State::Idle || paused || !phoneUsable()) return false;
  const size_t cap = static_cast<size_t>(cfg::kMaxRecordMs) * board::kVoiceRate / 1000 / 2 + 16;
  if (!liveBody || liveCap < cap) {
    free(liveBody);
    liveBody = static_cast<uint8_t*>(heap_caps_malloc(cap, MALLOC_CAP_SPIRAM));
    liveCap = liveBody ? cap : 0;
  }
  if (!liveBody) return false;
  liveSamples = samples;
  liveCount = count;
  liveDone = liveOut = 0;
  liveFinish = false;
  liveSend = false;
  st = State::Busy;
  job = Job::AskLive;
  return true;
}

void finishLiveAsk(bool send) {
  liveSend = send;
  liveFinish = true;
}

const AskResult& ask() { return askRes; }

void clear() {
  if (st.load() == State::Done) st = State::Idle;
}

bool takeReminder(int* id, char* text, size_t cap) {
  bool got = false;
  portENTER_CRITICAL(&remMux);
  if (remN > 0) {
    *id = remQ[0].id;
    snprintf(text, cap, "%s", remQ[0].text);
    for (int i = 1; i < remN; i++) remQ[i - 1] = remQ[i];
    remN--;
    got = true;
  }
  portEXIT_CRITICAL(&remMux);
  return got;
}

void todoAction(int id, bool done) {
  todoDone = done;
  todoId = id;
  todoNew = true;
}

bool canSendNow() {
  return phoneUsable() || (routeNow.load() != Route::PhoneOnly && networks::count() > 0);
}

void dropReminder(int id) {
  portENTER_CRITICAL(&remMux);
  int o = 0;
  for (int i = 0; i < remN; i++)
    if (remQ[i].id != id) remQ[o++] = remQ[i];
  remN = o;
  portEXIT_CRITICAL(&remMux);
}

bool pauseForSetup(uint32_t timeoutMs) {
  paused = true;
  keepUntil = 0;
  warm = false;
  const uint32_t t0 = millis();
  while ((radioBusy.load() || st.load() == State::Busy) && millis() - t0 < timeoutMs) delay(20);
  return !radioBusy.load() && st.load() != State::Busy;
}

void resume() { paused = false; }

void keepAwake(uint32_t untilMs) {
  const uint32_t ku = keepUntil.load();
  const bool expired = !ku || static_cast<int32_t>(ku - millis()) <= 0;
  if (untilMs && expired) warm = true;
  keepUntil = untilMs;
}

}  // namespace net