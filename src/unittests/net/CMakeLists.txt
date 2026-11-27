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
endif()
