# SPDX-FileCopyrightText: (C) 2025 Deskflow Developers
# SPDX-License-Identifier: MIT

if(WIN32)
  set(extra_libs version)
endif()

create_test(
  NAME SecureUtilsTests
  DEPENDS net
  LIBS base arch mt io ${extra_libs}
  SOURCE SecureUtilsTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/net"
)

create_test(
  NAME FingerprintTests
  DEPENDS net
  LIBS base arch mt io ${extra_libs}
  SOURCE FingerprintTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/net"
)

create_test(
  NAME FingerprintDatabaseTests
  DEPENDS net
  LIBS base arch mt io ${extra_libs}
  SOURCE FingerprintDatabaseTests.cpp
  WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/src/lib/net"
)



create_test(
  NAME ServerDiscoveryTests
  DEPENDS net
  LIBS base arch mt io ${extra_libs}
  SOURCE ServerDiscoveryTests.cpp
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME DiscoveryCliTests COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/discovery_cli_tests.py" "$<TARGET_FILE:${CMAKE_PROJECT_NAME}-core>")
  set_tests_properties(DiscoveryCliTests PROPERTIES TIMEOUT 60)
  add_dependencies(ServerDiscoveryTests ${CMAKE_PROJECT_NAME}-core)
endif()

set(DESKFLOW_INTEROP_CORE "" CACHE FILEPATH "Path to an upstream Deskflow core for the Linux interoperability test")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND Python3_Interpreter_FOUND AND DESKFLOW_INTEROP_CORE)
  add_test(NAME DeskflowInteropTest COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/deskflow_interop_test.py"
    "$<TARGET_FILE:${CMAKE_PROJECT_NAME}-core>" "${DESKFLOW_INTEROP_CORE}")
  set_tests_properties(DeskflowInteropTest PROPERTIES TIMEOUT 150)
  find_program(XINPUT_EXECUTABLE xinput)
  find_program(XDOTOOL_EXECUTABLE xdotool)
  if(BUILD_X11_SUPPORT AND XINPUT_EXECUTABLE AND XDOTOOL_EXECUTABLE)
    add_test(NAME DeskflowReceiveInputTest COMMAND "${Python3_EXECUTABLE}" -B
      "${CMAKE_CURRENT_SOURCE_DIR}/deskflow_interop_test.py"
      "$<TARGET_FILE:${CMAKE_PROJECT_NAME}-core>" "${DESKFLOW_INTEROP_CORE}" --receive-input)
    add_test(NAME SharedInputTest COMMAND "${Python3_EXECUTABLE}" -B
      "${CMAKE_CURRENT_SOURCE_DIR}/deskflow_interop_test.py"
      "$<TARGET_FILE:${CMAKE_PROJECT_NAME}-core>" "${DESKFLOW_INTEROP_CORE}" --shared-input)
    set_tests_properties(SharedInputTest PROPERTIES TIMEOUT 90)
  endif()
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND BUILD_X11_SUPPORT AND Python3_Interpreter_FOUND)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(LIBEIS QUIET IMPORTED_TARGET libeis-1.0)
  find_program(DBUS_RUN_SESSION dbus-run-session)
  find_program(XVFB_RUN xvfb-run)
  find_program(XINPUT_EXECUTABLE xinput)
  find_program(XDOTOOL_EXECUTABLE xdotool)
  set(SYNERGY_INTEROP_SERVER "" CACHE FILEPATH "Synergy server to test receiving mouse and keyboard on Linux")
  if(SYNERGY_INTEROP_SERVER AND XVFB_RUN AND XINPUT_EXECUTABLE AND XDOTOOL_EXECUTABLE)
    add_test(NAME SynergyReceiveInputTest COMMAND "${Python3_EXECUTABLE}" -B
      "${CMAKE_CURRENT_SOURCE_DIR}/deskflow_interop_test.py"
      "$<TARGET_FILE:${CMAKE_PROJECT_NAME}-core>" "${SYNERGY_INTEROP_SERVER}" --receive-input)
    set_tests_properties(SynergyReceiveInputTest PROPERTIES TIMEOUT 60)
  endif()
  if(LIBEIS_FOUND AND DBUS_RUN_SESSION AND XVFB_RUN AND XINPUT_EXECUTABLE AND XDOTOOL_EXECUTABLE)
    execute_process(COMMAND "${Python3_EXECUTABLE}" -c "import dbus, gi"
      RESULT_VARIABLE portal_test_modules OUTPUT_QUIET ERROR_QUIET)
    if(portal_test_modules EQUAL 0)
      add_executable(wayland-input-fixture wayland_input_eis.c)
      target_link_libraries(wayland-input-fixture PRIVATE PkgConfig::LIBEIS)
      set_target_properties(wayland-input-fixture PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
      add_dependencies(ServerDiscoveryTests wayland-input-fixture)
      add_test(NAME WaylandSharedInputTest COMMAND "${DBUS_RUN_SESSION}" --
        "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/wayland_shared_input.py"
        "$<TARGET_FILE:${CMAKE_PROJECT_NAME}-core>" "$<TARGET_FILE:wayland-input-fixture>" "${DESKFLOW_INTEROP_CORE}")
      set_tests_properties(WaylandSharedInputTest PROPERTIES TIMEOUT 60)
    endif()
  endif()
endif()
