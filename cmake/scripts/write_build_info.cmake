# write_build_info.cmake - Record the git commit a build is made from, at build time.
#
# Configure-time compile definitions keep the commit of the last configure, so a build after a new
# commit named the old one. This runs on every build instead, and rewrites OUTPUT only when its
# contents change, so a build at the same commit compiles nothing.
#
# Inputs (-D):
#   OUTPUT          - the C++ source to write
#   REPO_ROOT       - the repository to ask
#   GIT_EXECUTABLE  - git, or empty when it wasn't found
#   COMMIT, BRANCH, RELEASE_DATE - values from the environment at configure time (CI sets them);
#                     each one given wins over git
#   FALLBACK_RELEASE_DATE - the date when neither the environment nor git has one

function(_git_query out)
    set(${out} "" PARENT_SCOPE)
    if(NOT GIT_EXECUTABLE)
        return()
    endif()
    # --no-optional-locks: a build must not take the index lock from a git command the user runs.
    execute_process(
            COMMAND "${GIT_EXECUTABLE}" --no-optional-locks ${ARGN}
            WORKING_DIRECTORY "${REPO_ROOT}"
            OUTPUT_VARIABLE _value
            RESULT_VARIABLE _result
            ERROR_QUIET
            OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(_result EQUAL 0)
        set(${out} "${_value}" PARENT_SCOPE)
    endif()
endfunction()

function(_cxx_string out value)
    string(REPLACE "\\" "\\\\" value "${value}")
    string(REPLACE "\"" "\\\"" value "${value}")
    set(${out} "\"${value}\"" PARENT_SCOPE)
endfunction()

set(_commit "${COMMIT}")
if(_commit STREQUAL "")
    _git_query(_commit rev-parse HEAD)
endif()

set(_branch "${BRANCH}")
if(_branch STREQUAL "")
    _git_query(_branch rev-parse --abbrev-ref HEAD)
endif()
if(_branch STREQUAL "")
    set(_branch "unknown")
endif()

set(_release_date "${RELEASE_DATE}")
if(_release_date STREQUAL "")
    _git_query(_release_date log -1 --format=%cI)
endif()
if(_release_date STREQUAL "")
    set(_release_date "${FALLBACK_RELEASE_DATE}")
endif()

# Tracked files that differ from the commit; a CI build that names its commit is taken as clean.
set(_modified "false")
if(COMMIT STREQUAL "")
    _git_query(_status status --porcelain --untracked-files=no)
    if(NOT _status STREQUAL "")
        set(_modified "true")
    endif()
endif()

_cxx_string(_commit_literal "${_commit}")
_cxx_string(_branch_literal "${_branch}")
_cxx_string(_release_date_literal "${_release_date}")

set(_contents "// Written by cmake/scripts/write_build_info.cmake on every build; don't edit.
#include \"src/build_info.h\"

namespace build_info {
  std::string_view commit() {
    return ${_commit_literal};
  }

  std::string_view branch() {
    return ${_branch_literal};
  }

  std::string_view release_date() {
    return ${_release_date_literal};
  }

  bool modified() {
    return ${_modified};
  }
}  // namespace build_info
")

set(_existing "")
if(EXISTS "${OUTPUT}")
    file(READ "${OUTPUT}" _existing)
endif()
if(NOT _existing STREQUAL _contents)
    file(WRITE "${OUTPUT}" "${_contents}")
endif()
