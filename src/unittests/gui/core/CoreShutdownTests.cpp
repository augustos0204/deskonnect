// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "gui/core/CoreProcess.h"

#include <QDir>
#include <QLocalServer>
#include <QLocalSocket>
#include <QTemporaryDir>
#include <QtTest>

class CoreShutdownTests : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void disconnectActiveSession()
  {
    QTemporaryDir sandbox;
    QVERIFY(sandbox.isValid());
    qputenv("TMPDIR", sandbox.path().toUtf8());
    QCOMPARE(QDir::tempPath(), sandbox.path());
    Settings::setSettingsFile(sandbox.filePath("settings.ini"));
    Settings::setStateFile(sandbox.filePath("state.ini"));

    QLocalServer daemon, core;
    QVERIFY(daemon.listen(sandbox.filePath(kDaemonIpcName)));
    QVERIFY(core.listen(sandbox.filePath(kCoreIpcName)));
    QStringList commands;
    auto listen = [&](QLocalServer &server, bool reportsConnection) {
      connect(&server, &QLocalServer::newConnection, this, [&, reportsConnection] {
        auto *socket = server.nextPendingConnection();
        connect(socket, &QLocalSocket::readyRead, this, [&, socket, reportsConnection] {
          while (socket->canReadLine()) {
            const auto line = socket->readLine();
            if (line.startsWith("hello=")) {
              socket->write(line);
              if (reportsConnection)
                socket->write("connectionState=Connected\n");
            } else {
              commands.append(QString::fromUtf8(line.trimmed()));
            }
          }
        });
      });
    };
    listen(daemon, false);
    listen(core, true);

    ServerConfig config;
    deskflow::gui::CoreProcess session(config);
    session.setMode(Settings::CoreMode::Client);
    session.setAddress("localhost");
    session.start(Settings::ProcessMode::Service);
    QTRY_COMPARE(session.connectionState(), deskflow::core::ConnectionState::Connected);
    QVERIFY(commands.contains("start"));
    session.cleanup();
    session.cleanup();
    session.start(Settings::ProcessMode::Service);
    QTRY_VERIFY(commands.contains("stop"));
    QCOMPARE(commands.count("start"), 1);
    QCOMPARE(commands.count("stop"), 1);
    QCOMPARE(session.processState(), deskflow::core::ProcessState::Stopped);
    QCOMPARE(session.connectionState(), deskflow::core::ConnectionState::Disconnected);
  }
};
QTEST_GUILESS_MAIN(CoreShutdownTests)
#include "CoreShutdownTests.moc"
