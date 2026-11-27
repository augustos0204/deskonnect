// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "common/Enums.h"

namespace deskonnect {
enum class TrayStatus { Disconnected, Connecting, Connected, Waiting, Error };

constexpr TrayStatus trayStatus(deskflow::core::ProcessState process, deskflow::core::ConnectionState connection,
                               bool hasClients, bool failed, bool retrying)
{
  using deskflow::core::ConnectionState;
  using deskflow::core::ProcessState;
  if (process == ProcessState::Starting || process == ProcessState::RetryPending)
    return TrayStatus::Connecting;
  if (process == ProcessState::Started) {
    if (connection == ConnectionState::Connected || (connection == ConnectionState::Listening && hasClients))
      return TrayStatus::Connected;
    if (retrying)
      return TrayStatus::Connecting;
    if (!failed && connection == ConnectionState::Listening)
      return TrayStatus::Waiting;
    if (!failed && connection == ConnectionState::Connecting)
      return TrayStatus::Connecting;
  }
  return failed ? TrayStatus::Error : TrayStatus::Disconnected;
}
}
