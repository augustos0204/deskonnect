# SPDX-FileCopyrightText: (C) 2025 Deskflow Developers
# SPDX-License-Identifier: MIT

add_subdirectory(config)
add_subdirectory(core)

create_test(
  NAME LoggerTests
  DEPENDS gui
  SOURCE LoggerTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/gui"
)

if(UNIX AND BUILD_TAURI_UI)
  find_package(Python3 QUIET COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_test(NAME DiscoveryDesktopSessionTest COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/desktop_session_test.py" "$<TARGET_FILE:deskonnect-session>")
    set_tests_properties(DiscoveryDesktopSessionTest PROPERTIES TIMEOUT 20)
  endif()
endif()
