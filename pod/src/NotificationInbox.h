#pragma once

#include <Preferences.h>
#include <cstring>

#include "Data.h"

// Keep acknowledged IDs until they expire so a refresh cannot bring them back.
// Unacknowledged messages remain available after their feed expiry.
class NotificationInbox {
 public:
  static constexpr int kCapacity = 64;

  void load() {
    Preferences prefs;
    if (!prefs.begin("pmm", true, "pmm_nvs")) return;
    if (prefs.getBytesLength("inbox2") == sizeof(records_)) {
      if (prefs.getBytes("inbox2", records_, sizeof(records_)) != sizeof(records_)) reset();
    } else if (prefs.getBytesLength("inbox1") == sizeof(LegacyRecord) * kCapacity) {
      LegacyRecord old[kCapacity]{};
      if (prefs.getBytes("inbox1", old, sizeof(old)) != sizeof(old)) return;
      for (int i = 0; i < kCapacity; ++i) {
        memcpy(records_[i].alert.id, old[i].alert.id, sizeof(old[i].alert.id));
        memcpy(records_[i].alert.text, old[i].alert.text, sizeof(old[i].alert.text));
        records_[i].alert.expiresAt = old[i].alert.expiresAt;
        records_[i].alert.urgent = old[i].alert.urgent;
        records_[i].cleared = old[i].cleared;
        records_[i].sequence = old[i].sequence;
      }
      prefs.end();
      save();
    }
    for (auto& record : records_) {
      record.alert.id[sizeof(record.alert.id) - 1] = '\0';
      record.alert.text[sizeof(record.alert.text) - 1] = '\0';
      record.alert.title[sizeof(record.alert.title) - 1] = '\0';
      record.alert.category[sizeof(record.alert.category) - 1] = '\0';
    }
  }

  bool add(const DashboardAlert& alert, int64_t now) {
    Record* slot = nullptr;
    for (auto& record : records_) {
      if (strcmp(record.alert.id, alert.id) == 0) return false;
      if (!slot && (!record.alert.id[0] || (record.cleared && record.alert.expiresAt <= now))) slot = &record;
    }
    if (!slot) return false;
    const Record previous = *slot;
    *slot = {alert, false, nextSequence()};
    if (save()) return true;
    *slot = previous;
    return false;
  }

  int count() const {
    int n = 0;
    for (const auto& record : records_) if (visible(record)) ++n;
    return n;
  }

  const DashboardAlert* at(int index) const {
    const Record* record = ordered(index);
    return record ? &record->alert : nullptr;
  }

  bool clear(int index) {
    const Record* record = ordered(index);
    if (!record) return false;
    auto& target = records_[record - records_];
    target.cleared = true;
    if (save()) return true;
    target.cleared = false;
    return false;
  }

 private:
  struct LegacyAlert {
    char id[65];
    char text[97];
    int64_t expiresAt;
    bool urgent;
  };
  struct LegacyRecord {
    LegacyAlert alert;
    bool cleared;
    uint32_t sequence;
  };
  struct Record {
    DashboardAlert alert;
    bool cleared = false;
    uint32_t sequence = 0;
  };
  Record records_[kCapacity]{};

  void reset() { for (auto& record : records_) record = {}; }
  static bool visible(const Record& record) { return record.alert.id[0] && !record.cleared; }

  uint32_t nextSequence() const {
    uint32_t newest = 0;
    for (const auto& record : records_) if (record.sequence > newest) newest = record.sequence;
    return newest + 1;
  }

  const Record* ordered(int index) const {
    if (index < 0 || index >= kCapacity) return nullptr;
    uint32_t before = UINT32_MAX;
    const Record* candidate = nullptr;
    do {
      candidate = nullptr;
      for (const auto& record : records_) {
        if (visible(record) && record.sequence < before && (!candidate || record.sequence > candidate->sequence)) {
          candidate = &record;
        }
      }
      if (!candidate) return nullptr;
      before = candidate->sequence;
    } while (index-- > 0);
    return candidate;
  }

  bool save() const {
    Preferences prefs;
    if (!prefs.begin("pmm", false, "pmm_nvs") || prefs.putBytes("inbox2", records_, sizeof(records_)) != sizeof(records_)) return false;
    if (prefs.isKey("inbox1")) prefs.remove("inbox1");
    return true;
  }
};