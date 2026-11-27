// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "../../../../tauri-ui/native/TrayStatus.h"

#include <QtTest>

class TrayStatusTests : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void sessionLifecycle()
  {
    using deskflow::core::ConnectionState;
    using deskflow::core::ProcessState;
    using deskonnect::trayStatus;
    using deskonnect::TrayStatus;
    QCOMPARE(trayStatus(ProcessState::Stopped, ConnectionState::Disconnected, false, false, false), TrayStatus::Disconnected);
    QCOMPARE(trayStatus(ProcessState::Started, ConnectionState::Connecting, false, false, false), TrayStatus::Connecting);
    QCOMPARE(trayStatus(ProcessState::Started, ConnectionState::Connecting, false, true, false), TrayStatus::Error);
    QCOMPARE(trayStatus(ProcessState::RetryPending, ConnectionState::Disconnected, false, true, false), TrayStatus::Connecting);
    QCOMPARE(trayStatus(ProcessState::Started, ConnectionState::Disconnected, false, true, true), TrayStatus::Connecting);
    QCOMPARE(trayStatus(ProcessState::Started, ConnectionState::Connected, false, false, false), TrayStatus::Connected);
    QCOMPARE(trayStatus(ProcessState::Started, ConnectionState::Listening, false, false, false), TrayStatus::Waiting);
    QCOMPARE(trayStatus(ProcessState::Started, ConnectionState::Listening, true, false, false), TrayStatus::Connected);
    QCOMPARE(trayStatus(ProcessState::Stopped, ConnectionState::Disconnected, false, true, false), TrayStatus::Error);
  }
};
QTEST_GUILESS_MAIN(TrayStatusTests)
#include "TrayStatusTests.moc"
