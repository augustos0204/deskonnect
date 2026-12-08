// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include "base/Event.h"
#include "deskflow/IPlatformComputer.h"
#include "deskflow/SharedInput.h"

namespace deskonnect::input {
inline constexpr EventTypes eventTypes[] = {
    EventTypes::PrimaryComputerMotionOnSecondary,
    EventTypes::PrimaryComputerWheel,
    EventTypes::PrimaryComputerButtonDown,
    EventTypes::PrimaryComputerButtonUp,
    EventTypes::KeyStateKeyDown,
    EventTypes::KeyStateKeyUp,
    EventTypes::KeyStateKeyRepeat
};

inline Input fromEvent(const Event &event)
{
  using enum EventTypes;
  const auto type = event.getType();
  Input input{};
  if (type == PrimaryComputerMotionOnSecondary) {
    auto info = static_cast<const IPlatformComputer::MotionInfo *>(event.getData());
    input = {Motion, info->m_x, info->m_y};
  } else if (type == PrimaryComputerWheel) {
    auto info = static_cast<const IPlatformComputer::WheelInfo *>(event.getData());
    input = {Wheel, info->m_xDelta, info->m_yDelta};
  } else if (type == PrimaryComputerButtonDown || type == PrimaryComputerButtonUp) {
    auto info = static_cast<const IPlatformComputer::ButtonInfo *>(event.getData());
    input = {type == PrimaryComputerButtonDown ? Press : Lift, 0, 0, info->m_button};
  } else {
    auto info = static_cast<const IPlatformComputer::KeyInfo *>(event.getData());
    input = {
        type == KeyStateKeyDown ? KeyDown
        : type == KeyStateKeyUp ? KeyUp
                                : Repeat,
        int32_t(info->m_key), 0, info->m_button, uint16_t(info->m_mask)
    };
  }
  return input;
}
} // namespace deskonnect::input
