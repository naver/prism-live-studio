option(ENABLE_COMPOSITE_BLUR "Enable obs-composite-blur" ON)
if(NOT ENABLE_COMPOSITE_BLUR)
  target_disable(obs-composite-blur)
  return()
endif()

set(target obs-composite-blur)
set(PROJECT_NAME ${target})
set(PROJECT_FULL_NAME "Composite Blur")
set(PROJECT_VERSION 1.1.0)
set(PROJECT_VERSION_MAJOR 1)
set(PROJECT_VERSION_MINOR 1)
set(PROJECT_VERSION_PATCH 0)

find_package(Qt6 REQUIRED COMPONENTS Widgets)

add_library(${target} MODULE)

configure_file(${CMAKE_CURRENT_SOURCE_DIR}/src/version.h.in ${CMAKE_CURRENT_SOURCE_DIR}/src/version.h)

target_sources(
  ${target}
  PRIVATE
    src/obs-composite-blur-filter.c
    src/mask-image-loader.cpp
    src/mask-image-loader.h
    src/obs-composite-blur-plugin.c
    src/obs-composite-blur-properties.cpp
    src/obs-composite-blur-filter.h
    src/blur/gaussian-kernel.c
    src/blur/gaussian-kernel.h
    src/obs-utils.c
    src/obs-utils.h
    src/blur/gaussian.c
    src/blur/gaussian.h
    src/blur/box.c
    src/blur/box.h
    src/blur/pixelate.c
    src/blur/pixelate.h
    src/blur/dual_kawase.c
    src/blur/dual_kawase.h
    src/version.h
)

if(OS_WINDOWS)
  get_filename_component(ISS_FILES_DIR "${CMAKE_BINARY_DIR}\\..\\package" ABSOLUTE)
  file(TO_NATIVE_PATH "${ISS_FILES_DIR}" ISS_FILES_DIR)
  get_filename_component(ISS_PACKAGE_DIR "${CMAKE_PACKAGE_PREFIX}\\.." ABSOLUTE)
  file(TO_NATIVE_PATH "${ISS_PACKAGE_DIR}" ISS_PACKAGE_DIR)
  get_filename_component(ISS_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}" ABSOLUTE)
  file(TO_NATIVE_PATH "${ISS_SOURCE_DIR}" ISS_SOURCE_DIR)
  configure_file("installer.iss.in" "${CMAKE_CURRENT_BINARY_DIR}/installer.iss")
  configure_file(${CMAKE_CURRENT_SOURCE_DIR}/resource.rc.in ${CMAKE_CURRENT_BINARY_DIR}/${target}.rc)
  target_sources(${target} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/${target}.rc)
elseif(OS_MACOS)
  set(MACOS_BUNDLEID "com.finitesingularity.${target}")
  set(MACOSX_PLUGIN_GUI_IDENTIFIER "${MACOS_BUNDLEID}")
  set(MACOSX_PLUGIN_BUNDLE_VERSION "${PROJECT_VERSION}")
  set(MACOSX_PLUGIN_SHORT_VERSION_STRING "1")
  configure_file(cmake/bundle/macos/installer-macos.pkgproj.in ${CMAKE_BINARY_DIR}/installer-macos.generated.pkgproj)
  target_compile_options(${target} PRIVATE -Wall)
endif()

target_compile_features(${target} PRIVATE cxx_std_17)
target_link_libraries(${target} PRIVATE OBS::libobs Qt6::Widgets)

set_target_properties_obs(${target} PROPERTIES FOLDER "prism/plugins/sources" PREFIX "")
