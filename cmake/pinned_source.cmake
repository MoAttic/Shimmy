# SPDX-License-Identifier: MIT
# pinned_source(<name> <repository> <commit>) declares a FetchContent source by its full commit. The environment variable
# FETCHCONTENT_BASE_DIR may name a folder that all builds of a machine share. The source then lies there once, as
# <name>-<commit>, and every build reads it in place. Without the variable FetchContent fetches into the build tree.
# FETCHCONTENT_SOURCE_DIR_<NAME> names a local checkout and wins over both.
include_guard(GLOBAL)
include(FetchContent)

function(pinned_source name repository commit)
  FetchContent_Declare(${name} GIT_REPOSITORY "${repository}" GIT_TAG "${commit}" EXCLUDE_FROM_ALL)
  string(TOUPPER "FETCHCONTENT_SOURCE_DIR_${name}" chosen)
  if("$ENV{FETCHCONTENT_BASE_DIR}" STREQUAL "" OR ${chosen})
    return()
  endif()
  cmake_path(SET shared NORMALIZE "$ENV{FETCHCONTENT_BASE_DIR}")
  set(place "${shared}/${name}-${commit}")
  if(NOT IS_DIRECTORY "${place}")
    find_package(Git REQUIRED)
    # Two builds may fetch at once. Each works in a draft of its own, and the first rename wins.
    string(RANDOM LENGTH 12 mark)
    set(draft "${shared}/.draft-${name}-${mark}")
    execute_process(COMMAND "${GIT_EXECUTABLE}" init --quiet "${draft}" RESULT_VARIABLE made ERROR_VARIABLE said)
    if(made EQUAL 0)
      execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${draft}" fetch --quiet --depth 1 "${repository}" "${commit}"
        RESULT_VARIABLE made ERROR_VARIABLE said)
    endif()
    if(made EQUAL 0)
      execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${draft}" -c advice.detachedHead=false checkout --quiet FETCH_HEAD
        RESULT_VARIABLE made ERROR_VARIABLE said)
    endif()
    if(made EQUAL 0)
      file(RENAME "${draft}" "${place}" RESULT said)
    endif()
    file(REMOVE_RECURSE "${draft}")
    if(NOT IS_DIRECTORY "${place}")
      message(FATAL_ERROR "${name} at ${commit} of ${repository} is not in ${shared}: ${said}")
    endif()
  endif()
  set(${chosen} "${place}" PARENT_SCOPE)
endfunction()
