// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "../native/audio/PcmQueue.h"
#include "../native/audio/PlaybackClock.h"
#include "../native/audio/PlaybackContinuity.h"
#include <QThread>
#include <array>
#include <cassert>
#include <cstdio>

int main()
{
  for (int channels : {1, 2}) {
    const int size = channels * 480; // 240 frames, S16
    PcmQueue queue(channels);
    QByteArray audio;
    for (int id = 0; id < 20; ++id) audio += QByteArray(size, char(id));
    // Deliberately fragment inside samples, then simulate a blocked writer.
    queue.append(audio.left(3));
    queue.append(audio.mid(3));
    assert(queue.metrics()["queueMs"] == 40);
    assert(queue.metrics()["droppedBlocks"] == 12);
    int expected = 12;
    qint64 inFlight = size * 3;
    auto pending = [&] { return inFlight; };
    auto write = [&](const QByteArray &block) {
      assert(block == QByteArray(size, char(expected++)));
      inFlight += block.size();
      return block.size();
    };
    assert(queue.drain(pending, write) && expected == 12);
    inFlight = 0;
    assert(queue.drain(pending, write) && expected == 14);
    QThread::msleep(50);
    inFlight = 0;
    assert(queue.drain(pending, write) && expected == 14);
    assert(queue.metrics()["droppedBlocks"] == 18);
  }
  PlaybackContinuity output;
  std::array<short, 480> samples;
  assert(!output.ready(480, 240));
  assert(output.ready(720, 240));
  samples.fill(12000);
  output.finish(samples.data(), 240, 240);
  assert(samples.front() == 250 && samples.back() == 12000);
  output.finish(samples.data(), 0, 240);
  assert(samples.front() == 11750 && samples.back() == 0);
  assert(output.targetFrames() == 960 && !output.ready(720, 240) && output.ready(960, 240));
  output.finish(samples.data(), 0, 240);
  assert(output.targetFrames() == 1200 && output.ready(1200, 240));
  for (int i = 0; i < 60 * 200; ++i) output.finish(samples.data(), 240, 240);
  assert(output.targetFrames() == 720);
  for (double ppm : {-200., 200.}) {
    PlaybackClock clock;
    std::array<short,960> src;
    std::array<short,964> dst;
    for (size_t i = 0; i < src.size(); i += 2) { src[i] = 900; src[i+1] = -900; }
    double queued = 480;
    double peak = queued;
    for (int block = 0; block < 30 * 60 * 100; ++block) {
      const auto frames = clock.convert(src.data(), 480, dst.data(), unsigned(queued));
      assert(frames >= 479 && frames <= 481);
      assert(dst[2 * frames - 2] == 900 && dst[2 * frames - 1] == -900);
      queued += frames - 480. * (1. + ppm / 1e6);
      assert(queued > 0 && queued < 960);
      peak = std::max(peak, queued);
    }
    printf("30 simulated minutes, clock offset %+.0f ppm, ending buffer %.2f ms, peak %.2f ms\n",
           ppm, queued / 48., peak / 48.);
  }
}
