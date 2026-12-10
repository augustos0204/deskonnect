// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once
#include <QByteArray>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QQueue>

// PCM stays wire-compatible with v1. TCP and pipe fragments are reassembled
// before eviction so a discard can never swap stereo channels or split S16.
class PcmQueue {
public:
  explicit PcmQueue(int channels) : blockBytes(240 * channels * 2) { clock.start(); }
  void append(const QByteArray &bytes) {
    tail += bytes;
    qsizetype offset = 0;
    while (tail.size() - offset >= blockBytes) {
      if (blocks.size() == 8) discard();
      blocks.enqueue({clock.elapsed(), tail.mid(offset, blockBytes)});
      offset += blockBytes;
    }
    tail.remove(0, offset);
    peak = qMax(peak, blocks.size());
  }
  template<class PendingBytes, class Writer> bool drain(PendingBytes pendingBytes, Writer write, bool paced = false) {
    while (!blocks.isEmpty()) {
      if (clock.elapsed() - blocks.head().time > 40) { discard(); continue; }
      // Qt may report an empty pipe write queue while the OS pipe still holds
      // PCM. Limit catch-up to two blocks even when the pipe accepts a burst.
      const auto now = clock.elapsed();
      if (paced && nextWriteMs > now) break;
      // UDP sends complete immediately; only bytes still buffered by the writer count.
      if (pendingBytes() + blockBytes > 2 * blockBytes) break;
      if (write(blocks.head().bytes) != blockBytes) return false;
      if (paced) nextWriteMs = qMax(nextWriteMs, now - 5) + 5;
      blocks.dequeue();
      ++sent;
    }
    return true;
  }
  QJsonObject metrics() const {
    return {{"queueMs", blocks.size() * 5}, {"peakQueueMs", peak * 5},
            {"droppedBlocks", dropped}, {"deliveredBlocks", sent}};
  }
private:
  struct Block { qint64 time; QByteArray bytes; };
  void discard() { blocks.dequeue(); ++dropped; }
  int blockBytes;
  QElapsedTimer clock;
  QByteArray tail;
  QQueue<Block> blocks;
  qsizetype peak = 0;
  qint64 nextWriteMs = 0;
  qint64 dropped = 0, sent = 0;
};
