add_library(ToolKitscheduler STATIC
    ./scheduler.c
)

target_include_directories(ToolKitscheduler PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../include
)

target_link_libraries(ToolKitscheduler PUBLIC cJSON)
