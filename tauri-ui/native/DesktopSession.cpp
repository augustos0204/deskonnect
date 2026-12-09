// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "DesktopSession.h"
#include "audio/AudioSession.h"
#include "deskflow/ipc/LayoutChannel.h"
#include "common/PlatformInfo.h"
#include "common/LogLevel.h"
#include "common/I18N.h"
#include <QFileInfo>
#include <QSignalBlocker>
#include <QDateTime>
#include <QUuid>
#include <optional>

#include "gui/core/CoreProcess.h"
#include "gui/Diagnostic.h"
#include "gui/Logger.h"
#ifdef Q_OS_LINUX
#include <QDBusConnectionInterface>
#endif
#include "common/ExitCodes.h"
#include "gui/TlsUtility.h"
#include "net/FingerprintDatabase.h"
#include "net/NetworkAddress.h"
#include "net/SocketException.h"

#include <QCoreApplication>
#include <QLocalServer>
#include <QLocalSocket>
#include <QSharedMemory>
#include <QRegularExpression>
#include <QSysInfo>
#include <mutex>
#include <vector>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaEnum>
#include <QTimer>
#include <cstdio>

#ifdef Q_OS_MACOS
#include <ApplicationServices/ApplicationServices.h>
#endif

namespace {
std::mutex queueMutex;
std::vector<QByteArray> commands;
QTimer *wakeSession = nullptr; // Guarded by queueMutex.
thread_local DesktopEvent receiveEvent = nullptr;
thread_local void *eventContext = nullptr;

void sendEvent(const QString &type, const QJsonValue &value)
{
  const auto bytes = QJsonDocument(QJsonObject{{"type", type}, {"value", value}}).toJson(QJsonDocument::Compact);
  receiveEvent(eventContext, bytes.constData(), bytes.size());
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

const QStringList clientKeys{
    Settings::Client::DynamicConnectionRetry, Settings::Client::LanguageSync, Settings::Client::InvertXScroll,
    Settings::Client::InvertYScroll, Settings::Client::XScrollScale, Settings::Client::YScrollScale
};

QJsonObject clientOptions(bool defaults)
{
  QJsonObject result;
  for (const auto &key : clientKeys) {
    const auto value = defaults ? Settings::defaultValue(key) : Settings::value(key);
    if (key == Settings::Client::XScrollScale || key == Settings::Client::YScrollScale)
      result.insert(key, value.toDouble());
    else result.insert(key, value.toBool());
  }
  return result;
}

QJsonObject configSource()
{
  return {{"external", Settings::value(Settings::Server::ExternalConfig).toBool()},
          {"file", Settings::value(Settings::Server::ExternalConfigFile).toString()}};
}

QJsonObject networkOptions()
{
  return {{"port", Settings::value(Settings::Core::Port).toInt()},
          {"address", Settings::value(Settings::Core::Interface).toString()},
          {"tls", Settings::value(Settings::Security::TlsEnabled).toBool()},
          {"checkPeers", Settings::value(Settings::Security::CheckPeers).toBool()},
          {"certificate", Settings::value(Settings::Security::Certificate).toString()},
          {"keySize", Settings::value(Settings::Security::KeySize).toInt()}};
}

bool supportsService()
{
  return deskflow::platform::isWindows() && !Settings::isPortableMode();
}

QJsonObject applicationOptions()
{
  QJsonObject options{{"language", I18N::currentLanguage()}, {"closeToTray", Settings::value(Settings::Gui::CloseToTray).toBool()}};
  for (const auto &key : {Settings::Core::PreventSleep, Settings::Core::EnableEnterCommand, Settings::Core::EnableExitCommand})
    options.insert(key, Settings::value(key).toBool());
  for (const auto &key : {Settings::Core::ComputerEnterCommand, Settings::Core::ComputerExitCommand})
    options.insert(key, Settings::value(key).toString());
  if (supportsService()) {
    options.insert("service", Settings::value(Settings::Core::ProcessMode).value<Settings::ProcessMode>() == Settings::ProcessMode::Service);
    options.insert("elevate", Settings::value(Settings::Daemon::Elevate).toBool());
  }
  return options;
}

QJsonObject controllerLanguages()
{
  QJsonObject languages;
  for (const auto &name : I18N::detectedLanguages()) languages.insert(I18N::nativeTo639Name(name), name);
  if (!languages.contains(I18N::currentLanguage())) languages.insert(I18N::currentLanguage(), I18N::currentLanguage());
  return languages;
}

QJsonObject diagnosticOptions()
{
  return {{"level", Settings::logLevelText()}, {"file", Settings::value(Settings::Log::File).toString()},
          {"toFile", Settings::value(Settings::Log::ToFile).toBool()},
          {"verboseGui", Settings::value(Settings::Log::GuiDebug).toBool()}};
}

bool saveClientOptions(const QJsonObject &options)
{
  if (!Settings::isWritable() || options.size() != clientKeys.size()) return false;
  for (const auto &key : clientKeys) {
    const auto value = options.value(key);
    if (key == Settings::Client::XScrollScale || key == Settings::Client::YScrollScale) {
      if (!value.isDouble() || value.toDouble() < 0.1 || value.toDouble() > 10) return false;
    } else if (!value.isBool()) return false;
  }
  for (const auto &key : clientKeys) Settings::setValue(key, options.value(key).toVariant());
  Settings::save(false);
  return true;
}

} // namespace

extern "C" int deskonnect_session_submit(const char *bytes, size_t size)
{
  if (!bytes || size > 1024 * 1024) return 0;
  std::lock_guard lock(queueMutex);
  if (commands.size() >= 256) return 0;
  const bool wake = commands.empty();
  commands.emplace_back(bytes, qsizetype(size));
  if (wake && wakeSession) QMetaObject::invokeMethod(wakeSession, "start", Qt::QueuedConnection);
  return 1;
}

extern "C" int deskonnect_session_run(const char *executable, int resetProfile, DesktopEvent emitEvent, void *context)
{
  using deskflow::core::ProcessState;
  using deskflow::gui::CoreProcess;
  if (!executable || !emitEvent) return s_exitArgs;
  receiveEvent = emitEvent;
  eventContext = context;
  int argc = 1;
  QByteArray program(executable);
  char *argv[] = {program.data(), nullptr};
  QCoreApplication app(argc, argv);
  app.setApplicationName(kAppName);
  app.setOrganizationName(kAppName);
  QSharedMemory singleInstance(QString::fromLatin1(kGuiIpcName));
  if (singleInstance.attach()) singleInstance.detach();
  if (!singleInstance.create(1)) {
    QLocalSocket socket;
    socket.connectToServer(QString::fromLatin1(kGuiIpcName));
    socket.waitForConnected(1000);
    return s_exitDuplicate;
  }
  if (resetProfile) deskflow::gui::diagnostic::clearSettings(false);
  auto *logger = deskflow::gui::Logger::instance();
  logger->reserveStdoutForIpc();
  QObject::connect(logger, &deskflow::gui::Logger::newLine, &app, [](const QString &line) { sendEvent("log", line); });
  const auto previousHandler = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext &, const QString &line) {
    deskflow::gui::Logger::instance()->handleMessage(type, {}, line);
  });
  ServerConfig profile;
  CoreProcess core(profile);
  auto loadRole = [&] {
    core.setMode(Settings::value(Settings::Core::CoreMode).value<Settings::CoreMode>());
    core.setAddress(Settings::value(Settings::Client::RemoteHost).toString());
  };
  loadRole();
  QObject::connect(Settings::instance(), &Settings::serverSettingsChanged, &app, [&] { profile.commit(); });
  QByteArray fingerprint;
  auto loadCertificate = [&] {
    const auto path = Settings::value(Settings::Security::Certificate).toString();
    if (!QFileInfo::exists(path) && !deskflow::gui::TlsUtility::generateCertificate()) return false;
    fingerprint = deskflow::gui::TlsUtility::certFingerprint();
    return !fingerprint.isEmpty();
  };
  if (deskflow::gui::TlsUtility::isEnabled()) loadCertificate();
  auto trustedDatabase = [&] {
    return core.mode() == Settings::CoreMode::Client ? Settings::tlsTrustedServersDb() : Settings::tlsTrustedClientsDb();
  };
  QLocalServer wake;
  QLocalServer::removeServer(QString::fromLatin1(kGuiIpcName));
  wake.listen(QString::fromLatin1(kGuiIpcName));
  QObject::connect(&wake, &QLocalServer::newConnection, &app, [&] {
    while (auto *connection = wake.nextPendingConnection()) connection->deleteLater();
    sendEvent("window", "show");
  });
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
  QString serverProduct;
  AudioSession audio(&app);
  QJsonObject inputOffers, inputGrants, inputMasks;
  int localDevices = 3, offeredDevices = 0;
  QString inputOffer;
  QJsonObject identities, connectedSince, invitation;
  QSet<QString> declined;
  QString missingLayouts, invitationDatabase, invitationHost;
  bool daemonOffline = false;
  qint64 startedAt = 0, localConnectedAt = 0;
  const auto localUser = qEnvironmentVariable(deskflow::platform::isWindows() ? "USERNAME" : "USER");
  const auto &shareKey = Settings::Gui::ShareLayoutUser;
  bool shareUser = Settings::value(shareKey).toBool();
  QJsonObject localMonitor, deskFocus;
  auto localIdentity = [&] {
    return QJsonObject{{"audioVersion", audio.supported() ? 1 : 0}, {"audioRequests", audio.identity()}, {"inputOffer", inputOffer}, {"offeredDevices", offeredDevices}, {"feedback", true}, {"feedbackVersion", 2}, {"selector", true}, {"monitor", localMonitor}, {"product", "deskonnect"}, {"os", deskflow::platform::operatingSystem()}, {"hostname", QSysInfo::machineHostName()},
                       {"user", shareUser ? localUser : QString()}};
  };
  QTimer reloadRetry;
  reloadRetry.setInterval(3000);
  QTimer approvalDeadline;
  approvalDeadline.setSingleShot(true);
  QString revision, lastPublished;
  QJsonArray previousScreens;
  bool previousExternal = false;
  auto editorRevision = [](const QJsonObject &options) {
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(options).toJson(QJsonDocument::Compact),
                                                       QCryptographicHash::Sha256).toHex());
  };
  auto publish = [&] {
    const auto process = QMetaEnum::fromType<ProcessState>().valueToKey(static_cast<int>(core.processState()));
    const auto connection = QMetaEnum::fromType<deskflow::core::ConnectionState>().valueToKey(
        static_cast<int>(core.connectionState())
    );
    QJsonArray screens;
    const auto localName = Settings::value(Settings::Core::ComputerName).toString();
    const ServerConfig &config = profile;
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
    auto focus = server ? deskFocus : remoteMap.value("focus").toObject();
    if (server) {
      const auto name = focus.value("computer").toString();
      focus.insert("monitor", machines.value(name).toObject().value("monitor").toObject());
    }
    const QJsonObject bounds{{"columns", config.columns()}, {"rows", config.rows()}};
    QJsonObject map{{"focus", focus}, {"machines", machines}, {"since", connectedSince}, {"startedAt", startedAt},
                    {"bounds", bounds}, {"machineDetails", true}, {"revision", revision}, {"screens", screens}, {"external", config.useExternalConfig()},
                    {"clients", QJsonArray::fromStringList(connectedClients)}, {"inputGrants", inputGrants}, {"inputMasks", inputMasks}, {"localDevices", localDevices}, {"receipts", receipts}, {"managers", managers}};
    if (server && audio.supported()) {
      map.insert("audioOffers", audio.offers());
      map.insert("audioSources", audio.peerSources());
      map.insert("audioTickets", audio.tickets());
    }
    if (server && core.isStarted()) {
      const auto wire = deskonnect::layout::encode(map);
      if (wire != lastPublished && core.sendLayout("layoutPublish", wire)) lastPublished = wire;
    }
    const auto editor = config.editorOptions();
    sendEvent("state", QJsonObject{
        {"audio", audio.state()}, {"configSource", configSource()}, {"application", applicationOptions()}, {"languages", controllerLanguages()}, {"network", networkOptions()}, {"diagnostics", diagnosticOptions()}, {"serverOptions", editor}, {"editorRevision", editorRevision(editor)},
        {"process", QString::fromLatin1(process)}, {"connection", QString::fromLatin1(connection)},
        {"mode", core.mode() == Settings::CoreMode::Server ? "server" : "client"},
        {"clientOptions", clientOptions(false)}, {"clientDefaults", clientOptions(true)}, {"writable", Settings::isWritable()},
        {"missingLayouts", missingLayouts}, {"daemonOffline", daemonOffline}, {"hasHistory", !Settings::value(Settings::Client::RecentRemoteHosts).toStringList().isEmpty()}, {"invitation", invitation}, {"fingerprint", QString::fromLatin1(fingerprint.toHex(':').toUpper())},
        {"focus", focus}, {"machines", machines}, {"serverProduct", serverProduct}, {"since", connectedSince}, {"startedAt", startedAt}, {"bounds", bounds},
        {"localConnectedAt", localConnectedAt}, {"localUser", localUser}, {"shareUser", shareUser}, {"name", localName}, {"remoteMap", remoteMap}, {"revision", revision}, {"inputOffers", inputOffers}, {"inputGrants", inputGrants}, {"inputMasks", inputMasks}, {"localDevices", localDevices}, {"inputOffer", inputOffer}, {"offeredDevices", offeredDevices}, {"pendingManager", pendingManager}, {"managers", managers},
        {"screens", screens}, {"externalConfig", config.useExternalConfig()},
        {"clients", core.isStarted() ? QJsonArray::fromStringList(connectedClients) : QJsonArray{}},
        {"host", Settings::value(Settings::Client::RemoteHost).toString()},
        {"port", Settings::value(Settings::Core::Port).toInt()},
        {"tls", Settings::value(Settings::Security::TlsEnabled).toBool()}
    });
  };
  audio.changed = publish;
  audio.metrics = [](const QString &route, QJsonObject stats) {
    stats.insert("route", route);
    sendEvent("log", "Audio · " + QString::fromUtf8(QJsonDocument(stats).toJson(QJsonDocument::Compact)));
  };
  audio.discover();
  audio.error = [](const QString &route, const QString &reason) {
    sendEvent("audioError", QJsonObject{{"route", route}, {"message", reason}});
  };
  audio.activated = [](const QString &route) { sendEvent("audioActive", route); };
  QObject::connect(&core, &CoreProcess::daemonIpcClientConnectionFailed, &app, [&] {
    daemonOffline = true;
    publish();
  });
  QObject::connect(&core, &CoreProcess::connectionRefused, &app, [&](deskflow::core::ConnectionRefusal reason) {
    if (reason == deskflow::core::ConnectionRefusal::AlreadyConnected)
      sendEvent("error", QObject::tr("Já existe um cliente conectado com este nome. Escolha um nome exclusivo para este computador."));
  });
  QObject::connect(&core, &CoreProcess::missingKeyboardLayouts, &app, [&](const QString &layouts) {
    if (Settings::value(Settings::Gui::IgnoreMissingKeyboardLayouts).toBool()) return;
    missingLayouts = layouts;
    publish();
  });
  auto invite = [&](const QString &kind, const QString &identity) {
    if (!invitation.isEmpty() || declined.contains(kind + identity) || !core.isStarted()) return;
    invitationDatabase = trustedDatabase();
    invitationHost = Settings::value(Settings::Client::RemoteHost).toString();
    invitation = {{"id", QUuid::createUuid().toString(QUuid::WithoutBraces)}, {"kind", kind},
                  {"identity", identity}, {"role", core.mode() == Settings::CoreMode::Server ? "server" : "client"}};
    publish();
    sendEvent("window", "show");
  };
  QObject::connect(&core, &CoreProcess::peerFingerprint, &app, [&](const QString &raw) {
    const auto hex = QString(raw).remove(':');
    static const QRegularExpression sha256("^[0-9A-Fa-f]{64}$");
    if (!sha256.match(hex).hasMatch()) return;
    const Fingerprint fp{QCryptographicHash::Sha256, QByteArray::fromHex(hex.toLatin1())};
    FingerprintDatabase db;
    db.read(trustedDatabase());
    if (!db.isTrusted(fp)) invite("certificate", QString::fromLatin1(fp.data.toHex(':').toUpper()));
  });
  QObject::connect(&core, &CoreProcess::unrecognisedClient, &app, [&](const QString &name) {
    auto &config = profile;
    static const QRegularExpression validName(R"(^[a-zA-Z0-9_][a-zA-Z0-9_.-]{0,252}$)");
    if (core.mode() == Settings::CoreMode::Server && !config.useExternalConfig() && !config.isFull() &&
        !config.computerExists(name) && validName.match(name).hasMatch()) invite("computer", name);
  });
  auto receipt = [&](const QJsonObject &request, const QString &message, bool accepted) {
    receipts.insert(request.value("session").toString(), QJsonObject{
        {"id", request.value("id")}, {"message", message}, {"accepted", accepted}});
  };
  auto finishApply = [&](bool applied) {
    if (!candidate) return;
    reloadRetry.stop();
    auto &current = profile;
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
    auto &config = profile;
    QString error;
    if ((core.processState() != ProcessState::Stopped && !core.isStarted()) ||
        candidate || move.value("revision").toString() != revision || !Settings::isWritable() ||
        config.useExternalConfig())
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
    if (state == ProcessState::Started) {
      startedAt = QDateTime::currentMSecsSinceEpoch();
      Settings::setValue(Settings::Gui::AutoStartCore, true);
    }
    if (state == ProcessState::Stopped) {
      audio.reset();
      deskFocus = {};
      localMonitor = {};
      sendEvent("screenSelector", QJsonObject{});
      startedAt = 0;
      serverProduct.clear();
      identities = {};
      connectedSince = {};
      invitation = {};
      missingLayouts.clear();
      declined.clear();
      finishApply(false);
      managers = {};
      inputOffer.clear();
      offeredDevices = 0;
      inputOffers = {};
      inputGrants = {};
      inputMasks = {};
      localDevices = 3;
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
      if (core.mode() == Settings::CoreMode::Client) audio.reset();
      inputOffer.clear();
      offeredDevices = 0;
      core.sendLayout("layoutIdentity", deskonnect::layout::encode(localIdentity()));
      sendEvent("screenSelector", QJsonObject{});
      serverProduct.clear();
      localConnectedAt = 0;
    } else if (!localConnectedAt) {
      localConnectedAt = QDateTime::currentMSecsSinceEpoch();
      if (core.mode() == Settings::CoreMode::Client) {
        auto history = Settings::value(Settings::Client::RecentRemoteHosts).toStringList();
        const auto host = Settings::value(Settings::Client::RemoteHost).toString();
        history.removeAll(host);
        if (!host.isEmpty()) history.prepend(host);
        Settings::setValue(Settings::Client::RecentRemoteHosts, history.mid(0, 10));
      }
    }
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
    if (command == "serverProduct" && core.mode() == Settings::CoreMode::Client) {
      serverProduct = wire;
      publish();
      return;
    }
    if (command == "inputCaptureFailed" && core.mode() == Settings::CoreMode::Client) {
      inputOffer.clear();
      offeredDevices = 0;
      core.sendLayout("layoutIdentity", deskonnect::layout::encode(localIdentity()));
      sendEvent("error", QObject::tr("Não foi possível capturar o mouse e o teclado neste computador."));
      publish();
      return;
    }
    auto data = deskonnect::layout::decode(wire);
    if (command == "deskFocus" && core.mode() == Settings::CoreMode::Server) {
      deskFocus = data;
      publish();
      return;
    }
    if (command == "screenSelector" || command == "screenFeedback") {
      sendEvent(command == "screenSelector" ? "screenSelector" : "screenFeedback", data);
      return;
    }
    if (command == "remoteLayout" && core.mode() == Settings::CoreMode::Client &&
        core.connectionState() == deskflow::core::ConnectionState::Connected) {
      const auto tickets = data.take("audioTickets").toObject();
      const auto audioHost = data.take("audioHost").toString();
      audio.reconcile(audioHost, tickets);
      remoteMap = data;
      if (data.value("sentAt").isDouble())
        remoteMap.insert("clockOffset", QDateTime::currentMSecsSinceEpoch() - data.value("sentAt").toInteger());
    } else if (core.mode() == Settings::CoreMode::Server) {
      const auto session = data.value("session").toString();
      const auto peer = data.value("peer").toString();
      if (command == "audioRequests" && connectedClients.contains(peer) && !QUuid(session).isNull()) {
        audio.identify(session, peer, data.value("requests").toObject());
      } else if (command == "clientProduct" && connectedClients.contains(peer)) {
        auto info = identities.value(peer).toObject();
        info.insert("product", data.value("product"));
        identities.insert(peer, info);
      } else if (command == "inputOffer" && connectedClients.contains(peer) && !QUuid(session).isNull()) {
        auto offer = data.value("offer").toString();
        if (inputOffers.value(session).toObject().value("offer").toString() != offer) { inputGrants.remove(session); inputMasks.remove(session); }
        if (QUuid(offer).isNull()) inputOffers.remove(session);
        else inputOffers.insert(session, QJsonObject{{"peer", peer}, {"offer", offer}, {"devices", data.value("offeredDevices").toInt(3) & 3}});
      } else if (command == "layoutDetails" && connectedClients.contains(peer)) {
        if (!data.contains("product") && identities.value(peer).toObject().contains("product"))
          data.insert("product", identities.value(peer).toObject().value("product"));
        data.remove("peer");
        identities.insert(peer, data);
      } else if (command == "layoutReloaded" && candidate && data.value("id") == reloadId)
        finishApply(data.value("applied").toBool());
      else if (command == "layoutPeerLeft") {
        audio.leave(session);
        inputOffers.remove(session);
        inputMasks.remove(session);
        inputGrants.remove(session);
        managers.remove(session);
        receipts.remove(session);
        if (pendingManager.value("session") == session) pendingManager = {};
      } else if (command == "requestedLayout" && connectedClients.contains(peer) &&
                 !QUuid(session).isNull() && !QUuid(data.value("id").toString()).isNull()) {
        if (data.value("action") == "requestManager") {
          if (!pendingManager.isEmpty() || profile.useExternalConfig())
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
    const void *keys[] = {kAXTrustedCheckOptionPrompt};
    const void *values[] = {kCFBooleanTrue};
    auto options = CFDictionaryCreate(nullptr, keys, values, 1, nullptr, nullptr);
    const bool trusted = AXIsProcessTrustedWithOptions(options);
    CFRelease(options);
    if (!trusted) {
      sendEvent("error", QObject::tr("Allow Deskonnect in macOS Accessibility settings to start a session."));
      return;
    }
#endif
    core.start();
  };
  auto dispatch = [&](const QJsonObject &request) {
    const auto action = request.value("action").toString();
    if (candidate && action == "restart") {
      sendEvent("error", QObject::tr("Aguarde a aplicação da disposição atual."));
      return;
    }
    if (action == "dismissLayouts") {
      if (missingLayouts.isEmpty()) return;
      missingLayouts.clear();
      if (request.value("remember").toBool() && Settings::isWritable()) {
        Settings::setValue(Settings::Gui::IgnoreMissingKeyboardLayouts, true);
        Settings::save(false);
      }
    } else if (action == "daemonDecision") {
      if (!daemonOffline) return;
      daemonOffline = false;
      const auto choice = request.value("choice").toString();
      if (choice == "retry") core.retryDaemon();
      else if (choice == "desktop") {
        Settings::setValue(Settings::Core::ProcessMode, Settings::ProcessMode::Desktop);
        Settings::save(false);
      }
    } else if (action == "decideInvitation") {
      if (invitation.isEmpty() || request.value("id") != invitation.value("id") || !core.isStarted()) return;
      const auto decision = std::exchange(invitation, {});
      const auto identity = decision.value("identity").toString();
      const auto kind = decision.value("kind").toString();
      if (decision.value("role") != (core.mode() == Settings::CoreMode::Server ? "server" : "client")) return;
      if (invitationDatabase != trustedDatabase() ||
          (core.mode() == Settings::CoreMode::Client && invitationHost != Settings::value(Settings::Client::RemoteHost).toString())) {
        publish();
        return;
      }
      if (!request.value("accept").toBool()) {
        declined.insert(kind + identity);
        if (core.mode() == Settings::CoreMode::Client) core.stop();
      } else if (kind == "certificate") {
        const Fingerprint fp{QCryptographicHash::Sha256, QByteArray::fromHex(QString(identity).remove(':').toLatin1())};
        FingerprintDatabase db;
        const auto path = trustedDatabase();
        db.read(path);
        db.addTrusted(fp);
        if (!db.write(path)) sendEvent("error", QObject::tr("Não foi possível salvar o certificado."));
        else if (core.mode() == Settings::CoreMode::Client) core.restart();
      } else {
        auto &config = profile;
        if (!candidate && Settings::isWritable() && !config.useExternalConfig() &&
            !config.isFull() && !config.computerExists(identity)) {
          config.addClient(identity);
          Settings::save();
          core.restart();
        } else sendEvent("error", QObject::tr("Não foi possível adicionar este computador à mesa atual."));
      }
    } else if (action == "monitorFocus") {
      localMonitor = request.value("monitor").toObject();
      core.sendLayout("layoutIdentity", deskonnect::layout::encode(localIdentity()));
      publish();
#ifdef Q_OS_MACOS
    } else if (action == "audioSetup") {
      const auto pkg = QCoreApplication::applicationDirPath() + "/../Resources/Audio/DeskonnectAudio.pkg";
      if (!QFileInfo::exists(pkg) || !QProcess::startDetached("/usr/bin/open", {pkg}))
        sendEvent("error", QObject::tr("Não foi possível abrir o instalador de áudio."));
#endif
    } else if (action == "audioDevices") {
      audio.discover();
    } else if (action == "audioSelect" && core.isStarted()) {
      const bool server = core.mode() == Settings::CoreMode::Server;
      if (server || remoteMap.contains("audioOffers")) {
        audio.select(request.value("kind").toString(), request.value("device").toString(), server);
        if (!server) core.sendLayout("layoutIdentity", deskonnect::layout::encode(localIdentity()));
      }
    } else if (action == "audioApprove" && core.mode() == Settings::CoreMode::Server && core.isStarted()) {
      audio.approve(request.value("session").toString(), request.value("kind").toString(), request.value("id").toString(),
                    request.value("enabled").toBool(), Settings::value(Settings::Security::Certificate).toString());
    } else if (action == "offerInput" && core.mode() == Settings::CoreMode::Client && remoteMap.value("inputSupported").toBool()) {
      const int device = request.value("device").toInt(3);
      if (device < 1 || device > 3) return;
      offeredDevices = request.value("enabled").toBool() ? offeredDevices | device : offeredDevices & ~device;
      if (offeredDevices && inputOffer.isEmpty()) inputOffer = QUuid::createUuid().toString(QUuid::WithoutBraces);
      if (!offeredDevices && remoteMap.value("inputGranted").toString() != inputOffer) inputOffer.clear();
      core.sendLayout("layoutIdentity", deskonnect::layout::encode(localIdentity()));
    } else if (action == "inputDevice" && core.mode() == Settings::CoreMode::Server) {
      const int device = request.value("device").toInt();
      if (device != 1 && device != 2) return;
      const auto setDevice = [&](int mask) { return request.value("enabled").toBool() ? mask | device : mask & ~device; };
      if (request.value("local").toBool()) localDevices = setDevice(localDevices);
      else {
        const auto session = request.value("session").toString();
        const auto offered = inputOffers.value(session).toObject();
        if (!offered.isEmpty() && inputGrants.value(session) == offered.value("offer") &&
            request.value("offer") == offered.value("offer") && (offered.value("devices").toInt() & device))
          inputMasks.insert(session, setDevice(inputMasks.value(session).toInt(3)));
      }
    } else if (action == "grantInput" && core.mode() == Settings::CoreMode::Server) {
      auto session = request.value("session").toString();
      auto offered = inputOffers.value(session).toObject();
      if (!offered.isEmpty() && offered.value("offer") == request.value("offer") && connectedClients.contains(offered.value("peer").toString())) {
        if (request.value("enabled").toBool() && offered.value("devices").toInt(3)) inputGrants.insert(session, offered.value("offer"));
        else inputGrants.remove(session);
      }
    } else if (action == "shareUser") {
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
                         !profile.useExternalConfig();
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
      const auto mode = role == "server" ? Settings::CoreMode::Server : Settings::CoreMode::Client;
      core.setMode(mode);
      Settings::setValue(Settings::Core::CoreMode, mode);
      if (mode == Settings::CoreMode::Client) {
        core.setAddress(host);
        Settings::setValue(Settings::Client::RemoteHost, host);
      }
      Settings::setValue(Settings::Core::Port, port);
      Settings::save();
      startSession();
    } else if (action == "stop") {
      Settings::setValue(Settings::Gui::AutoStartCore, false);
      core.stop();
    } else if (action == "restart") {
      if (core.isStarted())
        core.restart();
    } else if (action == "saveSource") {
      const auto options = request.value("options").toObject();
      const auto before = configSource();
      const auto file = options.value("file").toString();
      if (!Settings::isWritable() || candidate || before != request.value("original").toObject() ||
          !options.value("external").isBool() || !options.value("file").isString()) {
        sendEvent("sourceError", QObject::tr("Aguarde a edição em andamento e recarregue a origem."));
        return;
      }
      if (options.value("external").toBool() &&
          (!QFileInfo(file).isAbsolute() || !QFileInfo(file).isFile() || !QFileInfo(file).isReadable() ||
           QFileInfo(file).canonicalFilePath() == QFileInfo(Settings::defaultValue(Settings::Server::ExternalConfigFile).toString()).canonicalFilePath())) {
        sendEvent("sourceError", QObject::tr("Escolha um arquivo de configuração externo legível, diferente do gerado pelo perfil."));
        return;
      }
      if (options != before) {
        Settings::setValue(Settings::Server::ExternalConfigFile, file);
        Settings::setValue(Settings::Server::ExternalConfig, options.value("external").toBool());
        Settings::save(false);
        if (core.isStarted() && core.mode() == Settings::CoreMode::Server) core.restart();
      }
      publish();
      sendEvent("sourceSaved", true);
      return;
    } else if (action == "saveApplication") {
      const auto options = request.value("options").toObject();
      const auto before = applicationOptions();
      if (!Settings::isWritable() || before != request.value("original").toObject() || before.keys() != options.keys()) {
        sendEvent("applicationError", QObject::tr("Recarregue o perfil antes de salvar."));
        return;
      }
      for (auto it = options.begin(); it != options.end(); ++it) {
        if (it.value().type() != before.value(it.key()).type()) {
          sendEvent("applicationError", QObject::tr("Preferência inválida."));
          return;
        }
      }
      if (!controllerLanguages().contains(options.value("language").toString()) ||
          (options.value(Settings::Core::EnableEnterCommand).toBool() && options.value(Settings::Core::ComputerEnterCommand).toString().trimmed().isEmpty()) ||
          (options.value(Settings::Core::EnableExitCommand).toBool() && options.value(Settings::Core::ComputerExitCommand).toString().trimmed().isEmpty())) {
        sendEvent("applicationError", QObject::tr("Confira o idioma e os comandos habilitados."));
        return;
      }
      if (before != options) {
        for (const auto &key : {Settings::Core::PreventSleep, Settings::Core::EnableEnterCommand, Settings::Core::EnableExitCommand,
                                Settings::Core::ComputerEnterCommand, Settings::Core::ComputerExitCommand})
          Settings::setValue(key, options.value(key).toVariant());
        if (supportsService()) {
          Settings::setValue(Settings::Daemon::Elevate, options.value("elevate").toBool());
          Settings::setValue(Settings::Core::ProcessMode, options.value("service").toBool() ? Settings::ProcessMode::Service : Settings::ProcessMode::Desktop);
        }
        Settings::setValue(Settings::Gui::CloseToTray, options.value("closeToTray").toBool());
        I18N::setLanguage(options.value("language").toString());
        Settings::save(false);
        auto coreOptions = options;
        coreOptions.insert("closeToTray", before.value("closeToTray"));
        coreOptions.insert("language", before.value("language"));
        if (coreOptions != before && core.isStarted()) core.restart();
      }
      publish();
      sendEvent("applicationSaved", true);
      return;
    } else if (action == "regenerateCertificate") {
      if (!Settings::isWritable() || core.processState() != ProcessState::Stopped || networkOptions() != request.value("original").toObject()) {
        sendEvent("networkError", QObject::tr("Encerre a sessão e recarregue as preferências antes de gerar o certificado."));
        return;
      }
      const int bits = request.value("bits").toInt();
      if ((bits != 2048 && bits != 4096) || !deskflow::gui::TlsUtility::generateCertificate(bits) || !loadCertificate()) {
        sendEvent("networkError", QObject::tr("Não foi possível gerar o certificado."));
        return;
      }
      Settings::setValue(Settings::Security::KeySize, bits);
      Settings::save(false);
      publish();
      sendEvent("networkSaved", true);
      return;
    } else if (action == "saveNetwork") {
      const auto options = request.value("options").toObject();
      const auto before = networkOptions();
      const auto port = options.value("port").toInt();
      const auto address = options.value("address").toString();
      const auto pem = options.value("certificate").toString();
      const auto bits = before.value("certificate") == pem ? before.value("keySize").toInt() :
                        deskflow::gui::TlsUtility::getCertKeyLength(pem);
      if (!Settings::isWritable() || request.value("original").toObject() != before) {
        sendEvent("networkError", QObject::tr("O perfil mudou ou permite apenas leitura. Recarregue antes de salvar."));
        return;
      }
      if (port < 1 || port > 65535 || !options.value("address").isString() ||
          (!address.isEmpty() && QHostAddress(address).isNull()) || !options.value("tls").isBool() ||
          !options.value("checkPeers").isBool() || (bits != 2048 && bits != 4096) ||
          !QFileInfo(pem).isAbsolute() || (before.value("certificate") != pem &&
          (!QFileInfo(pem).isFile() ||
           deskflow::gui::TlsUtility::certFingerprint(pem).isEmpty()))) {
        sendEvent("networkError", QObject::tr("Confira a porta, o IP local e o caminho de um certificado PEM válido."));
        return;
      }
      if (before != options) {
        // Apply one complete identity. Intermediate per-key notifications in the old
        // settings dialog can regenerate a certificate while its path is changing.
        {
          const QSignalBlocker batch(Settings::instance());
          Settings::setValue(Settings::Core::Port, port);
          Settings::setValue(Settings::Core::Interface, address);
          Settings::setValue(Settings::Security::Certificate, pem);
          Settings::setValue(Settings::Security::KeySize, bits);
          Settings::setValue(Settings::Security::CheckPeers, options.value("checkPeers").toBool());
          Settings::setValue(Settings::Security::TlsEnabled, options.value("tls").toBool());
          Settings::save(false);
        }
        if (options.value("tls").toBool() && !loadCertificate()) {
          sendEvent("networkError", QObject::tr("Perfil salvo, mas não foi possível carregar a identidade TLS."));
          publish();
          return;
        }
        if (core.isStarted()) core.restart();
      }
      publish();
      sendEvent("networkSaved", true);
      return;
    } else if (action == "saveDiagnostics") {
      const auto options = request.value("options").toObject();
      const auto file = options.value("file").toString();
      if (!Settings::isWritable() || request.value("original").toObject() != diagnosticOptions()) {
        sendEvent("diagnosticError", QObject::tr("O perfil mudou ou permite apenas leitura. Recarregue antes de salvar."));
        return;
      }
      if (!LogLevel::logLevelOptions().contains(options.value("level").toString()) ||
          !options.value("toFile").isBool() || !options.value("verboseGui").isBool() ||
          !options.value("file").isString() || (options.value("toFile").toBool() &&
          (!QFileInfo(file).isAbsolute() || QFileInfo(file).isDir() || !QFileInfo(QFileInfo(file).absolutePath()).isDir()))) {
        sendEvent("diagnosticError", QObject::tr("Confira o nível de log e o caminho absoluto do arquivo."));
        return;
      }
      const auto before = diagnosticOptions();
      const bool changedCoreLog = before.value("level") != options.value("level") ||
          before.value("toFile") != options.value("toFile") ||
          (options.value("toFile").toBool() && before.value("file") != options.value("file"));
      Settings::setValue(Settings::Log::Level, options.value("level").toString());
      Settings::setValue(Settings::Log::File, file);
      Settings::setValue(Settings::Log::ToFile, options.value("toFile").toBool());
      Settings::setValue(Settings::Log::GuiDebug, options.value("verboseGui").toBool());
      Settings::save(false);
      if (changedCoreLog) core.applyLogLevel();
      publish();
      sendEvent("diagnosticSaved", true);
      if (changedCoreLog && core.isStarted()) core.restart();
      return;
    } else if (action == "exportServer") {
      auto &config = profile;
      if (config.useExternalConfig()) {
        sendEvent("error", QObject::tr("O servidor usa um arquivo de configuração externo."));
        return;
      }
      QString content;
      QTextStream stream(&content);
      stream << config;
      stream.flush();
      sendEvent("serverExport", content);
      return;
    } else if (action == "saveServerOptions") {
      auto &config = profile;
      QString error;
      const auto current = config.editorOptions();
      const auto next = request.value("options").toObject();
      if (candidate || request.value("revision").toString() != editorRevision(current))
        error = QObject::tr("A configuração mudou. Recarregue o editor antes de salvar.");
      else if (next != current)
        error = config.applyEditorOptions(next);
      if (!error.isEmpty()) {
        sendEvent("serverEditorError", error);
        return;
      }
      publish();
      sendEvent("serverEditorSaved", true);
      if (next != current && core.isStarted() && core.mode() == Settings::CoreMode::Server) core.restart();
      return;
    } else if (action == "saveClientOptions") {
      if (!saveClientOptions(request.value("options").toObject())) {
        sendEvent("error", QObject::tr("Não foi possível salvar as opções. Confira a escala e a permissão de escrita."));
        return;
      }
      if (core.isStarted() && core.mode() == Settings::CoreMode::Client) core.restart();
    } else if (action == "clearHistory" && Settings::isWritable()) {
      Settings::setValue(Settings::Client::RecentRemoteHosts, QVariant());
      Settings::save(false);
    } else if (action == "renameComputer" || action == "removeComputer" || action == "resetProfile") {
      if (candidate || core.processState() != ProcessState::Stopped || !Settings::isWritable() ||
          request.value("revision").toString() != revision ||
          request.value("editor").toString() != editorRevision(profile.editorOptions())) {
        sendEvent("profileError", QObject::tr("Desconecte a sessão e confira a versão atual do perfil."));
        return;
      }
      if (action == "resetProfile") {
        Settings::resetProfile();
        I18N::restoreDefaultLanguage();
        profile = ServerConfig();
        shareUser = false;
        declined.clear();
        invitation = {};
        daemonOffline = false;
        revision.clear();
        loadRole();
        if (deskflow::gui::TlsUtility::isEnabled()) loadCertificate();
      } else {
        const auto error = profile.changeComputer(request.value("name").toString(), request.value("replacement").toString(),
                                                  action == "removeComputer");
        if (!error.isEmpty()) {
          sendEvent("profileError", error);
          return;
        }
      }
      publish();
      sendEvent("profileSaved", true);
      return;
    } else {
      sendEvent("error", QObject::tr("Unknown desktop command."));
      return;
    }
    publish();
  };

  bool firstSnapshot = true;
  QTimer timer;
  QObject::connect(&timer, &QTimer::timeout, &app, [&] {
    std::vector<QByteArray> batch;
    { std::lock_guard lock(queueMutex); batch.swap(commands); }
    for (const auto &bytes : batch) {
      const auto request = QJsonDocument::fromJson(bytes).object();
      const auto action = request.value("action").toString();
      if (action == "closeWindow") {
        bool hide = core.processState() == ProcessState::Stopped && Settings::value(Settings::Gui::CloseToTray).toBool();
#ifdef Q_OS_LINUX
        auto *bus = QDBusConnection::sessionBus().interface();
        hide = hide && bus && bus->isServiceRegistered("org.kde.StatusNotifierWatcher").value();
#endif
        if (hide) sendEvent("window", "hide");
        else { quitDesktop(); break; }
        continue;
      }
      if (action == "quit") { quitDesktop(); break; }
      if (action == "snapshot") {
        publish();
        if (firstSnapshot) qInfo("Desktop session delivered its first requested snapshot");
        firstSnapshot = false;
      }
      else if (candidate && action.startsWith("save")) {
        static const QHash<QString, QString> errors{
          {"saveSource","sourceError"}, {"saveApplication","applicationError"}, {"saveDiagnostics","diagnosticError"},
          {"saveServerOptions","serverEditorError"}, {"saveNetwork","networkError"}};
        sendEvent(errors.value(action,"error"), QObject::tr("Aguarde a edição em andamento antes de salvar."));
      } else dispatch(request);
    }
  });
  timer.setSingleShot(true);
  {
    std::lock_guard lock(queueMutex);
    wakeSession = &timer;
    if (!commands.empty()) timer.start();
  }
  publish();
  if (Settings::value(Settings::Gui::AutoStartCore).toBool() && core.mode() != Settings::CoreMode::None)
    QTimer::singleShot(0, &app, startSession);
  const int status = app.exec();
  {
    std::lock_guard lock(queueMutex);
    wakeSession = nullptr;
    commands.clear();
  }
  timer.stop();
  QObject::disconnect(&core, nullptr, &app, nullptr);
  if (!quitting) {
    core.cleanup();
    sendEvent("window", "quit");
  }
  qInstallMessageHandler(previousHandler);
  return status;
}
