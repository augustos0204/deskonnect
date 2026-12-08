// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "deskflow/SharedInput.h"

#include <QProcess>
#include <map>
#include <optional>

class EventQueueTimer;
class IEventQueue;

namespace deskflow {
int runWaylandInputCapture();

class WaylandSharedInput
{
public:
  WaylandSharedInput(IEventQueue *events, void *target);
  ~WaylandSharedInput();
  bool supported() const;
  bool configure(int devices, bool localFocus);
  void focus(bool localFocus);

private:
  bool start();
  void stop();
  void poll();
  void fail();
  void releaseHeld();
  void forward(deskonnect::input::Input input);

  IEventQueue *m_events;
  void *m_target;
  EventQueueTimer *m_timer = nullptr;
  QProcess m_process;
  int m_socket = -1;
  int m_granted = 0;
  mutable std::optional<bool> m_supported;
  std::map<std::pair<bool, uint16_t>, deskonnect::input::Input> m_held;
};
} // namespace deskflow
