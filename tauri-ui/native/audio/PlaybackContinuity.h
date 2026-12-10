// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once
#include <algorithm>

// Owned exclusively by the stereo output callback (48 kHz).
class PlaybackContinuity {
public:
  unsigned targetFrames() const { return target; }
  bool ready(unsigned available, unsigned requested) {
    if (buffering && available >= std::min(1440u, std::max(target, requested))) {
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
    if (copied == frames) {
      stableFrames += copied;
      if (stableFrames >= 30 * 48000) {
        target = std::max(720u, target - 240);
        stableFrames = 0;
      }
      return;
    }
    if (!buffering) target = std::min(1200u, target + 240);
    stableFrames = 0;
    buffering = true;
    for (unsigned i = copied; i < frames; ++i) {
      if (fadeOut) --fadeOut;
      for (unsigned ch = 0; ch < 2; ++ch) out[2*i+ch] = last[ch] * int(fadeOut) / 48;
    }
  }
private:
  unsigned target = 720, stableFrames = 0;
  bool buffering = true;
  unsigned fadeIn = 0, fadeOut = 0;
  short last[2]{};
};
