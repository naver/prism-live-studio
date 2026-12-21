project(prism-sticker)

find_package(Qt6 REQUIRED COMPONENTS Widgets)
find_package(FFmpeg REQUIRED COMPONENTS avformat avcodec avutil)

if(NOT TARGET OBS::properties-view)
  add_subdirectory("${CMAKE_SOURCE_DIR}/shared/properties-view" "${CMAKE_BINARY_DIR}/shared/properties-view")
endif()

add_library(${PROJECT_NAME} MODULE plugin-main.cpp sticker-sidebar.cpp)
target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_17)
target_link_libraries(${PROJECT_NAME} PRIVATE OBS::libobs OBS::frontend-api OBS::properties-view Qt6::Widgets
    libprism libsource-property FFmpeg::avformat FFmpeg::avcodec FFmpeg::avutil)
set_target_properties_obs(${PROJECT_NAME} PROPERTIES FOLDER "prism/plugins/sources" PREFIX "" AUTOMOC ON)
target_install_resources(${PROJECT_NAME})

if(OS_MACOS AND TARGET obs-studio)
  add_dependencies(obs-studio ${PROJECT_NAME})
  set_property(TARGET obs-studio APPEND PROPERTY XCODE_EMBED_PLUGINS ${PROJECT_NAME})
endif()
