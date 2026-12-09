# SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
include(FetchContent)
set(BUILD_SHARED_LIBS OFF)
set(LIBSRTP_TEST_APPS OFF)
set(ENABLE_WARNINGS_AS_ERRORS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
FetchContent_Declare(audio_srtp
  URL https://codeload.github.com/cisco/libsrtp/tar.gz/refs/tags/v2.7.0
  URL_HASH SHA256=54facb1727a557c2a76b91194dcb2d0a453aaf8e2d0cbbf1e3c2848c323e28ad
  SOURCE_SUBDIR unused)
FetchContent_MakeAvailable(audio_srtp)
add_subdirectory("${audio_srtp_SOURCE_DIR}" "${audio_srtp_BINARY_DIR}/library" EXCLUDE_FROM_ALL)
install(FILES "${audio_srtp_SOURCE_DIR}/LICENSE" DESTINATION "${CMAKE_INSTALL_LICENSE_DIR}/Audio/libSRTP")
