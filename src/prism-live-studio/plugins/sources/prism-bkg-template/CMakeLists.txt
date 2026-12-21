project(prism-bkg-template)

find_package(Qt6 REQUIRED COMPONENTS Widgets Svg)
find_package(FFmpeg REQUIRED COMPONENTS avcodec avformat avutil swscale)

add_library(${PROJECT_NAME} MODULE)

file(GLOB_RECURSE CODE_FILES CONFIGURE_DEPENDS *.c *.cpp *.h *.hpp *.ui)
target_sources(${PROJECT_NAME} PRIVATE ${CODE_FILES})
target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_17)

target_link_libraries(${PROJECT_NAME} PRIVATE
    OBS::libobs OBS::frontend-api
    Qt6::Widgets Qt6::Svg
    FFmpeg::avcodec FFmpeg::avformat FFmpeg::avutil FFmpeg::swscale
    libprism libresource liblog libutils-api libsource-property)

set_target_properties(${PROJECT_NAME} PROPERTIES AUTOMOC TRUE AUTOUIC TRUE AUTOGEN_PARALLEL AUTO)
set_target_properties_obs(${PROJECT_NAME} PROPERTIES FOLDER "prism/plugins/sources" PREFIX "")
target_install_resources(${PROJECT_NAME})
