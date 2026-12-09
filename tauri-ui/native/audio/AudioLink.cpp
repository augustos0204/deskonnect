// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "AudioLink.h"
#include <QFile>
#include <QSslKey>
#include <QSslConfiguration>
#include <QUuid>
#ifdef Q_OS_LINUX
#include <sys/prctl.h>
#include <signal.h>
#include <unistd.h>
#endif

namespace {
constexpr qint64 maxQueue = 48000; // 250 ms of stereo S16 PCM
}
AudioLink::AudioLink(QString kind, QString device, QString program, QObject *parent) :
    QObject(parent), m_kind(kind), m_device(device), m_program(program)
{
  m_deadline.setSingleShot(true);
  connect(&m_deadline, &QTimer::timeout, this, [this] { stop(tr("Tempo de conexão do áudio esgotado.")); });
  connect(&m_worker, &QProcess::errorOccurred, this, [this] { stop(m_worker.errorString()); });
  connect(&m_worker, &QProcess::finished, this, [this] { stop(tr("O dispositivo de áudio foi desconectado.")); });
  connect(&m_worker, &QProcess::readyReadStandardOutput, this, [this] {
    const auto bytes = m_worker.readAllStandardOutput();
    if (m_ready && m_peerReady && sending()) sendPcm(bytes);
  });
  connect(&m_worker, &QProcess::readyReadStandardError, this, [this] {
    while (m_worker.canReadLine()) {
      const auto line = m_worker.readLine().trimmed();
      const bool virtualReady = m_device.isEmpty() && line.startsWith("stream state changed connecting -> paused");
      const bool physicalReady = !m_device.isEmpty() && line.endsWith(" -> streaming");
      if (line != "DESKONNECT_READY" && !virtualReady && !physicalReady) continue;
      if (m_ready || m_stopped) continue;
      m_ready = true;
      m_socket->write("R", 1);

      receive();
    }
  });
  m_worker.setReadChannel(QProcess::StandardError);
#ifdef Q_OS_LINUX
  const auto parentPid = getpid();
  m_worker.setChildProcessModifier([parentPid] {
    if (prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != parentPid) _exit(1);
  });
#endif
}
AudioLink::~AudioLink()
{
  m_stopped = true;
  m_worker.disconnect(this);
  if (m_socket) { m_socket->disconnect(this); m_socket->abort(); }
  if (m_worker.state() != QProcess::NotRunning) {
#ifdef Q_OS_MACOS
    m_worker.terminate();
    if (m_worker.waitForFinished(200)) return;
#endif
    m_worker.kill(); m_worker.waitForFinished(1000);
  }
}
bool AudioLink::sending() const { return (m_kind == "microphone") == !m_device.isEmpty(); }
void AudioLink::stop(const QString &reason)
{
  if (m_stopped) return;
  m_stopped = true;
  m_server.close();
  m_deadline.stop();
  m_worker.terminate();
  if (m_socket) m_socket->abort();
  if (failed) failed(reason);
}
QJsonObject AudioLink::listen(const QString &pem)
{
  QFile file(pem);
  if (!file.open(QIODevice::ReadOnly)) return {};
  const auto bytes = file.readAll();
  QSslCertificate cert(bytes);
  QSslKey key(bytes, QSsl::Rsa);
  if (cert.isNull() || key.isNull()) return {};
  auto config = QSslConfiguration::defaultConfiguration();
  config.setLocalCertificate(cert);
  config.setPrivateKey(key);
  config.setPeerVerifyMode(QSslSocket::VerifyNone); // The client proves possession of its per-session ticket.
  m_server.setSslConfiguration(config);
  m_server.setMaxPendingConnections(2);
  m_server.setHandshakeTimeout(4000);
  if (!m_server.listen()) return {};
  m_listening = true;
  m_token = QUuid::createUuid().toRfc4122().toHex();
  connect(&m_server, &QTcpServer::pendingConnectionAvailable, this, [this] {
    while (auto *candidate = m_server.nextPendingConnection()) {
      auto *ssl = qobject_cast<QSslSocket *>(candidate);
      if (!ssl || m_socket) { candidate->deleteLater(); continue; }
      ssl->setSocketOption(QAbstractSocket::LowDelayOption, 1);
      attach(ssl);
      receive();
    }
  });
  m_deadline.start(12000);
  return {{"port", m_server.serverPort()}, {"pin", QString::fromLatin1(cert.digest(QCryptographicHash::Sha256).toHex())},
          {"token", QString::fromLatin1(m_token)}};
}
bool AudioLink::dial(const QString &host, const QJsonObject &ticket)
{
  const auto port = ticket.value("port").toInt();
  const auto pin = ticket.value("pin").toString().toLatin1();
  const auto token = ticket.value("token").toString().toLatin1();
  if (host.isEmpty() || port < 1 || port > 65535 || pin.size() != 64 || token.size() != 32) return false;
  auto *socket = new QSslSocket(this);
  attach(socket);
  socket->setPeerVerifyMode(QSslSocket::VerifyNone); // The control session supplies the exact server certificate digest.
  connect(socket, &QSslSocket::encrypted, this, [this, socket, pin, token] {
    if (socket->peerCertificate().digest(QCryptographicHash::Sha256).toHex() != pin) {
      stop(tr("Certificado do canal de áudio divergente."));
      return;
    }
    socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    socket->write(token);
  });
  socket->connectToHostEncrypted(host, port);
  m_deadline.start(12000);
  return true;
}
void AudioLink::attach(QSslSocket *socket)
{
  m_socket = socket;
  socket->setReadBufferSize(maxQueue);
  connect(socket, &QSslSocket::disconnected, this, [this] { stop(tr("Canal de áudio encerrado.")); });
  connect(socket, &QSslSocket::errorOccurred, this, [this](QAbstractSocket::SocketError code) {
    if (code == QAbstractSocket::RemoteHostClosedError) stop(tr("Canal de áudio encerrado."));
    else if (code == QAbstractSocket::ConnectionRefusedError) stop(tr("O servidor recusou a conexão de áudio."));
    else stop(tr("Falha no canal de áudio."));
  });
  connect(socket, &QSslSocket::readyRead, this, [this] { receive(); });
}
void AudioLink::startEndpoint()
{
  if (m_worker.state() != QProcess::NotRunning || m_stopped) return;
  QStringList args;
  if (m_device.isEmpty()) args << "virtual-" + m_kind;
  else args << m_kind << m_device;
  m_worker.start(m_program, args);
}
void AudioLink::sendPcm(const QByteArray &bytes)
{
  if (bytes.isEmpty() || !m_socket || m_stopped) return;
  if (m_socket->bytesToWrite() + m_socket->encryptedBytesToWrite() + bytes.size() > maxQueue) stop(tr("O canal de áudio está congestionado."));
  else m_socket->write(bytes);
}
void AudioLink::relayTo(AudioLink *other, bool receivePcm)
{
  m_relay = other;
  m_receivePcm = receivePcm;
}
void AudioLink::pumpRelay()
{
  if (!m_authenticated || !m_relay || !m_relay->m_authenticated) return;
  if (!m_peerReady && m_socket->bytesAvailable()) {
    if (m_socket->read(1) != "R") { stop(tr("Resposta de áudio inválida.")); return; }
    m_peerReady = true;
    m_relay->m_socket->write("R", 1);
  }
  if (!m_peerReady || !m_relay->m_peerReady) return;
  if (m_deadline.isActive()) { m_deadline.stop(); if (active) active(); }
  const auto bytes = m_socket->readAll();
  if (m_receivePcm) m_relay->sendPcm(bytes);
}
void AudioLink::receive()
{
  if (!m_socket || m_stopped || !m_socket->isEncrypted()) return;
  if (!m_authenticated) {
    if (m_listening) {
      if (m_socket->bytesAvailable() < m_token.size()) return;
      if (m_socket->read(m_token.size()) != m_token) { stop(tr("Autorização de áudio inválida.")); return; }
      m_server.close();
      m_socket->write("A", 1);
    } else {
      if (!m_socket->bytesAvailable()) return;
      if (m_socket->read(1) != "A") { stop(tr("Autorização de áudio inválida.")); return; }
    }
    m_authenticated = true;
    if (!m_relay && !m_device.isEmpty()) startEndpoint();
  }
  if (m_relay) {
    m_relay->pumpRelay();
    pumpRelay();
    return;
  }
  if (!m_peerReady) {
    if (!m_socket->bytesAvailable()) return;
    if (m_socket->read(1) != "R") { stop(tr("Resposta de áudio inválida.")); return; }
    m_peerReady = true;
    if (m_device.isEmpty()) startEndpoint();
  }
  if (m_ready && m_peerReady) {
    if (m_deadline.isActive()) { m_deadline.stop(); if (active) active(); }
    const auto bytes = m_socket->readAll();
    if (!sending()) {
      if (m_worker.bytesToWrite() + bytes.size() > maxQueue) stop(tr("O dispositivo de áudio deixou de consumir amostras."));
      else m_worker.write(bytes);
    }
  }
}
