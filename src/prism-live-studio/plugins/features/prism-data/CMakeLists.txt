set(target prism-data)
set(PROJECT_NAME ${target})

file(GLOB_RECURSE SOURCES_main *.c *.cpp *.h *.hpp *.m *.mm *.ui)
add_library(${target} MODULE ${SOURCES_main})

target_include_directories(${target} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/
)

target_compile_definitions(${target} PRIVATE PRISM_LOG_MODULE="prism-data")
target_link_libraries(${target} PRIVATE
    Qt::Core
    Qt::Widgets
    OBS::libobs
    OBS::frontend-api
    liblog
)

source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${SOURCES_main})

set_target_properties(${target} PROPERTIES AUTOMOC TRUE)

set_target_properties_obs(${target} PROPERTIES FOLDER "prism/plugins/features" PREFIX "")
