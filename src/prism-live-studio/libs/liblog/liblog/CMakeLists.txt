project(liblog)

find_package(Qt6Core REQUIRED)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED YES)

add_definitions(-DLIBLOG_LIB -D_CRT_SECURE_NO_WARNINGS)

file(GLOB_RECURSE CODE_FILES *.cpp *.h)
add_library(${PROJECT_NAME} SHARED ${CODE_FILES})

target_link_libraries(${PROJECT_NAME} Qt6::Core libutils-api libobs)

set_target_properties(${PROJECT_NAME} PROPERTIES FOLDER libs/liblog)
set_target_properties(${PROJECT_NAME} PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}")
set_target_properties_obs(${PROJECT_NAME} PROPERTIES FOLDER prism/libs/liblog)
