#include "Fonts.h"

extern const uint8_t kFont_huge[], kFont_big[], kFont_title[], kFont_body[], kFont_small[];

namespace pmmfont {

fx::Font huge, big, title, body, small;

bool begin() {
  bool ok = huge.load(kFont_huge);
  ok &= big.load(kFont_big);
  ok &= title.load(kFont_title);
  ok &= body.load(kFont_body);
  ok &= small.load(kFont_small);
  return ok;
}

}  // namespace pmmfont