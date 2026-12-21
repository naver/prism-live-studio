project(prism-facebook-platform)

find_package(Qt6 REQUIRED COMPONENTS Widgets Network Svg)

add_library(${PROJECT_NAME} MODULE)

file(GLOB_RECURSE CODE_FILES *.cpp *.h *.ui)
target_sources(${PROJECT_NAME} PRIVATE ${CODE_FILES} FacebookCommon.h FacebookCommon.cpp)
target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_17)

target_link_libraries(${PROJECT_NAME} PRIVATE OBS::libobs OBS::frontend-api Qt6::Widgets Qt6::Network Qt6::Svg libprism libhttp-client)
set_target_properties(${PROJECT_NAME} PROPERTIES AUTOMOC TRUE AUTOUIC TRUE AUTORCC TRUE AUTOGEN_PARALLEL AUTO)
set_target_properties_obs(${PROJECT_NAME} PROPERTIES FOLDER "prism/plugins/features/live/platforms" PREFIX "")
target_install_resources(${PROJECT_NAME})
