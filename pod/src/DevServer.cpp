#include "DevServer.h"

#ifdef POD_DEV

#include <Logging.h>
#include <WebServer.h>
#include <WiFi.h>

#include <algorithm>
#include <cstring>

#include "Ui.h"
#include "Voice.h"

namespace dev {

namespace {

constexpr const char* TAG = "DEV";
WebServer* server = nullptr;
bool started = false;
Command* pending = nullptr;
const char* state = "{}";
uint8_t* rawBuf = nullptr;
size_t rawCap = 0, rawBytes = 0;

void putLE(uint8_t* p, uint32_t v, int n) {
  for (int i = 0; i < n; i++) p[i] = static_cast<uint8_t>(v >> (8 * i));
}

void screen() {
  M5Canvas& c = ui::canvas();
  const int w = c.width(), h = c.height();
  const int row = (w * 3 + 3) & ~3;
  const uint32_t size = 54 + static_cast<uint32_t>(row) * h;
  uint8_t hdr[54] = {'B', 'M'};
  putLE(hdr + 2, size, 4);
  putLE(hdr + 10, 54, 4);
  putLE(hdr + 14, 40, 4);
  putLE(hdr + 18, w, 4);
  putLE(hdr + 22, h, 4);
  putLE(hdr + 26, 1, 2);
  putLE(hdr + 28, 24, 2);
  putLE(hdr + 34, static_cast<uint32_t>(row) * h, 4);
  WiFiClient cl = server->client();
  server->setContentLength(size);
  server->send(200, "image/bmp", "");
  cl.write(hdr, sizeof(hdr));
  uint8_t* line = static_cast<uint8_t*>(malloc(row));
  // bottom-up rows, BGR
  for (int y = h - 1; y >= 0; y--) {
    memset(line, 0, row);
    for (int x = 0; x < w; x++) {
      const auto p = c.readPixelRGB(x, y);
      line[x * 3] = p.b;
      line[x * 3 + 1] = p.g;
      line[x * 3 + 2] = p.r;
    }
    cl.write(line, row);
  }
  free(line);
}

void key() {
  const String k = server->arg("k");
  board::Input& in = pending->in;
  in.x = server->hasArg("x") ? server->arg("x").toInt() : 233;
  in.y = server->hasArg("y") ? server->arg("y").toInt() : 233;
  if (k == "green") in.green = true;
  else if (k == "blue") in.blue = true;
  else if (k == "red") in.red = true;
  else if (k == "tap") in.tap = true;
  else if (k == "hold") in.hold = true;
  else if (k == "up") in.swipeUp = true;
  else if (k == "down") {  // from the top edge unless y= is given
    in.swipeDown = true;
    in.startY = server->hasArg("y") ? in.y : 10;
  }
  else if (k == "left") in.swipeLeft = true;
  else if (k == "right") in.swipeRight = true;
  else {
    server->send(400, "text/plain", "unknown key");
    return;
  }
  server->send(200, "text/plain", "ok");
}

}  // namespace

void begin() {}

void loop(Command& cmd, const char* stateJson) {
  if (!WiFi.isConnected()) return;
  if (!started) {
    server = new WebServer(80);
    server->on("/screen.bmp", screen);
    server->on("/key", key);
    server->on("/ask", [] {
      snprintf(pending->ask, sizeof(pending->ask), "%s", server->arg("text").c_str());
      server->send(200, "text/plain", "ok");
    });
    server->on("/say", [] {
      snprintf(pending->say, sizeof(pending->say), "%s", server->arg("text").c_str());
      server->send(200, "text/plain", "ok");
    });
    // /voice?speed=72&pitch=64&throat=128&mouth=128&gain=200&rate=22050
    // (any subset; the rest stay). Applies to the next /say or answer.
    server->on("/voice", [] {
      voice::Style s = voice::style();
      if (server->hasArg("speed")) s.speed = static_cast<uint8_t>(server->arg("speed").toInt());
      if (server->hasArg("pitch")) s.pitch = static_cast<uint8_t>(server->arg("pitch").toInt());
      if (server->hasArg("throat")) s.throat = static_cast<uint8_t>(server->arg("throat").toInt());
      if (server->hasArg("mouth")) s.mouth = static_cast<uint8_t>(server->arg("mouth").toInt());
      if (server->hasArg("gain")) s.gain = server->arg("gain").toInt();
      if (server->hasArg("rate")) s.rate = server->arg("rate").toInt();
      if (server->hasArg("wpm")) s.wpm = server->arg("wpm").toInt();
      if (server->hasArg("epitch")) s.epitch = server->arg("epitch").toInt();
      if (server->hasArg("drive")) s.drive = server->arg("drive").toFloat();
      if (server->hasArg("sam")) s.esam = server->arg("sam") == "1";
      voice::setStyle(s);
      const voice::Style& c = voice::style();
      char b[200];
      snprintf(b, sizeof(b),
               "{\"speed\":%u,\"pitch\":%u,\"throat\":%u,\"mouth\":%u,\"gain\":%d,\"rate\":%d,"
               "\"wpm\":%d,\"epitch\":%d,\"drive\":%.2f,\"sam\":%d}",
               c.speed, c.pitch, c.throat, c.mouth, c.gain, c.rate, c.wpm, c.epitch, c.drive, c.esam ? 1 : 0);
      server->send(200, "application/json", b);
    });
    // curl -F "f=@speech.raw" "http://pod/play?rate=22050"
    server->on(
        "/play", HTTP_POST,
        [] {
          pending->play = voice::rawEnd(static_cast<int>(rawBytes / 2));
          char b[64];
          snprintf(b, sizeof(b), "{\"samples\":%u,\"ok\":%s}", static_cast<unsigned>(rawBytes / 2),
                   pending->play ? "true" : "false");
          server->send(200, "application/json", b);
        },
        [] {
          HTTPUpload& u = server->upload();
          if (u.status == UPLOAD_FILE_START) {
            int cap = 0;
            const int r = server->hasArg("rate") ? server->arg("rate").toInt() : 22050;
            rawBuf = reinterpret_cast<uint8_t*>(voice::rawBegin(r, cap));
            rawCap = rawBuf ? static_cast<size_t>(cap) * 2 : 0;
            rawBytes = 0;
          } else if (u.status == UPLOAD_FILE_WRITE && rawBuf) {
            const size_t n = std::min(u.currentSize, rawCap - rawBytes);
            memcpy(rawBuf + rawBytes, u.buf, n);
            rawBytes += n;
          }
        });
    server->on("/rec", [] {
      pending->recMs = static_cast<uint32_t>(server->arg("ms").toInt());
      server->send(200, "text/plain", "ok");
    });
    server->on("/mood", [] {
      snprintf(pending->mood, sizeof(pending->mood), "%s", server->hasArg("m") ? server->arg("m").c_str() : "idle");
      pending->moodHome = server->arg("s") == "home";
      server->send(200, "text/plain", "ok");
    });
    server->on("/preview", [] {
      snprintf(pending->preview, sizeof(pending->preview), "%s", server->hasArg("s") ? server->arg("s").c_str() : "list");
      server->send(200, "text/plain", "ok");
    });
    server->on("/wx", [] {
      snprintf(pending->wx, sizeof(pending->wx), "%s", server->hasArg("k") ? server->arg("k").c_str() : "clear");
      pending->wxDay = server->hasArg("d") ? server->arg("d").toInt() : 1;
      server->send(200, "text/plain", "ok");
    });
    server->on("/band", [] {
      pending->band = server->hasArg("i") ? server->arg("i").toInt() : 3;
      pending->bandScore = server->hasArg("s") ? server->arg("s").toInt() : 50;
      server->send(200, "text/plain", "ok");
    });
    server->on("/state", [] { server->send(200, "application/json", state); });
    server->begin();
    started = true;
    LOG_INF(TAG, "dev server at http://%s/", WiFi.localIP().toString().c_str());
  }
  pending = &cmd;
  state = stateJson;
  server->handleClient();
}

}  // namespace dev

#else

namespace dev {
void begin() {}
void loop(Command&, const char*) {}
}  // namespace dev

#endif