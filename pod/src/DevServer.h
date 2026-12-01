#pragma once

#include <BoardSupport.h>

// Development only (build with -DPOD_DEV, env "pod-dev"): a tiny web server
// on the home Wi-Fi so a PC can see and drive the pod without touching it.
//   GET /screen.bmp          the current frame as a 24-bit BMP
//   GET /key?k=green|blue|red|tap|hold|up|down|left|right[&x=&y=]
//   GET /ask?text=...        ask the robot a typed question
//   GET /say?text=...        speak text with the robot voice (no network)
//   GET /voice?speed=&pitch=&throat=&mouth=&gain=&rate=   robot voice style (see voice::Style)
//   POST /play?rate=22050    multipart file: raw 16-bit mono PCM, played as the voice
//   GET /rec?ms=3000       record from the microphone for ms, then ask (as a held touch)
//   GET /state               JSON: screen, mode, heap, fps
// The production build ("pod") leaves all of this out.
namespace dev {

struct Command {
  board::Input in;   // injected buttons/touches
  char ask[256] = "";
  char say[256] = "";
  uint32_t recMs = 0;
  bool play = false;  // /play loaded raw sound into the voice buffer
  char mood[12] = "";     // /mood?m=idle|listen|think|hard|happy|sad|surprise|sleepy[&s=home]
  bool moodHome = false;
  char preview[12] = "";  // /preview?s=list|kb|kb123|fail: Wi-Fi screens, radio untouched
  char wx[8] = "";        // /wx?k=clear|partly|cloudy|fog|rain|storm&d=1|0: test the solar icon
  int wxDay = 1;
  int band = -1, bandScore = 50;  // /band?i=0..6&s=score: test the risk look
};

void begin();
// Serves requests (call every loop while Wi-Fi is up). Fills `cmd`.
void loop(Command& cmd, const char* stateJson);

}  // namespace dev