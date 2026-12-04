# SPDX-FileCopyrightText: (C) 2024 Chris Rizzitello <sithlord48@gmail.com>
# SPDX-License-Identifier: MIT

# HACK This is set when the files is included so its the real path
# calling CMAKE_CURRENT_LIST_DIR after include would return the wrong scope var
set(MY_DIR ${CMAKE_CURRENT_LIST_DIR})
set(OSX_BUNDLE ${BUILD_OSX_BUNDLE})

set(OS_STRING "macos-${BUILD_ARCHITECTURE}")

if (OSX_BUNDLE)
  set(_codesign_identity "-")
  set(_codesign_flags "-hardened-runtime -timestamp")
  if (APPLE_CODESIGN_DEV)
    set(_codesign_identity "${APPLE_CODESIGN_DEV}")
  elseif(BUILD_TAURI_UI)
    # Ad-hoc signatures have no Team ID for hardened runtime library validation.
    set(_codesign_flags "")
  endif()
  if(BUILD_TAURI_UI)
    set(_bundle_bin "\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}")
    set(_extra_deploy_args "-no-plugins \"-executable=${_bundle_bin}/${CMAKE_PROJECT_NAME}-core\" \"-executable=${_bundle_bin}/libdeskonnect-session.dylib\"")
    # AppKit and WebKit own the UI. Only TLS backends need plugin deployment.
    foreach(plugin QTlsBackendOpenSSLPlugin QSecureTransportBackendPlugin QTlsBackendCertOnlyPlugin)
      if(TARGET Qt6::${plugin})
        get_target_property(kind Qt6::${plugin} QT_PLUGIN_TYPE)
        set(directory "${CMAKE_PROJECT_PROPER_NAME}.app/Contents/PlugIns/${kind}")
        install(CODE "file(REAL_PATH \"$<TARGET_FILE:Qt6::${plugin}>\" plugin_file)
          file(INSTALL DESTINATION \"\${CMAKE_INSTALL_PREFIX}/${directory}\" TYPE FILE FILES \"\${plugin_file}\")")
        string(APPEND _extra_deploy_args " \"-executable=\${CMAKE_INSTALL_PREFIX}/${directory}/$<TARGET_FILE_NAME:Qt6::${plugin}>\"")
      endif()
    endforeach()

  endif()
  install(CODE "execute_process(COMMAND
    ${DEPLOYQT}
    \"\${CMAKE_INSTALL_PREFIX}/${CMAKE_PROJECT_PROPER_NAME}.app\"
    ${_extra_deploy_args}
    ${_codesign_flags} \"-codesign=${_codesign_identity}\"
  )")
  set(CPACK_PACKAGE_ICON "${MY_DIR}/dmg-volume.icns")
  set(CPACK_DMG_BACKGROUND_IMAGE "${MY_DIR}/dmg-background.tiff")
  set(CPACK_DMG_DS_STORE_SETUP_SCRIPT "${MY_DIR}/generate_ds_store.applescript")
  set(CPACK_DMG_VOLUME_NAME "${CMAKE_PROJECT_PROPER_NAME}")
  set(CPACK_DMG_SLA_USE_RESOURCE_FILE_LICENSE ON)
  set(CPACK_GENERATOR "DragNDrop")
endif()
