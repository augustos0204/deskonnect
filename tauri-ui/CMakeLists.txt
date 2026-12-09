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

if(APPLE OR WIN32)
  add_subdirectory(native/audio)
endif()
add_subdirectory(native/audio/srtp)
add_library(deskonnect-session SHARED native/DesktopSession.cpp native/audio/AudioLink.cpp native/audio/SrtpMedia.cpp native/audio/AudioSession.cpp)
target_link_libraries(deskonnect-session PRIVATE gui libSRTP::srtp2)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_link_libraries(deskonnect-session PRIVATE Qt6::DBus)
  install(PROGRAMS native/audio/pipewire-endpoint DESTINATION "${CMAKE_INSTALL_BINDIR}" RENAME deskonnect-audio-endpoint)
  configure_file(native/audio/pipewire-endpoint "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/deskonnect-audio-endpoint" COPYONLY)
endif()
if(APPLE)
  set_target_properties(deskonnect-session PROPERTIES INSTALL_RPATH "@loader_path/../Frameworks")
endif()
install(TARGETS deskonnect-session LIBRARY DESTINATION "${CMAKE_INSTALL_BINDIR}" RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

# Let Cargo track incremental Rust, capability and embedded web asset dependencies.
add_custom_target(deskonnect-desktop ALL
  COMMAND "${CMAKE_COMMAND}" -E env "DESKONNECT_SESSION_LIB_DIR=$<TARGET_LINKER_FILE_DIR:deskonnect-session>" "${CARGO_EXECUTABLE}" build --locked --manifest-path "${manifest}"
          --target-dir "${cargo_dir}" "$<$<NOT:$<CONFIG:Debug>>:--release>"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "${cargo_dir}/${profile}/${executable}" "$<TARGET_FILE_DIR:${gui_app}>/${executable}"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:deskonnect-session>" "$<TARGET_FILE_DIR:${gui_app}>"
  DEPENDS deskonnect-session ${gui_app} deskonnect-core docs app_translations
  COMMAND_EXPAND_LISTS
  USES_TERMINAL
  VERBATIM
)

if(TARGET deskonnect-audio-endpoint)
  add_dependencies(deskonnect-desktop deskonnect-audio-endpoint)
endif()
if(TARGET DeskonnectAudio)
  add_dependencies(deskonnect-desktop deskonnect-audio-package)
  if(BUILD_OSX_BUNDLE)
    add_custom_command(TARGET deskonnect-desktop POST_BUILD
      COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:${gui_app}>/Resources/Audio"
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_BINARY_DIR}/native/audio/DeskonnectAudio.pkg"
        "$<TARGET_BUNDLE_CONTENT_DIR:${gui_app}>/Resources/Audio/DeskonnectAudio.pkg" VERBATIM)
  endif()
endif()
if(BUILD_OSX_BUNDLE AND APPLE_CODESIGN_DEV)
  set_property(GLOBAL APPEND PROPERTY _MAC_CODESIGN_DEPENDS deskonnect-desktop)
endif()
if(WIN32)
  add_dependencies(deskonnect-desktop deskonnect-daemon)
  add_custom_command(TARGET deskonnect-desktop POST_BUILD
    COMMAND "${DEPLOYQT}" --no-compiler-runtime --no-system-d3d-compiler --no-opengl-sw --no-quick-import
      --dir "${CMAKE_BINARY_DIR}/qt-depends" --plugindir "${CMAKE_BINARY_DIR}/qt-depends/plugins"
      "$<TARGET_FILE:deskonnect-core>" "$<TARGET_FILE:deskonnect-session>" "$<TARGET_FILE:deskonnect-daemon>"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different "${CMAKE_BINARY_DIR}/qt-depends" "$<TARGET_FILE_DIR:${gui_app}>"
    VERBATIM)
endif()
install(PROGRAMS "${cargo_dir}/${profile}/${executable}" DESTINATION "${CMAKE_INSTALL_BINDIR}")
