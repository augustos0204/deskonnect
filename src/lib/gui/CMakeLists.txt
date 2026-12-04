# SPDX-FileCopyrightText: (C) 2024 - 2026 Deskflow Developers
# SPDX-FileCopyrightText: (C) 2024 Symless Ltd
# SPDX-License-Identifier: MIT

set(CMAKE_INCLUDE_CURRENT_DIR ON)

if(APPLE)
  set (platform_sources
    OSXHelpers.h
    OSXHelpers.mm
  )
endif()

add_library(gui STATIC ${platform_sources}
    Diagnostic.cpp FileTail.cpp Logger.cpp TlsUtility.cpp config/Computer.cpp config/ComputerList.cpp
    config/ServerConfig.cpp config/ServerEditor.cpp core/CoreProcess.cpp core/NetworkMonitor.cpp
    ipc/CoreIpcClient.cpp ipc/DaemonIpcClient.cpp ipc/IpcClient.cpp)
target_include_directories(gui PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(gui PUBLIC common platform net Qt6::Core Qt6::Network)
