// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once
#include <algorithm>

// Owned exclusively by the stereo output callback (48 kHz).
class PlaybackContinuity {
public:
  bool ready(unsigned available, unsigned requested) {
    if (buffering && available >= std::min(1440u, std::max(720u, requested))) {
      buffering = false;
      fadeIn = 48;
    }
    return !buffering;
  }
  void finish(short *out, unsigned copied, unsigned frames) {
    for (unsigned i = 0; i < copied && fadeIn; ++i, --fadeIn)
      for (unsigned ch = 0; ch < 2; ++ch) out[2*i+ch] = out[2*i+ch] * int(49-fadeIn) / 48;
    if (copied) {
      for (unsigned ch = 0; ch < 2; ++ch) last[ch] = out[2*(copied-1)+ch];
      fadeOut = 48;
    }
    if (copied == frames) return;
    buffering = true;
    for (unsigned i = copied; i < frames; ++i) {
      if (fadeOut) --fadeOut;
      for (unsigned ch = 0; ch < 2; ++ch) out[2*i+ch] = last[ch] * int(fadeOut) / 48;
    }
  }
private:
  bool buffering = true;
  unsigned fadeIn = 0, fadeOut = 0;
  short last[2]{};
};
