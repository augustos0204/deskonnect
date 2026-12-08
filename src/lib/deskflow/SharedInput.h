// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <atomic>
#include <cstdint>

namespace deskonnect::input {
// Fixed-size extension packet; layout polling is only used for negotiation.
inline constexpr char packet[] = "DKIN%1i%4i%4i%2i%2i";
enum Kind : uint8_t { Release, Motion, Wheel, Press, Lift, KeyDown, KeyUp, Repeat, Granted, PauseDevices };
enum Devices : int { Mouse = 1, Keyboard = 2, Both = Mouse | Keyboard };
inline int deviceFor(Kind kind) { return kind >= KeyDown && kind <= Repeat ? Keyboard : Mouse; }
inline std::atomic_int localDevices = Both;
inline std::atomic_int captureDevices = 0;
struct Input {
  Kind kind;
  int32_t x = 0, y = 0;
  uint16_t button = 0, mask = 0;
};
inline constexpr int64_t eventTag = 0x444b494e;
inline thread_local bool injecting = false;
inline std::atomic_bool receiving = false;
inline std::atomic_bool capturing = false;
}
