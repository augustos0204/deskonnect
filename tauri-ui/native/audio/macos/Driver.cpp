// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "Properties.h"
#include <aspl/Driver.hpp>
#include <array>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

using namespace deskonnect::audio;
namespace {
using Clock = std::chrono::steady_clock;
class Route final : public aspl::IORequestHandler {
public:
  std::shared_ptr<aspl::Device> device;
  pid_t owner;
  Clock::time_point lastAccess = Clock::now();
  Route(pid_t pid, bool microphone) : owner(pid), ring(microphone ? 48000 : 4 * blockFrames * 4) {}
  void push(const void *data, size_t count) {
    auto src = static_cast<const uint8_t *>(data);
    if (count > ring.size()) { src += count - ring.size(); count = ring.size(); }
    if (count + size > ring.size()) {
      const auto drop = count + size - ring.size();
      pos = (pos + drop) % ring.size(); size -= drop;
    }
    const auto end = (pos + size) % ring.size();
    const auto first = std::min(count, ring.size() - end);
    memcpy(ring.data() + end, src, first); memcpy(ring.data(), src + first, count - first);
    size += count;
  }
  size_t pop(void *data, size_t count) {
    auto dst = static_cast<uint8_t *>(data);
    const auto n = std::min(size, count);
    const auto first = std::min(n, ring.size() - pos);
    memcpy(dst, ring.data() + pos, first); memcpy(dst + first, ring.data(), n - first);
    pos = (pos + n) % ring.size(); size -= n;
    return n;
  }
  void OnReadClientInput(const std::shared_ptr<aspl::Client>&, const std::shared_ptr<aspl::Stream>&,
                         Float64, Float64 timestamp, void *bytes, UInt32 count) override {
    std::unique_lock lock(io, std::try_to_lock);
    if (!lock || count > cached.size()) { memset(bytes, 0, count); return; }
    if (timestamp != cachedTime || count != cachedSize) {
      const auto copied = pop(cached.data(), count);
      memset(cached.data() + copied, 0, count - copied);
      cachedSize = count; cachedTime = timestamp;
    }
    memcpy(bytes, cached.data(), count);
  }
  void OnWriteMixedOutput(const std::shared_ptr<aspl::Stream>&, Float64, Float64, const void *data, UInt32 count) override {
    std::unique_lock lock(io, std::try_to_lock);
    if (lock) push(data, count);
  }
  std::mutex io;
private:
  std::vector<uint8_t> ring;
  std::array<uint8_t, 48000> cached{};
  size_t pos = 0, size = 0, cachedSize = 0;
  Float64 cachedTime = -1;
};

class Plugin final : public aspl::Plugin {
public:
  explicit Plugin(std::shared_ptr<aspl::Context> ctx) : aspl::Plugin(ctx), context(ctx) {
    for (auto key : {microphoneLease, speakerLease, microphoneData, speakerData})
      RegisterCustomProperty(key, []() -> CFPropertyListRef { return CFRetain(kCFBooleanFalse); }, [](CFPropertyListRef) {});
    monitor = std::thread([this] {
      std::unique_lock lock(control);
      while (!done) {
        wake.wait_for(lock, std::chrono::milliseconds(250));
        for (auto &route : routes)
          if (route && Clock::now() - route->lastAccess > std::chrono::seconds(3)) remove(route);
      }
    });
  }
  ~Plugin() override {
    { std::lock_guard lock(control); done = true; }
    wake.notify_all(); monitor.join();
  }
  OSStatus SetPropertyData(AudioObjectID obj, pid_t pid, const AudioObjectPropertyAddress *addr, UInt32 qs,
                           const void *q, UInt32 n, const void *data) override {
    const auto key = addr->mSelector;
    if (key != microphoneLease && key != speakerLease && key != microphoneData)
      return aspl::Plugin::SetPropertyData(obj, pid, addr, qs, q, n, data);
    if (pid <= 0 || n != sizeof(CFPropertyListRef) || !data) return kAudioHardwareIllegalOperationError;
    const auto value = *static_cast<const CFPropertyListRef *>(data);
    if (!value) return kAudioHardwareIllegalOperationError;
    std::lock_guard lock(control);
    auto &r = routes[key == speakerLease];
    if (r && r->owner != pid) return kAudioHardwareIllegalOperationError;
    if (key == microphoneData) {
      if (!r || CFGetTypeID(value) != CFDataGetTypeID()) return kAudioHardwareIllegalOperationError;
      auto pcm = static_cast<CFDataRef>(value);
      const auto count = CFDataGetLength(pcm);
      if (count > blockFrames * 2 || count % 2) return kAudioHardwareBadPropertySizeError;
      if (count) { std::lock_guard io(r->io); r->push(CFDataGetBytePtr(pcm), count); }
    } else if (CFEqual(value, kCFBooleanTrue)) {
      if (!r) {
        const bool mic = key == microphoneLease;
        aspl::DeviceParameters p;
        p.Name = mic ? "Deskonnect Microphone" : "Deskonnect Speaker";
        p.DeviceUID = mic ? "com.deskonnect.audio.microphone" : "com.deskonnect.audio.speaker";
        p.Manufacturer = "Deskonnect"; p.SampleRate = 48000; p.ChannelCount = mic ? 1 : 2;
        p.CanBeDefault = !mic;
        p.CanBeDefaultForSystemSounds = false;
        r = std::make_shared<Route>(pid, mic);
        r->device = std::make_shared<aspl::Device>(context, p);
        r->device->AddStreamWithControlsAsync(mic ? aspl::Direction::Input : aspl::Direction::Output);
        r->device->SetIOHandler(r); AddDevice(r->device);
      }
    } else if (CFEqual(value, kCFBooleanFalse)) { remove(r); return noErr; }
    else return kAudioHardwareIllegalOperationError;
    r->lastAccess = Clock::now();
    return noErr;
  }
  OSStatus GetPropertyData(AudioObjectID obj, pid_t pid, const AudioObjectPropertyAddress *addr, UInt32 qs,
                           const void *q, UInt32 n, UInt32 *used, void *data) const override {
    if (addr->mSelector != speakerData) return aspl::Plugin::GetPropertyData(obj, pid, addr, qs, q, n, used, data);
    std::lock_guard lock(control);
    const auto &r = routes[1];
    if (!r || r->owner != pid || n < sizeof(CFPropertyListRef)) return kAudioHardwareIllegalOperationError;
    std::array<UInt8, 2 * blockFrames * 4> block;
    size_t captured;
    { std::lock_guard io(r->io); captured = r->pop(block.data(), block.size()); }
    r->lastAccess = Clock::now();
    *static_cast<CFDataRef *>(data) = CFDataCreate(nullptr, block.data(), captured);
    *used = sizeof(CFDataRef); return noErr;
  }
private:
  void remove(std::shared_ptr<Route> &r) {
    if (!r) return;
    RemoveDevice(r->device); r->device->SetIOHandler(std::shared_ptr<aspl::IORequestHandler>{});
    r.reset();
  }
  std::shared_ptr<aspl::Context> context;
  mutable std::mutex control;
  std::condition_variable wake;
  std::array<std::shared_ptr<Route>, 2> routes;
  std::thread monitor;
  bool done = false;
};
}
extern "C" __attribute__((visibility("default"))) void *DeskonnectAudioFactory(CFAllocatorRef, CFUUIDRef type)
{
  if (!CFEqual(type, kAudioServerPlugInTypeUUID)) return nullptr;
  static auto context = std::make_shared<aspl::Context>();
  static auto driver = std::make_shared<aspl::Driver>(context, std::make_shared<Plugin>(context));
  return driver->GetReference();
}
