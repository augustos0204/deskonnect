/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Deskflow Developers
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Synergy App Ltd
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include "deskflow/SharedInput.h"
#include <functional>

#include <QJsonObject>
#include <QString>
#include <QUuid>
#include <QElapsedTimer>

#include "deskflow/Clipboard.h"
#include "deskflow/ProtocolTypes.h"
#include "server/ClientProxy.h"

class Event;
class EventQueueTimer;
class IEventQueue;

//! Proxy for client implementing protocol version 1.0
class ClientProxy1_0 : public ClientProxy
{
public:
  ClientProxy1_0(const std::string &name, deskflow::IStream *adoptedStream, IEventQueue *events);
  ClientProxy1_0(ClientProxy1_0 const &) = delete;
  ClientProxy1_0(ClientProxy1_0 &&) = delete;
  ~ClientProxy1_0() override;

  ClientProxy1_0 &operator=(ClientProxy1_0 const &) = delete;
  ClientProxy1_0 &operator=(ClientProxy1_0 &&) = delete;

  void offerLayout(const std::string &canonicalName, bool authenticated)
  {
    m_layoutPeer = canonicalName;
    m_layoutAuthenticated = authenticated;
  }

  std::function<void(deskonnect::input::Input)> sharedInput;
  void sendFeedback(const QJsonObject &state);
  void sendSelector(const QJsonObject &state);
  const QString &layoutSession() const { return m_layoutSession; }

  // IComputer
  bool getClipboard(ClipboardID id, IClipboard *) const override;
  void getShape(int32_t &x, int32_t &y, int32_t &width, int32_t &height) const override;
  void getCursorPos(int32_t &x, int32_t &y) const override;

  // IClient overrides
  void enter(int32_t xAbs, int32_t yAbs, uint32_t seqNum, KeyModifierMask mask, bool forScreensaver) override;
  bool leave() override;
  void setClipboard(ClipboardID, const IClipboard *) override;
  void grabClipboard(ClipboardID) override;
  void setClipboardDirty(ClipboardID, bool) override;
  void keyDown(KeyID, KeyModifierMask, KeyButton, const std::string &) override;
  void keyRepeat(KeyID, KeyModifierMask, int32_t count, KeyButton, const std::string &) override;
  void keyUp(KeyID, KeyModifierMask, KeyButton) override;
  void mouseDown(ButtonID) override;
  void mouseUp(ButtonID) override;
  void mouseMove(int32_t xAbs, int32_t yAbs) override;
  void mouseRelativeMove(int32_t xRel, int32_t yRel) override;
  void mouseWheel(int32_t xDelta, int32_t yDelta) override;
  void screensaver(bool activate) override;
  void resetOptions() override;
  void setOptions(const OptionsList &options) override;
  void sendDragInfo(uint32_t fileCount, const char *info, size_t size) override;
  void fileChunkSending(uint8_t mark, char *data, size_t dataSize) override;
  std::string getSecureInputApp() const override;
  void secureInputNotification(const std::string &app) const override;

protected:
  virtual bool parseHandshakeMessage(const uint8_t *code);
  virtual bool parseMessage(const uint8_t *code);

  virtual void resetHeartbeatRate();
  virtual void setHeartbeatRate(double rate, double alarm);
  virtual void resetHeartbeatTimer();
  virtual void addHeartbeatTimer();
  virtual void removeHeartbeatTimer();
  virtual bool recvClipboard();

private:
  void disconnect();
  void removeHandlers();

  void handleData();
  void handleDisconnect();
  void handleWriteError();
  void handleFlatline();

  bool recvInfo();
  bool recvGrabClipboard();

protected:
  struct ClientClipboard
  {
  public:
    ClientClipboard() = default;

  public:
    Clipboard m_clipboard;
    uint32_t m_sequenceNumber = 0;
    bool m_dirty = true;
  };

  ClientClipboard m_clipboard[kClipboardEnd];

private:
  using MessageParser = bool (ClientProxy1_0::*)(const uint8_t *);

  bool m_audioCapable = false;
  QJsonObject m_audioRequests;
  QString m_inputOffer;
  EventQueueTimer *m_inputWatch = nullptr;
  QElapsedTimer m_inputLease;
  int m_offeredDevices = 3, m_activeDevices = 0;
  void updateInputDevices(int mask);
  bool m_inputGranted = false;
  bool hasInputGrant(const QJsonObject &snapshot) const;
  void updateInputGrant(bool granted);
  int m_feedbackVersion = 0;
  bool m_selectorSupported = false;
  std::string m_layoutPeer;
  bool m_layoutAuthenticated = false;
  const QString m_layoutSession = QUuid::createUuid().toString(QUuid::WithoutBraces);
  QElapsedTimer m_lastIdentification;
  QJsonObject m_peerDetails;
  QString m_lastLayout;
  QElapsedTimer m_lastMove;
  ClientInfo m_info;
  double m_heartbeatAlarm;
  EventQueueTimer *m_heartbeatTimer = nullptr;
  MessageParser m_parser = &ClientProxy1_0::parseHandshakeMessage;
  IEventQueue *m_events;
};
