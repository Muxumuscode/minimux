#include "Link.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <BLEDevice.h>
#include <BLESecurity.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <Logging.h>
#include <esp_heap_caps.h>
#include <host/ble_hs.h>

#include <algorithm>
#include <atomic>
#include <cstring>

#if __has_include("Secrets.h")
#include "Secrets.h"  // gitignored: #define POD_TOKEN "..."
#endif
#ifndef POD_TOKEN
#define POD_TOKEN ""
#endif

extern "C" int ble_store_clear(void);  // NimBLE: forget all bonds

namespace phone {

namespace {

constexpr const char* TAG = "LINK";
// Pocket Link service and characteristics (random 128-bit UUIDs, ours)
constexpr const char* kService = "7f3a0001-5b1e-4c2d-9a6f-3e8b2d1c4a50";
constexpr const char* kReq = "7f3a0002-5b1e-4c2d-9a6f-3e8b2d1c4a50";   // pod -> phone (notify)
constexpr const char* kResp = "7f3a0003-5b1e-4c2d-9a6f-3e8b2d1c4a50";  // phone -> pod (write without response)
constexpr const char* kInfo = "7f3a0004-5b1e-4c2d-9a6f-3e8b2d1c4a50";  // phone status (write)
constexpr const char* kVer = "7f3a0005-5b1e-4c2d-9a6f-3e8b2d1c4a50";   // protocol version (read)
constexpr const char* kStatus = "7f3a0006-5b1e-4c2d-9a6f-3e8b2d1c4a50";  // pod status (read, notify)

// frame types (byte 0); byte 1 = message id; then the payload
// 4 = receipt (phone -> pod: [u32 bytes received in order]), 5 = "send a receipt"
// (pod -> phone). Body frames from the pod start with their u32 offset, so a
// lost piece shows as a gap and is sent again (2026-11-25: pieces were lost
// between the radios even with flow control).
constexpr uint8_t kHeader = 1, kBody = 2, kEnd = 3, kReceipt = 4, kAskReceipt = 5;
constexpr int kWindow = 16;              // pieces between receipts (~8 KB)
constexpr uint32_t kReceiptWaitMs = 1500;
constexpr size_t kMaxResp = 64 * 1024;
constexpr uint32_t kStreamIdleMs = 10000;  // a streamed answer gives up after this long without a frame

// streamed answers (protocol v3)
std::atomic<bool> respStream{false};
std::atomic<uint32_t> lastFrameMs{0};
StreamFn streamCb = nullptr;
constexpr uint32_t kPairShowMs = 60000;
// The NimBLE buffer pool is small (about 10 KB): a notification that finds it
// full is dropped. sendFrame() therefore retries until the stack takes it
// (2026-11-25: blind sending at 8 ms lost parts of recordings, and the robot
// "could not hear" the question).
constexpr uint32_t kFrameRetryMs = 4, kFrameGiveUpMs = 3000;

BLECharacteristic* reqC = nullptr;
BLECharacteristic* statusC = nullptr;
BLEServer* server = nullptr;

std::atomic<bool> isConnected{false};
std::atomic<bool> isSecure{false};   // encrypted and authenticated (paired)
std::atomic<bool> phoneNet{false};   // the phone said it has internet
std::atomic<int> phoneBat{-1};
std::atomic<uint16_t> mtu{23};
std::atomic<uint32_t> pairCode{0}, pairCodeAt{0};
std::atomic<uint16_t> connHandle{0};
std::atomic<bool> linkOn{true};          // false in "Wi-Fi only"
std::atomic<bool> resting{false};        // link sleep: radio off with the screen off on battery
std::atomic<uint32_t> pairUntil{0};      // millis() the pairing window closes (0 = closed)
std::atomic<bool> refuse{false};         // drop the phone that is pairing (window closed)
std::atomic<bool> forgetAsked{false};    // the app asked the pod to forget it
std::atomic<int> modeAsked{-1};
char statusJson[96] = "";
uint32_t statusAt = 0;
std::atomic<bool> statusDirty{false};

// Phase 2b: a reminder the app sent ({"remind": {"id", "text"}}), and one it
// closed ({"remind_off": id}). Written on the Bluetooth task, read by main.
portMUX_TYPE remMux = portMUX_INITIALIZER_UNLOCKED;
int remId = 0;
char remText[124] = "";
std::atomic<int> remOff{0};

bool pairingOpenNow() {
  const uint32_t u = pairUntil.load();
  return u && static_cast<int32_t>(u - millis()) > 0;
}

// Searching for the phone (battery, 2026-11-30): the pod advertises so the phone can
// find it. Fast (30-60 ms) is right while someone is using the pod or the phone was
// just here; with the screen off and no phone for kAwayMs, one announcement every
// 1.6-2 s is enough (the phone connects within a couple of seconds of coming back)
// and the radio sleeps in between. Units: 0.625 ms.
constexpr uint32_t kAwayMs = 60000;
constexpr uint16_t kAdvFastMin = 0x30, kAdvFastMax = 0x60;
constexpr uint16_t kAdvSlowMin = 0x0A00, kAdvSlowMax = 0x0C80;
std::atomic<bool> screenOff{false};
std::atomic<uint32_t> lastPhoneMs{0};  // last time a phone was connected (or start-up)
bool advSlow = false;

// the one request in flight
std::atomic<uint8_t> curId{0};
std::atomic<bool> respDone{false};
uint8_t* respBuf = nullptr;
size_t respLen = 0, respCap = 0;
int respStatus = -1;
std::atomic<bool> receiptIn{false};
std::atomic<uint32_t> receiptOff{0};

void resetLink() {
  isSecure = false;
  phoneNet = false;
  phoneBat = -1;
  mtu = 23;
}

class ServerCb : public BLEServerCallbacks {
  void onConnect(BLEServer*, ble_gap_conn_desc* desc) override {
    isConnected = true;
    lastPhoneMs = millis();
    if (desc) connHandle = desc->conn_handle;
    LOG_INF(TAG, "phone connected (encrypted %d)", desc ? desc->sec_state.encrypted : -1);
    if (desc && desc->sec_state.encrypted && desc->sec_state.authenticated) isSecure = true;
  }
  void onDisconnect(BLEServer* s, ble_gap_conn_desc*) override {
    isConnected = false;
    lastPhoneMs = millis();
    resetLink();
    respDone = true;  // wake a waiting request (it fails)
    LOG_INF(TAG, "phone disconnected");
    if (linkOn && !resting) s->startAdvertising();
  }
  void onMtuChanged(BLEServer*, ble_gap_conn_desc*, uint16_t m) override {
    mtu = m;
    LOG_INF(TAG, "MTU %u", m);
  }
};

class SecurityCb : public BLESecurityCallbacks {
  uint32_t onPassKeyRequest() override { return 0; }
  void onPassKeyNotify(uint32_t passkey) override {
    // A new phone: only while the pairing window is open (Phase 7b). A phone
    // that paired before reconnects without a code, so it never gets here.
    if (!pairingOpenNow()) {
      refuse = true;
      LOG_WRN(TAG, "a phone tried to pair with the window closed: refused");
      return;
    }
    pairCode = passkey;
    pairCodeAt = millis();
    LOG_INF(TAG, "pairing: code shown on screen");
  }
  bool onSecurityRequest() override { return true; }
  bool onConfirmPIN(uint32_t) override { return false; }  // display-only: no number comparison
  void onAuthenticationComplete(ble_gap_conn_desc* desc) override {
    isSecure = desc && desc->sec_state.encrypted && desc->sec_state.authenticated;
    if (isSecure && pairCodeAt.load()) pairUntil = 0;  // paired: the window has done its job
    pairCodeAt = 0;
    statusDirty = true;  // the app wants the pod's status right away
    LOG_INF(TAG, "paired: %s", isSecure.load() ? "yes" : "not authenticated");
  }
  void onAuthenticationComplete(ble_gap_conn_desc* desc, int status) override {
    if (status == 0) {
      onAuthenticationComplete(desc);
      return;
    }
    isSecure = false;
    pairCodeAt = 0;
    LOG_WRN(TAG, "pairing failed (%d)", status);
  }
};

// Phone -> pod: response frames.
class RespCb : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* c) override {
    const uint8_t* d = c->getData();
    const size_t n = c->getLength();
    if (n < 2 || d[1] != curId.load() || respDone) return;
    lastFrameMs = millis();
    if (d[0] == kReceipt && n >= 6) {
      receiptOff = static_cast<uint32_t>(d[2]) | (static_cast<uint32_t>(d[3]) << 8) | (static_cast<uint32_t>(d[4]) << 16) |
                   (static_cast<uint32_t>(d[5]) << 24);
      receiptIn = true;
    } else if (d[0] == kHeader) {
      JsonDocument h;
      if (deserializeJson(h, reinterpret_cast<const char*>(d + 2), n - 2)) return;
      respStatus = h["status"] | -1;
      respStream = h["stream"] | false;
      if (respStream) return;  // no buffer: each body frame goes straight to streamCb
      const size_t want = std::min<size_t>(h["len"] | 0, kMaxResp);
      free(respBuf);
      respCap = want;
      respLen = 0;
      respBuf = static_cast<uint8_t*>(heap_caps_malloc(respCap + 1, MALLOC_CAP_SPIRAM));
    } else if (d[0] == kBody && respStream) {
      if (streamCb) streamCb(d + 2, n - 2);
    } else if (d[0] == kBody && respBuf) {
      const size_t k = std::min(n - 2, respCap - respLen);
      memcpy(respBuf + respLen, d + 2, k);
      respLen += k;
    } else if (d[0] == kEnd) {
      if (respBuf) respBuf[respLen] = 0;
      respDone = true;
    }
  }
};

// Phone -> pod: {"net":true,"bat":82}
class InfoCb : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* c) override {
    JsonDocument j;
    if (deserializeJson(j, reinterpret_cast<const char*>(c->getData()), c->getLength())) return;
    if (!j["net"].isNull()) phoneNet = j["net"] | false;
    if (!j["bat"].isNull()) phoneBat = j["bat"] | -1;
    // Phase 7b: the app sets the mode, or asks the pod to forget it
    const char* m = j["mode"] | "";
    if (!strcmp(m, "both")) modeAsked = 0;
    else if (!strcmp(m, "phone")) modeAsked = 1;
    else if (!strcmp(m, "wifi")) modeAsked = 2;
    if (j["forget"] | false) forgetAsked = true;
    // Phase 2b reminders
    if (j["remind"].is<JsonObject>()) {
      const int id = j["remind"]["id"] | 0;
      const char* t = j["remind"]["text"] | "Reminder";
      if (id > 0) {
        portENTER_CRITICAL(&remMux);
        remId = id;
        snprintf(remText, sizeof(remText), "%s", t);
        portEXIT_CRITICAL(&remMux);
      }
    }
    if (!j["remind_off"].isNull()) {
      const int off = j["remind_off"] | 0;
      // closed on the phone before the pod could show it: drop it
      portENTER_CRITICAL(&remMux);
      if (remId == off) remId = 0;
      portEXIT_CRITICAL(&remMux);
      remOff = off;
    }
  }
};

bool sendFrame(uint8_t type, uint8_t id, const uint8_t* p, size_t n) {
  if (!isConnected || !reqC) return false;
  uint8_t buf[520];
  buf[0] = type;
  buf[1] = id;
  if (n) memcpy(buf + 2, p, n);
  const uint32_t t0 = millis();
  while (isConnected && millis() - t0 < kFrameGiveUpMs) {
    os_mbuf* om = ble_hs_mbuf_from_flat(buf, n + 2);
    if (om) {
      // the stack always takes the buffer, sent or not
      const int rc = ble_gatts_notify_custom(connHandle.load(), reqC->getHandle(), om);
      if (rc == 0) return true;
      if (rc != BLE_HS_ENOMEM && rc != BLE_HS_EBUSY) {
        LOG_WRN(TAG, "notify failed (%d)", rc);
        return false;
      }
    }
    delay(kFrameRetryMs);  // buffers full: let the radio catch up
  }
  LOG_WRN(TAG, "notify timed out");
  return false;
}

}  // namespace

void begin() {
  BLEDevice::init("MiniMux");  // was "PocketMM" (renamed 2026-11-26; the app finds the pod by its service)
  BLEDevice::setMTU(517);
  // Pairing with a code shown on the pod (Secure Connections, MITM
  // protection, bonded): only a phone whose owner can see this screen pairs.
  BLESecurity::setAuthenticationMode(true, true, true);
  BLESecurity::setCapability(ESP_IO_CAP_OUT);
  BLESecurity::setPassKey(false);  // random
  BLESecurity::regenPassKeyOnConnect(true);
  BLEDevice::setSecurityCallbacks(new SecurityCb());

  server = BLEDevice::createServer();
  server->setCallbacks(new ServerCb());
  BLEService* svc = server->createService(kService);
  reqC = svc->createCharacteristic(kReq, BLECharacteristic::PROPERTY_NOTIFY);
  BLECharacteristic* resp = svc->createCharacteristic(
      kResp, BLECharacteristic::PROPERTY_WRITE_NR | BLECharacteristic::PROPERTY_WRITE |
                 BLECharacteristic::PROPERTY_WRITE_ENC);
  resp->setCallbacks(new RespCb());
  BLECharacteristic* info = svc->createCharacteristic(
      kInfo, BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_ENC);
  info->setCallbacks(new InfoCb());
  BLECharacteristic* ver = svc->createCharacteristic(kVer, BLECharacteristic::PROPERTY_READ);
  ver->setValue("3");
  statusC = svc->createCharacteristic(kStatus, BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_READ_ENC |
                                                   BLECharacteristic::PROPERTY_NOTIFY);
  statusC->setValue("{}");
  svc->start();
  lastPhoneMs = millis();
  BLEAdvertising* adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(kService);
  adv->setMinInterval(kAdvFastMin);
  adv->setMaxInterval(kAdvFastMax);
  adv->start();
  LOG_INF(TAG, "advertising, internal heap free %u",
          static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
}

bool connected() { return isConnected; }

void lowPower(bool on) {
  screenOff = on;  // also decides how fast the pod searches for an absent phone (loop())
  if (!server || !isConnected) return;
  // intervals in 1.25 ms steps, timeout in 10 ms steps; the phone may adjust
  if (on) server->updateConnParams(connHandle.load(), 80, 160, 4, 600);  // 100-200 ms, may skip 4
  else server->updateConnParams(connHandle.load(), 12, 40, 0, 400);      // 15-50 ms
  LOG_INF(TAG, "link %s", on ? "slow (screen off)" : "quick");
}
void rest(bool on) {
  if (resting.exchange(on) == on || !server) return;
  BLEAdvertising* adv = BLEDevice::getAdvertising();
  if (on) {
    adv->stop();
    if (isConnected) server->disconnect(connHandle.load());
    LOG_INF(TAG, "link resting (screen off on battery)");
  } else {
    lastPhoneMs = millis();  // the "phone is away" timer starts fresh
    if (linkOn) adv->start();
    LOG_INF(TAG, "link awake");
  }
}
bool isResting() { return resting; }
bool ready() { return linkOn && isConnected && isSecure && phoneNet; }
bool secure() { return isConnected && isSecure; }

bool bonded() {
  int n = 0;
  ble_store_util_count(BLE_STORE_OBJ_TYPE_OUR_SEC, &n);
  return n > 0;
}

void setEnabled(bool on) {
  if (linkOn.exchange(on) == on || !server) return;
  BLEAdvertising* adv = BLEDevice::getAdvertising();
  if (on) {
    if (!resting) adv->start();
    LOG_INF(TAG, "link on");
  } else {
    pairUntil = 0;
    adv->stop();
    if (isConnected) server->disconnect(connHandle.load());
    LOG_INF(TAG, "link off (Wi-Fi only)");
  }
}
bool enabled() { return linkOn; }

void openPairing(uint32_t ms) {
  pairUntil = (millis() + ms) | 1;
  resting = false;  // pairing is someone using the pod: the radio is on
  if (linkOn) BLEDevice::getAdvertising()->start();
  LOG_INF(TAG, "pairing window open");
}
void closePairing() { pairUntil = 0; }
uint32_t pairingLeftMs() {
  if (!pairingOpenNow()) return 0;
  return pairUntil.load() - millis();
}

void setStatus(int battery, bool usb, const char* mode) {
  static int lastBat = -100;
  static bool lastUsb = false;
  static char lastMode[8] = "";
  // the battery % jitters: a 1-point change waits for the 5-minute refresh
  const bool change = usb != lastUsb || strcmp(mode, lastMode) != 0 || abs(battery - lastBat) >= 2;
  if (!change && statusJson[0]) return;
  lastBat = battery;
  lastUsb = usb;
  snprintf(lastMode, sizeof(lastMode), "%s", mode);
  snprintf(statusJson, sizeof(statusJson), "{\"bat\":%d,\"usb\":%s,\"mode\":\"%s\",\"fw\":\"7b\"}", battery,
           usb ? "true" : "false", mode);
  statusDirty = true;
}

int takeModeRequest() { return modeAsked.exchange(-1); }

bool takeReminder(int* id, char* text, size_t cap) {
  bool got = false;
  portENTER_CRITICAL(&remMux);
  if (remId > 0) {
    *id = remId;
    snprintf(text, cap, "%s", remText);
    remId = 0;
    got = true;
  }
  portEXIT_CRITICAL(&remMux);
  return got;
}
int takeReminderOff() { return remOff.exchange(0); }

void loop() {
  if (refuse.exchange(false) && server && isConnected) server->disconnect(connHandle.load());
  if (forgetAsked.exchange(false)) forget();
  if (server && linkOn && !resting && !isConnected) {
    const bool slow = screenOff && !pairingOpenNow() && millis() - lastPhoneMs.load() > kAwayMs;
    if (slow != advSlow) {
      advSlow = slow;
      BLEAdvertising* adv = BLEDevice::getAdvertising();
      adv->stop();
      adv->setMinInterval(slow ? kAdvSlowMin : kAdvFastMin);
      adv->setMaxInterval(slow ? kAdvSlowMax : kAdvFastMax);
      adv->start();
      LOG_INF(TAG, "searching for the phone: %s", slow ? "slow (away, screen off)" : "fast");
    }
  }
  if (!statusC || !statusJson[0]) return;
  if (statusDirty.exchange(false) || millis() - statusAt > 5 * 60000UL) {
    statusAt = millis();
    statusC->setValue(statusJson);
    if (isConnected && isSecure) statusC->notify();
  }
}
int phoneBattery() { return phoneBat; }

uint32_t pairingCode() {
  const uint32_t at = pairCodeAt.load();
  if (!at || millis() - at > kPairShowMs) return 0;
  return pairCode;
}

namespace {
int exchange(const char* worker, const char* ct, const uint8_t* body, size_t len, LiveFn src, uint32_t timeoutMs,
             char** out, size_t* outLen);
}  // namespace

int request(const char* worker, const char* ct, const uint8_t* body, size_t len, uint32_t timeoutMs, char** out,
            size_t* outLen) {
  return exchange(worker, ct, body, len, nullptr, timeoutMs, out, outLen);
}

int requestLive(const char* worker, const char* ct, LiveFn src, uint32_t timeoutMs, char** out, size_t* outLen) {
  return exchange(worker, ct, nullptr, 0, src, timeoutMs, out, outLen);
}

namespace {
int exchange(const char* worker, const char* ct, const uint8_t* body, size_t len, LiveFn src, uint32_t timeoutMs,
             char** out, size_t* outLen) {
  *out = nullptr;
  *outLen = 0;
  if (!ready()) return -1;
  const uint8_t id = static_cast<uint8_t>(curId.load() + 1);
  curId = id;
  respDone = false;
  respStream = false;
  respStatus = -1;
  free(respBuf);
  respBuf = nullptr;
  respLen = respCap = 0;

  // the device token goes only over this encrypted, paired link
  JsonDocument h;
  h["id"] = id;
  // "todo/12/done" (Phase 2b): the name is "todo", the rest goes as "p"
  const char* slash = strchr(worker, '/');
  if (slash) {
    char w[16];
    snprintf(w, sizeof(w), "%.*s", static_cast<int>(std::min<size_t>(slash - worker, sizeof(w) - 1)), worker);
    h["w"] = w;
    h["p"] = slash + 1;
  } else {
    h["w"] = worker;
  }
  h["ct"] = ct;
  if (src) h["len"] = -1;  // still being recorded
  else h["len"] = static_cast<uint32_t>(len);
  h["tok"] = POD_TOKEN;
  char hdr[300];
  const size_t hn = serializeJson(h, hdr, sizeof(hdr));
  const uint32_t t0 = millis();
  bool ok = sendFrame(kHeader, id, reinterpret_cast<const uint8_t*>(hdr), hn);
  // the body in windows of positioned pieces; after each window the phone
  // says how much it has in order, and the pod goes on from there
  // A frame is 2 + 4 bytes + data. Android cuts notifications at 512 bytes
  // (the largest attribute value), even with a bigger MTU: stay under it.
  const size_t chunk = std::max<int>(20, std::min<int>(mtu.load() - 3, 512) - 2 - 4);
  // A live body grows while this runs: pieces go out as they are made, a
  // receipt every kWindow pieces (or at the end), and on a gap the sending
  // goes back to what the phone has in order.
  const uint8_t* data = body;
  size_t avail = len, off = 0, sentTo = 0;
  bool done = true;
  int sinceReceipt = 0, resends = 0;
  uint8_t piece[520];
  while (ok) {
    if (src) {
      const LiveBody b = src();
      if (b.cancel) {
        LOG_INF(TAG, "%s: cancelled while sending", worker);
        curId = static_cast<uint8_t>(id + 1);  // late frames are ignored
        return -2;
      }
      data = b.data;
      avail = b.avail;
      done = b.done;
    }
    if (sentTo < avail) {
      const size_t n = std::min(chunk, avail - sentTo);
      piece[0] = static_cast<uint8_t>(sentTo), piece[1] = static_cast<uint8_t>(sentTo >> 8);
      piece[2] = static_cast<uint8_t>(sentTo >> 16), piece[3] = static_cast<uint8_t>(sentTo >> 24);
      memcpy(piece + 4, data + sentTo, n);
      ok = sendFrame(kBody, id, piece, n + 4);
      sentTo += n;
      sinceReceipt++;
    }
    const bool caughtUp = sentTo >= avail;
    if (ok && (sinceReceipt >= kWindow || (done && caughtUp && sentTo > off))) {
      bool got = false;
      for (int t = 0; ok && t < 4 && !got; t++) {
        receiptIn = false;
        ok = sendFrame(kAskReceipt, id, nullptr, 0);
        const uint32_t w0 = millis();
        while (ok && isConnected && !receiptIn && millis() - w0 < kReceiptWaitMs) delay(5);
        got = receiptIn;
      }
      if (!got) {
        LOG_WRN(TAG, "%s: no receipt from the phone", worker);
        return -1;
      }
      const size_t have = std::min<size_t>(receiptOff.load(), avail);
      if (have < sentTo && ++resends > 40) {
        LOG_WRN(TAG, "%s: too many lost pieces", worker);
        return -1;
      }
      off = sentTo = have;
      sinceReceipt = 0;
    }
    if (done && off >= avail) break;
    if (caughtUp && !done) delay(10);  // waiting for more of the recording
  }
  len = avail;
  if (resends) LOG_INF(TAG, "%s: %d windows had gaps (sent again)", worker, resends);
  ok = ok && sendFrame(kEnd, id, nullptr, 0);
  if (!ok) return -1;
  LOG_INF(TAG, "%s: sent %u bytes in %lu ms", worker, static_cast<unsigned>(len), static_cast<unsigned long>(millis() - t0));

  lastFrameMs = millis();
  while (!respDone && isConnected && millis() - t0 < timeoutMs &&
         !(respStream && millis() - lastFrameMs.load() > kStreamIdleMs))
    delay(20);
  if (respStream) {
    // a streamed answer: its frames already went to streamCb
    if (!respDone || !isConnected) {
      LOG_WRN(TAG, "%s: the stream stopped", worker);
      curId = static_cast<uint8_t>(id + 1);
      return -1;
    }
    LOG_INF(TAG, "%s: streamed, HTTP %d in %lu ms", worker, respStatus, static_cast<unsigned long>(millis() - t0));
    return respStatus;
  }
  if (!respDone || !isConnected || !respBuf) {
    LOG_WRN(TAG, "%s: no answer through the phone", worker);
    curId = static_cast<uint8_t>(id + 1);  // late frames are ignored
    return -1;
  }
  *out = reinterpret_cast<char*>(respBuf);
  *outLen = respLen;
  respBuf = nullptr;  // the caller owns it now
  LOG_INF(TAG, "%s: HTTP %d, %u bytes in %lu ms", worker, respStatus, static_cast<unsigned>(respLen),
          static_cast<unsigned long>(millis() - t0));
  return respStatus;
}

}  // namespace

int requestStream(const char* worker, const char* ct, const uint8_t* body, size_t len, uint32_t timeoutMs,
                  StreamFn onData) {
  streamCb = onData;
  char* out = nullptr;
  size_t n = 0;
  const int code = request(worker, ct, body, len, timeoutMs, &out, &n);
  streamCb = nullptr;
  if (out) LOG_WRN(TAG, "%s: not streamed (HTTP %d): %.120s", worker, code, out);
  free(out);
  return out ? (code == 200 ? -1 : code) : code;  // a plain 200 is not a voice
}

void forget() {
  pairUntil = 0;
  if (server && isConnected) server->disconnect(connHandle.load());
  ble_store_clear();
  resetLink();
  LOG_INF(TAG, "bonds cleared");
}

}  // namespace phone