#include "Data.h"

#include <ArduinoJson.h>
#include <BoardSupport.h>
#include <HTTPClient.h>
#include <Logging.h>
#include <NetworkClientSecure.h>

#include <cmath>
#include <cstdio>
#include <cstring>

#include "Config.h"

namespace data {

namespace {

constexpr const char* TAG = "DATA";

void copyStr(char* dst, size_t n, const char* src) {
  snprintf(dst, n, "%s", src ? src : "");
}

float optFloat(JsonVariantConst v) { return v.is<float>() || v.is<int>() ? v.as<float>() : NAN; }

}  // namespace

bool fetch(Snapshot& out, char* why, size_t whyLen) {
  // The certificate is checked against the built-in list of trusted
  // authorities (no pinning: Cloudflare rotates its CAs), so nobody on the
  // network can feed the pod fake numbers. Checking needs the right date:
  // until the clock is set (seconds after boot) the check is skipped.
  NetworkClientSecure client;
  if (board::clockValid()) client.useBuiltinCACertBundle();
  else client.setInsecure();
  HTTPClient http;
  http.setTimeout(10000);
  if (!http.begin(client, cfg::kFeedUrl)) {
    LOG_ERR(TAG, "begin failed");
    snprintf(why, whyLen, "could not start the web request");
    return false;
  }
  const int code = http.GET();
  if (code != 200) {
    LOG_ERR(TAG, "HTTP %d", code);
    // negative codes are connection-level (DNS, TLS, timeout)
    if (code < 0) snprintf(why, whyLen, "web error %d (%s)", code, HTTPClient::errorToString(code).c_str());
    else snprintf(why, whyLen, "server answered HTTP %d", code);
    http.end();
    return false;
  }
  const String body = http.getString();
  http.end();
  return parse(body.c_str(), out, why, whyLen);
}

static void readAlerts(JsonArrayConst events, Snapshot& s) {
  for (JsonObjectConst event : events) {
    if (s.alertCount == Snapshot::kAlertCapacity) break;
    const char* id = event["id"] | "";
    const char* text = event["text"] | "";
    const char* severity = event["severity"] | "";
    const int64_t expiresAt = event["expiresAt"] | 0LL;
    if (!*id || strlen(id) >= sizeof(DashboardAlert::id) || strchr(id, '\n') || !*text || expiresAt <= 0 ||
        (strcmp(severity, "notice") && strcmp(severity, "alert"))) continue;
    auto& alert = s.alerts[s.alertCount++];
    copyStr(alert.id, sizeof(alert.id), id);
    copyStr(alert.text, sizeof(alert.text), text);
    alert.expiresAt = expiresAt;
    alert.urgent = strcmp(severity, "alert") == 0;
    copyStr(alert.title, sizeof(alert.title), event["title"] | "");
    copyStr(alert.category, sizeof(alert.category), event["category"] | "");
  }
}

bool appendAlerts(const char* body, Snapshot& out) {
  JsonDocument doc;
  if (deserializeJson(doc, body) || !doc["alerts"].is<JsonArrayConst>()) return false;
  out.alertServerTime = doc["now"] | 0LL;
  readAlerts(doc["alerts"].as<JsonArrayConst>(), out);
  return true;
}

bool parse(const char* body, Snapshot& out, char* why, size_t whyLen) {
  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, body);
  if (err) {
    LOG_ERR(TAG, "JSON: %s", err.c_str());
    snprintf(why, whyLen, "bad data from server (%s)", err.c_str());
    return false;
  }

  Snapshot s;
  readAlerts(doc["alerts"].as<JsonArrayConst>(), s);
  s.chk = doc["chk"] | 0LL;
  s.score = doc["score"] | -1;
  s.bandIndex = doc["band"]["i"] | -1;
  copyStr(s.bandName, sizeof(s.bandName), doc["band"]["name"] | "");
  s.bandMin = doc["band"]["min"] | 0;
  s.bandMax = doc["band"]["max"] | 0;
  for (JsonVariantConst d : doc["drivers"].as<JsonArrayConst>()) {
    if (s.driverCount >= 3) break;
    Driver& dr = s.drivers[s.driverCount++];
    copyStr(dr.label, sizeof(dr.label), d["label"] | "");
    copyStr(dr.state, sizeof(dr.state), d["state"] | "");
    dr.value = d["value"] | -1;
  }
  s.btc = doc["btc"] | 0L;
  s.ch24 = optFloat(doc["ch24"]);
  s.fng = doc["fng"] | -1;
  for (JsonVariantConst h : doc["hist"].as<JsonArrayConst>()) {
    if (s.histLen >= 30) break;
    s.hist[s.histLen++] = h | 0;
  }

  JsonVariantConst wx = doc["wx"];
  if (!wx.isNull() && wx.is<JsonObjectConst>()) {
    s.wx.present = true;
    snprintf(s.wx.kind, sizeof(s.wx.kind), "%s", wx["k"] | "");
    s.wx.code = wx["c"] | -1;
    s.wx.cloud = wx["cl"] | -1;
    s.wx.day = wx["d"] | -1;
    s.wx.temp = wx["tc"] | -99;
  }

  JsonVariantConst so = doc["solar"];
  if (!so.isNull() && so.is<JsonObjectConst>()) {
    Solar& p = s.solar;
    p.present = true;
    p.kwh = so["kwh"] | 0.0f;
    p.w = so["w"] | 0;
    p.t = so["t"] | 0LL;
    p.on = so["on"] | 0;
    p.wk = optFloat(so["wk"]);
    p.mo = optFloat(so["mo"]);
    p.yr = optFloat(so["yr"]);
    p.tot = optFloat(so["tot"]);
    p.yd = optFloat(so["yd"]);
    p.bst = optFloat(so["bst"]);
    p.pk = so["pk"] | -1;
    p.pkt = so["pkt"] | 0LL;
    for (JsonVariantConst c : so["cur"].as<JsonArrayConst>()) {
      if (p.curLen >= 48) break;
      p.cur[p.curLen++] = c | 0;
    }
  }

  if (s.score < 0 || s.bandIndex < 0 || s.bandIndex > 6) {
    LOG_ERR(TAG, "payload missing score/band");
    snprintf(why, whyLen, "server data incomplete");
    return false;
  }
  s.valid = true;
  out = s;
  LOG_INF(TAG, "score %d band %d solar %s %.2f kWh %d W", s.score, s.bandIndex, s.solar.present ? "yes" : "null",
          s.solar.kwh, s.solar.w);
  return true;
}

}  // namespace data