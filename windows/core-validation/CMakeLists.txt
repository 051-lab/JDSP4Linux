cmake_minimum_required(VERSION 3.24)

project(JamesDspWindowsCoreValidation LANGUAGES C)

if(NOT WIN32)
    message(FATAL_ERROR "The Windows core validation gate must be built with a Windows toolchain.")
endif()

set(JDSP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../libjamesdsp/subtree/Main/libjamesdsp/jni/jamesdsp/jdsp")
set(JDSP_WRAPPER_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../libjamesdsp")
set(JDSP_ASSET_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../libjamesdsp/subtree/Main/CLI")

file(GLOB_RECURSE JDSP_CORE_SOURCES CONFIGURE_DEPENDS "${JDSP_ROOT}/*.c")

add_library(jamesdsp_core STATIC
    ${JDSP_CORE_SOURCES}
    "${JDSP_WRAPPER_ROOT}/PrintfStdOutExtension.c"
)

target_include_directories(jamesdsp_core
    PUBLIC "${JDSP_ROOT}"
    PRIVATE "${JDSP_WRAPPER_ROOT}"
)

target_compile_features(jamesdsp_core PRIVATE c_std_11)
target_compile_definitions(jamesdsp_core PRIVATE
    _CRT_NONSTDC_NO_DEPRECATE
    _CRT_SECURE_NO_DEPRECATE
    _CRT_SECURE_NO_WARNINGS
)

if(MSVC)
    target_compile_options(jamesdsp_core PRIVATE
        /W3
        /wd4018 /wd4090 /wd4101 /wd4244 /wd4267 /wd4334
    )
endif()

add_executable(jamesdsp_core_validation validation_main.c)
target_link_libraries(jamesdsp_core_validation PRIVATE jamesdsp_core)
target_compile_features(jamesdsp_core_validation PRIVATE c_std_11)
target_compile_definitions(jamesdsp_core_validation PRIVATE
    _CRT_SECURE_NO_WARNINGS
    JDSP_TEST_ASSET_DIR="${JDSP_ASSET_ROOT}"
)

enable_testing()
add_test(NAME jamesdsp_core_validation COMMAND jamesdsp_core_validation)
