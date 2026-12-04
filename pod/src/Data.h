#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ctime>

// One /risk/device payload, parsed. Missing optional fields keep their
// "unknown" marker (NAN for floats, -1 for ints).
struct Driver {
  char label[28] = "";
  char state[16] = "";
  int value = -1;
};

struct Solar {
  bool present = false;  // false = "solar": null
  float kwh = 0;
  int w = 0;
  int64_t t = 0;
  int on = 0;
  float wk = NAN, mo = NAN, yr = NAN, tot = NAN, yd = NAN, bst = NAN;
  int pk = -1;
  int64_t pkt = 0;
  int cur[48] = {0};
  int curLen = 0;
};

// Weather at the panels (/risk/device "wx", 2026-11-25), for the solar
// screen's big icon. kind: "clear", "partly", "cloudy", "fog", "rain" or
// "storm"; day 1 / 0 night (-1 unknown).
struct Weather {
  bool present = false;
  char kind[8] = "";
  int code = -1;
  int cloud = -1;  // %
  int day = -1;
  int temp = -99;  // C
};

struct DashboardAlert {
  char id[65] = "";
  char text[97] = "";
  int64_t expiresAt = 0;
  bool urgent = false;
  char title[33] = "";
  char category[25] = "";
};

struct Snapshot {
  bool valid = false;
  int64_t chk = 0;
  int score = -1;
  int bandIndex = -1;  // 0 = 80-100 (peak optimism) ... 6 = 0-20 (peak fear)
  char bandName[24] = "";
  int bandMin = 0, bandMax = 0;
  Driver drivers[3];
  int driverCount = 0;
  long btc = 0;
  float ch24 = NAN;
  int fng = -1;
  int hist[30] = {0};
  int histLen = 0;
  Solar solar;
  Weather wx;
  static constexpr int kAlertCapacity = 25;
  DashboardAlert alerts[kAlertCapacity];
  int alertCount = 0;
  bool sharedAlerts = false;
  int64_t alertServerTime = 0;
};

namespace data {

// GET /risk/device over the current Wi-Fi connection. Returns true and fills
// `out` on success; on any failure `out` is left untouched and `why` gets a
// short plain-language reason for the screen.
bool fetch(Snapshot& out, char* why, size_t whyLen);
// Parses a /risk/device body (fetched over Wi-Fi, or relayed by the phone).
bool parse(const char* body, Snapshot& out, char* why, size_t whyLen);
bool appendAlerts(const char* body, Snapshot& out);

}  // namespace data