add_library(ToolKitbash STATIC
    ./bash.c
)

target_include_directories(ToolKitbash PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../include
)
