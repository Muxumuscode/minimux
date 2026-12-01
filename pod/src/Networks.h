#pragma once

#include <cstddef>
#include <cstdint>

// Saved Wi-Fi networks (up to cfg::kMaxNetworks, newest first) in the pod's
// NVS, plus the phone setup page: a WPA2 hotspot "PocketMM-XXXX" (fresh
// 8-digit password, shown on screen and in the QR code) with a
// captive-portal form at 192.168.4.1. The Wi-Fi password is typed on the
// phone and stored only on the pod, never in git.
namespace networks {

int count();
// Fills ssid/password for slot i (0 = newest). Returns false if empty.
bool get(int i, char* ssid, size_t ssidLen, char* password, size_t pwLen);
// Saves a network as the newest; drops the oldest beyond the limit and any
// older entry with the same SSID.
void add(const char* ssid, const char* password);

// Setup page. begin() starts the hotspot, DNS and web server; loop() serves
// it; saved() turns true once the phone submitted a network (the caller then
// restarts). end() stops everything.
bool setupBegin();
void setupLoop();
bool setupSaved();
void setupEnd();
const char* setupName();
const char* setupPassword();
// Live setup status for the screen: phones joined, page requests served.
int setupStations();
uint32_t setupHits();

}  // namespace networks