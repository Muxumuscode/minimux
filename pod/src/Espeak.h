#pragma once

#include <cstdint>

// eSpeak NG (lib/espeak-ng), the clearer robot voice (backlog Phase 6).
// Its English data is not in the firmware: tools/espeak-data.bin is flashed
// once at 0x1CB0000, outside every partition, and copied to PSRAM at boot.
namespace espk {

constexpr int kRate = 22050;

// Loads and checks the data, starts eSpeak. False (and SAM stays the voice)
// when the data is missing or damaged.
bool begin();
bool ready();

// words per minute (80..450, 175 = eSpeak's default), pitch 0..100 (50)
void setParams(int speed, int pitch);

// Renders text at kRate into out (at most cap samples). Returns the number
// of samples, 0 when nothing could be said.
int render(const char* text, int16_t* out, int cap);

}  // namespace espk