# common and macOS target definitions

add_executable(sunshine MACOSX_BUNDLE ${SUNSHINE_TARGET_FILES})
foreach(dep ${SUNSHINE_TARGET_DEPENDENCIES})
    add_dependencies(sunshine ${dep})  # compile these before sunshine
endforeach()

include(${CMAKE_MODULE_PATH}/targets/unix.cmake)
include(${CMAKE_MODULE_PATH}/targets/macos.cmake)

target_link_libraries(sunshine ${SUNSHINE_EXTERNAL_LIBRARIES} ${EXTRA_LIBS})
target_compile_definitions(sunshine PUBLIC ${SUNSHINE_DEFINITIONS})

# The commit, branch and commit date, recorded on every build rather than at configure time (see
# src/build_info.h). The file only changes with them, so a build at the same commit compiles nothing.
find_package(Git QUIET)
set(SUNSHINE_BUILD_INFO_SOURCE "${CMAKE_BINARY_DIR}/generated-src/build_info.cpp")
add_custom_target(sunshine_build_info
        COMMAND "${CMAKE_COMMAND}"
                "-DOUTPUT=${SUNSHINE_BUILD_INFO_SOURCE}"
                "-DREPO_ROOT=${CMAKE_SOURCE_DIR}"
                "-DGIT_EXECUTABLE=${GIT_EXECUTABLE}"
                "-DCOMMIT=$ENV{COMMIT}"
                "-DBRANCH=$ENV{BRANCH}"
                "-DRELEASE_DATE=$ENV{RELEASE_DATE}"
                "-DFALLBACK_RELEASE_DATE=${PROJECT_RELEASE_DATE_ISO}"
                -P "${CMAKE_SOURCE_DIR}/cmake/scripts/write_build_info.cmake"
        BYPRODUCTS "${SUNSHINE_BUILD_INFO_SOURCE}"
        COMMENT "Recording the git commit"
        VERBATIM)
target_sources(sunshine PRIVATE "${SUNSHINE_BUILD_INFO_SOURCE}")
add_dependencies(sunshine sunshine_build_info)

set_target_properties(sunshine PROPERTIES CXX_STANDARD 23)
target_compile_options(sunshine PRIVATE $<$<COMPILE_LANGUAGE:CXX>:${SUNSHINE_COMPILE_OPTIONS}>)

# docs
if(BUILD_DOCS)
    add_subdirectory(third-party/doxyconfig docs)
endif()

set(TEST_DIR "")

# src/upnp
set_source_files_properties("${CMAKE_SOURCE_DIR}/src/upnp.cpp"
        DIRECTORY "${CMAKE_SOURCE_DIR}" "${TEST_DIR}"
        PROPERTIES COMPILE_FLAGS -Wno-pedantic)

# third-party/nanors
set_source_files_properties("${CMAKE_SOURCE_DIR}/src/rswrapper.c"
        DIRECTORY "${CMAKE_SOURCE_DIR}" "${TEST_DIR}"
        PROPERTIES COMPILE_FLAGS "-ftree-vectorize -funroll-loops")

string(TOUPPER "x${CMAKE_BUILD_TYPE}" BUILD_TYPE)
if(NOT "${BUILD_TYPE}" STREQUAL "XDEBUG")
    add_definitions(-DNDEBUG)
endif()
