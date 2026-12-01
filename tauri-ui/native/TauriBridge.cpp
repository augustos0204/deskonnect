// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "TauriBridge.h"
#include "TrayStatus.h"

#include "gui/MainWindow.h"
#include "gui/widgets/LogDock.h"
#include "net/NetworkAddress.h"
#include "net/SocketException.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaEnum>
#include <QRadioButton>
#include <QScreen>
#include <QPainter>
#include <QMenu>
#include <QTimer>
#include <cstdio>

#ifdef Q_OS_WIN
#include <QLocalServer>
#include <QLocalSocket>
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <poll.h>
#include <unistd.h>
#endif

#ifdef Q_OS_MACOS
bool checkMacAssistiveDevices();
#endif

namespace {

void sendEvent(const QString &type, const QJsonValue &value)
{
  const auto line = QJsonDocument(QJsonObject{{"type", type}, {"value", value}}).toJson(QJsonDocument::Compact) + '\n';
  std::fwrite(line.constData(), 1, static_cast<size_t>(line.size()), stdout);
  std::fflush(stdout);
}

// Read only available bytes. EOF means the owning Tauri process closed or crashed.
bool readCommands(QByteArray &buffer)
{
  char bytes[4096];
#ifdef Q_OS_WIN
  const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
  DWORD available = 0;
  if (!PeekNamedPipe(input, nullptr, 0, nullptr, &available, nullptr))
    return false;
  if (available == 0)
    return true;
  DWORD received = 0;
  if (!ReadFile(input, bytes, sizeof(bytes), &received, nullptr) || received == 0)
    return false;
#else
  pollfd descriptor{STDIN_FILENO, POLLIN, 0};
  const int ready = poll(&descriptor, 1, 0);
  if (ready < 0)
    return errno == EINTR;
  if (ready == 0)
    return true;
  const auto received = read(STDIN_FILENO, bytes, sizeof(bytes));
  if (received <= 0)
    return received < 0 && errno == EINTR;
#endif
  buffer.append(bytes, static_cast<qsizetype>(received));
  return buffer.size() <= 65536;
}

bool validHost(const QString &host)
{
  if (host.isEmpty() || host.size() > 253)
    return false;
  if (!QHostAddress(host).isNull())
    return true;
  static const QRegularExpression hostname(
      QStringLiteral(R"(^(?:[A-Za-z0-9_](?:[A-Za-z0-9_-]{0,61}[A-Za-z0-9_])?\.)*[A-Za-z0-9_](?:[A-Za-z0-9_-]{0,61}[A-Za-z0-9_])?\.?$)")
  );
  return hostname.match(host).hasMatch();
}

bool validDestinations(const QString &value, int port)
{
  const auto hosts = value.split(',', Qt::SkipEmptyParts);
  if (hosts.isEmpty() || value.size() > 4096)
    return false;
  for (const auto &endpoint : hosts) {
    try {
      const NetworkAddress address(endpoint.trimmed().toStdString(), port);
      if (!validHost(QString::fromStdString(address.getHostname())))
        return false;
    } catch (const SocketAddressException &) {
      return false;
    }
  }
  return true;
}

} // namespace

int TauriBridge::run(QApplication &app, MainWindow &window)
{
  using deskflow::core::ProcessState;
  using deskflow::gui::CoreProcess;
#ifndef Q_OS_WIN
  // The owner can exit while the controller is still draining the session.
  std::signal(SIGPIPE, SIG_IGN);
#endif
  auto &core = window.m_coreProcess;
  app.setQuitOnLastWindowClosed(false);
  window.m_trayIconManagedByBridge = true;
  auto *tray = window.m_trayIcon;
  QObject::disconnect(tray, &QSystemTrayIcon::activated, &window, &MainWindow::trayIconActivated);
  auto showPanel = [tray] {
    auto anchor = tray->geometry();
    if (anchor.isEmpty())
      anchor = QRect(QCursor::pos(), QSize(1, 1));
    const auto *screen = QGuiApplication::screenAt(anchor.center());
    if (screen) {
      const auto area = screen->availableGeometry();
      sendEvent("anchor", QJsonObject{{"x", anchor.center().x()}, {"top", anchor.top()}, {"bottom", anchor.bottom()},
                                      {"left", area.left()}, {"right", area.right()},
                                      {"minY", area.top()}, {"maxY", area.bottom()}});
    }
    sendEvent("window", "show");
  };
#ifdef Q_OS_WIN
  // Opening Deskonnect again activates the existing tray panel.
  auto *server = window.m_guiDupeChecker;
  QObject::disconnect(server, &QLocalServer::newConnection, &window, &MainWindow::showAndActivate);
  QObject::connect(server, &QLocalServer::newConnection, &window, [server, showPanel] {
    while (auto *connection = server->nextPendingConnection())
      connection->deleteLater();
    showPanel();
  });
#endif
  bool quitting = false;
  auto quitDesktop = [&] {
    if (quitting)
      return;
    quitting = true;
    core.cleanup();
    sendEvent("window", "quit");
    app.exit(0);
  };
  auto *menu = new QMenu(&window);
  menu->addAction(QStringLiteral("Abrir Deskonnect"), &app, showPanel);
  menu->addAction(QStringLiteral("Sair do Deskonnect"), &app, quitDesktop);
#ifdef Q_OS_MACOS
  tray->setContextMenu(nullptr); // A status item with a menu consumes the primary click on macOS.
#else
  tray->setContextMenu(menu);
#endif
  QObject::connect(tray, &QSystemTrayIcon::activated, &app, [=](QSystemTrayIcon::ActivationReason reason) {
#ifdef Q_OS_MACOS
    if (reason == QSystemTrayIcon::Context)
      menu->popup(QCursor::pos());
#endif
    if (reason == QSystemTrayIcon::Trigger)
      showPanel();
  });
  using deskflow::core::ConnectionState;
  QStringList connectedClients;
  bool failed = false;
  bool retrying = false;
  int frame = 0;
  QTimer animation;
  animation.setInterval(120);
  auto updateIcon = [&] {
    using deskonnect::TrayStatus;
    const auto status = deskonnect::trayStatus(core.processState(), core.connectionState(), !connectedClients.isEmpty(),
                                             failed, retrying);
    const bool pending = status == TrayStatus::Connecting;
    if (pending && !animation.isActive())
      animation.start();
    else if (!pending)
      animation.stop();
    QPixmap image(48, 48);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
#ifdef Q_OS_MACOS
    QColor ink(Qt::black);
#else
    QColor ink("#65dbc9");
#endif
    painter.setPen(QPen(ink, 3));
    painter.drawRoundedRect(QRectF(3, 5, 35, 25), 4, 4);
    painter.drawLine(9, 36, 19, 36);
    painter.setPen(QPen(ink, 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    QString label;
    if (pending) {
      painter.drawArc(QRectF(27, 29, 16, 16), -frame * 30 * 16, 235 * 16);
      label = QStringLiteral("Conectando");
    } else if (status == TrayStatus::Connected) {
      painter.drawLine(25, 36, 31, 42);
      painter.drawLine(31, 42, 44, 29);
      label = QStringLiteral("Conectado");
    } else if (status == TrayStatus::Error) {
      painter.drawLine(29, 32, 41, 44);
      painter.drawLine(41, 32, 29, 44);
      label = QStringLiteral("Erro de conexão");
    } else if (status == TrayStatus::Waiting) {
      painter.drawEllipse(QRectF(29, 32, 12, 12));
      label = QStringLiteral("Aguardando clientes");
    } else {
      painter.drawLine(27, 38, 43, 38);
      label = QStringLiteral("Desconectado");
    }
    painter.end();
    QIcon icon(image);
#ifdef Q_OS_MACOS
    icon.setIsMask(true);
#endif
    tray->setIcon(icon);
    tray->setToolTip(QStringLiteral("Deskonnect · ") + label);
  };
  QObject::connect(&animation, &QTimer::timeout, &app, [&] {
    frame = (frame + 1) % 12;
    updateIcon();
  });
  bool trayAvailable = QSystemTrayIcon::isSystemTrayAvailable();
  auto publish = [&] {
    const auto process = QMetaEnum::fromType<ProcessState>().valueToKey(static_cast<int>(core.processState()));
    const auto connection = QMetaEnum::fromType<deskflow::core::ConnectionState>().valueToKey(
        static_cast<int>(core.connectionState())
    );
    updateIcon();
    sendEvent("state", QJsonObject{
        {"process", QString::fromLatin1(process)}, {"connection", QString::fromLatin1(connection)},
        {"mode", core.mode() == Settings::CoreMode::Server ? "server" : "client"},
        {"name", Settings::value(Settings::Core::ComputerName).toString()},
        {"clients", core.isStarted() ? QJsonArray::fromStringList(connectedClients) : QJsonArray{}},
        {"host", Settings::value(Settings::Client::RemoteHost).toString()},
        {"port", Settings::value(Settings::Core::Port).toInt()},
        {"tls", Settings::value(Settings::Security::TlsEnabled).toBool()},
        {"closeToTray", trayAvailable}
    });
  };
  QObject::connect(&core, &CoreProcess::processStateChanged, &app, [&](ProcessState state) {
    if (state == ProcessState::Starting || state == ProcessState::Stopping)
      failed = false;
    if (state == ProcessState::Stopped) {
      connectedClients.clear();
      retrying = false;
    }
    publish();
  });
  QObject::connect(&core, &CoreProcess::connectedClientsChanged, &app, [&](const QStringList &clients) {
    connectedClients = clients;
    publish();
  });
  QObject::connect(&core, &CoreProcess::connectionStateChanged, &app, [&](ConnectionState state) {
    retrying = false;
    if (state == ConnectionState::Connected || state == ConnectionState::Listening)
      failed = false;
    publish();
  });
  QObject::connect(&core, &CoreProcess::retryIn, &app, [&](int) { retrying = true; updateIcon(); });
  QObject::connect(&core, &CoreProcess::connectionRefused, &app, [&] { failed = true; retrying = false; updateIcon(); });
  QObject::connect(&core, &CoreProcess::logLine, &app, [](const QString &line) { sendEvent("log", line); });
  QObject::connect(&core, &CoreProcess::error, &app, [&](CoreProcess::Error error) {
    failed = true;
    retrying = false;
    updateIcon();
    sendEvent("error", error == CoreProcess::Error::UnexpectedExit ? QObject::tr("The core exited unexpectedly. Check the activity log.")
                                                                 : QObject::tr("The core could not start. Check the activity log and the selected settings."));
  });

  auto startSession = [&] {
#ifdef Q_OS_MACOS
    if (!checkMacAssistiveDevices()) {
      failed = true;
      updateIcon();
      sendEvent("error", QObject::tr("Allow Deskonnect in macOS Accessibility settings to start a session."));
      return;
    }
#endif
    window.startCore();
  };
  auto dispatch = [&](const QJsonObject &request) {
    const auto action = request.value("action").toString();
    if (action == "start") {
      if (core.processState() != ProcessState::Stopped) {
        sendEvent("error", QObject::tr("Stop the current session first."));
        return;
      }
      const auto role = request.value("mode").toString();
      const auto host = request.value("host").toString().trimmed();
      const int port = request.value("port").toInt();
      if ((role != "server" && role != "client") || port < 1 || port > 65535 || (role == "client" && !validDestinations(host, port))) {
        sendEvent("error", QObject::tr("Enter a valid host and port."));
        return;
      }
      auto *radio = window.findChild<QRadioButton *>(role == "server" ? "rbModeServer" : "rbModeClient");
      auto *hostInput = window.findChild<QComboBox *>("cbHostname");
      if (!radio || !hostInput) {
        sendEvent("error", QObject::tr("Deskflow session controls could not be found."));
        return;
      }
      radio->setChecked(true);
      if (role == "client")
        hostInput->setEditText(host);
      Settings::setValue(Settings::Core::Port, port);
      Settings::save();
      startSession();
    } else if (action == "stop") {
      window.stopCore();
    } else if (action == "restart") {
      if (core.isStarted())
        window.resetCore();
    } else if (action == "settings") {
      window.openSettings();
    } else if (action == "topology") {
      window.showConfigureServer({});
    } else if (action == "clientOptions") {
      window.showConfigureClient();
    } else if (action == "fingerprint") {
      window.showMyFingerprint();
    } else if (action == "activity") {
      window.m_logDock->setFloating(true);
      window.m_logDock->resize(720, 440);
      window.m_logDock->raise();
      window.m_logDock->activateWindow();
    } else if (action == "advanced") {
      window.showAndActivate();
    } else if (action == "help") {
      window.showHelpViewer();
    } else {
      sendEvent("error", QObject::tr("Unknown desktop command."));
      return;
    }
    publish();
  };

  QString activeCommand;
  QByteArray pending;
  QTimer timer;
  QObject::connect(&timer, &QTimer::timeout, &app, [&] {
#ifndef Q_OS_WIN
    if (getppid() == 1) {
      quitDesktop();
      return;
    }
#endif
    if (!readCommands(pending)) {
      quitDesktop();
      return;
    }
    qsizetype end;
    while ((end = pending.indexOf('\n')) >= 0) {
      const auto request = QJsonDocument::fromJson(pending.first(end));
      pending.remove(0, end + 1);
      if (request.isObject()) {
        // Native dialogs can run a nested Qt loop. Keep polling for EOF while one is open.
        QTimer::singleShot(0, &window, [&, command = request.object()] {
          if (quitting)
            return;
          if (command.value("action") == "quit") {
            quitDesktop();
            return;
          }
          const auto action = command.value("action").toString();
          if (action == "snapshot") {
            publish();
            return;
          }
          // Editors use a nested Qt event loop. Stopping a running session is safe
          // while editing, but never re-enter a start/stop already in progress.
          if (action == "stop" && activeCommand == "topology" && core.isStarted()) {
            window.stopCore();
            publish();
            return;
          }
          if (auto *dialog = QApplication::activeModalWidget()) {
            dialog->raise();
            dialog->activateWindow();
            return;
          }
          if (!activeCommand.isEmpty()) {
            sendEvent("error", QObject::tr("The previous command is still running."));
            return;
          }
          activeCommand = action;
          dispatch(command);
          activeCommand.clear();
        });
      }
    }
  });
  QTimer trayMonitor;
  QObject::connect(&trayMonitor, &QTimer::timeout, &app, [&] {
    const bool available = QSystemTrayIcon::isSystemTrayAvailable();
    if (available != trayAvailable) {
      trayAvailable = available;
      publish();
    }
  });
  trayMonitor.start(2000);
  timer.start(75);
  publish();
  if (Settings::value(Settings::Gui::AutoStartCore).toBool())
    QTimer::singleShot(0, &window, startSession);
  const int status = app.exec();
  timer.stop();
  trayMonitor.stop();
  animation.stop();
  QObject::disconnect(&core, nullptr, &app, nullptr);
  if (!quitting) {
    core.cleanup();
    sendEvent("window", "quit");
  }
  return status;
}
