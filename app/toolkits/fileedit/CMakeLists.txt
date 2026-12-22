add_library(ToolKitfileedit STATIC
    ./fileedit.c
)

target_include_directories(ToolKitfileedit PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../include
)
