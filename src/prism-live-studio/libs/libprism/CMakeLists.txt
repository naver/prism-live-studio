project(libprism)

find_package(Qt6 REQUIRED COMPONENTS Widgets GuiPrivate Network)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED YES)
set(CMAKE_AUTOMOC TRUE)
set(CMAKE_AUTOUIC TRUE)
set(CMAKE_INCLUDE_CURRENT_DIR TRUE)

add_definitions(-DLIBPRISM_LIB -D_CRT_SECURE_NO_WARNINGS)

file(GLOB_RECURSE CODE_FILES *.cpp *.h *.hpp *.ui)
add_library(${PROJECT_NAME} SHARED ${CODE_FILES})

target_link_libraries(${PROJECT_NAME} Qt6::Widgets Qt6::Network Qt6::GuiPrivate libobs OBS::frontend-api libutils-api liblog libhttp-client libresource)
set_target_properties(${PROJECT_NAME} PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}")
set_target_properties(${PROJECT_NAME} PROPERTIES FOLDER prism/libs)
copy_to_obs_bin(${PROJECT_NAME})
copy_data_to_prism_studio(${PROJECT_NAME} libprism/images data/images)
copy_data_to_prism_studio(${PROJECT_NAME} libprism/resources data/resources)
