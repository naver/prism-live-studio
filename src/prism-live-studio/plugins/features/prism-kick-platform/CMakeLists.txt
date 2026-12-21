project(prism-kick-platform)

find_package(Qt6 REQUIRED COMPONENTS Widgets Svg Network)

set(PLS_API_COMMON_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../common)

add_library(${PROJECT_NAME} MODULE)
# Reconfigure when source or resource files are added or removed.
file(GLOB_RECURSE CODE_FILES CONFIGURE_DEPENDS *.cpp *.h *.hpp *.ui *.css)
file(GLOB_RECURSE RESOURCE_FILES CONFIGURE_DEPENDS data/*)
target_sources(${PROJECT_NAME} PRIVATE
	${CODE_FILES}
	${PLS_API_COMMON_DIR}/PLSAPICommon.cpp
	${PLS_API_COMMON_DIR}/PLSAPICommon.h)
target_include_directories(${PROJECT_NAME} PRIVATE ${PLS_API_COMMON_DIR})
target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_17)
target_link_libraries(${PROJECT_NAME} PRIVATE
	OBS::libobs OBS::frontend-api OBS::browser-panels Qt6::Widgets Qt6::Svg Qt6::Network libprism libhttp-client)
set_target_properties(${PROJECT_NAME} PROPERTIES AUTOMOC TRUE AUTOUIC TRUE AUTOGEN_PARALLEL AUTO)
set_target_properties_obs(${PROJECT_NAME} PROPERTIES FOLDER "prism/plugins/features/live/platforms" PREFIX "")
target_install_resources(${PROJECT_NAME})
