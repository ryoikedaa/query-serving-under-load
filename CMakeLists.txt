cmake_minimum_required(VERSION 3.20)
project(query_serving_under_load VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Homebrew SQLite is keg-only on macOS; the engine CMakeLists requires SQLite3.
if(APPLE AND EXISTS "/opt/homebrew/opt/sqlite")
  list(PREPEND CMAKE_PREFIX_PATH "/opt/homebrew/opt/sqlite")
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(LoadRelationalQueryEngine)

option(QSUL_ENABLE_TSAN "Enable ThreadSanitizer" OFF)

find_package(Threads REQUIRED)

function(qsul_set_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive-)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  if(QSUL_ENABLE_TSAN AND NOT MSVC)
    target_compile_options(${target} PRIVATE -fsanitize=thread -g -O1 -fno-omit-frame-pointer)
    target_link_options(${target} PRIVATE -fsanitize=thread)
  endif()
endfunction()

add_library(qsul_core
  src/benchmark.cpp
  src/catalog.cpp
  src/executor.cpp
  src/known_answer.cpp
  src/server.cpp
)
target_include_directories(qsul_core PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(qsul_core PUBLIC rqe_headers Threads::Threads)
target_compile_definitions(qsul_core PUBLIC
  "QSUL_RQE_GIT_TAG=\"${RQE_GIT_TAG}\""
  "QSUL_COMPILER=\"${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}\""
  "QSUL_BUILD_TYPE=\"${CMAKE_BUILD_TYPE}\""
)
qsul_set_warnings(qsul_core)

add_executable(qsul src/main.cpp)
target_link_libraries(qsul PRIVATE qsul_core)
qsul_set_warnings(qsul)

add_executable(qsul_known_answer tests/known_answer.cpp)
target_link_libraries(qsul_known_answer PRIVATE qsul_core)
qsul_set_warnings(qsul_known_answer)

add_executable(qsul_executor_tests tests/executor.cpp)
target_link_libraries(qsul_executor_tests PRIVATE qsul_core)
qsul_set_warnings(qsul_executor_tests)

add_executable(qsul_overload src/overload.cpp)
target_link_libraries(qsul_overload PRIVATE qsul_core)
qsul_set_warnings(qsul_overload)

add_executable(qsul_benchmark_smoke tests/benchmark_smoke.cpp)
target_link_libraries(qsul_benchmark_smoke PRIVATE qsul_core)
qsul_set_warnings(qsul_benchmark_smoke)

enable_testing()
add_test(NAME qsul_known_answer COMMAND qsul_known_answer)
add_test(NAME qsul_cli_check COMMAND qsul check)
add_test(NAME qsul_cli_demo COMMAND qsul demo)
add_test(NAME qsul_executor COMMAND qsul_executor_tests)
add_test(NAME qsul_benchmark_smoke COMMAND qsul_benchmark_smoke)
set_tests_properties(qsul_known_answer qsul_cli_check qsul_cli_demo PROPERTIES
  LABELS "qsul")
set_tests_properties(qsul_executor PROPERTIES LABELS "qsul" TIMEOUT 30)
set_tests_properties(qsul_benchmark_smoke PROPERTIES LABELS "qsul" TIMEOUT 60)
