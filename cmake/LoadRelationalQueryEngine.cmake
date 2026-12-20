# Pin and load ryoikedaa/relational-query-engine.
# Default: FetchContent from GitHub at RQE_GIT_TAG.
# Override: -DRQE_SOURCE_DIR=/absolute/path/to/checkout
#
# The engine CMake project is not an installed package. It already defines the
# INTERFACE target rqe_headers, so the simplest integration is add_subdirectory.

set(RQE_GIT_REPOSITORY "https://github.com/ryoikedaa/relational-query-engine.git"
    CACHE STRING "Git URL used when RQE_SOURCE_DIR is empty")
set(RQE_GIT_TAG "4d5731382c2e9ff44897117d5e520424f7673e16"
    CACHE STRING "Pinned public commit of relational-query-engine")
set(RQE_SOURCE_DIR "" CACHE PATH
    "Local relational-query-engine checkout. Empty uses the pinned GitHub fetch.")

function(qsul_require_engine_tree root)
  if(NOT EXISTS "${root}/include/rqe/operators.hpp")
    message(FATAL_ERROR
      "relational-query-engine tree at '${root}' is missing include/rqe/operators.hpp")
  endif()
  if(NOT EXISTS "${root}/CMakeLists.txt")
    message(FATAL_ERROR
      "relational-query-engine tree at '${root}' is missing CMakeLists.txt")
  endif()
endfunction()

function(qsul_warn_if_override_revision root)
  if(NOT EXISTS "${root}/.git")
    message(STATUS "RQE_SOURCE_DIR has no .git metadata; skipping revision check")
    return()
  endif()
  find_package(Git QUIET)
  if(NOT GIT_FOUND)
    message(WARNING "Git not found; cannot verify RQE_SOURCE_DIR revision")
    return()
  endif()
  execute_process(
    COMMAND "${GIT_EXECUTABLE}" -C "${root}" rev-parse HEAD
    OUTPUT_VARIABLE rqe_head
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE rqe_rev_rc)
  if(NOT rqe_rev_rc EQUAL 0)
    message(WARNING "Could not read HEAD of RQE_SOURCE_DIR='${root}'")
    return()
  endif()
  if(NOT rqe_head STREQUAL RQE_GIT_TAG)
    message(WARNING
      "RQE_SOURCE_DIR HEAD is ${rqe_head}, pinned public commit is ${RQE_GIT_TAG}. "
      "Contents may differ from the documented source revision.")
  else()
    message(STATUS "RQE_SOURCE_DIR HEAD matches pinned commit ${RQE_GIT_TAG}")
  endif()
endfunction()

if(RQE_SOURCE_DIR)
  get_filename_component(RQE_SOURCE_DIR_ABS "${RQE_SOURCE_DIR}" ABSOLUTE)
  qsul_require_engine_tree("${RQE_SOURCE_DIR_ABS}")
  qsul_warn_if_override_revision("${RQE_SOURCE_DIR_ABS}")
  message(STATUS "Using local relational-query-engine override: ${RQE_SOURCE_DIR_ABS}")
  add_subdirectory("${RQE_SOURCE_DIR_ABS}" "${CMAKE_BINARY_DIR}/_deps/rqe-build")
  set(RQE_RESOLVED_SOURCE_DIR "${RQE_SOURCE_DIR_ABS}")
  set(RQE_RESOLVED_REVISION "local-override")
else()
  include(FetchContent)
  message(STATUS
    "Fetching relational-query-engine ${RQE_GIT_TAG} from ${RQE_GIT_REPOSITORY}")
  FetchContent_Declare(
    relational_query_engine
    GIT_REPOSITORY "${RQE_GIT_REPOSITORY}"
    GIT_TAG "${RQE_GIT_TAG}"
    GIT_SHALLOW FALSE
  )
  FetchContent_MakeAvailable(relational_query_engine)
  set(RQE_RESOLVED_SOURCE_DIR "${relational_query_engine_SOURCE_DIR}")
  set(RQE_RESOLVED_REVISION "${RQE_GIT_TAG}")
endif()

if(NOT TARGET rqe_headers)
  message(FATAL_ERROR
    "relational-query-engine did not define target rqe_headers; "
    "the pinned CMake layout is required")
endif()
