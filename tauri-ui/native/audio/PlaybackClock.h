// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>

// Continuous fractional source position, shared by both stereo channels.
// At most 500 ppm of correction; changes in USB/DAC clock rate accumulate over
// seconds. Do not turn isolated network jitter into pitch modulation.
class PlaybackClock {
public:
  size_t convert(const short *in, size_t frames, short *out, unsigned buffered, unsigned target = 480) {
    average += 0.005 * (buffered - average);
    const double step = 1.0 + std::clamp((average - target) / target, -1.0, 1.0) * 0.0005;
    size_t count = 0;
    for (; position < frames; position += step) {
      const auto index = static_cast<size_t>(position);
      const double fraction = position - index;
      for (int ch = 0; ch < 2; ++ch) {
        const short lhs = index ? in[(index - 1) * 2 + ch] : previous[ch];
        out[count * 2 + ch] = static_cast<short>(std::lround(lhs + fraction * (in[index * 2 + ch] - lhs)));
      }
      ++count;
    }
    position -= frames;
    if (frames) { previous[0] = in[2 * frames - 2]; previous[1] = in[2 * frames - 1]; }
    return count;
  }
private:
  double average = 480, position = 0;
  short previous[2]{};
};
