cmake_minimum_required(VERSION 3.24)

project(JamesDspEndpointInspector LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "The endpoint inspector must be built with a Windows toolchain.")
endif()

add_executable(jamesdsp_endpoint_inspector
    endpoint_inspector.cpp
    ../apo/JamesDspApoIds.h)

target_compile_features(jamesdsp_endpoint_inspector PRIVATE cxx_std_17)
target_compile_definitions(jamesdsp_endpoint_inspector PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
    _WIN32_WINNT=0x0A00)
target_include_directories(jamesdsp_endpoint_inspector PRIVATE ../apo)
target_link_libraries(jamesdsp_endpoint_inspector PRIVATE ole32 propsys uuid)

if(MSVC)
    target_compile_options(jamesdsp_endpoint_inspector PRIVATE /W4 /permissive- /EHsc)
endif()

enable_testing()
add_test(NAME JamesDspEndpointInspectorReadOnly COMMAND jamesdsp_endpoint_inspector)
