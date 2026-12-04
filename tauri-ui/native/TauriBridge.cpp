// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "TauriBridge.h"
#include "deskflow/ipc/LayoutChannel.h"
#include "common/PlatformInfo.h"
#include <QDateTime>
#include <QUuid>
#include <optional>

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
  QJsonObject remoteMap, pendingManager, receipts, managers, applying;
  std::optional<ServerConfig> candidate;
  QString reloadId;
  QJsonObject identities, connectedSince;
  qint64 startedAt = 0, localConnectedAt = 0;
  const auto localUser = qEnvironmentVariable(deskflow::platform::isWindows() ? "USERNAME" : "USER");
  const auto &shareKey = Settings::Gui::ShareLayoutUser;
  bool shareUser = Settings::value(shareKey).toBool();
  auto localIdentity = [&] {
    return QJsonObject{{"os", deskflow::platform::operatingSystem()}, {"hostname", QSysInfo::machineHostName()},
                       {"user", shareUser ? localUser : QString()}};
  };
  QTimer reloadRetry;
  reloadRetry.setInterval(3000);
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
    auto machines = identities;
    machines.insert(localName, localIdentity());
    const QJsonObject bounds{{"columns", config.columns()}, {"rows", config.rows()}};
    QJsonObject map{{"machines", machines}, {"since", connectedSince}, {"startedAt", startedAt},
                    {"bounds", bounds}, {"machineDetails", true}, {"revision", revision}, {"screens", screens}, {"external", config.useExternalConfig()},
                    {"clients", QJsonArray::fromStringList(connectedClients)}, {"receipts", receipts}, {"managers", managers}};
    if (server && core.isStarted()) {
      const auto wire = deskonnect::layout::encode(map);
      if (wire != lastPublished && core.sendLayout("layoutPublish", wire)) lastPublished = wire;
    }
    sendEvent("state", QJsonObject{
        {"process", QString::fromLatin1(process)}, {"connection", QString::fromLatin1(connection)},
        {"mode", core.mode() == Settings::CoreMode::Server ? "server" : "client"},
        {"machines", machines}, {"since", connectedSince}, {"startedAt", startedAt}, {"bounds", bounds},
        {"localConnectedAt", localConnectedAt}, {"localUser", localUser}, {"shareUser", shareUser}, {"name", localName}, {"remoteMap", remoteMap}, {"revision", revision}, {"pendingManager", pendingManager}, {"managers", managers},
        {"screens", screens}, {"externalConfig", config.useExternalConfig()},
        {"clients", core.isStarted() ? QJsonArray::fromStringList(connectedClients) : QJsonArray{}},
        {"host", Settings::value(Settings::Client::RemoteHost).toString()},
        {"port", Settings::value(Settings::Core::Port).toInt()},
        {"tls", Settings::value(Settings::Security::TlsEnabled).toBool()}
    });
  };
  auto receipt = [&](const QJsonObject &request, const QString &message, bool accepted) {
    receipts.insert(request.value("session").toString(), QJsonObject{
        {"id", request.value("id")}, {"message", message}, {"accepted", accepted}});
  };
  auto finishApply = [&](bool applied) {
    if (!candidate) return;
    reloadRetry.stop();
    auto &current = window.serverConfig();
    QString message;
    if (applied) {
      current = *candidate;
      Settings::save();
      message = QObject::tr("Disposição aplicada.");
    } else {
      message = current.save(Settings::serverConfigFile())
          ? QObject::tr("O core não aplicou a disposição. Tente novamente.")
          : QObject::tr("Falha ao restaurar o arquivo da disposição anterior.");
    }
    if (!applying.contains("session")) sendEvent(applied ? "moveResult" : "error", message);
    else if (connectedClients.contains(applying.value("peer").toString())) receipt(applying, message, applied);
    candidate.reset();
    applying = {};
    reloadId.clear();
  };
  QObject::connect(&reloadRetry, &QTimer::timeout, &app, [&] {
    if (candidate) core.sendLayout("layoutReload", reloadId);
  });
  auto applyMove = [&](const QJsonObject &move) {
    const bool remote = move.contains("session");
    auto &config = window.serverConfig();
    QString error;
    if ((core.processState() != ProcessState::Stopped && !core.isStarted()) ||
        candidate || move.value("revision").toString() != revision || !Settings::isWritable() ||
        config.useExternalConfig() || QApplication::activeModalWidget())
      error = QObject::tr("A mesa mudou ou está indisponível. Tente novamente.");
    else {
      auto proposed = config;
      error = proposed.moveComputer(move.value("source").toString(), move.value("anchor").toString(), move.value("side").toString());
      if (error.isEmpty()) {
        if (!proposed.save(Settings::serverConfigFile()))
          error = QObject::tr("Não foi possível salvar a disposição no servidor.");
        else {
          applying = move;
          candidate = proposed;
          if (core.isStarted()) {
            reloadId = QUuid::createUuid().toString(QUuid::WithoutBraces);
            if (core.sendLayout("layoutReload", reloadId)) reloadRetry.start();
            else finishApply(false);
          } else finishApply(true);
        }
      }
    }
    if (!error.isEmpty()) {
      if (remote) receipt(move, error, false);
      else sendEvent("error", error);
    }
  };
  QObject::connect(&core, &CoreProcess::processStateChanged, &app, [&](ProcessState state) {
    if (state == ProcessState::Started) startedAt = QDateTime::currentMSecsSinceEpoch();
    if (state == ProcessState::Stopped) {
      startedAt = 0;
      identities = {};
      connectedSince = {};
      finishApply(false);
      managers = {};
      receipts = {};
      connectedClients.clear();
      pendingManager = {};
      remoteMap = {};
      lastPublished.clear();
      revision.clear();
    }
    publish();
  });
  QObject::connect(&core, &CoreProcess::connectedClientsChanged, &app, [&](const QStringList &clients) {
    for (const auto &name : connectedClients) {
      if (!clients.contains(name)) {
        identities.remove(name);
        connectedSince.remove(name);
      }
    }
    for (const auto &name : clients)
      if (!connectedSince.contains(name)) connectedSince.insert(name, QDateTime::currentMSecsSinceEpoch());
    connectedClients = clients;
    if (!clients.contains(pendingManager.value("peer").toString())) pendingManager = {};
    publish();
  });
  QObject::connect(&core, &CoreProcess::connectionStateChanged, &app, [&](auto state) {
    if (state != deskflow::core::ConnectionState::Connected) {
      remoteMap = {};
      localConnectedAt = 0;
    } else if (!localConnectedAt) localConnectedAt = QDateTime::currentMSecsSinceEpoch();
    publish();
  });
  QObject::connect(&core, &CoreProcess::layoutChannelReady, &app, [&] { lastPublished.clear(); core.sendLayout("layoutIdentity", deskonnect::layout::encode(localIdentity())); publish(); });
  QObject::connect(&approvalDeadline, &QTimer::timeout, &app, [&] {
    if (!pendingManager.isEmpty()) {
      receipt(pendingManager, QObject::tr("Pedido expirado. Tente novamente."), false);
      pendingManager = {};
      publish();
    }
  });
  QObject::connect(&core, &CoreProcess::layoutMessage, &app, [&](const QString &command, const QString &wire) {
    auto data = deskonnect::layout::decode(wire);
    if (command == "remoteLayout" && core.mode() == Settings::CoreMode::Client &&
        core.connectionState() == deskflow::core::ConnectionState::Connected) {
      remoteMap = data;
      if (data.value("sentAt").isDouble())
        remoteMap.insert("clockOffset", QDateTime::currentMSecsSinceEpoch() - data.value("sentAt").toInteger());
    } else if (core.mode() == Settings::CoreMode::Server) {
      const auto session = data.value("session").toString();
      const auto peer = data.value("peer").toString();
      if (command == "layoutDetails" && connectedClients.contains(peer)) {
        data.remove("peer");
        identities.insert(peer, data);
      } else if (command == "layoutReloaded" && candidate && data.value("id") == reloadId)
        finishApply(data.value("applied").toBool());
      else if (command == "layoutPeerLeft") {
        managers.remove(session);
        receipts.remove(session);
        if (pendingManager.value("session") == session) pendingManager = {};
      } else if (command == "requestedLayout" && connectedClients.contains(peer) &&
                 !QUuid(session).isNull() && !QUuid(data.value("id").toString()).isNull()) {
        if (data.value("action") == "requestManager") {
          if (!pendingManager.isEmpty() || window.serverConfig().useExternalConfig())
            receipt(data, QObject::tr("Autorização indisponível. Tente novamente."), false);
          else {
            pendingManager = data;
            approvalDeadline.start(45000);
          }
        } else if (data.value("action") == "moveScreen" && managers.value(session) == peer)
          applyMove(data);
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
    if (candidate && (action == "topology" || action == "settings" || action == "advanced" || action == "restart")) {
      sendEvent("error", QObject::tr("Aguarde a aplicação da disposição atual."));
      return;
    }
    if (action == "shareUser") {
      shareUser = request.value("enabled").toBool();
      Settings::setValue(shareKey, shareUser);
      Settings::save(false);
      core.sendLayout("layoutIdentity", deskonnect::layout::encode(localIdentity()));
    } else if (action == "requestManager" || action == "moveScreen") {
      if (core.mode() == Settings::CoreMode::Client) {
        const bool allowed = action == "requestManager" ? remoteMap.value("canRequestManager").toBool() :
            remoteMap.value("editable").toBool() && remoteMap.contains("canRequestManager") &&
            remoteMap.value("revision") == request.value("revision");
        if (!allowed || !core.sendLayout("layoutMove", deskonnect::layout::encode(request)))
          sendEvent("error", QObject::tr("Edição remota indisponível. Confira a conexão."));
      } else if (core.mode() == Settings::CoreMode::Server && action == "moveScreen") {
        applyMove(request);
      }
    } else if (action == "decideManager" && core.mode() == Settings::CoreMode::Server) {
      if (pendingManager.isEmpty() || request.value("id") != pendingManager.value("id")) return;
      const auto asked = std::exchange(pendingManager, {});
      approvalDeadline.stop();
      const bool allow = request.value("accept").toBool() && connectedClients.contains(asked.value("peer").toString()) &&
                         !window.serverConfig().useExternalConfig();
      if (allow) managers.insert(asked.value("session").toString(), asked.value("peer"));
      receipt(asked, allow ? QObject::tr("Permissão concedida para esta conexão.") : QObject::tr("O servidor recusou a permissão."), allow);
    } else if (action == "revokeManager" && core.mode() == Settings::CoreMode::Server) {
      managers.remove(request.value("session").toString());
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
