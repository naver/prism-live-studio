include(${PRISM_SRC_DIR}/cmake/disable_api.cmake)

InsertDisabledWinAPI()

add_subdirectory(libutils-api)
add_subdirectory(liblog)
add_subdirectory(libhttp-client)
add_subdirectory(libresource)
add_subdirectory(libprism)
add_subdirectory(libimage-picker)
add_subdirectory(libsource-property)
