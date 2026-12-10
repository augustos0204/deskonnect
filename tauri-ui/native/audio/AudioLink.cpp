// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "AudioLink.h"
#include <QFile>
#include <QRandomGenerator>
#include <QtEndian>
#include <QScopedValueRollback>
#include <QSslKey>
#include <QSslConfiguration>
#include <QUuid>
#ifdef Q_OS_LINUX
#include <sys/prctl.h>
#include <signal.h>
#include <unistd.h>
#endif

namespace {
QByteArray mediaToken(const QByteArray &token, bool repair = false)
{
  return QCryptographicHash::hash((repair ? "SRTP/1 repair " : "SRTP/1 ") + token, QCryptographicHash::Sha256).toHex().left(32);
}
QByteArray portBytes(quint16 port)
{
  QByteArray bytes(2, '\0');
  qToBigEndian(port, bytes.data());
  return bytes;
}
constexpr qint64 maxQueue = 48000; // 250 ms of stereo S16 PCM
}
AudioLink::AudioLink(QString kind, QString device, QString program, QObject *parent, QProcess *warmSpeaker, int graceMs) :
    QObject(parent), m_pcm(kind == "speaker" ? 2 : 1), m_kind(kind), m_device(device), m_program(program), m_worker(warmSpeaker ? warmSpeaker : new QProcess(this))
{
  m_worker->setParent(this);
  if (warmSpeaker) QTimer::singleShot(graceMs, this, [this] {
    if (!m_ready && !m_stopped) stop(tr("Tempo de conexão do áudio esgotado."));
  });
  m_playout.setTimerType(Qt::PreciseTimer);
  m_playout.setInterval(5);
  connect(&m_playout, &QTimer::timeout, this, [this] { if (m_media) m_media->flush(); drainPcm(); });
  m_statistics.setInterval(5000);
  connect(&m_statistics, &QTimer::timeout, this, [this] { if (sample) sample(metrics()); });
  connect(m_worker, &QProcess::bytesWritten, this, [this] { drainPcm(); });
  m_deadline.setSingleShot(true);
  connect(&m_deadline, &QTimer::timeout, this, [this] { stop(tr("Tempo de conexão do áudio esgotado.")); });
  connect(m_worker, &QProcess::errorOccurred, this, [this] { stop(m_worker->errorString()); });
  connect(m_worker, &QProcess::finished, this, [this] { stop(tr("O dispositivo de áudio foi desconectado.")); });
  connect(m_worker, &QProcess::readyReadStandardOutput, this, [this] {
    const auto bytes = m_worker->readAllStandardOutput();
    if (m_ready && m_peerReady && sending()) sendPcm(bytes);
  });
  connect(m_worker, &QProcess::readyReadStandardError, this, [this] {
    while (m_worker->canReadLine()) {
      const auto line = m_worker->readLine().trimmed();
      if (line.startsWith("DK_PLAYED ")) {
        const auto fields = line.split(' ');
        if (fields.size() == 3 || fields.size() == 4) {
          if (fields.size() == 4) m_playoutTargetMs = fields[3].toInt();
          const bool first = !m_deviceMeasured;
          m_deviceFrames = fields[1].toLongLong();
          m_missingFrames = fields[2].toLongLong();
          m_deviceMeasured = m_deviceFrames > 0;
          if (first && m_deviceMeasured && sample) sample(metrics());
        }
        continue;
      }
      const bool virtualReady = m_device.isEmpty() && line.startsWith("stream state changed connecting -> paused");
      const bool physicalReady = !m_device.isEmpty() && line.endsWith(" -> streaming");
      if (line != "DESKONNECT_READY" && !virtualReady && !physicalReady) continue;
      if (m_ready || m_stopped) continue;
      m_ready = true;
      m_socket->write("R", 1);

      receive();
    }
  });
  m_worker->setReadChannel(QProcess::StandardError);
#ifdef Q_OS_LINUX
  const auto parentPid = getpid();
  m_worker->setChildProcessModifier([parentPid] {
    if (prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != parentPid) _exit(1);
  });
#endif
}
AudioLink::~AudioLink()
{
  m_stopped = true;
  if (m_worker) m_worker->disconnect(this);
  if (m_socket) { m_socket->disconnect(this); m_socket->abort(); }
  if (m_worker && m_worker->state() != QProcess::NotRunning) {
#ifdef Q_OS_MACOS
    m_worker->terminate();
    if (m_worker->waitForFinished(200)) return;
#endif
    m_worker->kill(); m_worker->waitForFinished(1000);
  }
}
QProcess *AudioLink::takeVirtualSpeaker()
{
  if (!m_canRetainSpeaker || !m_worker || !m_device.isEmpty() || m_kind != "speaker" ||
      !m_ready || !m_authenticated || m_worker->state() != QProcess::Running) return nullptr;
  auto *worker = m_worker;
  m_worker = nullptr;
  worker->disconnect(this);
  worker->setParent(nullptr);
  return worker;
}
bool AudioLink::sending() const { return (m_kind == "microphone") == !m_device.isEmpty(); }
void AudioLink::stop(const QString &reason)
{
  if (m_stopped) return;
  m_stopped = true;
  m_server.close();
  m_statistics.stop();
  m_playout.stop();
  m_deadline.stop();
  if (!m_canRetainSpeaker || !m_ready || !sending()) m_worker->terminate();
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
  return {{"srtp", 1}, {"repair", true}, {"port", m_server.serverPort()}, {"pin", QString::fromLatin1(cert.digest(QCryptographicHash::Sha256).toHex())},
          {"token", QString::fromLatin1(m_token)}};
}
bool AudioLink::dial(const QString &host, const QJsonObject &ticket)
{
  const auto port = ticket.value("port").toInt();
  const auto pin = ticket.value("pin").toString().toLatin1();
  const auto token = ticket.value("token").toString().toLatin1();
  if (host.isEmpty() || port < 1 || port > 65535 || pin.size() != 64 || token.size() != 32) return false;
  m_offerSrtp = ticket.value("srtp").toInt() == 1;
  m_repair = m_offerSrtp && ticket.value("repair").toBool();
  auto *socket = new QSslSocket(this);
  attach(socket);
  socket->setPeerVerifyMode(QSslSocket::VerifyNone); // The control session supplies the exact server certificate digest.
  connect(socket, &QSslSocket::encrypted, this, [this, socket, pin, token] {
    if (socket->peerCertificate().digest(QCryptographicHash::Sha256).toHex() != pin) {
      stop(tr("Certificado do canal de áudio divergente."));
      return;
    }
    socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    if (m_offerSrtp) {
      m_media = std::make_unique<SrtpMedia>(m_kind == "speaker" ? 960 : 480);
      socket->write(mediaToken(token, m_repair) + portBytes(m_media->bind(socket->peerAddress())));
    } else socket->write(token);
  });
  socket->connectToHostEncrypted(host, port);
  m_deadline.start(12000);
  return true;
}
void AudioLink::attach(QSslSocket *socket)
{
  m_socket = socket;
  connect(socket, &QSslSocket::encryptedBytesWritten, this, [this] { drainPcm(); });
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
  if (m_stopped) return;
  if (m_worker->state() == QProcess::Running && m_canRetainSpeaker && !m_ready) {
    m_worker->readAllStandardOutput(); // Discard sound produced during the gap.
    m_ready = true;
    m_socket->write("R", 1);
    return;
  }
  if (m_worker->state() != QProcess::NotRunning) return;
  QStringList args;
  if (m_device.isEmpty()) args << "virtual-" + m_kind;
  else args << m_kind << m_device;
  m_worker->start(m_program, args);
}
void AudioLink::sendPcm(const QByteArray &bytes)
{
  if (bytes.isEmpty() || !m_socket || m_stopped) return;
  m_pcm.append(bytes);
  drainPcm();
}
QJsonObject AudioLink::metrics() const
{
  auto result = m_pcm.metrics();
  result.insert("transport", m_media ? m_media->transport() : QString("TLS/TCP"));
  if (m_media) {
    result.insert("networkLostBlocks", qint64(m_media->lostBlocks));
    if (m_repair) {
      result.insert("repairBlocksSent", qint64(m_media->repairsSent));
      result.insert("repairBlocksRecovered", qint64(m_media->repairsRecovered));
      if (m_media->peerLostBlocks >= 0) result.insert("peerNetworkLostBlocks", m_media->peerLostBlocks);
    }
    result.insert("udpBlocks", qint64(m_media->udpBlocks));
    result.insert("tlsBlocks", qint64(m_media->tlsBlocks));
  }
  if (m_deviceMeasured) {
    if (m_playoutTargetMs) result.insert("playoutTargetMs", m_playoutTargetMs);
    result.insert("playedFrames", m_deviceFrames);
    result.insert("missingFrames", m_missingFrames);
  }
  return result;
}
void AudioLink::drainPcm()
{
  if (m_draining || m_stopped || !m_socket || !m_peerReady || (!m_ready && !m_relay)) return;
  QScopedValueRollback guard(m_draining, true);
  const bool network = m_relay ? !m_receivePcm : sending();
  const auto pending = [&] {
    return network ? m_socket->bytesToWrite() + m_socket->encryptedBytesToWrite() : m_worker->bytesToWrite();
  };
  if (!m_pcm.drain(pending, [&](const QByteArray &block) {
    if (network && m_media) return m_media->write(block) ? qint64(block.size()) : qint64(-1);
    return network ? m_socket->write(block) : m_worker->write(block);
  }, !network)) stop(tr("Falha no canal de áudio."));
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
  if (m_deadline.isActive()) { m_deadline.stop(); m_statistics.start(); if (active) active(); }
  if (!m_playout.isActive()) m_playout.start();
  readMedia();
}
void AudioLink::receive()
{
  if (!m_socket || m_stopped || !m_socket->isEncrypted()) return;
  if (!m_authenticated) {
    if (m_listening) {
      if (m_socket->bytesAvailable() < m_token.size()) return;
      const auto proof = m_socket->peek(m_token.size());
      m_repair = proof == mediaToken(m_token, true);
      if (m_repair || proof == mediaToken(m_token)) {
        if (m_socket->bytesAvailable() < m_token.size()+2) return;
        m_socket->read(m_token.size());
        const auto peerPort = qFromBigEndian<quint16>(m_socket->read(2).constData());
        m_media = std::make_unique<SrtpMedia>(m_kind == "speaker" ? 960 : 480);
        const auto localPort = m_media->bind(m_socket->peerAddress());
        QByteArray key(30, Qt::Uninitialized);
        for (auto &byte : key) byte = char(QRandomGenerator::system()->generate());
        if (!configureMedia(key, peerPort)) { stop(tr("Falha no canal de áudio.")); return; }
        m_socket->write("A" + portBytes(localPort) + key);
      } else {
        if (m_socket->read(m_token.size()) != m_token) { stop(tr("Autorização de áudio inválida.")); return; }
        m_socket->write("A", 1);
      }
      m_server.close();
    } else {
      if (m_socket->bytesAvailable() < (m_offerSrtp ? 33 : 1)) return;
      if (m_socket->read(1) != "A") { stop(tr("Autorização de áudio inválida.")); return; }
      if (m_offerSrtp) {
        const auto peerPort = qFromBigEndian<quint16>(m_socket->read(2).constData());
        if (!configureMedia(m_socket->read(30), peerPort)) { stop(tr("Falha no canal de áudio.")); return; }
      }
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
    if (m_deadline.isActive()) { m_deadline.stop(); m_statistics.start(); if (active) active(); }
    if (!sending() && !m_playout.isActive()) m_playout.start();
    readMedia();
  }
}

bool AudioLink::configureMedia(QByteArray key, quint16 peerPort)
{
  const bool source = m_relay ? !m_receivePcm : sending();
  m_media->deliver = [this](const QByteArray &bytes) {
    if (!m_stopped && m_peerReady && (m_ready || (m_relay && m_relay->m_peerReady))) acceptPcm(bytes);
  };
  return m_media->configure(m_socket, peerPort, key, source, m_repair);
}
void AudioLink::acceptPcm(const QByteArray &bytes)
{
  if (m_relay) m_relay->sendPcm(bytes);
  else { m_pcm.append(bytes); drainPcm(); }
}
void AudioLink::readMedia()
{
  if (m_media) {
    if (!m_media->readControl()) stop(tr("Falha no canal de áudio."));
  } else {
    const auto bytes = m_socket->readAll();
    if (m_relay ? m_receivePcm : !sending()) acceptPcm(bytes);
  }
}
