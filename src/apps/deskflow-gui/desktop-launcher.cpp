// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "common/ExitCodes.h"
#include <filesystem>
#include <cstdio>
#include <optional>
#include <string_view>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include <vector>

#endif

// Handle terminal options before starting a webview, including in headless sessions.
static std::optional<int> terminalOption(int count, const std::filesystem::path &argument)
{
  if (count == 0 || (count == 1 && argument == "--reset")) return {};
#ifdef _WIN32
  AttachConsole(ATTACH_PARENT_PROCESS);
#endif
  const bool help = count == 1 && (argument == "-h" || argument == "--help");
  const bool version = count == 1 && (argument == "-v" || argument == "--version");
  const char *message = version ? "Deskonnect " DESKONNECT_VERSION "\n" :
      "Usage: deskonnect [-h|--help] [-v|--version] [--reset]\n";
#ifdef _WIN32
  const HANDLE stream = GetStdHandle(help || version ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
  DWORD written;
  WriteFile(stream, message, static_cast<DWORD>(std::string_view(message).size()), &written, nullptr);
#else
  std::fputs(message, help || version ? stdout : stderr);
#endif
  return help || version ? s_exitSuccess : s_exitArgs;
}

#ifdef _WIN32
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR arguments, int show)
{
  int count;
  auto argv = CommandLineToArgvW(GetCommandLineW(), &count);
  if (!argv) return 1;
  const auto status = terminalOption(count - 1, count == 2 ? argv[1] : L"");
  LocalFree(argv);
  if (status) return *status;
  std::vector<wchar_t> path(32768);
  const auto size = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
  if (!size || size == path.size()) return 1;
  const auto desktop = std::filesystem::path(path.data()).parent_path() / L"deskonnect-desktop.exe";
  const auto result = ShellExecuteW(nullptr, L"open", desktop.c_str(), arguments, nullptr, show);
  return reinterpret_cast<INT_PTR>(result) > 32 ? 0 : 1;
}
#else
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <vector>
#endif

int main(int argc, char **argv)
{
  if (const auto status = terminalOption(argc - 1, argc == 2 ? argv[1] : "")) return *status;
  std::error_code error;
#ifdef __APPLE__
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::vector<char> path(size);
  if (_NSGetExecutablePath(path.data(), &size) != 0) return 1;
  const auto self = std::filesystem::canonical(path.data(), error);
#elif defined(__FreeBSD__)
  const auto self = std::filesystem::canonical("/proc/curproc/file", error);
#else
  const auto self = std::filesystem::canonical("/proc/self/exe", error);
#endif
  if (error) return 1;
  auto desktop = (self.parent_path() / "deskonnect-desktop").string();
  argv[0] = desktop.data();
  execv(desktop.c_str(), argv);
  std::perror("deskonnect-desktop");
  return 1;
}
#endif
