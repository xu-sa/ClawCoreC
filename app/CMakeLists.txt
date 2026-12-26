
 
add_subdirectory(toolkits/scheduler)

# bash / fileedit toolkits are Linux-only (POSIX process / canonical path sandbox)
if(NOT DEFINED ENV{TOOLCHAIN_WINDOWS} AND NOT DEFINED ENV{TOOLCHAIN_ESP32})
    add_subdirectory(toolkits/bash)
    add_subdirectory(toolkits/fileedit)
    set(CLAW_LINUX_TOOLKITS ToolKitbash ToolKitfileedit)
endif()

add_executable(ClawCoreTest 
    ./main.c
)

target_link_libraries(ClawCoreTest PUBLIC 
 
    ToolKitscheduler
    ${CLAW_LINUX_TOOLKITS}
    ClawCore
)

target_include_directories(ClawCoreTest PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../lib/cJSON
)

target_include_directories(ClawCoreTest PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    cJSON
)
if(NOT DEFINED ENV{TOOLCHAIN_WINDOWS} AND NOT DEFINED ENV{TOOLCHAIN_ESP32})
set_target_properties(ClawCoreTest PROPERTIES
    BUILD_RPATH "$ORIGIN/../lib"
    BUILD_RPATH_USE_ORIGIN TRUE
)
endif()