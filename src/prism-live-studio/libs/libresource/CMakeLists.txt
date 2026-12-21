project(libresource)

find_package(Qt6Core REQUIRED)

add_definitions(-DPLSRESOURCEHANDLE_LIBRARY -DLIRESOURCE_LIB -D_CRT_SECURE_NO_WARNINGS)
include_directories(${Qt6Core_PRIVATE_INCLUDE_DIRS})
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED YES)
set(CMAKE_CXX_EXTENSIONS NO)
set(CMAKE_AUTOMOC TRUE)

if(OS_WINDOWS)
file(GLOB_RECURSE RESDOWNLOAD-SRC_FILES *.c *.cpp *.cxx *.cc)
file(GLOB_RECURSE RESDOWNLOAD-HDR_FILES *.h *.hpp *.hxx *.hh)
else()
file(GLOB RESDOWNLOAD-SRC_FILES *.c *.cpp *.cxx *.cc)
file(GLOB RESDOWNLOAD-HDR_FILES *.h *.hpp *.hxx *.hh)
endif()

add_library(libresource SHARED ${RESDOWNLOAD-SRC_FILES} ${RESDOWNLOAD-HDR_FILES})

target_link_libraries(libresource PRIVATE Qt6::Core liblog libutils-api libhttp-client)
set_target_properties(libresource PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}")
set_target_properties_obs(libresource PROPERTIES FOLDER prism/libs)
