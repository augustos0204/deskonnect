// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
// Exercise the compiled HAL bundle in-process without replacing the Mac's audio service.
#include "../native/audio/macos/Properties.h"
#include <CoreAudio/AudioServerPlugIn.h>
#include <dlfcn.h>
#include <cassert>
#include <array>
#include <cstring>
#include <thread>
#include <chrono>
using namespace deskonnect::audio;
int main(int argc, char **argv)
{
  assert(argc == 2);
  void *module = dlopen(argv[1], RTLD_NOW);
  assert(module);
  const auto factory = reinterpret_cast<void *(*)(CFAllocatorRef, CFUUIDRef)>(dlsym(module, "DeskonnectAudioFactory"));
  auto ref = reinterpret_cast<AudioServerPlugInDriverRef>(factory(nullptr, kAudioServerPlugInTypeUUID));
  auto count = [&] {
    UInt32 size = 0;
    auto key = address(kAudioPlugInPropertyDeviceList);
    assert(!(*ref)->GetPropertyDataSize(ref, kAudioObjectPlugInObject, 11, &key, 0, nullptr, &size));
    return size / sizeof(AudioObjectID);
  };
  auto lease = [&](auto selector, int pid, CFBooleanRef value) {
    auto key = address(selector);
    return (*ref)->SetPropertyData(ref, kAudioObjectPlugInObject, pid, &key, 0, nullptr, sizeof(value), &value);
  };
  auto ids = [&](AudioObjectID object, AudioObjectPropertySelector selector, AudioObjectPropertyScope scope) {
    std::array<AudioObjectID, 4> values{};
    auto key = address(selector); key.mScope = scope;
    UInt32 used = 0;
    assert(!(*ref)->GetPropertyData(ref, object, 11, &key, 0, nullptr, sizeof(values), &used, values.data()));
    return values;
  };
  assert(count() == 0);
  assert(!lease(microphoneLease, 11, kCFBooleanTrue));
  const auto mic = ids(kAudioObjectPlugInObject, kAudioPlugInPropertyDeviceList, kAudioObjectPropertyScopeGlobal)[0];
  assert(!lease(speakerLease, 22, kCFBooleanTrue));
  assert(count() == 2);
  const auto both = ids(kAudioObjectPlugInObject, kAudioPlugInPropertyDeviceList, kAudioObjectPropertyScopeGlobal);
  const auto speaker = both[0] == mic ? both[1] : both[0];
  const auto readStream = ids(mic, kAudioDevicePropertyStreams, kAudioObjectPropertyScopeInput)[0];
  const auto writeStream = ids(speaker, kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput)[0];
  const auto outputScope = kAudioObjectPropertyScopeOutput;
  assert(ids(speaker, kAudioDevicePropertyDeviceCanBeDefaultDevice, outputScope)[0] != 0);
  assert(ids(speaker, kAudioDevicePropertyDeviceCanBeDefaultSystemDevice, outputScope)[0] == 0);
  assert(ids(mic, kAudioDevicePropertyDeviceCanBeDefaultDevice, kAudioObjectPropertyScopeInput)[0] == 0);
  AudioServerPlugInIOCycleInfo cycle{};
  std::array<SInt16, 4> samples{4000, -4000, 2000, -2000}, output{};
  CFDataRef data = CFDataCreate(nullptr, reinterpret_cast<const UInt8 *>(samples.data()), sizeof(samples));
  auto input = address(microphoneData);
  assert(!(*ref)->SetPropertyData(ref, kAudioObjectPlugInObject, 11, &input, 0, nullptr, sizeof(data), &data));
  CFRelease(data);
  assert(!(*ref)->DoIOOperation(ref, mic, readStream, 7, kAudioServerPlugInIOOperationReadInput, 4, &cycle, output.data(), nullptr));
  assert(samples == output);
  assert(!(*ref)->DoIOOperation(ref, speaker, writeStream, 8, kAudioServerPlugInIOOperationWriteMix, 2, &cycle, samples.data(), nullptr));
  UInt32 used = 0; data = nullptr;
  auto out = address(speakerData);
  assert((*ref)->GetPropertyData(ref, kAudioObjectPlugInObject, 11, &out, 0, nullptr, sizeof(data), &used, &data) != noErr);
  assert(!(*ref)->GetPropertyData(ref, kAudioObjectPlugInObject, 22, &out, 0, nullptr, sizeof(data), &used, &data));
  assert(CFDataGetLength(data) == sizeof(samples) && !memcmp(samples.data(), CFDataGetBytePtr(data), sizeof(samples)));
  CFRelease(data);
  assert(!(*ref)->GetPropertyData(ref, kAudioObjectPlugInObject, 22, &out, 0, nullptr, sizeof(data), &used, &data));
  assert(CFDataGetLength(data) == 0);
  CFRelease(data);
  // 128- and 512-frame callbacks arrive at a different cadence than the helper.
  // Preserve the exact continuous stereo sequence across uneven reads.
  std::array<SInt16, 1280> waveform;
  for (size_t i = 0; i < waveform.size(); ++i) waveform[i] = static_cast<SInt16>(i + 1);
  assert(!(*ref)->DoIOOperation(ref, speaker, writeStream, 8, kAudioServerPlugInIOOperationWriteMix,
                                128, &cycle, waveform.data(), nullptr));
  assert(!(*ref)->DoIOOperation(ref, speaker, writeStream, 8, kAudioServerPlugInIOOperationWriteMix,
                                512, &cycle, waveform.data() + 256, nullptr));
  assert(!(*ref)->GetPropertyData(ref, kAudioObjectPlugInObject, 22, &out, 0, nullptr, sizeof(data), &used, &data));
  assert(CFDataGetLength(data) == sizeof(waveform));
  assert(!memcmp(waveform.data(), CFDataGetBytePtr(data), sizeof(waveform)));
  CFRelease(data);
  // A delayed reader resumes with the most recent four blocks (40 ms).
  for (short level = 1; level <= 6; ++level) {
    std::array<SInt16, 2 * blockFrames> burst;
    burst.fill(level);
    assert(!(*ref)->DoIOOperation(ref, speaker, writeStream, 8, kAudioServerPlugInIOOperationWriteMix,
                                 blockFrames, &cycle, burst.data(), nullptr));
  }
  data = nullptr;
  assert(!(*ref)->GetPropertyData(ref, kAudioObjectPlugInObject, 22, &out, 0, nullptr, sizeof(data), &used, &data));
  SInt16 oldest;
  memcpy(&oldest, CFDataGetBytePtr(data), sizeof(oldest));
  assert(oldest == 3);
  CFRelease(data);
  assert(lease(microphoneLease, 22, kCFBooleanFalse) != noErr);
  assert(!lease(microphoneLease, 11, kCFBooleanFalse));
  assert(count() == 1);
  std::this_thread::sleep_for(std::chrono::milliseconds(3500));
  assert(count() == 0);
}
