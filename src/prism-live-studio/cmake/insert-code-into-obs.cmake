# ------------------------------------------------------------------------------
# Insert prism-app source files into the obs-studio frontend target.
# ------------------------------------------------------------------------------
set(PRISM_APP_CODE_DIR "${CMAKE_CURRENT_LIST_DIR}/../injections/obs-studio")
set(PRISM_LIBOBS_CODE_DIR "${CMAKE_CURRENT_LIST_DIR}/../injections/libobs")

file(GLOB PRISM_APP_SOURCES CONFIGURE_DEPENDS
  "${PRISM_APP_CODE_DIR}/*.cpp"
  "${PRISM_APP_CODE_DIR}/*.h"
  "${PRISM_APP_CODE_DIR}/*.hpp"
  "${PRISM_APP_CODE_DIR}/*.hxx"
)

target_sources(obs-studio PRIVATE ${PRISM_APP_SOURCES})
target_link_libraries(obs-studio PRIVATE libutils-api liblog)
target_include_directories(obs-studio PRIVATE
  ${PRISM_APP_CODE_DIR}/
  ${PRISM_LIBOBS_CODE_DIR}/
  ${CMAKE_CURRENT_LIST_DIR}/../../obs-studio/frontend
)

source_group("PRISM app code" FILES ${PRISM_APP_SOURCES})

# ------------------------------------------------------------------------------
# Insert prism-libobs source files into the libobs target.
# ------------------------------------------------------------------------------
file(GLOB PRISM_LIBOBS_SOURCES CONFIGURE_DEPENDS
  "${PRISM_LIBOBS_CODE_DIR}/*.c"
  "${PRISM_LIBOBS_CODE_DIR}/*.cpp"
  "${PRISM_LIBOBS_CODE_DIR}/*.h"
  "${PRISM_LIBOBS_CODE_DIR}/*.hpp"
  "${PRISM_LIBOBS_CODE_DIR}/*.hxx"
)

target_sources(libobs PRIVATE ${PRISM_LIBOBS_SOURCES})
target_include_directories(libobs PRIVATE
  ${PRISM_LIBOBS_CODE_DIR}/
)
