project(libsource-property)

find_package(Qt6 REQUIRED COMPONENTS Widgets Svg)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED YES)
set(CMAKE_AUTOMOC TRUE)
set(CMAKE_AUTOUIC TRUE)
set(CMAKE_AUTOUIC_SEARCH_PATHS "${CMAKE_CURRENT_SOURCE_DIR}/ui")

add_definitions(-DLIBSOURCE_PROPERTY_LIB -D_CRT_SECURE_NO_WARNINGS)

# CONFIGURE_DEPENDS: re-glob at build time so newly added source files (e.g. the
# SP* themed base controls) are picked up without a manual re-configure.
file(GLOB_RECURSE CODE_FILES CONFIGURE_DEPENDS *.cpp *.c *.h *.hpp *.ui)
add_library(${PROJECT_NAME} SHARED ${CODE_FILES})

target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# Match libprism's link conventions (bare libobs target, proven for a prism lib);
# add Svg (SVG icons) + frontend-api (obs_frontend_* used by preview hosting).
# This is a plain SHARED library (NOT an OBS module): its widgets load CSS via
# sp-css.hpp which resolves resources through pls_get_app_data_path_pn
# (libutils-api) + pls_common_css (libprism), not the OBS module context.
target_link_libraries(${PROJECT_NAME} Qt6::Widgets Qt6::Svg libobs OBS::frontend-api libprism libutils-api liblog)

set_target_properties(${PROJECT_NAME} PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}")
set_target_properties(${PROJECT_NAME} PROPERTIES FOLDER prism/libs)
# Deployed like libprism: the DLL goes to bin/64bit (a plain dependency DLL,
# resolved by consumer plugins the same way libprism is), and its data goes to
# data/prism-studio/libsource-property/, where pls_get_app_data_path_pn()
# resolves (-> resources/{css,images}).
copy_to_obs_bin(${PROJECT_NAME})
copy_data_to_prism_studio(${PROJECT_NAME} libsource-property data)
