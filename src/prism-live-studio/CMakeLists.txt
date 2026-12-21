message(STATUS "prism-live-studio configure.")

if(NOT ENABLE_CORE_MODULES)
  message(FATAL_ERROR "PRISM requires ENABLE_CORE_MODULES=ON")
endif()

set(OBS_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../obs-studio")
set(PRISM_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(EXE_RC_PATH "${PRISM_SRC_DIR}/cmake/bundle/windows/prism-exe.rc.in")
set(LIB_RC_PATH "${PRISM_SRC_DIR}/cmake/bundle/windows/prism-module.rc.in")

set(version_file "${PRISM_SRC_DIR}/../../build/windows/version.txt")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${version_file}")
file(READ "${version_file}" PRISM_VERSION)
string(STRIP "${PRISM_VERSION}" PRISM_VERSION)
if(NOT PRISM_VERSION MATCHES "^[0-9]+[.][0-9]+[.][0-9]+[.][0-9]+$")
  message(FATAL_ERROR "Expected a four-part version in build/windows/version.txt")
endif()
string(REPLACE "." ";" _VERSION_PARTS "${PRISM_VERSION}")
string(REPLACE "." "," windows_version_tuple "${PRISM_VERSION}")
set(PRISM_WINDOWS_VERSION_TUPLE "${windows_version_tuple}" PARENT_SCOPE)
set(PRISM_WINDOWS_VERSION "${PRISM_VERSION}" PARENT_SCOPE)
message(STATUS "prism version: ${PRISM_VERSION}")
list(GET _VERSION_PARTS 0 PRISM_VERSION_MAJOR)
list(GET _VERSION_PARTS 1 PRISM_VERSION_MINOR)
list(GET _VERSION_PARTS 2 PRISM_VERSION_PATCH)
list(GET _VERSION_PARTS 3 PRISM_VERSION_TWEAK)

configure_file("${PRISM_SRC_DIR}/cmake/prism-version.h.in" "${CMAKE_CURRENT_BINARY_DIR}/config/prism-version.h")
include_directories(SYSTEM "${CMAKE_CURRENT_BINARY_DIR}/config")
include_directories("injections/libobs")

if (PERFORMANCE_STATS)
	message(STATUS "PERFORMANCE STATS ON.")
	add_definitions(-DPLS_PERFORMANCE_STATS)
endif()

if(TARGET obs-browser)
	target_compile_definitions(obs-browser PRIVATE PLS_PRISM_VERSION=\"${PRISM_VERSION_MAJOR}.${PRISM_VERSION_MINOR}.${PRISM_VERSION_PATCH}\")
endif()

foreach(path IN LISTS CMAKE_PREFIX_PATH)
    if(EXISTS "${path}/share/obs-deps/VERSION")
		if(EXISTS "${path}/lib/cmake/Qt6/Qt6Config.cmake")
			set(QTDIR ${path})
		endif()
	endif()
endforeach()

function(copy_qt_plugin target plugin)
	foreach(name IN LISTS ARGN)
		install(FILES "${QTDIR}/plugins/${plugin}/${name}$<$<CONFIG:Debug>:d>.dll"
			DESTINATION "${OBS_EXECUTABLE_DESTINATION}/${plugin}" COMPONENT Runtime)
		add_custom_command(
			TARGET ${target}
			POST_BUILD
			COMMAND "${CMAKE_COMMAND}" -E make_directory "${OBS_OUTPUT_DIR}/$<CONFIG>/${OBS_EXECUTABLE_DESTINATION}/${plugin}"
			COMMAND "${CMAKE_COMMAND}"
				"-DCONFIG=$<CONFIG>"
				"-DQT_PLUGIN_DIR=${QTDIR}/plugins/${plugin}"
				"-DNAME=${name}"
				"-DDEST_DIR=${OBS_OUTPUT_DIR}/$<CONFIG>/${OBS_EXECUTABLE_DESTINATION}/${plugin}"
				-P "${PRISM_SRC_DIR}/cmake/copy_qt_plugin.cmake"
			VERBATIM)
	endforeach()
endfunction()

function(copy_to_obs_bin target)
	get_target_property(target_type ${target} TYPE)
	if(target_type STREQUAL "SHARED_LIBRARY")
		install(TARGETS ${target} RUNTIME DESTINATION "${OBS_EXECUTABLE_DESTINATION}" COMPONENT Runtime)
	endif()
	add_custom_command(
		TARGET ${target}
		POST_BUILD
		COMMAND "${CMAKE_COMMAND}" -E make_directory "${OBS_OUTPUT_DIR}/$<CONFIG>/${OBS_EXECUTABLE_DESTINATION}"
		COMMAND
        	"${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:${target}>"
        	"${OBS_OUTPUT_DIR}/$<CONFIG>/${OBS_EXECUTABLE_DESTINATION}/"
		COMMAND
        	"${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_PDB_FILE:${target}>"
        	"${OBS_OUTPUT_DIR}/$<CONFIG>/${OBS_EXECUTABLE_DESTINATION}/"
		VERBATIM)
endfunction()

function(copy_exe_data_to_obs_data target obs_dir)
	foreach(name IN LISTS ARGN)
		set(path "${CMAKE_CURRENT_SOURCE_DIR}/${name}")
		if (IS_DIRECTORY "${path}")
			add_custom_command(
				TARGET ${target}
				POST_BUILD
				COMMAND "${CMAKE_COMMAND}" -E make_directory "${OBS_OUTPUT_DIR}/$<CONFIG>/data/${obs_dir}"
				COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different "${CMAKE_CURRENT_SOURCE_DIR}/${name}" "${OBS_OUTPUT_DIR}/$<CONFIG>/data/${obs_dir}"
				VERBATIM)
		else()
			add_custom_command(
				TARGET ${target}
				POST_BUILD
				COMMAND "${CMAKE_COMMAND}" -E make_directory "${OBS_OUTPUT_DIR}/$<CONFIG>/data/${obs_dir}"
				COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/${name}" "${OBS_OUTPUT_DIR}/$<CONFIG>/data/${obs_dir}"
				VERBATIM)
		endif()
	endforeach()
endfunction()

function(copy_exe_to_obs_plugins target)
	add_custom_command(
		TARGET ${target}
		POST_BUILD
		COMMAND "${CMAKE_COMMAND}" -E make_directory "${OBS_OUTPUT_DIR}/$<CONFIG>/${OBS_PLUGIN_DESTINATION}"
		COMMAND
        	"${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:${target}>"
        	"${OBS_OUTPUT_DIR}/$<CONFIG>/${OBS_PLUGIN_DESTINATION}/"
		COMMAND
        	"${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_PDB_FILE:${target}>"
        	"${OBS_OUTPUT_DIR}/$<CONFIG>/${OBS_PLUGIN_DESTINATION}/"
		VERBATIM)
endfunction()

function(copy_data_to_prism_studio target folder)
	foreach(name IN LISTS ARGN)
		set(path "${CMAKE_CURRENT_SOURCE_DIR}/${name}")
		if (IS_DIRECTORY "${path}")
			install(DIRECTORY "${path}/" DESTINATION "data/prism-studio/${folder}" COMPONENT Runtime)
			add_custom_command(
				TARGET ${target}
				POST_BUILD
				COMMAND "${CMAKE_COMMAND}" -E make_directory "${OBS_OUTPUT_DIR}/$<CONFIG>/data/prism-studio/${folder}"
				COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different "${CMAKE_CURRENT_SOURCE_DIR}/${name}" "${OBS_OUTPUT_DIR}/$<CONFIG>/data/prism-studio/${folder}"
				VERBATIM)
		else()
			install(FILES "${path}" DESTINATION "data/prism-studio/${folder}" COMPONENT Runtime)
			add_custom_command(
				TARGET ${target}
				POST_BUILD
				COMMAND "${CMAKE_COMMAND}" -E make_directory "${OBS_OUTPUT_DIR}/$<CONFIG>/data/prism-studio/${folder}"
				COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/${name}" "${OBS_OUTPUT_DIR}/$<CONFIG>/data/prism-studio/${folder}"
				VERBATIM)
		endif()
	endforeach()
endfunction()

if(OS_WINDOWS AND DEFINED ENV{DEBUG_VS_RELEASE})
	add_compile_options("$<$<CONFIG:RelWithDebInfo>:/Od>")
endif()

add_subdirectory(libs)
add_subdirectory(apps)
add_subdirectory(plugins)

if(OS_WINDOWS AND TARGET prism-info)
  add_subdirectory(cmake/windows/notices)
endif()

# Persist the Qt package selected by this configuration for installer fallback.
get_filename_component(PRISM_QT_ROOT "${Qt6_DIR}/../../.." ABSOLUTE)
file(WRITE "${CMAKE_BINARY_DIR}/prism-qt-root.txt" "${PRISM_QT_ROOT}\n")
