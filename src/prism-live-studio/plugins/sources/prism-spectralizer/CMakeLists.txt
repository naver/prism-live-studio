project(prism-spectralizer)

find_package(Qt6 REQUIRED COMPONENTS Widgets Svg)

add_library(${PROJECT_NAME} MODULE)

# CONFIGURE_DEPENDS lets CMake re-glob on build so newly added source files are
# picked up without a manual reconfigure. *.ui is included so AUTOUIC processes
# the Qt Designer forms.
file(GLOB_RECURSE CODE_FILES CONFIGURE_DEPENDS *.cpp *.h *.hpp *.ui)
target_sources(${PROJECT_NAME} PRIVATE ${CODE_FILES})
target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_17)

include(FetchContent)
block()
  # Keep FFTW's project options local to this dependency.
  set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
  set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
  set(BUILD_SHARED_LIBS OFF)
  set(BUILD_TESTS OFF)
  set(DISABLE_FORTRAN ON)
  FetchContent_Declare(
    prism_fftw
    URL https://www.fftw.org/fftw-3.3.10.tar.gz
    URL_HASH SHA256=56c932549852cddcfafdab3820b0200c7742675be92179e59e6215b340e26467
    EXCLUDE_FROM_ALL
  )
  FetchContent_MakeAvailable(prism_fftw)
  target_include_directories(fftw3 SYSTEM INTERFACE "$<BUILD_INTERFACE:${prism_fftw_SOURCE_DIR}/api>")
endblock()

target_link_libraries(${PROJECT_NAME} PRIVATE
    OBS::libobs OBS::frontend-api
    Qt6::Widgets Qt6::Svg
    libprism liblog libutils-api libsource-property
    fftw3)

set_target_properties(${PROJECT_NAME} PROPERTIES AUTOMOC TRUE AUTOUIC TRUE AUTOGEN_PARALLEL AUTO)
set_target_properties_obs(${PROJECT_NAME} PROPERTIES FOLDER "prism/plugins/sources" PREFIX "")
target_install_resources(${PROJECT_NAME})
