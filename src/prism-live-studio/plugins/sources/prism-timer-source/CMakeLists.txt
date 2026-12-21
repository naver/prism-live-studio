project(prism-timer-source)

find_package(Qt6 REQUIRED COMPONENTS Gui)

add_library(${PROJECT_NAME} MODULE timer-source.cpp timer-display.cpp timer-display.hpp timer-runtime.hpp)
target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_17)
target_link_libraries(${PROJECT_NAME} PRIVATE OBS::libobs OBS::frontend-api Qt6::Gui)
set_target_properties_obs(${PROJECT_NAME} PROPERTIES FOLDER "prism/plugins/sources" PREFIX "")
target_install_resources(${PROJECT_NAME})
