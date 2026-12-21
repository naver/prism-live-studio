project(prism-custom-rtmp-platform)

find_package(Qt6 REQUIRED COMPONENTS Widgets Svg)

add_library(${PROJECT_NAME} MODULE)

file(GLOB_RECURSE CODE_FILES *.cpp *.h)
file(GLOB_RECURSE UI_FILES *.ui)
target_sources(${PROJECT_NAME} PRIVATE ${CODE_FILES} ${UI_FILES})
target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_17)

target_link_libraries(${PROJECT_NAME} PRIVATE OBS::libobs OBS::frontend-api Qt6::Widgets Qt6::Svg libprism libhttp-client liblog libutils-api)
set_target_properties(${PROJECT_NAME} PROPERTIES AUTOMOC TRUE AUTOUIC TRUE AUTOGEN_PARALLEL AUTO)
set_target_properties_obs(${PROJECT_NAME} PROPERTIES FOLDER "prism/plugins/features/live/platforms" PREFIX "")
target_install_resources(${PROJECT_NAME})
