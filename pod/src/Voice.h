#pragma once

#include <cstddef>
#include <cstdint>

// The robot voice: eSpeak NG (Espeak.h, 22050 Hz, normalised and softly
// limited) when its data is in flash, else SAM (lib/SAM), 8-bit 22050 Hz,
// optionally resampled to 16 kHz.
// render() is slow-ish (tens of ms per sentence) and runs on the network
// task; play()/update() run on the main loop.
namespace voice {

bool begin();  // allocates the PSRAM buffer (30 s)

// How SAM sounds. speed: higher = slower (SAM's default 72); pitch: higher =
// lower voice (64); throat, mouth: formant shape (128, 128 = plain SAM).
// gain: 8-bit sample to 16-bit factor (128 = full scale). rate: 16000
// (resampled) or 22050 (SAM's own rate, no resampling).
struct Style {
  uint8_t speed, pitch, throat, mouth;
  int gain;
  int rate;
  // eSpeak (Phase 6), used whenever its data loaded: words per minute,
  // pitch 0..100, and the soft limiter's drive (0 = off; 2 = the owner's pick,
  // louder without harsh clipping). esam = true forces SAM (tests).
  int wpm = 150, epitch = 50;
  float drive = 2.0f;
  bool esam = false;
};
void setStyle(const Style& s);
const Style& style();

// Renders `text` (any case; non-English characters are dropped) into the
// buffer, replacing what was there. Returns false when nothing could be said.
bool render(const char* text);

// Streaming speech (assistant Phase 1): renderStart() renders only the first
// sentence (eSpeak; SAM renders everything) so playback can start at once;
// renderMore() then renders the rest, sentence by sentence, while it plays.
// Both run on the network task. stop() abandons what is still pending.
bool renderStart(const char* text);
void renderMore();

// Natural voice streamed from the Worker (network task): streamBegin()
// empties the buffer and opens a stream at `rate`; streamWrite() adds raw
// 16-bit little-endian mono bytes as they arrive (false once stop() was
// called); streamEnd() closes it. streamFallback() says `text` with the robot
// voice instead (English only) when the stream could not start.
bool streamBegin(int rate);
bool streamWrite(const uint8_t* data, size_t n);
void streamEnd();
void streamFallback(const char* text);

// Test path (pod-dev /play): raw 16-bit mono PCM from elsewhere. rawBegin()
// stops playback, empties the buffer and returns it with its size in samples;
// rawEnd() takes the number of samples written and prepares playback.
int16_t* rawBegin(int rate, int& capacity);
bool rawEnd(int samples);

// Starts playing the rendered speech. Call update() in each loop.
void play();
void update();
void stop();
bool speaking();
// Loudness 0..1 at the current playback position (for the robot's mouth).
float level();
// Length of the rendered speech in ms.
uint32_t lengthMs();

}  // namespace voice