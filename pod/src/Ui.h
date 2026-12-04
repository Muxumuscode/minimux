#pragma once

#include <M5Unified.h>

#include <cstdint>

#include "Data.h"
#include "Net.h"

// Screens on the 466x466 round AMOLED. Each frame is drawn into one PSRAM
// canvas and pushed at once (no flicker). Smooth fonts (Fonts.h) and
// anti-aliased shapes with transparency (Fx.h); true black everywhere the
// screen shows nothing, so the AMOLED pixels there stay off.
namespace ui {

void setNotificationCount(int count);

// Home (Phase 8) is the three-slice dashboard; swiping goes round all four.
enum class Screen : uint8_t { Home, Risk, Solar, Robot, Count };
bool notificationBadgeHit(Screen screen, int x, int y);

struct Status {
  bool fetching = false;       // a fetch is running now
  bool lastFetchOk = false;    // the most recent fetch succeeded
  const char* lastError = "";  // why the most recent fetch failed ("" = no error)
  bool noNetworks = false;     // nothing saved yet
  int battery = -1;            // %
  bool usb = false;
  bool online = false;         // radio connected right now
  int64_t now = 0;             // epoch s (0 = clock unknown)
  bool bandChanged = false;    // show the "new band" banner
  int homePressed = -1;        // Home slice under the finger (0 risk, 1 solar, 2 robot)
  uint8_t link = 0;            // what carries requests now: 0 nothing, 1 phone, 2 Wi-Fi (Phase 7b)
  uint8_t via = 0;             // what carried the last good update (same codes)
  const char* toast = "";      // a short banner at the top ("Phone connected"), "" = none
};

// What the robot (assistant) screen shows.
enum class RobotMode : uint8_t { Idle, Listening, Thinking, Speaking, Answer, Error };
struct RobotView {
  RobotMode mode = RobotMode::Idle;
  uint32_t since = 0;      // millis() when this mode began
  float mic = 0;           // live microphone level 0..1 (Listening)
  float voice = 0;         // speech loudness 0..1 (Speaking)
  float recordS = 0;       // seconds recorded so far (Listening)
  const char* heard = "";  // what the assistant understood
  const char* reply = "";  // the answer (or the error, in Error)
  bool spanish = false;    // the answer is Spanish (shown, not spoken)
};

void begin();
// Which screens exist (Settings.h): Home and Robot always; Risk and Solar only
// with a dashboard feed and their page switched on.
bool pageOn(Screen s);
M5Canvas& canvas();  // the frame buffer (the dev screenshot server reads it)
// Last frame: total, background copy and display push, in microseconds.
void timings(uint32_t& frameUs, uint32_t& copyUs, uint32_t& pushUs);
uint32_t backgroundUs();  // the last static background render (dev)

// Restart a screen's intro animation (call when switching to it).
void enter(Screen s);
// A new snapshot arrived: the gauges glide to the new values.
void dataArrived(const Snapshot& before, const Snapshot& after);

// The Home slice at a point: 0 risk, 1 solar, 2 robot, -1 the middle.
int homeHit(int x, int y);

// Draw one frame of a dashboard screen and push it to the display.
void frame(Screen s, const Snapshot& snap, const Status& st, const RobotView& rv);

void drawSetup(const char* hotspotName, const char* password, int stations, uint32_t hits);
// Menu (swipe up): "Play Trivia" and "Wi-Fi setup". `pressed` lights up the
// item under the finger.
enum class MenuItem : uint8_t { None, PlayTrivia, Spending, Settings, Notifications };
void drawMenu(bool dualBoot, MenuItem pressed, int notificationCount);
MenuItem menuHit(int x, int y);
void drawSettings(const char* heading, const char* const* labels, const char* const* values, int count, int pressed);
int settingsHit(int x, int y, int count);
enum class InboxItem : uint8_t { None, Previous, Next, Clear };
void drawNotifications(const DashboardAlert* alert, int index, int count, InboxItem pressed);
InboxItem inboxHit(int x, int y, int index, int count);
void drawInboxList(const DashboardAlert* const* alerts, int first, int total, int pressed);
int inboxListHit(int x, int y, int first, int total);
void drawIncomingAlert(const DashboardAlert& alert, int additional, uint32_t elapsedMs);
const char* alertType(const DashboardAlert& alert);

// Quick menu (swipe down from the top edge): settings and a status row.
constexpr int kVolumeSteps = 5;
constexpr int kBrightSteps = 3;
struct QuickView {
  int volume = 0;           // 0..kVolumeSteps
  int bright = 1;           // 0..kBrightSteps-1
  bool vibration = true;
  bool voice = true;        // the robot speaks its answers
  int battery = -1;         // %
  bool usb = false;
  int64_t updatedAgoS = -1; // since the last good dashboard update (-1 = none yet)
  float todayUsd = -1;      // robot spending today (-1 = unknown)
  uint8_t link = 0;         // 0 offline, 1 phone, 2 Wi-Fi (Phase 7b)
  int phoneBattery = -1;    // the phone's %, with link = 1
  int route = 0;            // 0 both, 1 phone only, 2 Wi-Fi only
  const char* routeFlash = "";  // just switched: the new mode's name, "" = none
};
enum class QuickItem : uint8_t { None, VolumeDown, VolumeUp, Bright0, Bright1, Bright2, Vibration, Voice, Route };
// slide 0..1: the panel slides down from the top as it opens.
void drawQuick(const QuickView& v, QuickItem pressed, float slide);
QuickItem quickHit(int x, int y);
void drawMessage(const char* title, const char* line1, const char* line2 = nullptr);
// Phase 2b: a due reminder (text from the to-do), animated for 2 s after sinceMs.
void drawReminder(const char* text, uint32_t sinceMs);

// Connections (Phase 7b): the phone and Wi-Fi status, the mode, pairing and
// forgetting the phone.
struct ConnView {
  int route = 0;              // 0 both, 1 phone only, 2 Wi-Fi only
  bool paired = false;        // a phone is paired with the pod
  bool connected = false;     // ... and connected now
  bool secure = false;        // ... and encrypted (paired link up)
  bool phoneOnline = false;   // the phone has internet
  int phoneBattery = -1;
  const char* wifiName = "";  // the Wi-Fi network in use, "" = none
  int wifiSaved = 0;          // networks saved on the pod
  uint32_t pairLeftS = 0;     // the pairing window, seconds left (0 = closed)
  bool forgetArmed = false;   // "tap again to forget"
};
enum class ConnItem : uint8_t { None, RoutePhone, RouteBoth, RouteWifi, Pair, Forget };
void drawConnections(const ConnView& v, ConnItem pressed);
ConnItem connHit(int x, int y);

// Wi-Fi on the pod (Phase 5). The list: networks, then actions; 4 rows show
// at a time from `first`. bars 0..4 for a network, -1 for an action row.
struct WifiRow {
  const char* name;
  int bars;
  bool lock;
};
constexpr int kWifiRowsVisible = 4;
void drawWifiList(const WifiRow* rows, int n, int first, int pressed, const char* status);
int wifiListHit(int x, int y, int first, int n);  // row index, or -1

// The ring keyboard: keys on a ring at the screen edge, the password in the
// middle. A key code is the character itself (32..126) or one of these.
enum class KbPage : uint8_t { Lower, Upper, Digits, Symbols };
constexpr int kKeyNone = 0, kKeyShift = 1, kKeyDigits = 2, kKeyLetters = 3, kKeySymbols = 4, kKeyCenter = 5;
void drawKeyboard(const char* ssid, const char* password, bool show, KbPage page, int pressedKey);
int keyboardHit(int x, int y, KbPage page);

// Detail pages (Phase 8): tap a full-screen app. `s` is Risk, Solar or Robot.
struct RobotInfo {
  const char* heard = "";   // the last question
  const char* reply = "";   // the whole last answer
  const char* model = "";   // who answered ("... +web" = searched)
  float cost = -1;          // USD for that answer (-1 = none yet)
  float todayUsd = -1;      // robot spending today
  int asksToday = -1;
};
void drawDetail(Screen s, const Snapshot& snap, const Status& st, const RobotInfo& ri, uint32_t sinceMs);

// Spending page (Phase 3): today, this week, month, year and all time, as of
// the last answer (agoS seconds ago; -1 = unknown).
void drawSpending(const net::Totals& t, int64_t agoS);

}  // namespace ui