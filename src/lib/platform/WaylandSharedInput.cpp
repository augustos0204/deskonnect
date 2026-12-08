// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "platform/WaylandSharedInput.h"

#include "base/EventQueue.h"
#include "deskflow/SharedInputEvent.h"
#include "deskflow/ipc/CoreIpc.h"
#include "deskflow/unix/AppUtilUnix.h"
#include "platform/EiComputer.h"
#include "platform/XDGPortalRegistry.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusReply>
#include <QDBusVariant>
#include <sys/socket.h>
#include <unistd.h>
#ifdef __linux__
#include <signal.h>
#include <sys/prctl.h>
#endif

namespace deskflow {
using namespace deskonnect::input;

WaylandSharedInput::WaylandSharedInput(IEventQueue *events, void *target) : m_events(events), m_target(target)
{
}

bool WaylandSharedInput::supported() const
{
  if (m_supported.has_value())
    return *m_supported;
#ifdef __linux__
  auto query = QDBusMessage::createMethodCall(
      "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", "org.freedesktop.DBus.Properties", "Get"
  );
  query << QStringLiteral("org.freedesktop.portal.InputCapture") << QStringLiteral("SupportedCapabilities");
  const QDBusReply<QDBusVariant> reply = QDBusConnection::sessionBus().call(query, QDBus::Block, 1000);
  constexpr uint keyboardAndPointer = 3;
  m_supported = reply.isValid() && (reply.value().variant().toUInt() & keyboardAndPointer) == keyboardAndPointer;
#else
  m_supported = false;
#endif
  return *m_supported;
}

WaylandSharedInput::~WaylandSharedInput()
{
  stop();
}

bool WaylandSharedInput::configure(int devices, bool localFocus)
{
  if (m_granted != devices) stop();
  m_granted = devices && supported() ? devices : 0;
  if (!m_granted || localFocus) {
    stop();
    return !devices || m_granted;
  }
  if (start())
    return true;
  m_granted = false;
  return false;
}

void WaylandSharedInput::focus(bool localFocus)
{
  if (localFocus)
    stop();
  else if (m_granted && capturing.load() && !start())
    fail();
}

bool WaylandSharedInput::start()
{
#ifdef __linux__
  if (m_socket >= 0)
    return true;
  int ends[2];
  if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, ends) < 0)
    return false;
  // The receiving EIS connection owns its event queue and GLib context.
  // Isolate it from the injecting connection and inherit only the private socket.
  m_process.setUnixProcessParameters(QProcess::UnixProcessFlag::CloseFileDescriptors);
  m_process.setStandardOutputFile(QProcess::nullDevice());
  m_process.setStandardErrorFile(QProcess::nullDevice());
  m_process.setChildProcessModifier([child = ends[1]] {
    if (dup2(child, STDIN_FILENO) < 0)
      _exit(1);
  });
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("DESKONNECT_CAPTURE_DEVICES", QString::number(m_granted));
  m_process.setProcessEnvironment(environment);
  m_process.start(QCoreApplication::applicationFilePath(), {"--wayland-client-input"});
  const bool started = m_process.waitForStarted();
  close(ends[1]);
  if (!started) {
    close(ends[0]);
    return false;
  }
  m_socket = ends[0];
  m_timer = m_events->newTimer(0.008, nullptr);
  m_events->addHandler(EventTypes::Timer, m_timer, [this](const Event &) { poll(); });
  return true;
#else
  return false;
#endif
}

void WaylandSharedInput::forward(Input input)
{
  m_events->dispatchEvent(Event(EventTypes::WaylandInputFrame, m_target, &input, Event::EventFlags::DontFreeData));
}

void WaylandSharedInput::releaseHeld()
{
  for (const auto &[key, release] : m_held)
    forward(release);
  m_held.clear();
}

void WaylandSharedInput::stop()
{
  if (m_timer) {
    m_events->removeHandler(EventTypes::Timer, m_timer);
    m_events->deleteTimer(m_timer);
    m_timer = nullptr;
  }
  if (m_socket >= 0) {
    close(m_socket);
    m_socket = -1;
    m_process.kill();
    m_process.waitForFinished();
  }
  releaseHeld();
}

void WaylandSharedInput::fail()
{
  m_granted = false;
  stop();
  capturing.store(false);
  ipcSendToClient("inputCaptureFailed", {});
}

void WaylandSharedInput::poll()
{
  if (!capturing.load()) {
    configure(false, false);
    return;
  }
  for (int i = 0; i < 128; ++i) {
    Input input{};
    const auto n = recv(m_socket, &input, sizeof(input), MSG_DONTWAIT);
    if (n < 0 && (errno == EAGAIN || errno == EINTR))
      return;
    if (n != sizeof(input) || input.kind > Repeat) {
      fail();
      return;
    }
    if (input.kind == Release) {
      releaseHeld();
      continue;
    }
    if (input.kind == KeyDown || input.kind == Press) {
      auto release = input;
      release.kind = input.kind == KeyDown ? KeyUp : Lift;
      m_held[{release.kind == KeyUp, input.button}] = release;
    } else if (input.kind == KeyUp || input.kind == Lift) {
      m_held.erase({input.kind == KeyUp, input.button});
    }
    forward(input);
  }
}

int runWaylandInputCapture()
{
#ifdef __linux__
  int type = 0;
  socklen_t typeLen = sizeof(type);
  if (getsockopt(STDIN_FILENO, SOL_SOCKET, SO_TYPE, &type, &typeLen) < 0 || type != SOCK_SEQPACKET)
    return 1;
  struct ucred peer{};
  socklen_t len = sizeof(peer);
  if (prctl(PR_SET_PDEATHSIG, SIGKILL) < 0 || getsockopt(STDIN_FILENO, SOL_SOCKET, SO_PEERCRED, &peer, &len) < 0 ||
      peer.uid != getuid() || peer.pid != getppid() || peer.pid <= 1)
    return 1;
  EventQueue events;
  AppUtilUnix util(&events);
  platform::setAppId();
  captureDevices.store(qEnvironmentVariableIsSet("DESKONNECT_CAPTURE_DEVICES") ? qEnvironmentVariableIntValue("DESKONNECT_CAPTURE_DEVICES") & Both : Both);
  EiComputer source(true, &events, true, true);
  const auto writeInput = [](const Input &input) {
    if (send(STDIN_FILENO, &input, sizeof(input), MSG_NOSIGNAL | MSG_DONTWAIT) != sizeof(input))
      _exit(1);
  };
  for (auto type : eventTypes)
    events.addHandler(type, source.getEventTarget(), [&](const Event &event) { writeInput(fromEvent(event)); });
  events.addHandler(EventTypes::WaylandInputReset, source.getEventTarget(), [&](const Event &) {
    writeInput({Release});
  });
  source.enable();
  return events.loop();
#else
  return 1;
#endif
}
} // namespace deskflow
