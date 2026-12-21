# Both the installer and the build-tree application use these Runtime rules.
set(CMAKE_INSTALL_MESSAGE LAZY)
set(notice_destination "${OBS_PLUGIN_DESTINATION}/prism-info/data/licenses")

function(install_notice_group title directory subdir)
  set(files ${ARGN})
  if(NOT files)
    file(GLOB_RECURSE files CONFIGURE_DEPENDS LIST_DIRECTORIES false RELATIVE "${directory}" "${directory}/*")
  endif()
  set(links "")
  foreach(file IN LISTS files)
    cmake_path(GET file PARENT_PATH parent)
    cmake_path(GET file FILENAME name)
    # Give extensionless upstream notices a readable file type on Windows.
    if(NOT name MATCHES "\\.(txt|TXT|html|spdx)$")
      string(APPEND name ".txt")
    endif()
    set(path "${subdir}/${parent}")
    cmake_path(APPEND path "${name}")
    install(FILES "${directory}/${file}" DESTINATION "${notice_destination}/${subdir}/${parent}"
            RENAME "${name}" COMPONENT Runtime)
    string(APPEND links "<li><a href=\"${path}\">${file}</a></li>\n")
  endforeach()
  string(APPEND sections "<details><summary>${title}</summary><ul>\n${links}</ul></details>\n")
  set(sections "${sections}" PARENT_SCOPE)
endfunction()

find_package(MbedTLS 3...<4 REQUIRED)
if(MbedTLS_VERSION VERSION_EQUAL "3.6.4")
  install_notice_group("Mbed TLS 3.6.4 — Copyright The Mbed TLS Contributors"
                       "${CMAKE_CURRENT_SOURCE_DIR}/mbedtls-3.6.4" mbedtls)
endif()

if(TARGET prism-spectralizer)
  include(FetchContent)
  FetchContent_GetProperties(prism_fftw)
  install_notice_group("FFTW — prism-spectralizer" "${prism_fftw_SOURCE_DIR}" fftw AUTHORS COPYRIGHT COPYING)
endif()

if(TARGET obs-browser)
  install_notice_group("Chromium Embedded Framework and Chromium — obs-browser" "${CEF_ROOT_DIR}" cef
                       LICENSE.txt CREDITS.html README.txt)
  install_notice_group("obs-browser — John R. Bradley, Lain Bailey and contributors"
                       "${OBS_SRC_DIR}/plugins/obs-browser" obs-browser COPYING)
  install_notice_group("Browser Source Interaction — CEF and Chromium sample code"
                       "${CMAKE_CURRENT_SOURCE_DIR}/../../../injections/obs-browser/interaction/win"
                       cefclient-interaction NOTICE.txt LICENSE LICENSE.chromium.txt)
endif()

if(TARGET obs-websocket)
  install_notice_group("obs-websocket — Stephane Lepin, Kyle Manning and contributors"
                       "${OBS_SRC_DIR}/plugins/obs-websocket" obs-websocket LICENSE)
endif()

if(TARGET obs-composite-blur)
  install_notice_group("Composite Blur 1.1.0 — FiniteSingularity and contributors"
                       "${PRISM_SRC_DIR}/plugins/sources/obs-composite-blur" composite-blur LICENSE)
endif()

# The Windows frontend configures json11 and BLAKE2 after the PRISM overlay.
if(ENABLE_FRONTEND)
  install_notice_group("json11" "${OBS_SRC_DIR}/deps/json11" json11 LICENSE.txt)
  install_notice_group("BLAKE2" "${OBS_SRC_DIR}/deps/blake2" blake2 LICENSE.blake2)
endif()

if(TARGET w32-pthreads)
  install_notice_group("pthreads-win32" "${OBS_SRC_DIR}/deps/w32-pthreads" pthreads-win32 COPYING COPYING.LIB)
endif()
if(TARGET caption)
  install_notice_group("libcaption" "${OBS_SRC_DIR}/deps/libcaption" libcaption LICENSE.txt)
endif()
if(TARGET obsglad)
  install_notice_group("GLAD — Khronos platform header" "${OBS_SRC_DIR}/deps/glad/include/KHR" glad khrplatform.h)
endif()
if(TARGET libdshowcapture)
  install_notice_group("libdshowcapture — Lain Bailey and contributors" "${OBS_SRC_DIR}/deps/libdshowcapture/src"
                       libdshowcapture COPYING external/capture-device-support/LICENSE)
endif()
if(TARGET decklink)
  install_notice_group("DeckLink SDK — Blackmagic Design" "${OBS_SRC_DIR}/plugins/decklink" decklink LICENSE.decklink-sdk)
endif()

foreach(prefix IN LISTS CMAKE_PREFIX_PATH)
  if(EXISTS "${prefix}/share/obs-deps/VERSION" AND IS_DIRECTORY "${prefix}/licenses/FFmpeg")
    file(STRINGS "${prefix}/share/obs-deps/VERSION" obs_deps_version LIMIT_COUNT 1)
    install_notice_group("OBS dependencies ${obs_deps_version}" "${prefix}/licenses" obs-deps)
    if(obs_deps_version STREQUAL "2026-10-23")
      install_notice_group("FFmpeg 8.1.2 — Windows build" "${CMAKE_CURRENT_SOURCE_DIR}/ffmpeg-8.1.2" ffmpeg)
    endif()
    break()
  endif()
endforeach()

find_package(Qt6 REQUIRED COMPONENTS Core)
get_filename_component(qt_prefix "${Qt6_DIR}/../../.." ABSOLUTE)
if(IS_DIRECTORY "${qt_prefix}/licenses/qt6")
  install_notice_group("Qt ${Qt6_VERSION} — package notices" "${qt_prefix}/licenses/qt6" qt)
endif()
if(IS_DIRECTORY "${qt_prefix}/sbom")
  install_notice_group("Qt ${Qt6_VERSION} — module and third-party SPDX manifests" "${qt_prefix}/sbom" qt/sbom)
endif()
if(Qt6_VERSION VERSION_EQUAL "6.11.1")
  install_notice_group("Qt 6.11.1 — GPL and LGPL version 3" "${CMAKE_CURRENT_SOURCE_DIR}/qt-6.11.1" qt)
endif()
install_notice_group("Qt Flow Layout example — The Qt Company Ltd. (BSD-3-Clause)"
                     "${CMAKE_CURRENT_SOURCE_DIR}/qt-flowlayout" qt-flowlayout BSD-3-Clause.txt)

configure_file(index.html.in index.html @ONLY)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/index.html" DESTINATION "${notice_destination}" COMPONENT Runtime)
add_custom_target(prism-third-party-notices
  COMMAND "${CMAKE_COMMAND}" "-DCMAKE_INSTALL_PREFIX=${OBS_OUTPUT_DIR}/$<CONFIG>"
          "-DCMAKE_INSTALL_CONFIG_NAME=$<CONFIG>" -DCMAKE_INSTALL_COMPONENT=Runtime
          -P "${CMAKE_CURRENT_BINARY_DIR}/cmake_install.cmake"
  VERBATIM)
add_dependencies(prism-info prism-third-party-notices)
