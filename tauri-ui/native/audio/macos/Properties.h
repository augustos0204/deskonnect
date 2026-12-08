// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once
#include <CoreAudio/CoreAudio.h>
namespace deskonnect::audio {
constexpr auto microphoneLease = 'dkML', speakerLease = 'dkSL', microphoneData = 'dkMD', speakerData = 'dkSD';
constexpr int blockFrames = 480;
inline AudioObjectPropertyAddress address(AudioObjectPropertySelector selector) {
  return {selector, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
}
}
