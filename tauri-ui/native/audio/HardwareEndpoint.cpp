// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#define MA_NO_ENGINE
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#include "PlaybackClock.h"
#include "PlaybackContinuity.h"
#include <atomic>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
int configureWindowsAudioDriver(bool install);
bool windowsAudioDriverInstalled();
int virtualWindowsEndpoint(bool microphone);
#endif
#ifdef __APPLE__
int virtualMacEndpoint(const std::string &mode);
bool macAudioPluginInstalled();
std::string installedMacAudioVersion();
#endif

namespace {
struct Audio {
  ma_pcm_rb ring;
  PlaybackContinuity continuity;
  std::atomic<unsigned> targetFrames{720};
  bool capture;
  unsigned channels;
  std::atomic<uint64_t> played{0}, missing{0};
};
std::string identifier(const ma_device_id &id)
{
#ifdef __APPLE__
  const auto *bytes = reinterpret_cast<const unsigned char *>(id.coreaudio);
  auto size = strlen(id.coreaudio);
#else
  const auto *bytes = reinterpret_cast<const unsigned char *>(id.wasapi);
  size_t size = 0;
  while (size < sizeof(id.wasapi) / sizeof(id.wasapi[0]) && id.wasapi[size]) ++size;
  size *= sizeof(id.wasapi[0]);
#endif
  constexpr char hex[] = "0123456789abcdef";
  std::string out;
  for (size_t i = 0; i < size; ++i) { out += hex[bytes[i] >> 4]; out += hex[bytes[i] & 15]; }
  return out;
}
std::string json(const char *name)
{
  std::string text = "\"";
  for (auto p = name; *p; ++p) {
    if (static_cast<unsigned char>(*p) < 32) continue;
    if (*p == '"' || *p == '\\') text += '\\';
    text += *p;
  }
  return text + '"';
}
unsigned transfer(Audio &audio, void *samples, unsigned frames, bool write)
{
  auto *p = static_cast<short *>(samples);
  unsigned done = 0;
  while (done < frames) {
    ma_uint32 n = frames - done;
    void *buf = nullptr;
    const auto result = write ? ma_pcm_rb_acquire_write(&audio.ring, &n, &buf) : ma_pcm_rb_acquire_read(&audio.ring, &n, &buf);
    if (result != MA_SUCCESS || !n) break;
    const auto bytes = n * audio.channels * sizeof(short);
    if (write) { memcpy(buf, p, bytes); ma_pcm_rb_commit_write(&audio.ring, n); }
    else { memcpy(p, buf, bytes); ma_pcm_rb_commit_read(&audio.ring, n); }
    done += n; p += n * audio.channels;
  }
  return done;
}
void process(ma_device *device, void *out, const void *in, ma_uint32 frames)
{
  auto &a = *static_cast<Audio *>(device->pUserData);
  if (a.capture) transfer(a, const_cast<void *>(in), frames, true);
  else {
    const auto copied = a.continuity.ready(ma_pcm_rb_available_read(&a.ring), frames) ? transfer(a, out, frames, false) : 0;
    const auto previous = a.played.fetch_add(copied, std::memory_order_relaxed);
    if (previous || copied) a.missing.fetch_add(frames - copied, std::memory_order_relaxed);
    a.continuity.finish(static_cast<short *>(out), copied, frames);
    a.targetFrames.store(a.continuity.targetFrames(), std::memory_order_relaxed);
  }
}
}
int main(int argc, char **argv)
{
  if (argc < 2) return 64;
  std::string mode = argv[1];
#ifdef __APPLE__
  if (mode == "virtual-microphone" || mode == "virtual-speaker") return virtualMacEndpoint(mode);
  constexpr auto backend = ma_backend_coreaudio;
#else
  if (mode == "driver-status") return windowsAudioDriverInstalled() ? 0 : 1;
  if (mode == "install-driver" || mode == "remove-driver") return configureWindowsAudioDriver(mode == "install-driver");
  constexpr auto backend = ma_backend_wasapi;
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
  if (mode == "virtual-microphone" || mode == "virtual-speaker") return virtualWindowsEndpoint(mode == "virtual-microphone");
#endif
  const bool list = mode == "list" || mode == "inspect";
  if (!list && (argc != 3 || (mode != "microphone" && mode != "speaker"))) return 64;
  ma_context context;
  if (ma_context_init(&backend, 1, nullptr, &context) != MA_SUCCESS) return 1;
  ma_device_info *outputs, *inputs;
  ma_uint32 numOutputs, numInputs;
  if (ma_context_get_devices(&context, &outputs, &numOutputs, &inputs, &numInputs) != MA_SUCCESS) return 1;
  bool found = false, first = true;
  ma_device_id id{};
  if (list) fputs("{\"devices\":[", stdout);
  for (bool input : {false, true}) {
    const auto *devices = input ? inputs : outputs;
    const auto n = input ? numInputs : numOutputs;
    const char *kind = input ? "microphone" : "speaker";
    for (ma_uint32 i = 0; i < n; ++i) {
#ifdef __APPLE__
      const bool own = std::string(devices[i].id.coreaudio).starts_with("com.deskonnect.audio.");
#endif
#ifdef _WIN32
      const bool own = strstr(devices[i].name, "Deskonnect Audio") || strstr(devices[i].name, "Deskonnect Microphone") ||
                       strstr(devices[i].name, "Deskonnect Speaker");
#endif
      if (own && mode != "inspect") continue;
      const auto uid = identifier(devices[i].id);
      if (list) {
        printf("%s{\"name\":%s,\"id\":\"%s\",\"kind\":\"%s\",\"virtual\":%s}",
               first ? "" : ",", json(devices[i].name).c_str(), uid.c_str(), kind, own ? "true" : "false");
        first = false;
      } else if (mode == kind && uid == argv[2]) { id = devices[i].id; found = true; }
    }
  }
  if (list) {
#ifdef __APPLE__
    printf("],\"virtual\":%s,\"installedHal\":%s,\"bundledHal\":\"%s\"}\n", macAudioPluginInstalled() ? "true" : "false",
           json(installedMacAudioVersion().c_str()).c_str(), DESKONNECT_HAL_VERSION);
#else
    printf("],\"virtual\":%s}\n", windowsAudioDriverInstalled() ? "true" : "false");
#endif
    ma_context_uninit(&context);
    return 0;
  }
  const bool followDefault = mode == "speaker" && std::string(argv[2]) == "default";
  if (!found && !followDefault) return 1;
  Audio a{};
  a.capture = mode == "microphone";
  a.channels = a.capture ? 1 : 2;
  if (ma_pcm_rb_init(ma_format_s16, a.channels, a.capture ? 4800 : 1440, nullptr, nullptr, &a.ring) != MA_SUCCESS) return 1;
  auto cfg = ma_device_config_init(a.capture ? ma_device_type_capture : ma_device_type_playback);
  cfg.sampleRate = 48000;
  cfg.periodSizeInMilliseconds = 5;
  cfg.capture.channels = cfg.playback.channels = a.channels;
  cfg.capture.format = cfg.playback.format = ma_format_s16;
  cfg.capture.pDeviceID = cfg.playback.pDeviceID = followDefault ? nullptr : &id;
  cfg.dataCallback = process; cfg.pUserData = &a;
  // The default device is stopped and restarted internally during a native reroute.
  if (!followDefault) cfg.notificationCallback = [](const ma_device_notification *n) {
    if (n->type == ma_device_notification_type_stopped || n->type == ma_device_notification_type_rerouted) std::_Exit(1);
  };
  ma_device device;
  if (ma_device_init(&context, &cfg, &device) != MA_SUCCESS || ma_device_start(&device) != MA_SUCCESS) return 1;
  fputs("DESKONNECT_READY\n", stderr); fflush(stderr);
  std::vector<short> block(480 * a.channels);
  PlaybackClock playbackClock;
  std::vector<short> adjusted(482 * 2);
  auto reportAt = std::chrono::steady_clock::now();
  while (true) {
    if (a.capture) {
      const auto n = transfer(a, block.data(), 480, false);
      if (!n) { std::this_thread::sleep_for(std::chrono::milliseconds(2)); continue; }
      if (fwrite(block.data(), a.channels * sizeof(short), n, stdout) != n || fflush(stdout)) break;
    } else {
      const auto n = fread(block.data(), a.channels * sizeof(short), 240, stdin);
      if (!n) break;
      const auto count = playbackClock.convert(block.data(), n, adjusted.data(), ma_pcm_rb_available_read(&a.ring),
                                               a.targetFrames.load(std::memory_order_relaxed) - 240);
      size_t offset = 0;
      while (offset < count) {
        offset += transfer(a, adjusted.data() + offset * a.channels, count - offset, true);
        if (offset < count) std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
      const auto now = std::chrono::steady_clock::now();
      const auto played = a.played.load(std::memory_order_relaxed);
      if (played && now >= reportAt) {
        fprintf(stderr, "DK_PLAYED %llu %llu %u\n", static_cast<unsigned long long>(played),
                static_cast<unsigned long long>(a.missing.load(std::memory_order_relaxed)), a.targetFrames.load(std::memory_order_relaxed) / 48);
        fflush(stderr);
        reportAt = now + std::chrono::seconds(1);
      }
    }
  }
  return 0;
}
