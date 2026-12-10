# SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
include(FetchContent)
FetchContent_Declare(audio_miniaudio
  URL https://raw.githubusercontent.com/mackron/miniaudio/f40cf03f80cdb7e741d43e53b7e706e8c1394bcf/miniaudio.h
  URL_HASH SHA256=7e4f3f13c8fe66df2080ac3dd12a89193e3c2463cb7f067c798abd7331cd8ee6
  DOWNLOAD_NAME miniaudio.h DOWNLOAD_NO_EXTRACT TRUE)
FetchContent_MakeAvailable(audio_miniaudio)
add_executable(deskonnect-audio-endpoint HardwareEndpoint.cpp)
target_include_directories(deskonnect-audio-endpoint PRIVATE "${audio_miniaudio_SOURCE_DIR}")
install(TARGETS deskonnect-audio-endpoint RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
if(WIN32)
  target_compile_definitions(deskonnect-audio-endpoint PRIVATE NOMINMAX)
  target_sources(deskonnect-audio-endpoint PRIVATE windows/VirtualEndpoint.cpp windows/InstallDriver.cpp)
  target_link_libraries(deskonnect-audio-endpoint PRIVATE ole32 uuid setupapi newdev)
  set(DESKONNECT_WINDOWS_AUDIO_PACKAGE_DIR "" CACHE PATH "Signed WaveRT driver package for this target architecture")
  if(DESKONNECT_WINDOWS_AUDIO_PACKAGE_DIR)
    foreach(ext inf sys cat)
      install(FILES "${DESKONNECT_WINDOWS_AUDIO_PACKAGE_DIR}/DeskonnectAudio.${ext}"
        DESTINATION "${CMAKE_INSTALL_BINDIR}/Audio")
    endforeach()
  endif()
  return()
endif()

FetchContent_Declare(audio_aspl
  URL https://codeload.github.com/gavv/libASPL/tar.gz/47f688ed6bb637ab8b7f4b36864734b2b1f69b6b
  URL_HASH SHA256=6ea01e80b4413881e47975b5bff3dba03deb8b841b077c222c7b54cdc5dcd5d2
  SOURCE_SUBDIR unused)
FetchContent_MakeAvailable(audio_aspl)
# The pinned archive includes the generated HAL accessors.
file(GLOB aspl_sources "${audio_aspl_SOURCE_DIR}/src/*.cpp")
add_library(DeskonnectAudio MODULE macos/Driver.cpp ${aspl_sources})
target_include_directories(DeskonnectAudio PRIVATE "${audio_aspl_SOURCE_DIR}/include")
target_link_libraries(DeskonnectAudio PRIVATE "-framework CoreAudio" "-framework CoreFoundation")
set_target_properties(DeskonnectAudio PROPERTIES BUNDLE TRUE BUNDLE_EXTENSION driver
  MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/macos/Info.plist")
target_sources(deskonnect-audio-endpoint PRIVATE macos/VirtualEndpoint.cpp)
target_link_libraries(deskonnect-audio-endpoint PRIVATE "-framework CoreAudio" "-framework AudioToolbox" "-framework CoreFoundation")
if(BUILD_OSX_BUNDLE)
  set_target_properties(deskonnect-audio-endpoint PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "$<TARGET_BUNDLE_CONTENT_DIR:${CMAKE_PROJECT_PROPER_NAME}>/MacOS")
endif()
set(hal_plist "${CMAKE_CURRENT_SOURCE_DIR}/macos/Info.plist")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${hal_plist}")
execute_process(COMMAND /usr/libexec/PlistBuddy -c "Print CFBundleShortVersionString" "${hal_plist}"
  OUTPUT_VARIABLE hal_version OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
target_compile_definitions(deskonnect-audio-endpoint PRIVATE DESKONNECT_HAL_VERSION="${hal_version}")
set(audio_stage "${CMAKE_CURRENT_BINARY_DIR}/hal")
set(audio_package "${CMAKE_CURRENT_BINARY_DIR}/DeskonnectAudio.pkg")
set(audio_signer "-")
if(APPLE_CODESIGN_DEV)
  set(audio_signer "${APPLE_CODESIGN_DEV}")
endif()
set(DESKONNECT_INSTALLER_IDENTITY "" CACHE STRING "Developer ID Installer identity for the optional HAL package")
if(DESKONNECT_INSTALLER_IDENTITY)
  set(pkg_sign --sign "${DESKONNECT_INSTALLER_IDENTITY}")
endif()
add_custom_command(OUTPUT "${audio_package}"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "$<TARGET_BUNDLE_DIR:DeskonnectAudio>" "${audio_stage}/DeskonnectAudio.driver"
  COMMAND /usr/bin/codesign --force --sign "${audio_signer}" "${audio_stage}/DeskonnectAudio.driver"
  COMMAND /usr/bin/pkgbuild --root "${audio_stage}" --ownership recommended
    --scripts "${CMAKE_CURRENT_SOURCE_DIR}/macos/pkg-scripts"
    --identifier com.deskonnect.audio.hal --version "${hal_version}" --install-location /Library/Audio/Plug-Ins/HAL
    ${pkg_sign} "${audio_package}"
  DEPENDS DeskonnectAudio macos/Info.plist macos/pkg-scripts/postinstall VERBATIM)
add_custom_target(deskonnect-audio-package ALL DEPENDS "${audio_package}")
install(FILES "${audio_package}" DESTINATION "${CMAKE_INSTALL_LICENSE_DIR}/Audio")
install(FILES "${audio_aspl_SOURCE_DIR}/LICENSE" "${audio_aspl_SOURCE_DIR}/LICENSE.apple2012"
  "${audio_aspl_SOURCE_DIR}/LICENSE.apple2020" DESTINATION "${CMAKE_INSTALL_LICENSE_DIR}/Audio/libASPL")
