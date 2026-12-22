add_library(cJSON ${CMAKE_CURRENT_SOURCE_DIR}/cJSON.c)
target_include_directories(cJSON PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/
)
set_target_properties(cJSON PROPERTIES OUTPUT_NAME "cJSON")