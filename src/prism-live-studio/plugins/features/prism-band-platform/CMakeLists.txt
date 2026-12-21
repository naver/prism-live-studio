project(prism-band-platform)

find_package(Qt6 REQUIRED COMPONENTS Widgets Svg Network)

add_library(${PROJECT_NAME} MODULE)

file(GLOB_RECURSE CODE_FILES CONFIGURE_DEPENDS *.cpp *.h)
target_sources(${PROJECT_NAME} PRIVATE ${CODE_FILES})
target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_17)
target_link_libraries(${PROJECT_NAME} PRIVATE
	OBS::libobs
	OBS::frontend-api
	Qt6::Widgets
	Qt6::Svg
	Qt6::Network
	libprism
	libhttp-client)
set_target_properties(${PROJECT_NAME} PROPERTIES AUTOMOC TRUE AUTOGEN_PARALLEL AUTO)
set_target_properties_obs(${PROJECT_NAME} PROPERTIES FOLDER "prism/plugins/features/live/platforms" PREFIX "")
target_install_resources(${PROJECT_NAME})
