#include "Networks.h"

#include <BoardSupport.h>
#include <DNSServer.h>
#include <Logging.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_random.h>

#include <cstdio>
#include <cstring>

#include "Config.h"

namespace networks {

namespace {

constexpr const char* TAG = "NETS";
constexpr const char* kNs = "pmm-wifi";

struct Entry {
  char ssid[33];
  char pw[65];
};

int load(Entry* out) {
  Preferences p;
  if (!p.begin(kNs, true, "pmm_nvs")) return 0;
  const int n = p.getInt("n", 0);
  int got = 0;
  for (int i = 0; i < n && i < cfg::kMaxNetworks; i++) {
    char k[4];
    snprintf(k, sizeof(k), "s%d", i);
    const String s = p.getString(k, "");
    snprintf(k, sizeof(k), "p%d", i);
    const String w = p.getString(k, "");
    if (!s.length()) continue;
    snprintf(out[got].ssid, sizeof(out[got].ssid), "%s", s.c_str());
    snprintf(out[got].pw, sizeof(out[got].pw), "%s", w.c_str());
    got++;
  }
  p.end();
  return got;
}

void store(const Entry* e, int n) {
  Preferences p;
  if (!p.begin(kNs, false, "pmm_nvs")) return;
  p.clear();
  p.putInt("n", n);
  for (int i = 0; i < n; i++) {
    char k[4];
    snprintf(k, sizeof(k), "s%d", i);
    p.putString(k, e[i].ssid);
    snprintf(k, sizeof(k), "p%d", i);
    p.putString(k, e[i].pw);
  }
  p.end();
}

// ---- setup page -------------------------------------------------------------
WebServer server(80);
DNSServer dns;
bool saved = false;
String scanOptions;
// The hotspot is WPA2 with a fresh 8-digit password each time, shown on the
// screen and inside the QR code (like Papwick's setup on this device). Some
// phones refuse to stay on an OPEN network that has no internet.
char apPass[9] = "";
uint32_t pageHits = 0;

String htmlEscape(const String& s) {
  String o;
  for (char c : s) {
    if (c == '<') o += "&lt;";
    else if (c == '>') o += "&gt;";
    else if (c == '&') o += "&amp;";
    else if (c == '"') o += "&quot;";
    else o += c;
  }
  return o;
}

const char* kPageHead =
    "<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>MiniMux</title><style>body{font-family:system-ui,sans-serif;background:#0b0d12;color:#e8eaf0;"
    "max-width:420px;margin:24px auto;padding:0 16px}h1{font-size:20px}label{display:block;margin:14px 0 6px;"
    "color:#9aa4b2}input,select{width:100%;box-sizing:border-box;padding:12px;font-size:16px;border-radius:8px;"
    "border:1px solid #2a2f3a;background:#151922;color:#e8eaf0}button{margin-top:18px;width:100%;padding:14px;"
    "font-size:17px;border:0;border-radius:8px;background:#ffb020;color:#111;font-weight:600}p{color:#9aa4b2}"
    "</style></head><body>";

void handleRoot() {
  pageHits++;
  String page = kPageHead;
  page += "<h1>MiniMux: Wi-Fi</h1><p>Pick the network the pod should use. It is saved only on the pod.</p>"
          "<form method=post action=/save><label>Network (2.4 GHz, strongest first)</label>"
          "<select name=pick id=pick onchange=\"other.style.display=this.value=='__other'?'block':'none'\">";
  page += scanOptions;
  page += "<option value=__other>Other (type the name)...</option></select>"
          "<input id=other name=ssid maxlength=32 placeholder='exact network name' style='display:none;margin-top:8px' "
          "autocomplete=off autocapitalize=none autocorrect=off spellcheck=false>"
          "<label>Password</label><input id=pw name=pw type=password maxlength=64 "
          "autocomplete=off autocapitalize=none autocorrect=off spellcheck=false>"
          "<label style='display:flex;gap:8px;align-items:center'><input type=checkbox style='width:auto' "
          "onclick=\"pw.type=this.checked?'text':'password'\"> show password</label>"
          "<p>Check capital letters carefully. Phones often capitalise the first letter.</p>"
          "<button type=submit>Save and restart</button></form></body></html>";
  server.send(200, "text/html", page);
}

void handleSave() {
  const String pick = server.arg("pick");
  const String ssid = (pick.length() && pick != "__other") ? pick : server.arg("ssid");
  const String pw = server.arg("pw");
  if (!ssid.length() || ssid.length() > 32 || pw.length() > 64) {
    server.send(400, "text/plain", "Invalid network name or password.");
    return;
  }
  add(ssid.c_str(), pw.c_str());
  String page = kPageHead;
  page += "<h1>Saved</h1><p>The pod restarts and connects to <b>" + htmlEscape(ssid) +
          "</b>. You can close this page and rejoin your usual Wi-Fi.</p></body></html>";
  server.send(200, "text/html", page);
  saved = true;
  LOG_INF(TAG, "network saved");
}

}  // namespace

int count() {
  Entry e[cfg::kMaxNetworks];
  return load(e);
}

bool get(int i, char* ssid, size_t ssidLen, char* password, size_t pwLen) {
  Entry e[cfg::kMaxNetworks];
  const int n = load(e);
  if (i < 0 || i >= n) return false;
  snprintf(ssid, ssidLen, "%s", e[i].ssid);
  snprintf(password, pwLen, "%s", e[i].pw);
  return true;
}

void add(const char* ssid, const char* password) {
  Entry old[cfg::kMaxNetworks];
  const int n = load(old);
  Entry next[cfg::kMaxNetworks];
  int m = 0;
  snprintf(next[m].ssid, sizeof(next[m].ssid), "%s", ssid);
  snprintf(next[m].pw, sizeof(next[m].pw), "%s", password);
  m++;
  for (int i = 0; i < n && m < cfg::kMaxNetworks; i++) {
    if (strcmp(old[i].ssid, ssid) == 0) continue;
    next[m++] = old[i];
  }
  store(next, m);
}

bool setupBegin() {
  saved = false;
  // Scan first (station mode), then switch to the hotspot.
  scanOptions = "";
  WiFi.mode(WIFI_STA);
  int found = WiFi.scanNetworks();
  if (found <= 0) found = WiFi.scanNetworks(false, false, false, 500);  // a 2nd, slower scan finds more
  // strongest first, each name once
  int order[40];
  int n = 0;
  for (int i = 0; i < found && n < 40; i++) {
    if (!WiFi.SSID(i).length()) continue;
    bool dup = false;
    for (int j = 0; j < n; j++) if (WiFi.SSID(order[j]) == WiFi.SSID(i)) { dup = true; break; }
    if (!dup) order[n++] = i;
  }
  for (int a = 0; a < n; a++)
    for (int b = a + 1; b < n; b++)
      if (WiFi.RSSI(order[b]) > WiFi.RSSI(order[a])) { const int t = order[a]; order[a] = order[b]; order[b] = t; }
  for (int k = 0; k < n && k < 20; k++) {
    const int i = order[k];
    const int rssi = WiFi.RSSI(i);
    const char* bars = rssi > -60 ? "strong" : rssi > -72 ? "good" : "weak";
    scanOptions += "<option value=\"" + htmlEscape(WiFi.SSID(i)) + "\">" + htmlEscape(WiFi.SSID(i)) + " (" + bars +
                   (WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? ", open" : "") + ")</option>";
  }
  LOG_INF(TAG, "scan: %d networks listed", n);
  WiFi.scanDelete();
  snprintf(apPass, sizeof(apPass), "%08lu", static_cast<unsigned long>(esp_random() % 100000000UL));
  pageHits = 0;
  if (!board::wifi::startAp(board::wifi::deviceName(), apPass)) return false;
  dns.start(53, "*", WiFi.softAPIP());
  server.on("/", HTTP_GET, handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  // Captive portal: every other URL (the phone's "is there internet?" check,
  // e.g. /generate_204 or /hotspot-detect.html) gets a redirect to the form.
  // That redirect is what makes phones pop the setup page open.
  server.onNotFound([]() {
    pageHits++;
    server.sendHeader("Location", "http://" + WiFi.softAPIP().toString() + "/", true);
    server.send(302, "text/plain", "");
  });
  server.begin();
  LOG_INF(TAG, "setup page on %s", WiFi.softAPIP().toString().c_str());
  return true;
}

void setupLoop() {
  dns.processNextRequest();
  server.handleClient();
}

bool setupSaved() { return saved; }

void setupEnd() {
  server.stop();
  dns.stop();
  board::wifi::shutdown();
}

const char* setupName() { return board::wifi::deviceName(); }
const char* setupPassword() { return apPass; }
int setupStations() { return WiFi.softAPgetStationNum(); }
uint32_t setupHits() { return pageHits; }

}  // namespace networks