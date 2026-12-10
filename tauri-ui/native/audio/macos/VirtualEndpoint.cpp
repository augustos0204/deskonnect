// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "Properties.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <csignal>
#include <fcntl.h>
#include <string>
#include <thread>
#include <unistd.h>
using namespace deskonnect::audio;

static volatile sig_atomic_t stopping = 0;
static AudioObjectID plugin()
{
  CFStringRef bundle = CFSTR("com.deskonnect.audio.driver");
  AudioObjectID result = kAudioObjectUnknown;
  auto query = address(kAudioHardwarePropertyTranslateBundleIDToPlugIn);
  UInt32 size = sizeof(result);
  if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &query, sizeof(bundle), &bundle, &size, &result)) return kAudioObjectUnknown;
  return result;
}
bool macAudioPluginInstalled() { return plugin() != kAudioObjectUnknown; }
std::string installedMacAudioVersion()
{
  auto url = CFURLCreateWithFileSystemPath(nullptr, CFSTR("/Library/Audio/Plug-Ins/HAL/DeskonnectAudio.driver"),
                                           kCFURLPOSIXPathStyle, true);
  auto info = CFBundleCopyInfoDictionaryForURL(url);
  CFRelease(url);
  if (!info) return {};
  auto value = static_cast<CFStringRef>(CFDictionaryGetValue(info, CFSTR("CFBundleShortVersionString")));
  char version[64]{};
  if (value && CFGetTypeID(value) == CFStringGetTypeID())
    CFStringGetCString(value, version, sizeof(version), kCFStringEncodingUTF8);
  CFRelease(info);
  return version;
}
int virtualMacEndpoint(const std::string &mode)
{
  signal(SIGTERM, [](int) { stopping = 1; });
  const auto owner = getppid();
  const auto id = plugin();
  if (!id) return 1;
  const bool mic = mode == "virtual-microphone";
  const auto lease = address(mic ? microphoneLease : speakerLease);
  const auto prop = address(mic ? microphoneData : speakerData);
  CFBooleanRef on = kCFBooleanTrue, off = kCFBooleanFalse;
  if (AudioObjectSetPropertyData(id, &lease, 0, nullptr, sizeof(on), &on)) return 1;
  fprintf(stderr, "DESKONNECT_READY\n"); fflush(stderr);
  std::array<UInt8, blockFrames * 2> pcm{};
  size_t carry = 0;
  if (mic) fcntl(STDIN_FILENO, F_SETFL, fcntl(STDIN_FILENO, F_GETFL) | O_NONBLOCK);
  auto next = std::chrono::steady_clock::now();
  while (!stopping && getppid() == owner) {
    if (mic) {
      auto n = read(STDIN_FILENO, pcm.data() + carry, pcm.size() - carry);
      if (!n || (n < 0 && errno != EAGAIN && errno != EINTR)) break;
      const auto total = carry + (n > 0 ? size_t(n) : 0);
      const auto even = total / 2 * 2;
      CFDataRef chunk = CFDataCreate(nullptr, pcm.data(), even);
      auto status = AudioObjectSetPropertyData(id, &prop, 0, nullptr, sizeof(chunk), &chunk);
      CFRelease(chunk);
      if (status) break;
      carry = total - even;
      if (carry) pcm[0] = pcm[even];
    } else {
      CFDataRef chunk = nullptr; UInt32 size = sizeof(chunk);
      if (AudioObjectGetPropertyData(id, &prop, 0, nullptr, &size, &chunk) || !chunk) break;
      const auto n = size_t(CFDataGetLength(chunk));
      bool ok = !n || (fwrite(CFDataGetBytePtr(chunk), 1, n, stdout) == n && !fflush(stdout));
      CFRelease(chunk);
      if (!ok) break;
    }
    // Missed deadlines are elapsed audio time. Bursting old blocks can congest the TLS route.
    next = std::max(next + std::chrono::milliseconds(10), std::chrono::steady_clock::now());
    std::this_thread::sleep_until(next);
  }
  AudioObjectSetPropertyData(id, &lease, 0, nullptr, sizeof(off), &off);
  return 0;
}
