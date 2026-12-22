cmake_minimum_required(VERSION 3.21)
project(Tolmach VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(COMMONLIB_ENABLE_IPO OFF CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_SE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_AE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_VR OFF CACHE BOOL "" FORCE)

add_subdirectory(extern/CommonLibSSE-GG)
include(extern/CommonLibSSE-GG/cmake/CommonLibSSE.cmake)

add_library(tolmach_core STATIC
    src/core/Package.cpp
    src/core/Dsd.cpp
    src/core/Xtranslator.cpp
    src/core/Hash.cpp
    src/core/Catalog.cpp
    src/core/ModMeta.cpp
    src/core/FileRead.cpp
)
target_include_directories(tolmach_core PUBLIC src)
target_compile_features(tolmach_core PUBLIC cxx_std_23)
target_link_libraries(tolmach_core PUBLIC bcrypt)
if(MSVC)
    target_compile_options(tolmach_core PRIVATE /utf-8 /W4)
endif()

add_commonlibsse_plugin(${PROJECT_NAME}
    NAME Tolmach
    AUTHOR Tolmach
    VERSION 0.1.0
    SOURCES
        src/plugin/Plugin.cpp
        src/plugin/Mods.cpp
        src/plugin/Languages.cpp
        src/plugin/Catalog.cpp
        src/plugin/Translations.cpp
)
target_link_libraries(${PROJECT_NAME} PRIVATE tolmach_core winhttp bcrypt)
target_include_directories(${PROJECT_NAME} PRIVATE third_party src)
target_precompile_headers(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/extern/CommonLibSSE-GG/include/SKSE/Impl/PCH.h")

set(tolmach_plugin_cpp "${CMAKE_CURRENT_BINARY_DIR}/__${PROJECT_NAME}Plugin.cpp")
file(READ "${tolmach_plugin_cpp}" tolmach_plugin_text)
if(NOT tolmach_plugin_text MATCHES "using namespace std::literals")
    file(WRITE "${tolmach_plugin_cpp}" "#include <string_view>\nusing namespace std::literals;\n${tolmach_plugin_text}")
endif()
target_compile_definitions(${PROJECT_NAME} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
if(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE /utf-8)
endif()

add_library(ATolmach SHARED src/plugin/EarlyFont.cpp)
set_target_properties(ATolmach PROPERTIES PREFIX "" OUTPUT_NAME "ATolmach")
target_compile_definitions(ATolmach PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
if(MSVC)
    target_compile_options(ATolmach PRIVATE /utf-8)
endif()

add_executable(tolmach-check src/tools/Check.cpp)
target_link_libraries(tolmach-check PRIVATE tolmach_core)
if(MSVC)
    target_compile_options(tolmach-check PRIVATE /utf-8)
endif()

add_executable(tolmach-tests tests/TolmachTests.cpp)
target_link_libraries(tolmach-tests PRIVATE tolmach_core)
if(MSVC)
    target_compile_options(tolmach-tests PRIVATE /utf-8)
endif()
enable_testing()
add_test(NAME tolmach-tests COMMAND tolmach-tests)
