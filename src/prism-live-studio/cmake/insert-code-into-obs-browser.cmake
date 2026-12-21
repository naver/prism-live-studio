# ------------------------------------------------------------------------------
# Insert PRISM browser-panel and interaction code into the OBS obs-browser
# target after OBS creates the obs-browser subdirectory target.
# ------------------------------------------------------------------------------
if(NOT TARGET obs-browser)
  return()
endif()

set(PRISM_OBS_BROWSER_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../obs-studio/plugins/obs-browser")
set(PRISM_OBS_BROWSER_DATA_DIR "${CMAKE_CURRENT_LIST_DIR}/../injections/obs-browser")
set(PRISM_OBS_BROWSER_PANEL_DIR "${PRISM_OBS_BROWSER_DATA_DIR}/panel")
set(PRISM_INTERACTION_ROOT "${PRISM_OBS_BROWSER_DATA_DIR}/interaction")

if(OS_WINDOWS)
  set(PRISM_OBS_BROWSER_RESOURCE_DESTINATION "${OBS_PLUGIN_DESTINATION}/obs-browser/data")
else()
  set(PRISM_OBS_BROWSER_RESOURCE_DESTINATION "${OBS_DATA_DESTINATION}/obs-plugins/obs-browser")
endif()

function(prism_obs_browser_add_resource resource)
  if(ARGN)
    list(GET ARGN 0 target_destination)
  else()
    set(target_destination "${PRISM_OBS_BROWSER_RESOURCE_DESTINATION}")
  endif()

  install(FILES "${resource}" DESTINATION "${target_destination}" COMPONENT Runtime)

  get_filename_component(resource_name "${resource}" NAME)
  set(resource_output_dir "${OBS_OUTPUT_DIR}/$<CONFIG>/${target_destination}")
  add_custom_command(
    TARGET prism_obs_browser_resources
    POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${resource_output_dir}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${resource}"
            "${resource_output_dir}/${resource_name}"
    VERBATIM)

  source_group("Resources" FILES "${resource}")
endfunction()

add_custom_target(prism_obs_browser_resources)
set_target_properties(
  prism_obs_browser_resources
  PROPERTIES FOLDER "plugins/obs-browser")
add_dependencies(obs-browser prism_obs_browser_resources)

if(ENABLE_BROWSER_PANELS AND TARGET browser-panels)
  target_sources(browser-panels INTERFACE "${PRISM_OBS_BROWSER_PANEL_DIR}/PLSBrowserPanel.h")
  target_include_directories(browser-panels INTERFACE "${PRISM_OBS_BROWSER_PANEL_DIR}")

  target_sources(
    obs-browser
    PRIVATE
            "${PRISM_OBS_BROWSER_PANEL_DIR}/pls-browser-ext.cpp"
            "${PRISM_OBS_BROWSER_PANEL_DIR}/pls-browser-ext.h")
  target_include_directories(obs-browser PRIVATE "${PRISM_OBS_BROWSER_PANEL_DIR}")
endif()

prism_obs_browser_add_resource("${PRISM_OBS_BROWSER_DATA_DIR}/prism-error.html")

if(OS_WINDOWS)
  set(PRISM_INTERACTION_RESOURCE_ROOT "${PRISM_INTERACTION_ROOT}/resources/images")
  set(PRISM_INTERACTION_RESOURCE_DESTINATION "${PRISM_OBS_BROWSER_RESOURCE_DESTINATION}/images")

  prism_obs_browser_add_resource("${PRISM_INTERACTION_RESOURCE_ROOT}/PRISMLiveStudio.ico"
                                 "${PRISM_INTERACTION_RESOURCE_DESTINATION}")

  target_sources(
    obs-browser
    PRIVATE
            "${PRISM_INTERACTION_ROOT}/win/interaction_def.h"
            "${PRISM_INTERACTION_ROOT}/win/interaction_delegate.cpp"
            "${PRISM_INTERACTION_ROOT}/win/interaction_delegate.h"
            "${PRISM_INTERACTION_ROOT}/win/interaction_hdc.hpp"
            "${PRISM_INTERACTION_ROOT}/win/interaction_main.h"
            "${PRISM_INTERACTION_ROOT}/win/interaction_main_win.cpp"
            "${PRISM_INTERACTION_ROOT}/win/interaction_main_win.h"
            "${PRISM_INTERACTION_ROOT}/win/interaction_manager.cpp"
            "${PRISM_INTERACTION_ROOT}/win/interaction_manager.h"
            "${PRISM_INTERACTION_ROOT}/win/interaction_util_win.hpp"
            "${PRISM_INTERACTION_ROOT}/win/interaction_view.h"
            "${PRISM_INTERACTION_ROOT}/win/interaction_view_win.cpp"
            "${PRISM_INTERACTION_ROOT}/win/interaction_view_win.h"
            "${PRISM_INTERACTION_ROOT}/win/interaction_window_helper.cpp"
            "${PRISM_INTERACTION_ROOT}/win/interaction_window_helper.h"
            "${PRISM_INTERACTION_ROOT}/win/osr_ime_handler_win.cc"
            "${PRISM_INTERACTION_ROOT}/win/osr_ime_handler_win.h")
  target_include_directories(obs-browser PRIVATE "${PRISM_OBS_BROWSER_ROOT}" "${PRISM_INTERACTION_ROOT}/win")
  # CEF's release wrapper uses the NDEBUG layout of its reference-counted types.
  target_compile_definitions(obs-browser PRIVATE $<$<NOT:$<CONFIG:Debug>>:NDEBUG>)
  target_link_libraries(obs-browser PRIVATE Qt::Core Imm32 Comctl32 WinMM)
  set_target_properties(obs-browser PROPERTIES AUTOMOC ON)
endif()
