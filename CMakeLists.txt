cmake_minimum_required(VERSION 3.10)

if(DEFINED ENV{TOOLCHAIN_WINDOWS})
    set(CMAKE_SYSTEM_NAME Windows CACHE STRING "ClawCore target platform" FORCE)
endif()

project(ccore)

set(CMAKE_BUILD_TYPE Debug)

set(LIB_PATH)

set(INC_PATH)

add_subdirectory(lib/cJSON)

if(DEFINED ENV{TOOLCHAIN_WINDOWS})

    add_compile_definitions(CLAW_WINDOWS CURL_STATICLIB WIN32_LEAN_AND_MEAN NOMINMAX)
    set(INC_PATH
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/lib/cJSON
        ${CMAKE_CURRENT_SOURCE_DIR}/lib/windows/curl/include
    )
    # find_library(CLAW_CURL_LIB NAMES libcurl.a
        # PATHS ${CMAKE_CURRENT_SOURCE_DIR}/lib/windows/curl/lib NO_DEFAULT_PATH REQUIRED)
    set(LIB_PATH 
        ${CMAKE_CURRENT_SOURCE_DIR}/lib/windows/curl/lib/libcurl.a
        ws2_32 crypt32 wldap32 bcrypt iphlpapi secur32 normaliz)
    set(PROJECT_PATH "windows")

elseif(DEFINED ENV{TOOLCHAIN_ESP32})
    add_compile_definitions(CLAW_ESP32)
    set(PROJECT_PATH "esp32")
else()
    add_compile_definitions(CLAW_LINUX)
    find_package(Threads REQUIRED)
    find_package(CURL REQUIRED)
    set(LIB_PATH
        CURL::libcurl
        Threads::Threads
    )
    set(INC_PATH
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/lib/cJSON
        ${CURL_INCLUDE_DIRS}
    )
    set(PROJECT_PATH "linux")

endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/../output/${PROJECT_PATH}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/../output/${PROJECT_PATH}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/../output/${PROJECT_PATH}/lib)


add_library(ClawCore SHARED
    src/Ccore.c
    src/Ccoretoolkit.c
    src/CcoreMem.c
    src/CcoreCommands.c
    src/Ccoredata.c

    src/utils/JsonBuilder.c
    src/utils/JsonEscape.c
    src/utils/httphandler.c
    src/utils/parsers.c
    src/utils/Toolexecutor.c
    src/utils/filesystem.c
    src/utils/timestamp.c
)

target_include_directories(ClawCore PRIVATE ${INC_PATH})

# Ensure DLL Symbol are exported in windows
if(DEFINED ENV{TOOLCHAIN_WINDOWS})
    target_compile_definitions(ClawCore PRIVATE CCORE_EXPORTS)
endif()

target_link_libraries(ClawCore PRIVATE ${LIB_PATH} cJSON)

add_subdirectory(./app)

# ---- 安装 / 卸载（系统级安装）----
# 安装:   cmake --install build                # 默认 prefix = /usr/local
#         cmake --install build --prefix /usr  # Arch 建议装到 /usr
# 卸载:   sudo cmake --build build --target uninstall
include(GNUInstallDirs)

install(TARGETS ClawCore
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/include/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    FILES_MATCHING PATTERN "*.h"
)

install(CODE "message(STATUS \"ClawCore 已安装。若安装到系统库目录，建议运行 sudo ldconfig 刷新动态库缓存。\")")

# 生成卸载脚本：读取 build/install_manifest.txt 删除已安装文件
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake_uninstall.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/cmake_uninstall.cmake
    @ONLY
)
if(NOT TARGET uninstall)
    add_custom_target(uninstall
        COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_BINARY_DIR}/cmake_uninstall.cmake
        COMMENT "Uninstalling ClawCore"
    )
endif()
