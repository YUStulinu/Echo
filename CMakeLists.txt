cmake_minimum_required(VERSION 3.20)
project(echo CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(CORE core/src/dsp.cpp core/src/fingerprint.cpp core/src/index.cpp core/src/decode.cpp core/src/capi.cpp)

function(echo_flags target)
  target_include_directories(${target} PUBLIC core/include core/src third_party)
  if(MSVC)
    target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(${target} PRIVATE /W4 /O2 /wd4244 /wd4267 /wd4456 /wd4245 /wd4701 /wd4146 /wd4334)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -O3)
  endif()
endfunction()

add_library(echo_core STATIC ${CORE})
echo_flags(echo_core)

# The shared library for Python (ctypes).
add_library(echo SHARED ${CORE})
target_compile_definitions(echo PRIVATE ECHO_SHARED)
echo_flags(echo)

find_package(Threads REQUIRED)
add_executable(echo-cli core/tools/echo_cli.cpp)
target_link_libraries(echo-cli PRIVATE echo_core Threads::Threads)
echo_flags(echo-cli)

enable_testing()
add_executable(echo_tests core/tests/tests.cpp)
target_link_libraries(echo_tests PRIVATE echo_core)
echo_flags(echo_tests)
add_test(NAME echo_tests COMMAND echo_tests)
