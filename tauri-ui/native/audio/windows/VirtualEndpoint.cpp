// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include <windows.h>
#include <winioctl.h>
#include "AudioControl.h"
#include <array>
#include <chrono>
#include <cstdio>
#include <thread>
bool windowsAudioDriverInstalled()
{
  wchar_t path[256];
  return QueryDosDeviceW(L"DeskonnectSpeaker", path, 256) && QueryDosDeviceW(L"DeskonnectMicrophone", path, 256);
}
int virtualWindowsEndpoint(bool microphone)
{
  HANDLE device = CreateFileW(microphone ? L"\\\\.\\DeskonnectMicrophone" : L"\\\\.\\DeskonnectSpeaker",
                              GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (device == INVALID_HANDLE_VALUE) return 1;
  DWORD transferred;
  if (!DeviceIoControl(device, DK_AUDIO_START, nullptr, 0, nullptr, 0, &transferred, nullptr)) { CloseHandle(device); return 1; }
  fputs("DESKONNECT_READY\n", stderr); fflush(stderr);
  std::array<short, 960> block;
  auto next = std::chrono::steady_clock::now();
  while (true) {
    if (microphone) {
      const auto n = fread(block.data(), sizeof(short), 480, stdin);
      if (!n || !DeviceIoControl(device, DK_AUDIO_PCM, block.data(), DWORD(n * sizeof(short)), nullptr, 0, &transferred, nullptr)) break;
    } else {
      if (!DeviceIoControl(device, DK_AUDIO_PCM, nullptr, 0, block.data(), sizeof(block), &transferred, nullptr)) break;
      if (fwrite(block.data(), 1, transferred, stdout) != transferred || fflush(stdout)) break;
      next += std::chrono::milliseconds(10);
      std::this_thread::sleep_until(next);
    }
  }
  CloseHandle(device);
  return 0;
}
