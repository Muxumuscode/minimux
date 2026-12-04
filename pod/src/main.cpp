// MiniMux — the TriviaPOD as a pocket risk + solar gauge with a
// little robot assistant. Plan and decisions: the design notes
// (repo root).
//
// Controls:
//   green button / swipe left   next screen (Risk -> Solar -> Robot)
//   blue button / swipe right   previous screen
//   swipe up / hold the screen  menu: Play Trivia (dual boot), Wi-Fi setup
//                               (on the Robot screen, hold = talk instead)
//   Robot: hold the screen, ask, let go. It answers on screen and, in English,
//          out loud with a retro robot voice.
//   any touch or button         wakes the screen
//   red button                  screen off / on
//   red button twice            power off: the M5PM1 does it itself (factory rule, kept on so it
//                               also works in the TriviaPOD game); on USB only the screen turns off
// It buzzes when the risk score moves into a new band.

#include <BoardSupport.h>
#include <Logging.h>
#include <M5Unified.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_sleep.h>
#include <esp_system.h>

#include <algorithm>
#include <cstring>
#include <ctime>

#include "BootSwitch.h"
#include "Config.h"
#include "Data.h"
#include "DevServer.h"
#include "Net.h"
#include "Networks.h"
#include "NotificationInbox.h"
#include "Ui.h"
#include "Link.h"
#include "Robot.h"
#include "Voice.h"

// The smooth fonts draw each glyph from a stack buffer (the score digits are
// ~16 KB each): give the loop task room.
SET_LOOP_TASK_STACK_SIZE(48 * 1024);

// Black box for debugging without a serial console: survives resets (not a
// power cut); read it with esptool read-mem at the address `nm` gives for gDiag.
//   [0] magic 0x44494147  [1] boots  [2] last reset reason  [3] stage  [4] loops  [5] last net state
RTC_NOINIT_ATTR uint32_t gDiag[6];
void diag(int i, uint32_t v) { gDiag[i] = v; }

namespace {

constexpr const char* TAG = "MAIN";
#ifdef POD_DEV
constexpr bool kDev = true;
#else
constexpr bool kDev = false;
#endif

enum class Mode : uint8_t { Dashboard, Menu, Setup, Quick, Spending, WifiPick, Detail, Connections, Reminder,
                            Notifications, NotificationDetail, Settings, IncomingAlert };
enum class NetJob : uint8_t { None, Fetch, Ask };

Mode mode = Mode::Dashboard;
ui::Screen screen = ui::Screen::Home;
uint32_t detailSince = 0;  // when a detail page opened (long answers scroll from there)
char lastModel[48] = "";   // the last answer, for the robot detail page
float lastCost = -1;
Snapshot snap;
ui::Status status;
ui::RobotView rv;

NetJob netJob = NetJob::None;
uint32_t nextFetchAt = 0;  // millis() of the next fetch
uint32_t lastFetchStart = 0;  // millis() when the last fetch began
uint32_t lastDraw = 0;
bool dirty = true;
uint32_t bannerUntil = 0;
char lastError[96] = "";
bool dualBoot = false;  // booted through the dual-boot bootloader

// robot
int16_t* rec = nullptr;  // recording, PSRAM
std::atomic<size_t> recLen{0};  // the network task reads it during a live question
bool liveAsk = false;           // this recording is going to the phone as it is made
const size_t recMax = cfg::kMaxRecordMs * board::kVoiceRate / 1000;
bool recording = false;
uint32_t pressStart = 0;
bool swallowRelease = false;  // the release after talking is not a swipe
bool askQueued = false;
char askTyped[256] = "";
char reply[700] = "";
char heard[200] = "";
float micSmooth = 0;

int loadLastBand() {
  Preferences p;
  if (!p.begin("pmm", true, "pmm_nvs")) return -1;
  const int b = p.getInt("band", -1);
  p.end();
  return b;
}

void saveLastBand(int b) {
  Preferences p;
  if (!p.begin("pmm", false, "pmm_nvs")) return;
  p.putInt("band", b);
  p.end();
}

// Volume: a step 0..ui::kVolumeSteps, saved in the pod's memory. 0 = sound
// off (the robot still shows its answers).
constexpr uint8_t kVolumeLevels[ui::kVolumeSteps + 1] = {0, 40, 80, 130, 190, 255};
constexpr int kVolumeDefault = 4;
int volumeStep = kVolumeDefault;

void applyVolume() { board::setVolume(kVolumeLevels[volumeStep]); }

void loadVolume() {
  Preferences p;
  if (p.begin("pmm", true, "pmm_nvs")) {
    volumeStep = p.getInt("vol", kVolumeDefault);
    p.end();
  }
  volumeStep = std::max(0, std::min(ui::kVolumeSteps, volumeStep));
  applyVolume();
}

void changeVolume(int delta) {
  const int next = std::max(0, std::min(ui::kVolumeSteps, volumeStep + delta));
  if (next == volumeStep) {
    board::vibrate(40);  // already at the end
    return;
  }
  volumeStep = next;
  applyVolume();
  Preferences p;
  if (p.begin("pmm", false, "pmm_nvs")) {
    p.putInt("vol", volumeStep);
    p.end();
  }
  board::beep(880, 70);  // a sample of the new loudness
}

ui::MenuItem menuPressed = ui::MenuItem::None;  // lit while the finger is on it

// Quick menu settings (Phase 2), saved in "pmm": bri (0..2), vib, voc.
constexpr uint8_t kBrightLevels[ui::kBrightSteps] = {50, 140, 255};
constexpr int kBrightDefault = 1;
int brightStep = kBrightDefault;
bool vibrationOn = true;
bool voiceOn = true;  // the robot speaks its answers (off = shown only)
ui::QuickItem quickPressed = ui::QuickItem::None;
uint32_t quickOpenedAt = 0;
// A swipe down that starts this close to the top edge opens the quick menu.
constexpr int kTopZone = 120;  // was 80: hard to hit with a real finger
// Holding green this long starts talking; a shorter press changes screen.
constexpr uint32_t kGreenHoldMs = 350;
constexpr uint32_t kSlideMs = 220;

void saveSetting(const char* key, int v) {
  Preferences p;
  if (p.begin("pmm", false, "pmm_nvs")) {
    p.putInt(key, v);
    p.end();
  }
}

// Phase 7b: how the pod reaches the internet ("cmode": 0 both, 1 phone only,
// 2 Wi-Fi only), and the short banner at the top ("Phone connected").
int routeMode = 0;
char toastText[32] = "";
uint32_t toastUntil = 0;
char routeFlash[24] = "";
uint32_t routeFlashUntil = 0;
ui::ConnItem connPressed = ui::ConnItem::None;
uint32_t forgetArmedAt = 0;

void showToast(const char* t, uint32_t ms = 2500) {
  snprintf(toastText, sizeof(toastText), "%s", t);
  toastUntil = millis() + ms;
  dirty = true;
}

// Phase 2b: the reminder card (from the phone, or picked up over Wi-Fi).
int remId = 0;
char remText[124] = "";
uint32_t remSince = 0;

void closeOverlay();

void openReminder(int id, const char* text) {
  remId = id;
  snprintf(remText, sizeof(remText), "%s", text);
  remSince = millis();
  mode = Mode::Reminder;
  board::wake();
  board::vibrate(220, 140, 3);
  LOG_INF(TAG, "reminder %d: %s", id, text);
  dirty = true;
}

// Takes a waiting reminder when the pod can show it (not in Wi-Fi setup,
// not while recording or pairing); a reminder the phone closed goes away.
void updateReminders(bool recordingNow) {
  const int off = phone::takeReminderOff();
  if (off) net::dropReminder(off);
  if (off && mode == Mode::Reminder && off == remId) closeOverlay();
  if (mode == Mode::Reminder || mode == Mode::IncomingAlert || mode == Mode::Setup || mode == Mode::WifiPick ||
      recordingNow || phone::pairingCode()) return;
  int id = 0;
  char t[124];
  if (phone::takeReminder(&id, t, sizeof(t)) || net::takeReminder(&id, t, sizeof(t))) openReminder(id, t);
}

const char* routeName(int r) { return r == 1 ? "Phone only" : r == 2 ? "Wi-Fi only" : "Phone + Wi-Fi"; }

void applyRoute(int r, bool save) {
  routeMode = std::max(0, std::min(2, r));
  const net::Route nr = routeMode == 1 ? net::Route::PhoneOnly : routeMode == 2 ? net::Route::WifiOnly : net::Route::Both;
  net::setRoute(nr);
  phone::setEnabled(nr != net::Route::WifiOnly);
  if (save) saveSetting("cmode", routeMode);
  LOG_INF(TAG, "connection mode: %s", net::routeKey(nr));
  dirty = true;
}

// Deep sleep delay in minutes of screen off on battery (0 = never), picked in the menu. Saved as "dsl".
constexpr int kSleepChoices[] = {10, 30, 60, 120, 0};
constexpr int kSleepChoiceN = sizeof(kSleepChoices) / sizeof(kSleepChoices[0]);
int deepSleepMin = static_cast<int>(cfg::kDeepSleepAfterMs / 60000UL);
enum class AlertAudio : uint8_t { Silent, Chime, Voice };
AlertAudio alertAudio = AlertAudio::Chime;
bool alertQuietHours = false;
enum class SettingsPage : uint8_t { Root, Alerts, Display, Connections, Sound };
SettingsPage settingsPage = SettingsPage::Root;
int settingsPressed = -1;

bool validSleepChoice(int m) {
  for (int i = 0; i < kSleepChoiceN; i++) if (kSleepChoices[i] == m) return true;
  return false;
}

void saveDeepSleep() {
  Preferences p;
  if (p.begin("pmm", false, "pmm_nvs")) {
    p.putInt("dsl", deepSleepMin);
    p.end();
  }
}

// The menu button's second line.
const char* deepSleepText() {
  static char t[48];
  if (deepSleepMin == 0) snprintf(t, sizeof(t), "never (only the link rests)");
  else if (deepSleepMin < 60) snprintf(t, sizeof(t), "after %d min with the screen off", deepSleepMin);
  else if (deepSleepMin == 60) snprintf(t, sizeof(t), "after 1 hour with the screen off");
  else snprintf(t, sizeof(t), "after %d hours with the screen off", deepSleepMin / 60);
  return t;
}

void loadSettings() {
  Preferences p;
  if (p.begin("pmm", true, "pmm_nvs")) {
    routeMode = p.getInt("cmode", 0);
    deepSleepMin = p.getInt("dsl", deepSleepMin);
    alertAudio = static_cast<AlertAudio>(std::clamp(static_cast<int>(p.getInt("alertaudio", 1)), 0, 2));
    alertQuietHours = p.getInt("alertquiet", 0) != 0;
    if (!validSleepChoice(deepSleepMin)) deepSleepMin = static_cast<int>(cfg::kDeepSleepAfterMs / 60000UL);
    brightStep = p.getInt("bri", kBrightDefault);
    vibrationOn = p.getInt("vib", 1) != 0;
    voiceOn = p.getInt("voc", 1) != 0;
    p.end();
  }
  brightStep = std::max(0, std::min(ui::kBrightSteps - 1, brightStep));
  board::setBrightness(kBrightLevels[brightStep]);
  board::setVibration(vibrationOn);
}

// Robot spending today (local day), from each answer's cost; saved so
// it survives a restart. Phase 3 replaces it with the Worker's totals.
int spendDay = 0;
float spendToday = 0;

int localDay() {
  if (!board::clockValid()) return 0;
  const time_t t = time(nullptr);
  struct tm lt;
  localtime_r(&t, &lt);
  return (lt.tm_year + 1900) * 10000 + (lt.tm_mon + 1) * 100 + lt.tm_mday;
}

void loadSpend() {
  Preferences p;
  if (p.begin("pmm", true, "pmm_nvs")) {
    spendDay = p.getInt("spd", 0);
    spendToday = p.getFloat("spu", 0);
    p.end();
  }
}

float todaySpend() {
  const int d = localDay();
  if (d == 0) return -1;
  return d == spendDay ? spendToday : 0;
}

void addSpend(float usd) {
  const int d = localDay();
  if (d == 0 || usd <= 0) return;
  if (d != spendDay) {
    spendDay = d;
    spendToday = 0;
  }
  spendToday += usd;
  Preferences p;
  if (p.begin("pmm", false, "pmm_nvs")) {
    p.putInt("spd", spendDay);
    p.putFloat("spu", spendToday);
    p.end();
  }
}

uint32_t lastOkMs = 0;  // millis() of the last good dashboard update (0 = none)

// Spending totals from the Worker (Phase 3), saved as "tot" (with the time
// they came, "tota") so they show after a restart.
net::Totals totals;
int64_t totalsAt = 0;  // epoch s (0 = unknown)

void loadTotals() {
  Preferences p;
  if (!p.begin("pmm", true, "pmm_nvs")) return;
  if (p.getBytesLength("tot") == sizeof(totals)) p.getBytes("tot", &totals, sizeof(totals));
  totalsAt = p.getLong64("tota", 0);
  p.end();
}

void setTotals(const net::Totals& t) {
  totals = t;
  totalsAt = board::clockValid() ? static_cast<int64_t>(time(nullptr)) : 0;
  // the quick menu's "robot today" follows the Worker's day total
  const int d = localDay();
  if (d) {
    spendDay = d;
    spendToday = t.day.usd;
  }
  Preferences p;
  if (!p.begin("pmm", false, "pmm_nvs")) return;
  p.putBytes("tot", &totals, sizeof(totals));
  p.putLong64("tota", totalsAt);
  p.putInt("spd", spendDay);
  p.putFloat("spu", spendToday);
  p.end();
}

void closeOverlay() {
  mode = Mode::Dashboard;
  menuPressed = ui::MenuItem::None;
  quickPressed = ui::QuickItem::None;
  ui::enter(screen);
  dirty = true;
}

void setRobot(ui::RobotMode m) {
  rv.mode = m;
  rv.since = millis();
}

NotificationInbox notificationInbox;
int notificationIndex = 0;
int notificationFirst = 0;
int inboxPressed = -1;
Mode notificationReturnMode = Mode::Menu;
ui::InboxItem notificationPressed = ui::InboxItem::None;
String previousAlertIds;
DashboardAlert pendingAlert, incomingAlert;
int pendingAlertCount = 0, incomingAdditional = 0;
uint32_t incomingAt = 0;
bool alertSpeaking = false;
Mode alertReturnMode = Mode::Dashboard;

void openNotifications(Mode returnMode) {
  notificationReturnMode = returnMode;
  mode = Mode::Notifications;
  notificationFirst = 0;
  notificationIndex = 0;
  notificationPressed = ui::InboxItem::None;
  inboxPressed = -1;
  menuPressed = ui::MenuItem::None;
  dirty = true;
}

bool quietForAlerts() {
  if (!alertQuietHours) return false;
  if (!board::clockValid()) return true;
  const time_t now = time(nullptr);
  tm local{};
  localtime_r(&now, &local);
  return local.tm_hour >= 23 || local.tm_hour < 7;
}

void captureDashboardAlerts(const Snapshot& next) {
  if (!board::clockValid() || !next.alertCount) return;
  const auto now = time(nullptr);
  const int countBefore = notificationInbox.count();
  const DashboardAlert* announce = nullptr;
  for (int i = next.alertCount - 1; i >= 0; --i) {
    const auto& event = next.alerts[i];
    if (event.expiresAt <= now || !notificationInbox.add(event, now)) continue;
    LOG_INF(TAG, "notification saved: %s", event.id);
    const String key = String("\n") + event.id + "\n";
    if (previousAlertIds.indexOf(key) >= 0) continue;
    if (!announce || event.urgent || !announce->urgent) announce = &event;
  }
  const int added = notificationInbox.count() - countBefore;
  if (!added) return;
  dirty = true;
  if (mode == Mode::NotificationDetail && countBefore) notificationIndex += added;
  if (mode == Mode::Notifications && inboxPressed >= 0) {
    notificationFirst += added;
    inboxPressed += added;
  }
  if (!announce || quietForAlerts()) return;
  if (!pendingAlertCount || announce->urgent || !pendingAlert.urgent) pendingAlert = *announce;
  pendingAlertCount = std::min(NotificationInbox::kCapacity, pendingAlertCount + added);
}

void showPendingAlert(const board::Input& in) {
  if (!pendingAlertCount) return;
  if (quietForAlerts() || pendingAlert.expiresAt <= time(nullptr)) {
    pendingAlertCount = 0;
    return;
  }
  if (mode == Mode::IncomingAlert || mode == Mode::Setup || mode == Mode::WifiPick || mode == Mode::Reminder ||
      mode == Mode::Detail || mode == Mode::NotificationDetail || board::light() == board::Light::Off ||
      in.any() || in.pressed || in.greenDown ||
      recording || askQueued || phone::pairingCode() || net::state() != net::State::Idle || voice::speaking() ||
      rv.mode == ui::RobotMode::Thinking || rv.mode == ui::RobotMode::Listening || rv.mode == ui::RobotMode::Speaking) return;
  incomingAlert = pendingAlert;
  incomingAdditional = pendingAlertCount - 1;
  pendingAlertCount = 0;
  incomingAt = millis();
  alertReturnMode = mode;
  mode = Mode::IncomingAlert;
  board::wake();
  alertSpeaking = false;
  if (alertAudio != AlertAudio::Silent) {
    if (alertAudio == AlertAudio::Voice && incomingAlert.urgent && volumeStep > 0 &&
        voice::render(ui::alertType(incomingAlert))) {
      voice::play();
      alertSpeaking = true;
    } else {
      board::beep(incomingAlert.urgent ? 740 : 880, 75, 35);
      board::beep(incomingAlert.urgent ? 1100 : 1175, 95);
    }
    if (incomingAlert.urgent) board::vibrate(160, 110, 2);
  }
  LOG_INF(TAG, "incoming alert card: %s", incomingAlert.id);
  dirty = true;
}

void onNewSnapshot(const Snapshot& next) {
  // The paired phone gets this time over HTTPS. A Bluetooth-only pod may never run NTP.
  if (!board::clockValid() && next.sharedAlerts && next.alertServerTime >= 1700000000LL &&
      next.alertServerTime < 4102444800LL) {
    board::setClock(static_cast<time_t>(next.alertServerTime));
  }
  const Snapshot before = snap;
  snap = next;
  captureDashboardAlerts(snap);
  if (!snap.valid) return;
  ui::dataArrived(before, snap);
  // the robot glances at the number that changed (risk left, solar right)
  if (before.valid && before.score != snap.score) robot::glance(-1);
  else if (before.valid && abs(before.solar.w - snap.solar.w) > std::max(200, before.solar.w / 5)) robot::glance(1);
  const int last = loadLastBand();
  if (!snap.sharedAlerts && last >= 0 && last != snap.bandIndex) {
    // The score moved into a new band: buzz, wake, show the risk screen.
    LOG_INF(TAG, "band %d -> %d", last, snap.bandIndex);
    board::vibrate(220, 140, 3);
    board::wake();
    if (mode == Mode::Dashboard && rv.mode == ui::RobotMode::Idle) {
      screen = ui::Screen::Home;
      ui::enter(screen);
      robot::surprise();  // "oh!"
    }
    bannerUntil = millis() + 60UL * 60UL * 1000UL;  // banner for an hour
  }
  if (last != snap.bandIndex) saveLastBand(snap.bandIndex);
}

// ---------------------------------------------------------------- link sleep
//
// Screen off on battery: after kLinkRestAfterMs the Bluetooth link is turned off so the
// chip can sleep (battery: 7 %/h with the link, 2.7 %/h without). It wakes on any touch or
// button, and for the 30-minute refresh (a "check-in": the link comes back, the pod
// waits up to kCheckinMs for the phone, refreshes, and rests again). On USB, nothing rests.
uint32_t screenOffSince = 0;  // millis() when the screen went off (0 = on)
uint32_t checkinUntil = 0;    // the link is awake for a check-in until then (0 = no check-in)

void linkSleep() {
  const uint32_t now = millis();
  const bool off = board::light() == board::Light::Off;
  if (!off || board::onUsb() || mode == Mode::Setup) {
    screenOffSince = 0;
    checkinUntil = 0;
    phone::rest(false);
    return;
  }
  if (!screenOffSince) screenOffSince = now;
  if (checkinUntil) return;  // updateNet owns completion or expiry
  const bool busy = net::state() != net::State::Idle || recording || phone::pairingCode() != 0 ||
                    phone::pairingLeftMs() > 0;
  if (!busy && now - screenOffSince >= cfg::kLinkRestAfterMs) phone::rest(true);
}

// ---------------------------------------------------------------- network

void updateNet() {
  // results
  if (net::state() == net::State::Done) {
    if (netJob == NetJob::Fetch) {
      status.fetching = false;
      status.lastFetchOk = net::fetchOk();
      if (net::fetchOk()) {
        lastError[0] = 0;
        lastOkMs = millis();
        onNewSnapshot(net::snapshot());
      } else {
        snprintf(lastError, sizeof(lastError), "%s", net::error());
      }
      // A failed first fetch right after a start or a deep-sleep wake is usually the phone still
      // reconnecting (measured 2026-12-02: the dashboard came 60 s after the wake, the length of the
      // retry wait). Look again in 4 s during the first two minutes, then the usual minute.
      const bool phoneComing = !net::fetchOk() && millis() < 120000UL && phone::enabled() && phone::bonded() &&
                               net::route() != net::Route::WifiOnly && !phone::ready();
      nextFetchAt = millis() + (net::fetchOk() ? cfg::kPollMs : phoneComing ? 4000UL : cfg::kRetryMs);
    } else if (netJob == NetJob::Ask) {
      const net::AskResult& r = net::ask();
      if (r.totals.valid) setTotals(r.totals);
      else if (r.ok) addSpend(r.cost);  // an old Worker: count it here
      snprintf(lastModel, sizeof(lastModel), "%s", r.model);
      lastCost = r.ok ? r.cost : -1;
      snprintf(heard, sizeof(heard), "%s", r.heard);
      rv.heard = heard;
      if (r.ok) {
        snprintf(reply, sizeof(reply), "%s", r.reply);
        rv.spanish = strcmp(r.lang, "es") == 0;
        LOG_INF(TAG, "answer (%s, %s, $%.5f): %s", r.lang, r.model, r.cost, r.reply);
        if (r.spoken && volumeStep > 0 && voiceOn) {
          voice::play();
          setRobot(ui::RobotMode::Speaking);
        } else {
          setRobot(ui::RobotMode::Answer);
        }
      } else {
        const char* e = net::error();
        if (strstr(e, "token") || strstr(e, "401")) snprintf(reply, sizeof(reply), "My brain is not set up yet. The device token is missing.");
        else snprintf(reply, sizeof(reply), "%s", e[0] ? e : "Something went wrong.");
        rv.spanish = false;
        setRobot(ui::RobotMode::Error);
      }
      rv.reply = reply;
      board::wake();
    }
    netJob = NetJob::None;
    net::clear();
    dirty = true;
  }

  if (net::state() != net::State::Idle || mode == Mode::Setup || mode == Mode::WifiPick || phone::pairingCode()) return;
  const bool screenOff = board::light() == board::Light::Off;
  if (screenOff && mode != Mode::Dashboard) return;

  // a question waits (typed in dev, or recorded while a fetch ran)
  if (askQueued) {
    if (mode == Mode::Dashboard &&
        net::startAsk(askTyped[0] ? nullptr : rec, askTyped[0] ? size_t{0} : recLen.load(), askTyped[0] ? askTyped : nullptr)) {
      netJob = NetJob::Ask;
      askQueued = false;
    }
    return;
  }
  // the dashboard, every 5 minutes (not while the robot is busy)
  const bool robotBusy = recording || voice::speaking() || rv.mode == ui::RobotMode::Thinking;
  // screen off: every 30 minutes only (it refreshes at once on waking: overdue)
  const bool offHold = screenOff && lastFetchStart &&
                       millis() - lastFetchStart < cfg::kOffPollMs;
  // Without a dashboard feed, check private alerts during awake refreshes.
  if (!robotBusy && !offHold && (!screenOff || cfg::kHasFeed) &&
      static_cast<int32_t>(millis() - nextFetchAt) >= 0) {
    // link sleep: a refresh with the screen off on battery goes through the phone, so wake the
    // link and wait for it (up to kCheckinMs); with no phone, skip this refresh (no Wi-Fi in a pocket)
    if (board::light() == board::Light::Off && !board::onUsb() && phone::enabled() && phone::bonded() &&
        net::route() != net::Route::WifiOnly && !phone::ready()) {
      if (!checkinUntil) {
        phone::rest(false);
        checkinUntil = (millis() + cfg::kCheckinMs) | 1;
        return;
      }
      if (static_cast<int32_t>(checkinUntil - millis()) > 0) return;  // waiting for the phone
      checkinUntil = 0;
      lastFetchStart = millis();
      nextFetchAt = millis() + cfg::kOffPollMs;  // the phone is not here: skip this one
      return;
    }
    checkinUntil = 0;  // the phone is ready, or this refresh uses Wi-Fi
    lastFetchStart = millis();
    if (!phone::ready() && networks::count() == 0) {
      status.noNetworks = true;
      nextFetchAt = millis() + cfg::kRetryMs;
      return;
    }
    status.noNetworks = false;
    if (net::startFetch()) {
      netJob = NetJob::Fetch;
      status.fetching = true;
      dirty = true;
    }
  }
}

void ask(const char* typed) {
  snprintf(askTyped, sizeof(askTyped), "%s", typed ? typed : "");
  askQueued = true;
  heard[0] = 0;
  rv.heard = heard;
  setRobot(ui::RobotMode::Thinking);
}

// ---------------------------------------------------------------- robot

void startRecording() {
  voice::stop();
  if (!rec || !board::voiceCaptureBegin()) {
    snprintf(reply, sizeof(reply), "My microphone did not start.");
    rv.reply = reply;
    setRobot(ui::RobotMode::Error);
    return;
  }
  board::vibrate(25);
  recording = true;
  recLen = 0;
  micSmooth = 0;
  // through the phone, the recording goes out while he talks (faster answers)
  liveAsk = net::startLiveAsk(rec, &recLen);
  setRobot(ui::RobotMode::Listening);
}

void stopRecording(bool send) {
  board::voiceCaptureEnd();
  recording = false;
  swallowRelease = true;
  if (liveAsk) {
    liveAsk = false;
    const bool go = send && recLen >= static_cast<size_t>(board::kVoiceRate / 2);
    net::finishLiveAsk(go);
    if (go) {
      // most of it is already on the phone: wait for the answer
      board::vibrate(25);
      heard[0] = 0;
      rv.heard = heard;
      netJob = NetJob::Ask;
      setRobot(ui::RobotMode::Thinking);
      return;
    }
  }
  if (!send) {
    setRobot(ui::RobotMode::Idle);
    return;
  }
  if (recLen < board::kVoiceRate / 2) {  // under half a second
    snprintf(reply, sizeof(reply), "Hold the screen while you talk, then let go.");
    rv.reply = reply;
    setRobot(ui::RobotMode::Error);
    return;
  }
  board::vibrate(25);
  ask(nullptr);
}

void updateRobot(bool touchDown) {
  if (recording) {
    int16_t frame[board::kVoiceFrame];
    float peak = 0;
    while (board::voiceRead(frame)) {
      for (int i = 0; i < board::kVoiceFrame; i++) peak = std::max(peak, fabsf(frame[i] / 32768.0f));
      const size_t n = std::min<size_t>(board::kVoiceFrame, recMax - recLen);
      memcpy(rec + recLen, frame, n * sizeof(int16_t));
      recLen += n;
    }
    // a little gain on the display level so normal speech fills the ring
    micSmooth = std::max(peak * 2.2f, micSmooth * 0.86f);
    rv.mic = std::min(1.0f, micSmooth);
    rv.recordS = static_cast<float>(recLen) / board::kVoiceRate;
    if (!touchDown || recLen >= recMax) stopRecording(true);
    return;
  }

  // hold to talk (from idle, an answer, or an error)
  const bool canTalk = rv.mode == ui::RobotMode::Idle || rv.mode == ui::RobotMode::Answer ||
                       rv.mode == ui::RobotMode::Error || rv.mode == ui::RobotMode::Speaking;
  if (touchDown && canTalk) {
    if (!pressStart) pressStart = millis();
    if (millis() - pressStart > cfg::kTalkHoldMs) startRecording();
  } else if (!touchDown) {
    pressStart = 0;
  }

}

// The robot's mood moves on from any screen (the Home slice shows it too):
// speaking ends when the voice does, an answer or error fades back to idle.
void updateMood() {
  if (rv.mode == ui::RobotMode::Speaking) {
    rv.voice = voice::level();
    if (!voice::speaking()) setRobot(ui::RobotMode::Answer);
  }
  if ((rv.mode == ui::RobotMode::Answer || rv.mode == ui::RobotMode::Error) && millis() - rv.since > cfg::kAnswerShowMs)
    setRobot(ui::RobotMode::Idle);
}

// ---------------------------------------------------------------- drawing

void drawWifi();  // Wi-Fi on the pod, below

// pod-dev: frame times over the USB cable every 2 s (smoother screens,
// 2026-11-27): frames drawn (fps = n / 2), average and worst frame, push.
void frameStats() {
  static uint32_t since = 0, n = 0, sum = 0, worst = 0, pushSum = 0;
  uint32_t fUs, cUs, pUs;
  ui::timings(fUs, cUs, pUs);
  n++;
  sum += fUs;
  pushSum += pUs;
  worst = std::max(worst, fUs);
  if (!since) since = millis();
  if (millis() - since >= 2000) {
    LOG_INF(TAG, "frames screen=%d n=%u avg=%uus worst=%uus push=%uus psram=%u", static_cast<int>(screen),
            static_cast<unsigned>(n), static_cast<unsigned>(sum / n), static_cast<unsigned>(worst),
            static_cast<unsigned>(pushSum / n), static_cast<unsigned>(ESP.getFreePsram()));
    LOG_INF(TAG, "  per frame us: glow %u rrect %u disc %u arc %u line %u text %u cres %u vfade %u",
            static_cast<unsigned>(fx::gProf[0] / n), static_cast<unsigned>(fx::gProf[1] / n),
            static_cast<unsigned>(fx::gProf[2] / n), static_cast<unsigned>(fx::gProf[3] / n),
            static_cast<unsigned>(fx::gProf[4] / n), static_cast<unsigned>(fx::gProf[5] / n),
            static_cast<unsigned>(fx::gProf[6] / n), static_cast<unsigned>(fx::gProf[7] / n));
    memset(fx::gProf, 0, sizeof(fx::gProf));
    since = millis();
    n = sum = worst = pushSum = 0;
  }
}

// The battery log (battery sleep, 2026-11-29): every 10 minutes the battery
// %, its voltage, USB or not and the minutes the screen has been on so far,
// 48 hours kept in memory. Typed "b" over the USB cable prints it, so a night
// on battery can be read the next morning.
//
// Deep sleep (2026-12-02): the log lives in RTC memory, which keeps its content through deep sleep
// and through a software restart (not through a power cut: the magic number says so). The minute
// column counts the time asleep too, so a night shows as one stretch.
struct BatEntry {
  uint32_t minute;    // since the first start-up, counting the deep sleep
  uint16_t mv;
  int8_t pct;
  uint8_t usb;
  uint16_t onMin;     // screen-on minutes since the first start-up
  uint16_t restMin;   // minutes the phone link rested (link sleep)
  uint16_t deepMin;   // minutes in deep sleep
};
constexpr int kBatLogN = 288;
constexpr uint32_t kBatMagic = 0x42415431;  // "BAT1"
struct BatState {
  uint32_t magic;
  int count, head;
  uint32_t baseMs;      // time before this boot, in ms (deep sleep included)
  uint32_t screenOnMs, restMs, deepMs;
  uint32_t lastMinute;  // minute of the newest entry
  BatEntry log[kBatLogN];
};
RTC_NOINIT_ATTR BatState bat;
uint32_t batNextMs = 0, screenTickMs = 0;

// Call once in setup(). sleptS: seconds of deep sleep before this boot (0 = none or unknown).
void batteryLogInit(bool wokeDeep, uint32_t sleptS) {
  // after a power cut the RTC memory is garbage; after a restart or a deep sleep it is the old log
  const bool keep = bat.magic == kBatMagic && bat.count >= 0 && bat.count <= kBatLogN && bat.head >= 0 &&
                    bat.head < kBatLogN && esp_reset_reason() != ESP_RST_POWERON;
  if (!keep) {
    memset(&bat, 0, sizeof(bat));
    bat.magic = kBatMagic;
    return;
  }
  bat.baseMs = bat.lastMinute * 60000UL;
  if (wokeDeep) {
    bat.baseMs += sleptS * 1000UL;
    bat.deepMs += sleptS * 1000UL;
  }
  batNextMs = 0;  // a first entry at once: it shows the level after the sleep
}

void batteryLog() {
  const uint32_t now = millis();
  if (screenTickMs && board::light() != board::Light::Off) bat.screenOnMs += now - screenTickMs;
  if (screenTickMs && phone::isResting()) bat.restMs += now - screenTickMs;
  screenTickMs = now;
  if (batNextMs && static_cast<int32_t>(now - batNextMs) < 0) return;
  batNextMs = now + cfg::kBatLogMs;
  BatEntry& e = bat.log[bat.head];
  e.minute = (bat.baseMs + now) / 60000;
  e.mv = static_cast<uint16_t>(std::max(0, board::batteryMv()));
  e.pct = static_cast<int8_t>(board::batteryLevel());
  e.usb = board::onUsb() ? 1 : 0;
  e.onMin = static_cast<uint16_t>(std::min<uint32_t>(bat.screenOnMs / 60000, 65535));
  e.restMin = static_cast<uint16_t>(std::min<uint32_t>(bat.restMs / 60000, 65535));
  e.deepMin = static_cast<uint16_t>(std::min<uint32_t>(bat.deepMs / 60000, 65535));
  bat.lastMinute = e.minute;
  bat.head = (bat.head + 1) % kBatLogN;
  bat.count = std::min(bat.count + 1, kBatLogN);
}

void printBatteryLog() {
  Serial.printf("battery log (%d entries, every 10 min): minute, %%, mV, usb, screen-on minutes, link-rest minutes, deep-sleep minutes\n",
                static_cast<int>(bat.count));
  for (int i = 0; i < bat.count; i++) {
    const BatEntry& e = bat.log[(bat.head - bat.count + i + kBatLogN) % kBatLogN];
    Serial.printf("%lu, %d, %u, %u, %u, %u, %u\n", static_cast<unsigned long>(e.minute), e.pct, e.mv, e.usb, e.onMin,
                  e.restMin, e.deepMin);
  }
}

// Deep sleep: after kDeepSleepAfterMs of screen off on battery with nothing going on (see linkSleep()).
// The serial command "z" asks for it at once, also on USB (to test the wake-up with the cable in).
bool deepSleepRequested = false;
esp_sleep_wakeup_cause_t diagWakeCause = ESP_SLEEP_WAKEUP_UNDEFINED;
bool diagDeepWake = false;
uint32_t diagSleepSeconds = 0;

void enterDeepSleep(const char* why) {
  LOG_INF(TAG, "deep sleep: %s", why);
  batNextMs = 0;  // one more entry now: the level at the start of the sleep
  batteryLog();
  if (recording) stopRecording(false);
  voice::stop();
  phone::rest(true);       // no advertising, the phone is let go
  if (WiFi.getMode() != WIFI_OFF) {  // else the stack logs an error: it was never started
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }
  delay(50);
  if (!board::deepSleep()) {
    // it did not sleep (a button reads down): the screen stays off, try again later
    LOG_WRN(TAG, "deep sleep did not start");
  }
}

void deepSleepCheck() {
  static uint32_t retryAt = 0;
  const uint32_t now = millis();
  if (deepSleepRequested) {
    deepSleepRequested = false;
    enterDeepSleep("serial z");
    retryAt = now + 60UL * 1000UL;
    return;
  }
  if (deepSleepMin == 0 || !screenOffSince) return;  // never, or screen on, USB or setup: linkSleep() zeroes it
  if (now - screenOffSince < static_cast<uint32_t>(deepSleepMin) * 60000UL) return;
  if (retryAt && static_cast<int32_t>(retryAt - now) > 0) return;
  const bool busy = net::state() != net::State::Idle || recording || phone::pairingCode() != 0 ||
                    phone::pairingLeftMs() > 0 || checkinUntil != 0 || mode == Mode::Reminder ||
                    mode == Mode::Setup || board::onUsb() || board::light() != board::Light::Off;
  if (busy) return;
  enterDeepSleep("screen off long enough");
  retryAt = now + 5UL * 60UL * 1000UL;
}

// pod-dev: "s0".."s3" over the USB cable shows that screen (0 home, 1 risk,
// 2 solar, 3 robot) and replays its entry animation, so frame times can be
// measured without touching the pod.
void serialCommands() {
  static char line[16];
  static int len = 0;
  while (Serial.available()) {
    const int c = Serial.read();
    if (c == 10 || c == 13) {  // end of line
      line[len] = 0;
      if (len == 1 && line[0] == 'b') printBatteryLog();
      if (len == 1 && line[0] == 'd') {
        Serial.printf("status: reset=%u wake=%u deep_wake=%u sleep_s=%lu delay_min=%d off_s=%lu "
                      "usb=%u rested=%u checkin=%u net=%u route=%u via=%u alerts=%d private_feed=%u clock=%u inbox=%d\n",
                      static_cast<unsigned>(esp_reset_reason()), static_cast<unsigned>(diagWakeCause),
                      diagDeepWake ? 1U : 0U, static_cast<unsigned long>(diagSleepSeconds), deepSleepMin,
                      static_cast<unsigned long>(screenOffSince ? (millis() - screenOffSince) / 1000 : 0),
                      board::onUsb() ? 1U : 0U, phone::isResting() ? 1U : 0U, checkinUntil ? 1U : 0U,
                      static_cast<unsigned>(net::state()), static_cast<unsigned>(net::route()),
                      static_cast<unsigned>(net::lastVia()), snap.alertCount, snap.sharedAlerts ? 1U : 0U,
                      board::clockValid() ? 1U : 0U, notificationInbox.count());
      }
      if (len == 1 && line[0] == 'r') {
        board::wake();
        nextFetchAt = millis();
      }
      if (len == 1 && line[0] == 'n' && (mode == Mode::Dashboard || mode == Mode::Menu)) {
        board::wake();
        openNotifications(mode);
        Serial.println("notifications list open");
      }
      if (len == 1 && line[0] == 'z') deepSleepRequested = true;
      if (kDev && len == 2 && line[0] == 's' && line[1] >= '0' && line[1] <= '3') {
        board::wake();
        mode = Mode::Dashboard;
        screen = static_cast<ui::Screen>(line[1] - '0');
        ui::enter(screen);
        dirty = true;
        LOG_INF(TAG, "serial: screen %d", static_cast<int>(screen));
      }
      len = 0;
    } else if (len < static_cast<int>(sizeof(line)) - 1) {
      line[len++] = static_cast<char>(c);
    }
  }
}

int settingsRows() {
  switch (settingsPage) {
    case SettingsPage::Root: return 4;
    case SettingsPage::Sound: return 3;
    default: return 2;
  }
}

void drawSettingsPage() {
  switch (settingsPage) {
    case SettingsPage::Root: {
      const char* labels[] = {"Alerts", "Display & power", "Connections", "Sound & haptics"};
      const char* values[] = {"chime, voice, quiet hours", "brightness and deep sleep", "phone and Wi-Fi", "volume, voice, vibration"};
      ui::drawSettings("SETTINGS", labels, values, 4, settingsPressed);
      break;
    }
    case SettingsPage::Alerts: {
      const char* labels[] = {"Alert sound", "Quiet hours"};
      const char* sound = alertAudio == AlertAudio::Silent ? "Silent" : alertAudio == AlertAudio::Chime ? "Chime" : "Voice for urgent alerts";
      const char* values[] = {sound, alertQuietHours ? "11 PM to 7 AM" : "Off"};
      ui::drawSettings("ALERTS", labels, values, 2, settingsPressed);
      break;
    }
    case SettingsPage::Display: {
      const char* labels[] = {"Brightness", "Deep sleep"};
      const char* brightness[] = {"Low", "Medium", "High"};
      const char* values[] = {brightness[brightStep], deepSleepText()};
      ui::drawSettings("DISPLAY & POWER", labels, values, 2, settingsPressed);
      break;
    }
    case SettingsPage::Connections: {
      const char* labels[] = {"Phone & route", "Wi-Fi setup"};
      const char* values[] = {routeName(routeMode), "pick a saved or new network"};
      ui::drawSettings("CONNECTIONS", labels, values, 2, settingsPressed);
      break;
    }
    case SettingsPage::Sound: {
      const char* labels[] = {"Volume", "Assistant voice", "Vibration"};
      char volume[20];
      snprintf(volume, sizeof(volume), "%d of %d", volumeStep, ui::kVolumeSteps);
      const char* values[] = {volumeStep ? volume : "Muted", voiceOn ? "On" : "Off", vibrationOn ? "On" : "Off"};
      ui::drawSettings("SOUND & HAPTICS", labels, values, 3, settingsPressed);
      break;
    }
  }
}

void draw() {
  ui::setNotificationCount(notificationInbox.count());
  status.battery = board::batteryLevel();
  status.usb = board::onUsb();
  status.online = net::online();
  status.now = board::clockValid() ? static_cast<int64_t>(time(nullptr)) : 0;
  status.lastError = lastError;
  status.bandChanged = bannerUntil && static_cast<int32_t>(millis() - bannerUntil) < 0;
  status.link = static_cast<uint8_t>(net::now());
  status.via = static_cast<uint8_t>(net::lastVia());
  status.toast = toastUntil && static_cast<int32_t>(toastUntil - millis()) > 0 ? toastText : "";
  // a phone is pairing: its code comes first, over any screen
  if (const uint32_t code = phone::pairingCode()) {
    char b[32];
    snprintf(b, sizeof(b), "%03lu %03lu", static_cast<unsigned long>(code / 1000),
             static_cast<unsigned long>(code % 1000));
    ui::drawMessage("Pair your phone", b, "type this code in MiniMux Link");
    lastDraw = millis();
    dirty = false;
    return;
  }
  if (mode == Mode::Setup) {
    ui::drawSetup(networks::setupName(), networks::setupPassword(), networks::setupStations(), networks::setupHits());
  } else if (mode == Mode::Menu) {
    ui::drawMenu(dualBoot, menuPressed, notificationInbox.count());
  } else if (mode == Mode::Settings) {
    drawSettingsPage();
  } else if (mode == Mode::IncomingAlert) {
    ui::drawIncomingAlert(incomingAlert, incomingAdditional, millis() - incomingAt);
  } else if (mode == Mode::Notifications) {
    const DashboardAlert* rows[] = {notificationInbox.at(notificationFirst), notificationInbox.at(notificationFirst + 1),
                                    notificationInbox.at(notificationFirst + 2)};
    ui::drawInboxList(rows, notificationFirst, notificationInbox.count(), inboxPressed);
  } else if (mode == Mode::NotificationDetail) {
    ui::drawNotifications(notificationInbox.at(notificationIndex), notificationIndex,
                          notificationInbox.count(), notificationPressed);
  } else if (mode == Mode::WifiPick) {
    drawWifi();
  } else if (mode == Mode::Connections) {
    ui::ConnView v;
    v.route = routeMode;
    v.paired = phone::bonded();
    v.connected = phone::connected();
    v.secure = phone::secure();
    v.phoneOnline = phone::ready();
    v.phoneBattery = phone::phoneBattery();
    static char ssid[33];
    ssid[0] = 0;
    if (board::wifi::connected()) snprintf(ssid, sizeof(ssid), "%s", WiFi.SSID().c_str());
    v.wifiName = ssid;
    v.wifiSaved = networks::count();
    v.pairLeftS = (phone::pairingLeftMs() + 999) / 1000;
    v.forgetArmed = forgetArmedAt && millis() - forgetArmedAt < 3000;
    ui::drawConnections(v, connPressed);
  } else if (mode == Mode::Reminder) {
    ui::drawReminder(remText, millis() - remSince);
  } else if (mode == Mode::Detail) {
    ui::RobotInfo ri;
    ri.heard = heard;
    ri.reply = reply;
    ri.model = lastModel;
    ri.cost = lastCost;
    ri.todayUsd = todaySpend();
    ui::drawDetail(screen, snap, status, ri, millis() - detailSince);
  } else if (mode == Mode::Spending) {
    const int64_t now = board::clockValid() ? static_cast<int64_t>(time(nullptr)) : 0;
    ui::drawSpending(totals, totalsAt && now ? now - totalsAt : -1);
  } else if (mode == Mode::Quick) {
    ui::QuickView v;
    v.volume = volumeStep;
    v.bright = brightStep;
    v.vibration = vibrationOn;
    v.voice = voiceOn;
    v.battery = status.battery;
    v.usb = status.usb;
    v.updatedAgoS = lastOkMs ? static_cast<int64_t>((millis() - lastOkMs) / 1000) : -1;
    v.todayUsd = todaySpend();
    v.link = status.link;
    v.phoneBattery = phone::phoneBattery();
    v.route = routeMode;
    v.routeFlash = routeFlashUntil && static_cast<int32_t>(routeFlashUntil - millis()) > 0 ? routeFlash : "";
    ui::drawQuick(v, quickPressed, static_cast<float>(millis() - quickOpenedAt) / kSlideMs);
  } else {
    ui::frame(screen, snap, status, rv);
    if (kDev) frameStats();
  }
  lastDraw = millis();
  dirty = false;
}

void enterSetup() {
  // Say something at once: the radio hand-over and the network scan take a
  // few seconds, and a menu that just sits there looks frozen.
  ui::drawMessage("Wi-Fi setup", "Looking for networks...", "a few seconds");
  voice::stop();
  if (recording) stopRecording(false);
  // The setup hotspot needs the radio: the network task lets go of it first.
  if (!net::pauseForSetup(15000)) LOG_WRN(TAG, "network task still busy, starting setup anyway");
  board::wifi::shutdown();
  delay(100);
  mode = Mode::Setup;
  if (!networks::setupBegin()) {
    LOG_ERR(TAG, "setup page failed");
    board::wifi::shutdown();
    net::resume();
    ui::drawMessage("Wi-Fi setup", "Could not start the hotspot.", "Try again in a moment.");
    delay(2500);
    mode = Mode::Dashboard;
    ui::enter(screen);
  }
  menuPressed = ui::MenuItem::None;
  dirty = true;
}

// ---------------------------------------------------------------- Wi-Fi on the pod (Phase 5)

enum class WStep : uint8_t { Scanning, List, Keyboard, Connecting, Result };
WStep wStep = WStep::Scanning;
constexpr int kWifiMax = 16;
board::wifi::Network wNets[kWifiMax];
int wCount = 0, wFirst = 0, wPressedRow = -1, wPressedKey = ui::kKeyNone;
char wSsid[33] = "", wPw[64] = "";
bool wSecured = true, wShow = false, wOk = false;
ui::KbPage wPage = ui::KbPage::Lower;
uint32_t wSince = 0;
bool wPreview = false;  // pod-dev /preview: the screens with sample networks, radio untouched
constexpr uint32_t kScanMs = 15000, kConnectMs = 15000, kResultMs = 1800;
// list rows after the networks
constexpr const char* kRowRescan = "Scan again";
constexpr const char* kRowPhone = "Use my phone instead";

int wRows() { return wCount + 2; }

void wifiScan() {
  if (wPreview) return;
  wStep = WStep::Scanning;
  wSince = millis();
  wCount = 0;
  wFirst = 0;
  if (!board::wifi::startScan()) wStep = WStep::List;
  dirty = true;
}

void enterWifiPick() {
  ui::drawMessage("Wi-Fi", "Looking for networks...", "a few seconds");
  voice::stop();
  if (recording) stopRecording(false);
  // the same radio hand-over as the phone setup
  if (!net::pauseForSetup(15000)) LOG_WRN(TAG, "network task still busy, scanning anyway");
  board::wifi::shutdown();
  delay(100);
  mode = Mode::WifiPick;
  menuPressed = ui::MenuItem::None;
  wifiScan();
}

void leaveWifiPick() {
  if (!wPreview) {
    board::wifi::shutdown();
    net::resume();
  }
  wPreview = false;
  closeOverlay();
  nextFetchAt = millis();  // fetch at once (the new network, if any)
}

void wifiConnect() {
  wStep = WStep::Connecting;
  wSince = millis();
  if (wPreview) {  // no radio in a preview: show the failure screen
    wOk = false;
    wStep = WStep::Result;
    dirty = true;
    return;
  }
  board::wifi::shutdown();
  delay(50);
  if (!board::wifi::startConnect(wSsid, wSecured ? wPw : "")) {
    wOk = false;
    wStep = WStep::Result;
  }
  dirty = true;
}

void drawWifi() {
  char b[64];
  switch (wStep) {
    case WStep::Scanning:
      ui::drawMessage("Wi-Fi", "Looking for networks...", "a few seconds");
      break;
    case WStep::List: {
      ui::WifiRow rows[kWifiMax + 2];
      for (int i = 0; i < wCount; i++) {
        const int r = wNets[i].rssi;
        rows[i] = {wNets[i].ssid, r > -55 ? 4 : r > -65 ? 3 : r > -75 ? 2 : 1, wNets[i].secured};
      }
      rows[wCount] = {kRowRescan, -1, false};
      rows[wCount + 1] = {kRowPhone, -1, false};
      snprintf(b, sizeof(b), wCount ? "%d network%s found" : "no networks found", wCount, wCount == 1 ? "" : "s");
      ui::drawWifiList(rows, wRows(), wFirst, wPressedRow, b);
      break;
    }
    case WStep::Keyboard:
      ui::drawKeyboard(wSsid, wPw, wShow, wPage, wPressedKey);
      break;
    case WStep::Connecting: {
      static const char* dots[] = {"", ".", "..", "..."};
      snprintf(b, sizeof(b), "Connecting%s", dots[(millis() / 400) % 4]);
      ui::drawMessage(wSsid, b, "up to 15 seconds");
      break;
    }
    case WStep::Result:
      if (wOk) ui::drawMessage("Connected", wSsid, "saved on the pod");
      else ui::drawMessage("Could not connect", wSecured ? "Wrong password?" : "The network did not answer.",
                           "tap = try again  ·  blue = list");
      break;
  }
}

void updateWifiPick(const board::Input& in, bool wokeOnly) {
  const bool act = !wokeOnly;
  switch (wStep) {
    case WStep::Scanning: {
      const int n = board::wifi::scanResults(wNets, kWifiMax);
      if (n >= 0 || millis() - wSince > kScanMs) {
        wCount = std::max(0, n);
        // hidden networks cannot be picked from a list
        int k = 0;
        for (int i = 0; i < wCount; i++)
          if (wNets[i].ssid[0]) wNets[k++] = wNets[i];
        wCount = k;
        board::wifi::shutdown();
        wStep = WStep::List;
        dirty = true;
      } else if (millis() - lastDraw > 400) {
        dirty = true;
      }
      if (in.blue) leaveWifiPick();
      break;
    }
    case WStep::List: {
      const int under = in.pressed && act ? ui::wifiListHit(in.px, in.py, wFirst, wRows()) : -1;
      if (under != wPressedRow) {
        wPressedRow = under;
        dirty = true;
      }
      if (in.blue) {
        leaveWifiPick();
      } else if (act && in.swipeUp) {
        wFirst = std::min(wFirst + 2, std::max(0, wRows() - ui::kWifiRowsVisible));
        dirty = true;
      } else if (act && in.swipeDown) {
        if (wFirst == 0) leaveWifiPick();
        else wFirst = std::max(0, wFirst - 2);
        dirty = true;
      } else if (act && in.tap) {
        const int i = ui::wifiListHit(in.x, in.y, wFirst, wRows());
        if (i < 0) break;
        board::vibrate(25);
        wPressedRow = -1;
        if (i == wCount) {
          wifiScan();
        } else if (i == wCount + 1) {
          if (wPreview) break;
          board::wifi::shutdown();
          enterSetup();  // the phone/QR way, unchanged
        } else {
          snprintf(wSsid, sizeof(wSsid), "%s", wNets[i].ssid);
          wSecured = wNets[i].secured;
          wPw[0] = 0;
          wShow = false;
          wPage = ui::KbPage::Lower;
          if (wSecured) {
            wStep = WStep::Keyboard;
            dirty = true;
          } else {
            wifiConnect();  // open network: no password
          }
        }
      }
      break;
    }
    case WStep::Keyboard: {
      const int under = in.pressed && act ? ui::keyboardHit(in.px, in.py, wPage) : ui::kKeyNone;
      if (under != wPressedKey) {
        wPressedKey = under;
        dirty = true;
      }
      const size_t len = strlen(wPw);
      if (in.blue) {
        if (len) wPw[len - 1] = 0;
        else wStep = WStep::List;
        dirty = true;
      } else if (in.green) {
        if (len >= 8) wifiConnect();
        else board::vibrate(40, 60, 2);  // WPA passwords have at least 8 characters
      } else if (act && in.swipeDown) {
        wStep = WStep::List;
        dirty = true;
      } else if (act && in.tap) {
        const int k = ui::keyboardHit(in.x, in.y, wPage);
        board::vibrate(12);
        if (k == ui::kKeyCenter) wShow = !wShow;
        else if (k == ui::kKeyShift) wPage = wPage == ui::KbPage::Upper ? ui::KbPage::Lower : ui::KbPage::Upper;
        else if (k == ui::kKeyDigits) wPage = ui::KbPage::Digits;
        else if (k == ui::kKeyLetters) wPage = ui::KbPage::Lower;
        else if (k == ui::kKeySymbols) wPage = ui::KbPage::Symbols;
        else if (k >= 32 && k < 127 && len < sizeof(wPw) - 1) {
          wPw[len] = static_cast<char>(k);
          wPw[len + 1] = 0;
          if (wPage == ui::KbPage::Upper) wPage = ui::KbPage::Lower;  // shift is for one letter
        }
        wPressedKey = ui::kKeyNone;
        dirty = true;
      }
      break;
    }
    case WStep::Connecting:
      if (board::wifi::connected()) {
        networks::add(wSsid, wSecured ? wPw : "");
        LOG_INF(TAG, "Wi-Fi saved: %s", wSsid);
        wOk = true;
        wStep = WStep::Result;
        wSince = millis();
        board::vibrate(60);
        dirty = true;
      } else if (millis() - wSince > kConnectMs) {
        board::wifi::shutdown();
        wOk = false;
        wStep = WStep::Result;
        wSince = millis();
        board::vibrate(40, 60, 2);
        dirty = true;
      } else if (millis() - lastDraw > 400) {
        dirty = true;
      }
      break;
    case WStep::Result:
      if (wOk) {
        if (millis() - wSince > kResultMs) leaveWifiPick();
      } else if (act && (in.tap || in.green)) {
        wStep = wSecured ? WStep::Keyboard : WStep::List;
        dirty = true;
      } else if (in.blue || (act && in.swipeDown)) {
        wStep = WStep::List;
        dirty = true;
      }
      break;
  }
}

void leaveSetup() {
  networks::setupEnd();
  net::resume();
  mode = Mode::Dashboard;
  ui::enter(screen);
  nextFetchAt = millis();
  dirty = true;
}

void goScreen(int delta) {
  const int n = static_cast<int>(ui::Screen::Count);
  int next = static_cast<int>(screen);
  do {
    next = (next + n + delta) % n;  // skip pages that are switched off (Settings.h)
  } while (!ui::pageOn(static_cast<ui::Screen>(next)));
  screen = static_cast<ui::Screen>(next);
  ui::enter(screen);
  if (screen != ui::Screen::Robot && !recording) voice::stop();
  dirty = true;
}

char stateJson[400] = "{}";

}  // namespace

void setup() {
  if (gDiag[0] != 0x44494147) memset(gDiag, 0, sizeof(gDiag));
  gDiag[0] = 0x44494147;
  gDiag[1]++;
  gDiag[2] = static_cast<uint32_t>(esp_reset_reason());
  diag(3, 1);
  const bool wokeDeep = board::wokeFromDeepSleep();
  diagWakeCause = esp_sleep_get_wakeup_cause();
  diagDeepWake = wokeDeep;
  board::begin();
  diag(3, 2);
  board::setTimeZone(cfg::kTimeZone);
  board::syncClock();
  const uint32_t sleptS = board::clockValid() ? board::deepSleepSeconds() : 0;
  diagSleepSeconds = sleptS;
  batteryLogInit(wokeDeep, sleptS);
  if (wokeDeep) LOG_INF(TAG, "woke from deep sleep after %lu s", static_cast<unsigned long>(sleptS));
  board::imuOff();
  ui::begin();
  diag(3, 3);
  ui::drawMessage("MiniMux", "starting...");
  diag(3, 4);
  voice::begin();
  loadVolume();
  loadSettings();
  notificationInbox.load();
  {
    Preferences prefs;
    if (prefs.begin("pmm", true, "pmm_nvs")) previousAlertIds = prefs.getString("eventids", "\n");
  }
  loadSpend();
  loadTotals();
  diag(3, 5);
  rec = static_cast<int16_t*>(heap_caps_malloc(recMax * sizeof(int16_t), MALLOC_CAP_SPIRAM));
  dualBoot = bootswitch::dualBootActive();
  LOG_INF(TAG, "networks saved: %d", networks::count());
  net::begin(kDev);
  phone::begin();
  applyRoute(routeMode, false);
  dev::begin();
  if (networks::count() == 0) enterSetup();
  nextFetchAt = millis();
  rv.since = millis();
  ui::enter(screen);
  diag(3, 6);
}

void loop() {
  gDiag[4]++;
  gDiag[5] = static_cast<uint32_t>(net::state()) | (net::online() ? 0x100 : 0) | (static_cast<uint32_t>(netJob) << 4);
  diag(3, 10);
  M5.update();
  serialCommands();
  board::Input in = board::poll();
  static dev::Command cmd;
  if (kDev && net::online()) {
    uint32_t fUs, cUs, pUs;
    ui::timings(fUs, cUs, pUs);
    snprintf(stateJson, sizeof(stateJson),
             "{\"screen\":%d,\"mode\":%d,\"robot\":%d,\"frameUs\":%u,\"copyUs\":%u,\"pushUs\":%u,\"heap\":%u,"
             "\"psram\":%u,\"fetching\":%s,\"score\":%d,\"bgUs\":%u}",
             static_cast<int>(screen), static_cast<int>(mode), static_cast<int>(rv.mode), static_cast<unsigned>(fUs),
             static_cast<unsigned>(cUs), static_cast<unsigned>(pUs),
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)), status.fetching ? "true" : "false",
             snap.score, static_cast<unsigned>(ui::backgroundUs()));
    dev::loop(cmd, stateJson);
    // injected input
    const board::Input& d = cmd.in;
    in.tap |= d.tap;
    in.hold |= d.hold;
    in.swipeUp |= d.swipeUp;
    in.swipeLeft |= d.swipeLeft;
    in.swipeRight |= d.swipeRight;
    if (d.swipeDown) {
      in.swipeDown = true;
      in.startY = d.startY;
    }
    in.blue |= d.blue;
    in.green |= d.green;
    in.red |= d.red;
    if (d.tap || d.hold) {
      in.x = d.x;
      in.y = d.y;
    }
    cmd.in = board::Input();
    if (cmd.mood[0]) {
      // pod-dev /mood?m=...&s=home|robot: show a robot mood for screenshots
      const char* m = cmd.mood;
      mode = Mode::Dashboard;
      screen = cmd.moodHome ? ui::Screen::Home : ui::Screen::Robot;
      ui::enter(screen);
      snprintf(heard, sizeof(heard), "%s", "what is the weather tomorrow?");
      rv.heard = heard;
      snprintf(reply, sizeof(reply), "%s", "Tomorrow looks sunny with a high of 30 degrees. Great for your panels!");
      rv.reply = reply;
      rv.spanish = false;
      if (!strcmp(m, "listen")) { setRobot(ui::RobotMode::Listening); rv.mic = 0.6f; }
      else if (!strcmp(m, "think")) setRobot(ui::RobotMode::Thinking);
      else if (!strcmp(m, "hard")) { setRobot(ui::RobotMode::Thinking); rv.since = millis() - 7000; }
      else if (!strcmp(m, "happy")) setRobot(ui::RobotMode::Answer);
      else if (!strcmp(m, "sad")) {
        snprintf(reply, sizeof(reply), "%s", "My brain did not answer. Try again in a minute.");
        setRobot(ui::RobotMode::Error);
      } else if (!strcmp(m, "surprise")) { setRobot(ui::RobotMode::Idle); robot::surprise(); }
      else if (!strcmp(m, "sleepy")) { setRobot(ui::RobotMode::Idle); rv.since = millis() - 130000; robot::sleepNow(); }
      else setRobot(ui::RobotMode::Idle);
      cmd.mood[0] = 0;
      dirty = true;
    }
    if (cmd.band >= 0) {
      // a test band and score for the risk screens (until the next fetch)
      static const char* names[] = {"PEAK OPTIMISM", "HOT", "WARM", "NO CLEAR SIGNAL", "CHEAP", "VERY CHEAP", "PEAK FEAR"};
      snap.bandIndex = std::min(6, cmd.band);
      snap.score = cmd.bandScore;
      snprintf(snap.bandName, sizeof(snap.bandName), "%s", names[snap.bandIndex]);
      cmd.band = -1;
      dirty = true;
    }
    if (cmd.wx[0]) {
      // a test weather for the solar screen's icon (until the next fetch)
      snap.wx.present = true;
      snprintf(snap.wx.kind, sizeof(snap.wx.kind), "%s", cmd.wx);
      snap.wx.day = cmd.wxDay;
      snap.wx.temp = 28;
      snap.wx.code = static_cast<int>(cmd.wx[0]) + cmd.wxDay;
      cmd.wx[0] = 0;
      dirty = true;
    }
    if (cmd.preview[0]) {
      // sample networks, then the asked screen: list | kb | kb123 | fail
      static const char* names[] = {"Home_WiFi", "Claro-5G-7781", "Cafe Libre", "Altice_2.4G", "Vecino", "Oficina-Guest"};
      wCount = 6;
      for (int i = 0; i < wCount; i++) {
        snprintf(wNets[i].ssid, sizeof(wNets[i].ssid), "%s", names[i]);
        wNets[i].rssi = static_cast<int8_t>(-48 - i * 8);
        wNets[i].secured = i != 2;
      }
      wPreview = true;
      wFirst = 0;
      mode = Mode::WifiPick;
      snprintf(wSsid, sizeof(wSsid), "%s", names[0]);
      wSecured = true;
      snprintf(wPw, sizeof(wPw), "%s", "Secret2026");
      wShow = false;
      wPage = strcmp(cmd.preview, "kb123") == 0 ? ui::KbPage::Digits : ui::KbPage::Lower;
      wStep = strncmp(cmd.preview, "kb", 2) == 0 ? WStep::Keyboard : strcmp(cmd.preview, "fail") == 0 ? WStep::Result : WStep::List;
      wOk = false;
      cmd.preview[0] = 0;
      dirty = true;
    }
  }

  const uint32_t lightMs = board::onUsb() ? cfg::kLightUsbMs : cfg::kLightBatteryMs;
  // In setup mode the screen stays on (the QR code must stay readable).
  const bool wokeOnly = board::updateLight(in, mode == Mode::Setup ? 0 : lightMs);
  // battery sleep (2026-11-29): the clock and naps follow the screen and USB;
  // the phone link slows down while the screen is off
  board::applyPower();
  static board::Light lastLight = board::Light::On;
  if ((board::light() == board::Light::Off) != (lastLight == board::Light::Off)) {
    phone::lowPower(board::light() == board::Light::Off);
    if (board::light() != board::Light::Off && lastFetchStart && millis() - lastFetchStart >= 15000) {
      nextFetchAt = millis();
    }
  }
  lastLight = board::light();
  linkSleep();
  batteryLog();
  deepSleepCheck();
  if (in.any() || in.pressed) robot::poke();  // wakes it from sleepy
  // the pairing code must stay readable while the phone asks for it
  static bool wasPairing = false;
  const bool pairing = phone::pairingCode() != 0;
  if (pairing) board::wake();
  if (pairing != wasPairing) dirty = true;
  wasPairing = pairing;

  // Phase 7b: the phone link's housekeeping, the mode the app asked for, and
  // a banner when the phone comes or goes
  phone::loop();
  phone::setStatus(board::batteryLevel(), board::onUsb(), routeMode == 1 ? "phone" : routeMode == 2 ? "wifi" : "both");
  const int asked = phone::takeModeRequest();
  if (asked >= 0 && asked != routeMode) {
    applyRoute(asked, true);
    char t[32];
    snprintf(t, sizeof(t), "%s (from phone)", routeName(asked));
    showToast(t);
  }
  {
    static bool wasLinked = false;
    static uint8_t lastLink = 255;
    const bool linked = phone::secure();
    if (linked != wasLinked) {
      wasLinked = linked;
      if (routeMode != 2) {
        showToast(linked ? "Phone connected" : "Phone disconnected");
        board::vibrate(30);
      }
    }
    const uint8_t link = static_cast<uint8_t>(net::now());
    if (link != lastLink) {
      lastLink = link;
      dirty = true;
    }
    static bool toastOn = false;
    const bool on = toastUntil && static_cast<int32_t>(toastUntil - millis()) > 0;
    if (on != toastOn) {
      toastOn = on;
      dirty = true;
    }
  }
  updateReminders(recording);
  board::updateAudio();
  board::updateChargeLed();
  voice::update();

  // Red power button: double press = power off, single press = screen off.
  if (in.redDouble) {
    ui::drawMessage("Turning off", board::onUsb() ? "Unplug USB to power off fully" : "Goodbye");
    delay(1200);
    board::powerOff();  // on USB the power chip only cuts the display
  } else if (in.red && !wokeOnly) {
    if (recording) stopRecording(false);
    voice::stop();
    board::setLight(board::Light::Off);
  }

  const bool touchDown = M5.Touch.getDetail().isPressed();

  const bool badgeTap = in.tap && !wokeOnly && !recording && !phone::pairingCode() &&
      mode != Mode::Setup && mode != Mode::WifiPick && mode != Mode::Reminder && mode != Mode::Notifications &&
      ui::notificationBadgeHit(mode == Mode::Dashboard ? screen : ui::Screen::Count, in.x, in.y);
  if (badgeTap) {
    if (mode == Mode::NotificationDetail) {
      mode = Mode::Notifications;
      dirty = true;
    } else {
      if (alertSpeaking) voice::stop();
      alertSpeaking = false;
      openNotifications(mode == Mode::IncomingAlert ? alertReturnMode : mode);
    }
    board::vibrate(25);
  } else if (mode == Mode::Setup) {
    networks::setupLoop();
    if (networks::setupSaved()) {
      ui::drawMessage("Saved", "Restarting to connect...");
      delay(1500);
      networks::setupEnd();
      ESP.restart();
    }
    if ((in.blue || (in.swipeDown && !wokeOnly)) && networks::count() > 0) leaveSetup();
  } else if (mode == Mode::WifiPick) {
    updateWifiPick(in, wokeOnly);
  } else if (mode == Mode::IncomingAlert) {
    const uint32_t elapsed = millis() - incomingAt;
    if (in.blue || (in.tap && !wokeOnly) || elapsed >= 8000 || board::light() == board::Light::Off) {
      if (alertSpeaking) voice::stop();
      alertSpeaking = false;
      if (alertReturnMode == Mode::Dashboard) closeOverlay();
      else {
        mode = alertReturnMode;
        dirty = true;
      }
    } else if (elapsed < 480 && millis() - lastDraw >= 45) {
      dirty = true;
    }
  } else if (mode == Mode::Reminder) {
    // tap = done, any swipe = again in an hour, blue = close (it stays open on the phone)
    const bool swiped = in.swipeUp || in.swipeDown || in.swipeLeft || in.swipeRight;
    if (in.tap && !wokeOnly) {
      board::vibrate(40);
      net::todoAction(remId, true);
      closeOverlay();
      showToast(net::canSendNow() ? "Done" : "Done, sends when online");
    } else if (swiped && !wokeOnly) {
      board::vibrate(25);
      net::todoAction(remId, false);
      closeOverlay();
      showToast(net::canSendNow() ? "Again in 1 hour" : "Snoozed, sends when online");
    } else if (in.blue) {
      closeOverlay();
    } else if (millis() - remSince < 2200 || millis() - lastDraw > 1000) {
      dirty = true;  // the bell rings, long text scrolls
    }
  } else if (mode == Mode::Detail) {
    if (in.blue || (!wokeOnly && (in.tap || in.swipeDown))) closeOverlay();
    else if (screen == ui::Screen::Robot && millis() - lastDraw > 1000) dirty = true;  // long answers scroll
  } else if (mode == Mode::Spending) {
    if (in.blue || ((in.swipeDown || in.swipeUp) && !wokeOnly)) {
      mode = Mode::Menu;  // back to the menu it came from
      dirty = true;
    }
  } else if (mode == Mode::Menu) {
    // light up the item under the finger
    const ui::MenuItem under = in.pressed && !wokeOnly ? ui::menuHit(in.px, in.py) : ui::MenuItem::None;
    if (under != menuPressed) {
      menuPressed = under;
      dirty = true;
    }
    if (in.blue || (in.swipeDown && !wokeOnly)) {
      closeOverlay();
    } else if (in.tap && !wokeOnly) {
      const ui::MenuItem item = ui::menuHit(in.x, in.y);
      if (item != ui::MenuItem::None) board::vibrate(25);
      if (item == ui::MenuItem::Notifications) {
        openNotifications(Mode::Menu);
      } else if (item == ui::MenuItem::Spending) {
        mode = Mode::Spending;
        menuPressed = ui::MenuItem::None;
        dirty = true;
      } else if (item == ui::MenuItem::PlayTrivia && dualBoot) {
        ui::drawMessage("Starting TriviaPOD", "Turn off and on to come back");
        delay(1200);
        if (!bootswitch::playTriviaOnce()) {
          mode = Mode::Dashboard;
          dirty = true;
        }
      } else if (item == ui::MenuItem::Settings) {
        mode = Mode::Settings;
        settingsPage = SettingsPage::Root;
        settingsPressed = -1;
        dirty = true;
      }
    }
  } else if (mode == Mode::Settings) {
    const int under = in.pressed && !wokeOnly ? ui::settingsHit(in.px, in.py, settingsRows()) : -1;
    if (under != settingsPressed) {
      settingsPressed = under;
      dirty = true;
    }
    if (!wokeOnly && (in.blue || in.swipeDown)) {
      if (settingsPage == SettingsPage::Root) mode = Mode::Menu;
      else settingsPage = SettingsPage::Root;
      settingsPressed = -1;
      dirty = true;
    } else if (!wokeOnly && in.tap) {
      const int row = ui::settingsHit(in.x, in.y, settingsRows());
      if (row >= 0) {
        board::vibrate(25);
        settingsPressed = -1;
        dirty = true;
        if (settingsPage == SettingsPage::Root) {
          constexpr SettingsPage pages[] = {SettingsPage::Alerts, SettingsPage::Display,
                                            SettingsPage::Connections, SettingsPage::Sound};
          settingsPage = pages[row];
        } else if (settingsPage == SettingsPage::Alerts) {
          if (row == 0) {
            alertAudio = static_cast<AlertAudio>((static_cast<int>(alertAudio) + 1) % 3);
            saveSetting("alertaudio", static_cast<int>(alertAudio));
          } else {
            alertQuietHours = !alertQuietHours;
            saveSetting("alertquiet", alertQuietHours);
          }
        } else if (settingsPage == SettingsPage::Display && row == 0) {
          brightStep = (brightStep + 1) % ui::kBrightSteps;
          board::setBrightness(kBrightLevels[brightStep]);
          saveSetting("bri", brightStep);
        } else if (settingsPage == SettingsPage::Display) {
          int at = 0;
          for (int i = 0; i < kSleepChoiceN; i++) if (kSleepChoices[i] == deepSleepMin) at = i;
          deepSleepMin = kSleepChoices[(at + 1) % kSleepChoiceN];
          saveDeepSleep();
          LOG_INF(TAG, "deep sleep: %d min", deepSleepMin);
        } else if (settingsPage == SettingsPage::Connections) {
          if (row == 0) {
            mode = Mode::Connections;
            connPressed = ui::ConnItem::None;
            forgetArmedAt = 0;
          } else enterWifiPick();
        } else if (row == 0) {
          changeVolume(volumeStep == ui::kVolumeSteps ? -ui::kVolumeSteps : 1);
        } else if (row == 1) {
          voiceOn = !voiceOn;
          if (!voiceOn) voice::stop();
          saveSetting("voc", voiceOn);
        } else {
          vibrationOn = !vibrationOn;
          board::setVibration(vibrationOn);
          saveSetting("vib", vibrationOn);
        }
      }
    }
  } else if (mode == Mode::Notifications) {
    const int count = notificationInbox.count();
    const int under = in.pressed && !wokeOnly ? ui::inboxListHit(in.px, in.py, notificationFirst, count) : -1;
    if (under != inboxPressed) {
      inboxPressed = under;
      dirty = true;
    }
    if (!wokeOnly && in.blue) {
      if (notificationReturnMode == Mode::Dashboard) closeOverlay();
      else {
        mode = notificationReturnMode;
        dirty = true;
      }
    } else if (!wokeOnly && in.tap) {
      const int hit = ui::inboxListHit(in.x, in.y, notificationFirst, count);
      if (hit >= 0) {
        notificationIndex = hit;
        notificationPressed = ui::InboxItem::None;
        mode = Mode::NotificationDetail;
      } else if (hit == -2) notificationFirst = std::max(0, notificationFirst - 3);
      else if (hit == -3) notificationFirst += 3;
      if (hit != -1) dirty = true;
    }
  } else if (mode == Mode::NotificationDetail) {
    const int count = notificationInbox.count();
    const auto under = in.pressed && !wokeOnly ? ui::inboxHit(in.px, in.py, notificationIndex, count) : ui::InboxItem::None;
    if (under != notificationPressed) {
      notificationPressed = under;
      dirty = true;
    }
    if (in.blue && !wokeOnly) {
      mode = Mode::Notifications;
      dirty = true;
    } else if (!wokeOnly && in.tap) {
      const auto item = ui::inboxHit(in.x, in.y, notificationIndex, count);
      if (item == ui::InboxItem::Previous) --notificationIndex;
      if (item == ui::InboxItem::Next) ++notificationIndex;
      if (item == ui::InboxItem::Clear && notificationInbox.clear(notificationIndex)) {
        notificationIndex = std::max(0, std::min(notificationIndex, count - 2));
        notificationFirst = (notificationIndex / 3) * 3;
        mode = Mode::Notifications;
      }
      if (item != ui::InboxItem::None) dirty = true;
    }
  } else if (mode == Mode::Connections) {
    const ui::ConnItem under = in.pressed && !wokeOnly ? ui::connHit(in.px, in.py) : ui::ConnItem::None;
    if (under != connPressed) {
      connPressed = under;
      dirty = true;
    }
    // the pairing countdown and the forget confirmation tick
    static uint32_t lastTick = 0;
    if (millis() - lastTick > 1000) {
      lastTick = millis();
      dirty = true;
    }
    if (in.blue || ((in.swipeDown || in.swipeUp) && !wokeOnly)) {
      mode = Mode::Settings;
      settingsPage = SettingsPage::Connections;
      dirty = true;
    } else if (in.tap && !wokeOnly) {
      const ui::ConnItem item = ui::connHit(in.x, in.y);
      if (item != ui::ConnItem::None) board::vibrate(25);
      if (item != ui::ConnItem::Forget) forgetArmedAt = 0;
      switch (item) {
        case ui::ConnItem::RoutePhone:
          applyRoute(1, true);
          break;
        case ui::ConnItem::RouteBoth:
          applyRoute(0, true);
          break;
        case ui::ConnItem::RouteWifi:
          applyRoute(2, true);
          break;
        case ui::ConnItem::Pair:
          if (routeMode == 2) break;
          if (phone::pairingLeftMs()) phone::closePairing();
          else phone::openPairing(120000);
          break;
        case ui::ConnItem::Forget:
          if (!phone::bonded()) break;
          if (forgetArmedAt && millis() - forgetArmedAt < 3000) {
            forgetArmedAt = 0;
            phone::forget();
            showToast("Phone forgotten");
          } else {
            forgetArmedAt = millis();
          }
          break;
        case ui::ConnItem::None:
          break;
      }
      dirty = true;
    }
  } else if (mode == Mode::Quick) {
    const ui::QuickItem under = in.pressed && !wokeOnly ? ui::quickHit(in.px, in.py) : ui::QuickItem::None;
    if (under != quickPressed) {
      quickPressed = under;
      dirty = true;
    }
    if (millis() - quickOpenedAt < kSlideMs + 40) dirty = true;  // the slide-in animation
    {
      static bool flashOn = false;
      const bool on = routeFlashUntil && static_cast<int32_t>(routeFlashUntil - millis()) > 0;
      if (on != flashOn) {
        flashOn = on;
        dirty = true;
      }
    }
    if (in.blue || (in.swipeUp && !wokeOnly)) {
      closeOverlay();
    } else if (in.tap && !wokeOnly) {
      const ui::QuickItem item = ui::quickHit(in.x, in.y);
      switch (item) {
        case ui::QuickItem::VolumeDown:
        case ui::QuickItem::VolumeUp:
          changeVolume(item == ui::QuickItem::VolumeUp ? 1 : -1);
          break;
        case ui::QuickItem::Bright0:
        case ui::QuickItem::Bright1:
        case ui::QuickItem::Bright2:
          brightStep = static_cast<int>(item) - static_cast<int>(ui::QuickItem::Bright0);
          board::setBrightness(kBrightLevels[brightStep]);
          saveSetting("bri", brightStep);
          break;
        case ui::QuickItem::Vibration:
          vibrationOn = !vibrationOn;
          board::setVibration(vibrationOn);
          saveSetting("vib", vibrationOn ? 1 : 0);
          break;
        case ui::QuickItem::Voice:
          voiceOn = !voiceOn;
          if (!voiceOn) voice::stop();
          saveSetting("voc", voiceOn ? 1 : 0);
          break;
        case ui::QuickItem::Route:
          // Both -> Phone only -> Wi-Fi only -> Both
          applyRoute(routeMode == 0 ? 1 : routeMode == 1 ? 2 : 0, true);
          snprintf(routeFlash, sizeof(routeFlash), "%s", routeName(routeMode));
          routeFlashUntil = millis() + 1500;
          break;
        case ui::QuickItem::None:
          break;
      }
      if (item != ui::QuickItem::None) {
        board::vibrate(25);  // touch feedback (silent when vibration is off)
        dirty = true;
      }
    }
  } else {
    static uint32_t devHoldUntil = 0;  // dev /rec: a simulated held touch
    if (kDev && cmd.recMs) {
      screen = ui::Screen::Robot;
      ui::enter(screen);
      devHoldUntil = millis() + cmd.recMs;
      cmd.recMs = 0;
      if (!recording) startRecording();
    }
    const bool devHold = kDev && static_cast<int32_t>(devHoldUntil - millis()) > 0;
    // Green button: a short press = next screen (on release); held = talk to
    // the robot (push-to-talk) from any screen, until it is let go.
    static uint32_t greenSince = 0;
    static bool greenTalk = false, greenWoke = false;
    if (in.greenDown) {
      if (!greenSince) {
        greenSince = millis();
        greenWoke = wokeOnly;
      }
      if (!greenTalk && !recording && rv.mode != ui::RobotMode::Thinking && millis() - greenSince >= kGreenHoldMs) {
        greenTalk = true;
        if (screen != ui::Screen::Robot) {
          screen = ui::Screen::Robot;
          ui::enter(screen);
        }
        startRecording();
        dirty = true;
      }
    } else if (greenSince) {
      if (!greenTalk && !greenWoke && !recording) goScreen(1);
      greenSince = 0;
      greenTalk = false;
    }
    const bool greenHeld = greenTalk && in.greenDown;
    if (screen == ui::Screen::Robot) {
      // a touch that starts at the top edge is a swipe for the quick menu, not "talk"
      const bool fromTop = in.pressed && in.startY < kTopZone;
      updateRobot((touchDown && !wokeOnly && !fromTop) || devHold || greenHeld);
      // keep the radio ready for a question, but not with the screen off (battery)
      if (board::light() != board::Light::Off) net::keepAwake(millis() + cfg::kRobotWifiMs);
      if (recording || rv.mode == ui::RobotMode::Thinking || rv.mode == ui::RobotMode::Speaking) board::wake();
    }
    const bool robotHolds = screen == ui::Screen::Robot;
    if (swallowRelease) {
      // the finger that just talked lifts off: ignore its swipe/tap
      if (!touchDown) swallowRelease = false;
    } else if (!wokeOnly && !recording) {
      if (in.swipeDown && in.startY < kTopZone) {
        mode = Mode::Quick;
        quickOpenedAt = millis();
        quickPressed = ui::QuickItem::None;
        board::vibrate(15);
        dirty = true;
      } else if (in.swipeLeft) goScreen(1);
      else if (in.blue || in.swipeRight) goScreen(-1);
      else if (in.swipeUp || (in.hold && !robotHolds)) {
        mode = Mode::Menu;
        dirty = true;
      } else if (in.tap) {
        if (screen == ui::Screen::Home) {
          // a slice opens its app
          const int sl = ui::homeHit(in.x, in.y);
          if (sl >= 0) {
            board::vibrate(20);
            screen = sl == 0 ? ui::Screen::Risk : sl == 1 ? ui::Screen::Solar : ui::Screen::Robot;
            ui::enter(screen);
            dirty = true;
          }
        } else if (screen != ui::Screen::Robot || rv.mode != ui::RobotMode::Listening) {
          // a full-screen app: tap for details
          board::vibrate(15);
          mode = Mode::Detail;
          detailSince = millis();
          dirty = true;
        }
      }
    }
    // Home: the slice under the finger sinks in
    const int pressedSlice =
        screen == ui::Screen::Home && in.pressed && !wokeOnly && !recording ? ui::homeHit(in.px, in.py) : -1;
    if (pressedSlice != status.homePressed) {
      status.homePressed = pressedSlice;
      dirty = true;
    }
    if (kDev) {
      if (cmd.ask[0]) {
        screen = ui::Screen::Robot;
        ui::enter(screen);
        ask(cmd.ask);
        cmd.ask[0] = 0;
      }
      if (cmd.say[0]) {
        screen = ui::Screen::Robot;
        snprintf(reply, sizeof(reply), "%s", cmd.say);
        rv.reply = reply;
        rv.heard = "";
        rv.spanish = false;
        voice::stop();
        if (voice::render(cmd.say)) {
          voice::play();
          setRobot(ui::RobotMode::Speaking);
        }
        cmd.say[0] = 0;
      }
      if (cmd.play) {
        cmd.play = false;
        screen = ui::Screen::Robot;
        snprintf(reply, sizeof(reply), "%s", "(test sound)");
        rv.reply = reply;
        rv.heard = "";
        rv.spanish = false;
        ui::enter(screen);
        if (volumeStep > 0) {
          voice::play();
          setRobot(ui::RobotMode::Speaking);
        }
      }
    }
  }

  updateMood();
  diag(3, 11);
  updateNet();
  showPendingAlert(in);
  diag(3, 12);

  // Dashboards animate (about 30 fps on USB, 20 on battery, the Home face 15); setup and the
  // menu redraw only when something changed. Nothing is drawn while the
  // screen is off.
  if (board::light() == board::Light::Off) {
    // with the screen off the loop checks input 20 times a second (not 100);
    // on battery the chip naps in between (board::applyPower)
    delay(cfg::kOffLoopMs);
    return;
  }
  uint32_t interval;
  if (mode == Mode::Setup) interval = 2000;
  else if (mode == Mode::Menu || mode == Mode::Quick || mode == Mode::WifiPick || mode == Mode::Detail ||
           mode == Mode::Notifications || mode == Mode::NotificationDetail || mode == Mode::Settings ||
           mode == Mode::IncomingAlert) interval = 30000;
  // the Home face on battery: 15 fps is enough for blinks and glances and
  // saves charge (robot face home, 2026-11-27); on the desk (USB) the full 30
  else if (screen == ui::Screen::Home && mode == Mode::Dashboard) interval = board::onUsb() ? 30 : 66;
  else interval = board::onUsb() ? 30 : 50;
  if (dirty || millis() - lastDraw >= interval) {
    diag(3, 13);
    draw();
    diag(3, 14);
  }
  delay(1);
}