#include "Espeak.h"

#include <Arduino.h>
#include <Logging.h>
#include <esp_flash.h>
#include <esp_heap_caps.h>
#include <esp_rom_crc.h>
#include <esp_vfs.h>
#include <espeak-ng/speak_lib.h>
#include <fcntl.h>
#include <sys/errno.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstring>

namespace espk {

namespace {

constexpr const char* TAG = "ESPEAK";
constexpr uint32_t kFlashAddr = 0x1CB0000;  // see tools/make_espeak_blob.py
constexpr uint32_t kFlashEnd = 0x2000000;
constexpr const char* kMount = "/mem";      // eSpeak's data folder is /mem/d
constexpr const char* kDir = "/d";
constexpr int kMaxFiles = 16, kMaxOpen = 4;

struct Entry {
  char name[40];
  uint32_t offset, size;
};

struct File {
  const char* name = nullptr;
  const uint8_t* data = nullptr;
  uint32_t size = 0;
};

File files[kMaxFiles];
int fileCount = 0;
bool ok = false;

struct Open {
  const File* f = nullptr;
  uint32_t pos = 0;
};
Open opened[kMaxOpen];

int16_t* dst = nullptr;
int dstCap = 0, dstLen = 0;

// "/d/lang/en-us" -> the file, or nullptr
const File* find(const char* path) {
  const size_t n = strlen(kDir);
  if (strncmp(path, kDir, n) != 0 || path[n] != '/') return nullptr;
  for (int i = 0; i < fileCount; i++)
    if (strcmp(files[i].name, path + n + 1) == 0) return &files[i];
  return nullptr;
}

// A read-only file system over the PSRAM copy (eSpeak reads its voice file
// with fopen and checks its data folder with stat).
int vOpen(const char* path, int flags, int) {
  if ((flags & O_ACCMODE) != O_RDONLY) {
    errno = EROFS;
    return -1;
  }
  const File* f = find(path);
  if (!f) {
    errno = ENOENT;
    return -1;
  }
  for (int i = 0; i < kMaxOpen; i++)
    if (!opened[i].f) {
      opened[i] = {f, 0};
      return i;
    }
  errno = ENFILE;
  return -1;
}

ssize_t vRead(int fd, void* buf, size_t n) {
  if (fd < 0 || fd >= kMaxOpen || !opened[fd].f) {
    errno = EBADF;
    return -1;
  }
  Open& o = opened[fd];
  const size_t k = std::min<size_t>(n, o.f->size - o.pos);
  memcpy(buf, o.f->data + o.pos, k);
  o.pos += k;
  return static_cast<ssize_t>(k);
}

off_t vSeek(int fd, off_t off, int whence) {
  if (fd < 0 || fd >= kMaxOpen || !opened[fd].f) {
    errno = EBADF;
    return -1;
  }
  Open& o = opened[fd];
  const off_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? o.pos : o.f->size;
  const off_t p = base + off;
  if (p < 0 || p > static_cast<off_t>(o.f->size)) {
    errno = EINVAL;
    return -1;
  }
  o.pos = static_cast<uint32_t>(p);
  return p;
}

int vClose(int fd) {
  if (fd < 0 || fd >= kMaxOpen || !opened[fd].f) {
    errno = EBADF;
    return -1;
  }
  opened[fd] = {};
  return 0;
}

void fillStat(struct stat* st, const File* f) {
  memset(st, 0, sizeof(*st));
  if (f) {
    st->st_mode = S_IFREG | 0444;
    st->st_size = f->size;
  } else {
    st->st_mode = S_IFDIR | 0555;
  }
}

int vFstat(int fd, struct stat* st) {
  if (fd < 0 || fd >= kMaxOpen || !opened[fd].f) {
    errno = EBADF;
    return -1;
  }
  fillStat(st, opened[fd].f);
  return 0;
}

int vStat(const char* path, struct stat* st) {
  if (strcmp(path, kDir) == 0) {
    fillStat(st, nullptr);
    return 0;
  }
  const File* f = find(path);
  if (!f) {
    errno = ENOENT;
    return -1;
  }
  fillStat(st, f);
  return 0;
}

int onSamples(short* wav, int n, espeak_EVENT*) {
  if (wav && n > 0 && dst) {
    const int k = std::min(n, dstCap - dstLen);
    memcpy(dst + dstLen, wav, k * sizeof(int16_t));
    dstLen += k;
  }
  return 0;
}

bool loadBlob() {
  uint8_t head[24];
  if (esp_flash_read(nullptr, head, kFlashAddr, sizeof(head)) != ESP_OK) return false;
  if (memcmp(head, "PMMESPK1", 8) != 0) {
    LOG_WRN(TAG, "no eSpeak data at 0x%X (flash tools/espeak-data.bin)", static_cast<unsigned>(kFlashAddr));
    return false;
  }
  uint32_t count, payload, crc;
  memcpy(&count, head + 8, 4);
  memcpy(&payload, head + 12, 4);
  memcpy(&crc, head + 16, 4);
  const uint32_t table = count * sizeof(Entry);
  const uint32_t total = sizeof(head) + table + payload;
  if (count == 0 || count > kMaxFiles || kFlashAddr + total > kFlashEnd) {
    LOG_ERR(TAG, "bad eSpeak data header");
    return false;
  }
  auto* blob = static_cast<uint8_t*>(heap_caps_malloc(total, MALLOC_CAP_SPIRAM));
  if (!blob) {
    LOG_ERR(TAG, "no PSRAM for %u bytes", static_cast<unsigned>(total));
    return false;
  }
  if (esp_flash_read(nullptr, blob, kFlashAddr, total) != ESP_OK) {
    free(blob);
    return false;
  }
  const uint8_t* data = blob + sizeof(head) + table;
  if (esp_rom_crc32_le(0, data, payload) != crc) {
    LOG_ERR(TAG, "eSpeak data damaged (CRC)");
    free(blob);
    return false;
  }
  const Entry* e = reinterpret_cast<const Entry*>(blob + sizeof(head));
  for (uint32_t i = 0; i < count; i++) {
    if (e[i].name[39] != 0 || e[i].offset + e[i].size > payload) {
      LOG_ERR(TAG, "bad eSpeak data entry");
      free(blob);
      return false;
    }
    files[i] = {e[i].name, data + e[i].offset, e[i].size};
  }
  fileCount = static_cast<int>(count);
  return true;
}

}  // namespace

bool begin() {
  if (ok) return true;
  const uint32_t t0 = millis();
  if (!loadBlob()) return false;
  esp_vfs_t vfs = {};
  vfs.flags = ESP_VFS_FLAG_DEFAULT;
  vfs.open = vOpen;
  vfs.read = vRead;
  vfs.lseek = vSeek;
  vfs.close = vClose;
  vfs.fstat = vFstat;
  vfs.stat = vStat;
  if (esp_vfs_register(kMount, &vfs, nullptr) != ESP_OK) {
    LOG_ERR(TAG, "VFS register failed");
    return false;
  }
  const int rate = espeak_Initialize(AUDIO_OUTPUT_SYNCHRONOUS, 200, "/mem/d", espeakINITIALIZE_DONT_EXIT);
  if (rate != kRate) {
    LOG_ERR(TAG, "init failed (%d)", rate);
    return false;
  }
  espeak_SetSynthCallback(onSamples);
  if (espeak_SetVoiceByName("en-us") != EE_OK) {
    LOG_ERR(TAG, "no en-us voice");
    return false;
  }
  ok = true;
  setParams(150, 50);
  LOG_INF(TAG, "ready in %u ms", static_cast<unsigned>(millis() - t0));
  return true;
}

bool ready() { return ok; }

void setParams(int speed, int pitch) {
  if (!ok) return;
  espeak_SetParameter(espeakRATE, std::max(80, std::min(450, speed)), 0);
  espeak_SetParameter(espeakPITCH, std::max(0, std::min(100, pitch)), 0);
}

int render(const char* text, int16_t* out, int cap) {
  if (!ok || !text || !out || cap <= 0) return 0;
  dst = out;
  dstCap = cap;
  dstLen = 0;
  const espeak_ERROR r =
      espeak_Synth(text, strlen(text) + 1, 0, POS_CHARACTER, 0, espeakCHARS_UTF8, nullptr, nullptr);
  dst = nullptr;
  if (r != EE_OK) {
    LOG_ERR(TAG, "synth failed (%d)", static_cast<int>(r));
    return 0;
  }
  return dstLen;
}

}  // namespace espk

// eSpeak maps its big data files straight from memory (no copy) when this
// returns them; see dictionary.c / synthdata.c.
extern "C" void* espeak_mem_map(const char* path, int* len) {
  if (strncmp(path, "/mem", 4) != 0) return nullptr;
  const espk::File* f = espk::find(path + 4);
  if (!f) return nullptr;
  if (len) *len = static_cast<int>(f->size);
  return const_cast<uint8_t*>(f->data);
}