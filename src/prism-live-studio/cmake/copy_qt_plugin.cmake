# CONFIG QT_PLUGIN_DIR NAME DEST_DIR
message(STATUS "Copy Qt plugin ${QT_PLUGIN_DIR}/${NAME} to ${DEST_DIR}")
if (${CONFIG} STREQUAL "Debug")
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" -E copy_if_different "${QT_PLUGIN_DIR}/${NAME}d.dll"
            "${DEST_DIR}")
else()
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" -E copy_if_different "${QT_PLUGIN_DIR}/${NAME}.dll"
            "${DEST_DIR}")
endif()
