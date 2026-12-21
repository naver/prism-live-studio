project(libhttp-client)

find_package(Qt6 REQUIRED COMPONENTS Core Network)

add_definitions(-DLIBHTTPCLIENT_LIB -D_CRT_SECURE_NO_WARNINGS)
include_directories(${libutils-api_SOURCE_DIR})

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED YES)

set(CMAKE_INCLUDE_CURRENT_DIR TRUE)
set(CMAKE_AUTOMOC TRUE)

add_library(${PROJECT_NAME} SHARED libhttp-client.cpp libhttp-client.h)

target_link_libraries(${PROJECT_NAME} Qt6::Core Qt6::Network libutils-api liblog)

set_target_properties(${PROJECT_NAME} PROPERTIES FOLDER libs)
set_target_properties(${PROJECT_NAME} PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}")

set_target_properties_obs(${PROJECT_NAME} PROPERTIES FOLDER prism/libs)
copy_qt_plugin(${PROJECT_NAME} tls qcertonlybackend qschannelbackend)
copy_qt_plugin(${PROJECT_NAME} networkinformation qnetworklistmanager)
