# SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
# SPDX-License-Identifier: MIT

find_program(CARGO_EXECUTABLE cargo REQUIRED)
set(manifest "${CMAKE_CURRENT_SOURCE_DIR}/src-tauri/Cargo.toml")
set(profile "$<IF:$<CONFIG:Debug>,debug,release>")
set(cargo_dir "${CMAKE_CURRENT_BINARY_DIR}/cargo")
set(executable "deskonnect-desktop${CMAKE_EXECUTABLE_SUFFIX}")
if(APPLE)
  set(gui_app ${CMAKE_PROJECT_PROPER_NAME})
else()
  set(gui_app ${CMAKE_PROJECT_NAME})
endif()

# Let Cargo track incremental Rust, capability and embedded web asset dependencies.
add_custom_target(deskonnect-desktop ALL
  COMMAND "${CARGO_EXECUTABLE}" build --locked --manifest-path "${manifest}"
          --target-dir "${cargo_dir}" "$<$<NOT:$<CONFIG:Debug>>:--release>"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "${cargo_dir}/${profile}/${executable}" "$<TARGET_FILE_DIR:${gui_app}>/${executable}"
  DEPENDS ${gui_app} deskonnect-core docs app_translations
  COMMAND_EXPAND_LISTS
  USES_TERMINAL
  VERBATIM
)

if(BUILD_OSX_BUNDLE AND APPLE_CODESIGN_DEV)
  set_property(GLOBAL APPEND PROPERTY _MAC_CODESIGN_DEPENDS deskonnect-desktop)
endif()
if(WIN32)
  add_dependencies(deskonnect-desktop deskonnect-daemon)
endif()
install(PROGRAMS "${cargo_dir}/${profile}/${executable}" DESTINATION "${CMAKE_INSTALL_BINDIR}")
