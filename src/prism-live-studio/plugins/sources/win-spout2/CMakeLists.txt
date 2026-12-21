option(ENABLE_WIN_SPOUT2 "Enable building win-spout2 (Spout2) plugin" ON)
if(NOT ENABLE_WIN_SPOUT2)
  target_disable(win-spout2)
  return()
endif()

include(FetchContent)
block()
  set(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT FALSE)
  set(SPOUT_BUILD_CMT OFF)
  set(SPOUT_BUILD_LIBRARY ON)
  set(SPOUT_BUILD_SPOUTDX ON)
  set(SPOUT_BUILD_SPOUTDX_EXAMPLES OFF)
  set(SKIP_INSTALL_ALL ON)
  FetchContent_Declare(
    prism_spout
    URL https://codeload.github.com/leadedge/Spout2/zip/9db0efadba16e1d884164d348f556922cfc80c50
    URL_HASH SHA256=85a0c53e0f83dfe49985a6363bb3fdbc9b56465045cf0b82b2a340f694d2a052
    EXCLUDE_FROM_ALL)
  FetchContent_MakeAvailable(prism_spout)

  set(sdk "${prism_spout_SOURCE_DIR}/SPOUTSDK")
  target_include_directories(SpoutDX SYSTEM INTERFACE "${sdk}/SpoutDirectX/SpoutDX" "${sdk}/SpoutGL")

  # 2.007.009 ships its factory header in DLL-export mode. Plugin consumers import the factory.
  file(READ "${sdk}/SpoutLibrary/SpoutLibrary.h" factory_header)
  string(REPLACE "#define SPOUTLIBRARY_EXPORTS" "// #define SPOUTLIBRARY_EXPORTS" factory_header "${factory_header}")
  file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/spout-include/SpoutLibrary.h" CONTENT "${factory_header}")
  target_include_directories(SpoutLibrary SYSTEM INTERFACE "${CMAKE_CURRENT_BINARY_DIR}/spout-include")
endblock()

find_package(Qt6 REQUIRED COMPONENTS Widgets)

add_library(win-spout2 MODULE)

target_sources(
  win-spout2
  PRIVATE
    src/win-spout.cpp
    src/win-spout.h
    src/win-spout-source.cpp
    src/win-spout-output.cpp
    src/win-spout-filter.cpp
    src/win-spout-config.cpp
    src/win-spout-config.h
    src/ui/win-spout-output-settings.cpp
    src/ui/win-spout-output-settings.h
    src/ui/win-spout-output-settings.ui)

target_compile_features(win-spout2 PRIVATE cxx_std_17)

target_link_libraries(
  win-spout2
  PRIVATE
    OBS::libobs
    OBS::frontend-api
    OBS::w32-pthreads
    Qt6::Widgets
    libutils-api
    liblog
    SpoutDX
    SpoutLibrary
    libprism)

set_target_properties(
  win-spout2
  PROPERTIES
    AUTOMOC TRUE
    AUTOUIC TRUE
    AUTOUIC_SEARCH_PATHS "${CMAKE_CURRENT_SOURCE_DIR}/src/ui")

# Both SDK entry points link Spout's core statically. OBS loads the two DLLs beside the plugin.
set(spout_runtime_dlls "$<TARGET_FILE:SpoutDX>" "$<TARGET_FILE:SpoutLibrary>")
add_custom_command(
  TARGET win-spout2
  POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${OBS_OUTPUT_DIR}/$<CONFIG>/${OBS_PLUGIN_DESTINATION}/win-spout2"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${spout_runtime_dlls}
          "${OBS_OUTPUT_DIR}/$<CONFIG>/${OBS_PLUGIN_DESTINATION}/win-spout2"
  VERBATIM)

install(FILES ${spout_runtime_dlls} DESTINATION "${OBS_PLUGIN_DESTINATION}/win-spout2" COMPONENT Runtime)

set_target_properties_obs(win-spout2 PROPERTIES FOLDER "prism/plugins/sources" PREFIX "")
