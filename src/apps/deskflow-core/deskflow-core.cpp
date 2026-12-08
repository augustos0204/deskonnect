/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Chris Rizzitello <sithlord48@gmail.com>
 * SPDX-FileCopyrightText: (C) 2012 - 2016, 2025 - 2026 Synergy App Ltd
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "CoreArgParser.h"
#include "CoreArgs.h"

#include "arch/Arch.h"
#include "base/EventQueue.h"
#include "base/Log.h"
#include "common/Constants.h"
#include "common/ExitCodes.h"
#include "common/Settings.h"
#include "deskflow/ClientApp.h"
#include "deskflow/ServerApp.h"
#include "deskflow/ipc/CoreIpcServer.h"
#include "deskflow/ProtocolTypes.h"
#include "net/LegacyDiscovery.h"
#include "net/ServerDiscovery.h"

#if defined(Q_OS_WIN)
#include "arch/win32/ArchMiscWindows.h"
#endif

#include <QCoreApplication>
#if WINAPI_LIBPORTAL && defined(__linux__)
#include "platform/WaylandSharedInput.h"
#endif
#ifdef Q_OS_MACOS
#include "platform/OSXCocoaApp.h"
#endif
#include <QFileInfo>
#include <QJsonDocument>
#include <QSharedMemory>
#include <QTextStream>
#include <QThread>

#include <memory>
#include <string_view>

void qtMessageHandler(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
  const auto utf8 = message.toUtf8();
  switch (type) {
  case QtDebugMsg:
    CLOG->print(context.file, context.line, CLOG_TAG_DEBUG "%s", utf8.constData());
    break;
  case QtInfoMsg:
    CLOG->print(context.file, context.line, CLOG_TAG_INFO "%s", utf8.constData());
    break;
  case QtWarningMsg:
    CLOG->print(context.file, context.line, CLOG_TAG_WARN "%s", utf8.constData());
    break;
  case QtCriticalMsg:
    CLOG->print(context.file, context.line, CLOG_TAG_ERR "%s", utf8.constData());
    break;
  case QtFatalMsg:
    CLOG->print(context.file, context.line, CLOG_TAG_CRIT "%s", utf8.constData());
    break;
  }
  if (type == QtFatalMsg) {
    abort();
  }
}

void showHelp(const CoreArgParser &parser)
{
  QTextStream(stdout) << parser.helpText();
}

App *createApp(const CoreArgParser &parser, EventQueue &events, const QString &processName)
{
  if (parser.serverMode()) {
    return new ServerApp(&events, processName);
  } else if (parser.clientMode()) {
    return new ClientApp(&events, processName);
  }
  return nullptr;
}

static int runDiscovery(int &argc, char **argv)
{
  QCoreApplication app(argc, argv);
  QCommandLineParser parser;
  parser.setApplicationDescription(QStringLiteral("Discover Deskflow servers on the local network."));
  parser.addPositionalArgument("discover", "Listen for Deskflow server announcements.");
  parser.addHelpOption();
  parser.addOption(QCommandLineOption("json", "Write the versioned JSON result (default)."));
  parser.addOption(QCommandLineOption("known", "Also check server addresses saved in the local profile."));
  parser.addOption(QCommandLineOption("lan", "Also look for legacy Deskflow servers on directly connected IPv4 networks."));
  parser.addOption(CoreArgs::configOption);
  parser.process(app);
  if (parser.positionalArguments().size() != 1) {
    QTextStream(stderr) << "Unexpected arguments for discover. See discover --help.\n";
    return s_exitArgs;
  }

  auto result = deskflow::discovery::discover();
  if (parser.isSet(CoreArgs::configOption))
    Settings::setSettingsFile(parser.value(CoreArgs::configOption));
  if (parser.isSet("lan"))
    deskflow::discovery::appendLocalServers(result, deskflow::discovery::localDiscoveryNetworks(), kDefaultPort);
  if (parser.isSet("known")) {
    deskflow::discovery::appendConfiguredServers(result);
  }
  QTextStream(stdout) << QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact)) << Qt::endl;
  return s_exitSuccess;
}

static int runCore(int argc, char **argv)
{
#if defined(Q_OS_WIN)
  ArchMiscWindows::setInstanceWin32(GetModuleHandle(nullptr));
#endif

  QCoreApplication::setApplicationName(QStringLiteral("%1 Core").arg(kAppName));
  QCoreApplication app(argc, argv);

  Arch arch;
  arch.init();

  Log log;
  qInstallMessageHandler(qtMessageHandler);

#if WINAPI_LIBPORTAL && defined(__linux__)
  if (argc == 2 && std::string_view(argv[1]) == "--wayland-client-input") {
    int result = 1;
    std::unique_ptr<QThread> capture(QThread::create([&result] { result = deskflow::runWaylandInputCapture(); }));
    QObject::connect(capture.get(), &QThread::finished, &app, &QCoreApplication::quit);
    capture->start();
    app.exec();
    capture->wait();
    return result;
  }
#endif

  CoreArgParser parser(QCoreApplication::arguments());

  // Print any parser errors
  if (!parser.errorText().isEmpty()) {
    QTextStream(stdout) << parser.errorText() << "\n";
  }

  if (parser.help()) {
    showHelp(parser);
    return s_exitSuccess;
  }

  if (parser.version()) {
    QTextStream(stdout) << parser.versionText();
    return s_exitSuccess;
  }

  // Before we check any more args we need to check for a duplicate process.
  // Create a shared memory segment with a unique key
  // This is to prevent a new instance from running if one is already running
  QSharedMemory sharedMemory(kCoreBinName);

  // Attempt to attach first and detach in order to clean up stale shm chunks
  // This can happen if the previous instance was killed or crashed
  if (sharedMemory.attach())
    sharedMemory.detach();

  if (!sharedMemory.create(1) && parser.singleInstanceOnly()) {
    LOG_WARN("an instance of deskflow core is already running");
    return s_exitDuplicate;
  }

  parser.parse();

  EventQueue events;
  const auto processName = QFileInfo(argv[0]).fileName();

  App *coreApp = createApp(parser, events, processName);

  const auto ipcServer = new deskflow::core::ipc::CoreIpcServer(&app); // NOSONAR - Qt managed
  QObject::connect(
      ipcServer, &deskflow::core::ipc::IpcServer::stopProcessRequested, coreApp, &App::quit, Qt::DirectConnection
  );
  if (auto *server = dynamic_cast<ServerApp *>(coreApp))
    QObject::connect(ipcServer, &deskflow::core::ipc::CoreIpcServer::layoutReloadRequested, server,
                     &ServerApp::requestLayoutReload, Qt::DirectConnection);
  QObject::connect(ipcServer, &deskflow::core::ipc::CoreIpcServer::inputsPaused, coreApp, [&events](int mask) {
    if (mask & 1) events.addEvent(Event(EventTypes::ServerMousePaused, events.getSystemTarget()));
    if (mask & 2) events.addEvent(Event(EventTypes::ServerKeyboardPaused, events.getSystemTarget()));
  }, Qt::DirectConnection);
  ipcServer->listen();

  QThread coreThread;
  QObject::connect(&coreThread, &QThread::finished, &app, &QCoreApplication::quit);
  coreApp->run(coreThread);

  int exitCode = QCoreApplication::exec();
  coreThread.wait();

  if (exitCode == s_exitSuccess) {
    exitCode = coreApp->getExitCode();
  }
  delete coreApp;

  LOG_DEBUG("core exited, code: %d", exitCode);
  return exitCode;
}

int main(int argc, char **argv)
{
  if (argc > 1 && std::string_view(argv[1]) == "discover")
    return runDiscovery(argc, argv);
#ifdef Q_OS_MACOS
  return runCocoaApp(argc, argv, runCore);
#else
  return runCore(argc, argv);
#endif
}
