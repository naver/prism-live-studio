project(prism-dual-output)

find_package(Qt6 REQUIRED COMPONENTS Widgets Svg)

add_library(${PROJECT_NAME} MODULE)

file(GLOB_RECURSE CODE_FILES CONFIGURE_DEPENDS *.cpp *.h)
target_sources(${PROJECT_NAME} PRIVATE ${CODE_FILES})
target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_17)

target_link_libraries(${PROJECT_NAME} PRIVATE OBS::libobs OBS::frontend-api Qt6::Widgets Qt6::Svg libprism liblog libutils-api libsource-property)
if(OS_WINDOWS)
	find_package(Detours REQUIRED)
	target_link_libraries(${PROJECT_NAME} PRIVATE Detours::Detours)
endif()
set_target_properties(${PROJECT_NAME} PROPERTIES AUTOMOC TRUE AUTOUIC TRUE AUTORCC TRUE AUTOGEN_PARALLEL AUTO)
set_target_properties_obs(${PROJECT_NAME} PROPERTIES FOLDER "prism/plugins/features" PREFIX "")
target_install_resources(${PROJECT_NAME})
