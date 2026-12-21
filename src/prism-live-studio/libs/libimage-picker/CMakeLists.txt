project(libimage-picker)

find_package(Qt6 REQUIRED COMPONENTS Widgets Svg)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED YES)
set(CMAKE_AUTOMOC TRUE)
set(CMAKE_AUTOUIC TRUE)

add_definitions(-DLIBIMAGE_PICKER_LIB)

file(GLOB_RECURSE CODE_FILES CONFIGURE_DEPENDS *.cpp *.h *.ui)
add_library(${PROJECT_NAME} SHARED ${CODE_FILES})

target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(${PROJECT_NAME} Qt6::Widgets Qt6::Svg libobs OBS::frontend-api libprism libutils-api liblog)
if(OS_WINDOWS)
	target_link_libraries(${PROJECT_NAME} ole32)
endif()

set_target_properties(${PROJECT_NAME} PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}")
set_target_properties(${PROJECT_NAME} PROPERTIES FOLDER prism/libs)

copy_to_obs_bin(${PROJECT_NAME})
copy_data_to_prism_studio(${PROJECT_NAME} libimage-picker data)
