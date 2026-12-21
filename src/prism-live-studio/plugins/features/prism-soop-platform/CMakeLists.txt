project(prism-soop-platform)

find_package(Qt6 REQUIRED COMPONENTS Widgets)

add_library(${PROJECT_NAME} MODULE plugin-main.cpp SoopPlatform.cpp SoopLiveInfo.cpp)
target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_17)
target_link_libraries(${PROJECT_NAME} PRIVATE OBS::libobs OBS::frontend-api Qt6::Widgets libprism)
set_target_properties_obs(${PROJECT_NAME} PROPERTIES FOLDER "prism/plugins/features/live/platforms" PREFIX "")
target_install_resources(${PROJECT_NAME})
