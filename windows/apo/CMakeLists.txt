cmake_minimum_required(VERSION 3.24)

project(JamesDspApoSpike LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "The APO spike must be built with a Windows toolchain.")
endif()

add_library(JamesDspApo SHARED
    AudioMediaType.cpp
    JamesDspApo.cpp
    JamesDspApo.def
    JamesDspApoIds.h)

target_compile_features(JamesDspApo PRIVATE cxx_std_17)
target_compile_definitions(JamesDspApo PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
target_link_libraries(JamesDspApo PRIVATE advapi32 audiobaseprocessingobject ole32 uuid)

add_executable(apo_smoke_test
    AudioMediaType.cpp
    apo_smoke_test.cpp
    JamesDspApoIds.h)

target_compile_features(apo_smoke_test PRIVATE cxx_std_17)
target_compile_definitions(apo_smoke_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
target_link_libraries(apo_smoke_test PRIVATE ole32 uuid)

add_executable(apo_endpoint_loopback_probe
    endpoint_loopback_probe.cpp)

target_compile_features(apo_endpoint_loopback_probe PRIVATE cxx_std_17)
target_compile_definitions(apo_endpoint_loopback_probe PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE)
target_link_libraries(apo_endpoint_loopback_probe PRIVATE ole32 uuid)

if(MSVC)
    target_compile_options(JamesDspApo PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(apo_smoke_test PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(apo_endpoint_loopback_probe PRIVATE /W4 /permissive- /EHsc)
endif()

enable_testing()
add_test(
    NAME JamesDspApoSmokeTest
    COMMAND apo_smoke_test $<TARGET_FILE:JamesDspApo>)
