// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include <windows.h>
#include <setupapi.h>
#include <newdev.h>
#include <devguid.h>
#include <filesystem>
#include <cstdio>
#include <cwchar>

// Run explicitly from an elevated terminal. Touch only our root hardware ID.
int configureWindowsAudioDriver(bool install)
{
  constexpr wchar_t hardware[] = L"ROOT\\DeskonnectAudio\0";
  wchar_t executable[32768];
  const auto len = GetModuleFileNameW(nullptr, executable, 32768);
  if (!len || len >= 32768) return 1;
  const auto inf = std::filesystem::path(executable).parent_path() / L"Audio" / L"DeskonnectAudio.inf";
  if (install && GetFileAttributesW(inf.c_str()) == INVALID_FILE_ATTRIBUTES) {
    fputs("Missing signed Audio/DeskonnectAudio.inf package.\n", stderr); return 1;
  }
  HDEVINFO set = SetupDiGetClassDevsW(&GUID_DEVCLASS_MEDIA, nullptr, nullptr, 0);
  if (set == INVALID_HANDLE_VALUE) return 1;
  SP_DEVINFO_DATA entry{sizeof(SP_DEVINFO_DATA)};
  bool found = false;
  for (DWORD index = 0; SetupDiEnumDeviceInfo(set, index, &entry); ++index) {
    wchar_t ids[1024]{}; DWORD type = 0, used = 0;
    if (!SetupDiGetDeviceRegistryPropertyW(set, &entry, SPDRP_HARDWAREID, &type, reinterpret_cast<BYTE *>(ids),
                                           sizeof(ids) - 2 * sizeof(wchar_t), &used) || type != REG_MULTI_SZ) continue;
    for (auto *id = ids; *id; id += wcslen(id) + 1) if (!_wcsicmp(id, hardware)) { found = true; break; }
    if (found) break;
  }
  bool ok = true, created = false;
  if (!install) {
    if (found) ok = SetupDiCallClassInstaller(DIF_REMOVE, set, &entry);
  } else {
    if (!found) {
      ok = SetupDiCreateDeviceInfoW(set, L"MEDIA", &GUID_DEVCLASS_MEDIA, L"Deskonnect Audio", nullptr, DICD_GENERATE_ID, &entry)
        && SetupDiSetDeviceRegistryPropertyW(set, &entry, SPDRP_HARDWAREID, reinterpret_cast<const BYTE *>(hardware), sizeof(hardware))
        && SetupDiCallClassInstaller(DIF_REGISTERDEVICE, set, &entry);
      created = ok;
    }
    BOOL reboot = FALSE;
    if (ok) ok = UpdateDriverForPlugAndPlayDevicesW(nullptr, hardware, inf.c_str(), 0, &reboot);
    if (ok && reboot) fputs("Restart Windows to finish installing the audio component.\n", stderr);
  }
  const auto error = ok ? ERROR_SUCCESS : GetLastError();
  if (!ok && created) SetupDiCallClassInstaller(DIF_REMOVE, set, &entry);
  SetupDiDestroyDeviceInfoList(set);
  if (!ok) fprintf(stderr, "Windows audio driver setup failed (%lu).\n", error);
  return ok ? 0 : 1;
}
