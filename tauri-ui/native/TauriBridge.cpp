// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "TauriBridge.h"
#include "deskflow/ipc/LayoutChannel.h"
#include <QUuid>
#include <QSettings>

#include "gui/MainWindow.h"
#include "gui/widgets/LogDock.h"
#include "net/NetworkAddress.h"
#include "net/SocketException.h"

#include <QApplication>
#include <QComboBox>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaEnum>
#include <QRadioButton>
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
  window.m_trayIcon->hide();
#ifdef Q_OS_WIN
  // Opening Deskonnect again activates the existing desktop window.
  auto *server = window.m_guiDupeChecker;
  QObject::disconnect(server, &QLocalServer::newConnection, &window, &MainWindow::showAndActivate);
  QObject::connect(server, &QLocalServer::newConnection, &window, [server] {
    while (auto *connection = server->nextPendingConnection())
      connection->deleteLater();
    sendEvent("window", "show");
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
  QStringList connectedClients;
  QJsonObject remoteMap, pendingMove, receipts;
  QTimer approvalDeadline;
  approvalDeadline.setSingleShot(true);
  QString revision, lastPublished;
  QJsonArray previousScreens;
  bool previousExternal = false;
  auto publish = [&] {
    const auto process = QMetaEnum::fromType<ProcessState>().valueToKey(static_cast<int>(core.processState()));
    const auto connection = QMetaEnum::fromType<deskflow::core::ConnectionState>().valueToKey(
        static_cast<int>(core.connectionState())
    );
    QJsonArray screens;
    const auto localName = Settings::value(Settings::Core::ComputerName).toString();
    const ServerConfig &config = window.serverConfig();
    if (core.mode() == Settings::CoreMode::Server && !config.useExternalConfig() && config.columns() > 0) {
      const auto &computers = config.computers();
      for (qsizetype i = 0; i < computers.size(); ++i) {
        const auto &computer = computers.at(i);
        if (!computer.isNull())
          screens.append(QJsonObject{{"name", computer.name()}, {"column", int(i % config.columns())},
                                     {"row", int(i / config.columns())}, {"local", computer.name() == localName}});
      }
    }
    const bool server = core.mode() == Settings::CoreMode::Server;
    if (revision.isEmpty() || previousScreens != screens || previousExternal != config.useExternalConfig()) {
      revision = QUuid::createUuid().toString(QUuid::WithoutBraces);
      previousScreens = screens;
      previousExternal = config.useExternalConfig();
    }
    QJsonObject map{{"revision", revision}, {"screens", screens}, {"external", config.useExternalConfig()},
                    {"clients", QJsonArray::fromStringList(connectedClients)}, {"receipts", receipts}};
    if (server && core.isStarted()) {
      const auto wire = deskonnect::layout::encode(map);
      if (wire != lastPublished && core.sendLayout("layoutPublish", wire)) lastPublished = wire;
    }
    sendEvent("state", QJsonObject{
        {"process", QString::fromLatin1(process)}, {"connection", QString::fromLatin1(connection)},
        {"mode", core.mode() == Settings::CoreMode::Server ? "server" : "client"},
        {"name", localName}, {"remoteMap", remoteMap}, {"revision", revision}, {"pendingMove", pendingMove},
        {"screens", screens}, {"externalConfig", config.useExternalConfig()},
        {"clients", core.isStarted() ? QJsonArray::fromStringList(connectedClients) : QJsonArray{}},
        {"host", Settings::value(Settings::Client::RemoteHost).toString()},
        {"port", Settings::value(Settings::Core::Port).toInt()},
        {"tls", Settings::value(Settings::Security::TlsEnabled).toBool()}
    });
  };
  QObject::connect(&core, &CoreProcess::processStateChanged, &app, [&](ProcessState state) {
    if (state == ProcessState::Stopped) {
      connectedClients.clear();
      pendingMove = {};
      remoteMap = {};
      lastPublished.clear();
      revision.clear();
    }
    publish();
  });
  QObject::connect(&core, &CoreProcess::connectedClientsChanged, &app, [&](const QStringList &clients) {
    connectedClients = clients;
    if (!clients.contains(pendingMove.value("peer").toString())) pendingMove = {};
    publish();
  });
  QObject::connect(&core, &CoreProcess::connectionStateChanged, &app, [&](auto state) {
    if (state != deskflow::core::ConnectionState::Connected) remoteMap = {};
    publish();
  });
  QObject::connect(&core, &CoreProcess::layoutChannelReady, &app, [&] { lastPublished.clear(); publish(); });
  auto receipt = [&](const QJsonObject &move, const QString &message, bool accepted) {
    receipts.insert(move.value("peer").toString(), QJsonObject{
        {"id", move.value("id")}, {"message", message}, {"accepted", accepted}});
  };
  QObject::connect(&approvalDeadline, &QTimer::timeout, &app, [&] {
    if (!pendingMove.isEmpty()) {
      receipt(pendingMove, QObject::tr("Pedido expirado. Tente novamente."), false);
      pendingMove = {};
      publish();
    }
  });
  QObject::connect(&core, &CoreProcess::layoutMessage, &app, [&](const QString &command, const QString &wire) {
    auto data = deskonnect::layout::decode(wire);
    if (command == "remoteLayout" && core.mode() == Settings::CoreMode::Client &&
        core.connectionState() == deskflow::core::ConnectionState::Connected) {
      remoteMap = data;
    } else if (command == "requestedLayout" && core.mode() == Settings::CoreMode::Server &&
               connectedClients.contains(data.value("peer").toString())) {
      if (QUuid(data.value("id").toString()).isNull()) return;
      if (!pendingMove.isEmpty() || data.value("revision").toString() != revision || QApplication::activeModalWidget())
        receipt(data, QObject::tr("Mesa ocupada ou alterada. Tente novamente."), false);
      else {
        pendingMove = data;
        approvalDeadline.start(45000);
      }
    }
    publish();
  });
  QObject::connect(&core, &CoreProcess::logLine, &app, [](const QString &line) { sendEvent("log", line); });
  QObject::connect(&core, &CoreProcess::error, &app, [&](CoreProcess::Error error) {
    sendEvent("error", error == CoreProcess::Error::UnexpectedExit ? QObject::tr("The core exited unexpectedly. Check the activity log.")
                                                                 : QObject::tr("The core could not start. Check the activity log and the selected settings."));
  });

  auto startSession = [&] {
#ifdef Q_OS_MACOS
    if (!checkMacAssistiveDevices()) {
      sendEvent("error", QObject::tr("Allow Deskonnect in macOS Accessibility settings to start a session."));
      return;
    }
#endif
    window.startCore();
  };
  auto dispatch = [&](const QJsonObject &request) {
    const auto action = request.value("action").toString();
    if (action == "moveScreen" || action == "decideMove") {
      auto move = request;
      if (action == "decideMove") {
        if (pendingMove.isEmpty() || request.value("id") != pendingMove.value("id")) return;
        move = std::exchange(pendingMove, {});
        if (!request.value("accept").toBool()) {
          receipt(move, QObject::tr("O servidor recusou a mudança."), false);
          publish();
          return;
        }
      }
      if (core.mode() == Settings::CoreMode::Client) {
        if (action != "moveScreen" || !remoteMap.value("editable").toBool() ||
            remoteMap.value("revision") != move.value("revision") ||
            !core.sendLayout("layoutMove", deskonnect::layout::encode(move)))
          sendEvent("error", QObject::tr("Edição remota indisponível. Confira a conexão."));
        return;
      }
      QString error;
      auto &config = window.serverConfig();
      if (core.mode() != Settings::CoreMode::Server || move.value("revision").toString() != revision || !Settings::isWritable() ||
          (action == "decideMove" && !connectedClients.contains(move.value("peer").toString())))
        error = QObject::tr("A mesa mudou ou está indisponível. Tente novamente.");
      else {
        const auto original = config;
        error = config.moveComputer(move.value("source").toString(), move.value("anchor").toString(), move.value("side").toString());
        if (error.isEmpty()) {
          Settings::save();
          QSettings stored(Settings::settingsFile(), QSettings::IniFormat);
          stored.sync();
          if (stored.status() != QSettings::NoError || !config.save(Settings::serverConfigFile())) {
            config = original;
            Settings::save();
            error = QObject::tr("Não foi possível salvar a disposição no servidor.");
          }
        }
      }
      if (action == "decideMove") receipt(move, error.isEmpty() ? QObject::tr("Disposição confirmada pelo servidor.") : error, error.isEmpty());
      if (!error.isEmpty()) sendEvent("error", error);
      else {
        if (action == "moveScreen") sendEvent("moveResult", QObject::tr("Disposição salva no servidor."));
        if (core.isStarted()) window.resetCore();
      }
    } else if (action == "start") {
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
  timer.start(75);
  publish();
  if (Settings::value(Settings::Gui::AutoStartCore).toBool())
    QTimer::singleShot(0, &window, startSession);
  const int status = app.exec();
  timer.stop();
  QObject::disconnect(&core, nullptr, &app, nullptr);
  if (!quitting) {
    core.cleanup();
    sendEvent("window", "quit");
  }
  return status;
}
