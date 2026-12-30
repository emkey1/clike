# clike — a C-like front end for the PSCAL VM.
#
# Parses C-like source into the shared PSCAL AST and runs it on pscal-core's VM.
# Pulls pscal-core in via FetchContent, so building this repo on its own fetches
# and builds the shared core automatically.
cmake_minimum_required(VERSION 3.18)
project(clike C)

# Default to an optimised build that keeps its line numbers for crash reports. With
# no build type CMake compiles at -O0. The default is a cache value, so
# -DCMAKE_BUILD_TYPE=Debug (or any other) still wins.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type (default RelWithDebInfo)" FORCE)
endif()
message(STATUS "CLike build type: ${CMAKE_BUILD_TYPE}")

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
add_compile_options(-Wall)
if(UNIX AND NOT APPLE)
    add_compile_definitions(_GNU_SOURCE _POSIX_C_SOURCE=200809L)
endif()
if(CMAKE_C_COMPILER_ID STREQUAL "AppleClang")
    add_compile_options(-Wno-nullability-completeness)
endif()

find_package(Threads REQUIRED)

include(FetchContent)
FetchContent_Declare(
    pscal_core
    GIT_REPOSITORY https://github.com/emkey1/pscal-core.git
    GIT_TAG main
)
FetchContent_MakeAvailable(pscal_core)

# Core public headers + the generated pscal_paths.h (configure_file in core writes
# it under the top-level binary dir), plus CLike's own headers.
include_directories(
    ${pscal_core_SOURCE_DIR}/src
    ${pscal_core_SOURCE_DIR}/src/third_party/yyjson
    ${CMAKE_BINARY_DIR}/generated
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# Clike version: the date of the last language-affecting change
# (YYYY-MM-DD-N), checked into VERSION so everything built from this commit
# reports the same value. Bumped on language changes, never per build, so the
# date means "semantics last changed". Same arrangement aether already uses;
# this repo reported a hardcoded 0.0.0 until then, which made `clike -v`
# useless for telling two builds apart.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" CLIKE_VERSION LIMIT_COUNT 1)
# file(STRINGS) reads VERSION at configure time and bakes it into
# PROGRAM_VERSION below, so a plain incremental build after a bump would keep
# reporting the stale value. Register it as a configure dependency.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
if(NOT CLIKE_VERSION)
    set(CLIKE_VERSION "unknown")
endif()
message(STATUS "Clike version: ${CLIKE_VERSION}")

# Which published image this binary was built for, e.g. pscal-rootfs-2026.09.19.2.
# Passed in by the rootfs build; a developer build leaves it "untagged". Passed
# rather than discovered with `git describe` on purpose: the rootfs build clones
# --depth 1, and a shallow clone carries no tags to describe. The matching git
# tag is pushed to this repo after the image is published, so the string names a
# commit you can actually check out.
set(PSCAL_ROOTFS_TAG "untagged" CACHE STRING
    "Name of the published rootfs build this binary belongs to")

add_compile_definitions(
    PROGRAM_VERSION="${CLIKE_VERSION}"
    PSCAL_GIT_TAG="${PSCAL_ROOTFS_TAG}"
    ENABLE_EXT_BUILTIN_MATH ENABLE_EXT_BUILTIN_STRINGS ENABLE_EXT_BUILTIN_SYSTEM
    ENABLE_EXT_BUILTIN_USER ENABLE_EXT_BUILTIN_YYJSON ENABLE_EXT_BUILTIN_3D
    ENABLE_EXT_BUILTIN_GRAPHICS
)

set(CLIKE_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/src/clike/main.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/clike/lexer.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/clike/parser.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/clike/ast.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/clike/builtins.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/clike/builtins/thread.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/clike/semantics.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/clike/translate.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/clike/opt.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/clike/preproc.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/clike/macros.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/clike/library.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/clike/state.c
)

add_executable(clike ${CLIKE_SOURCES})
target_link_libraries(clike PRIVATE pscal_core_static Threads::Threads m)

# ---- Install ----------------------------------------------------------------
# `cmake --install build` puts `clike` on PATH and ships the examples and the
# language docs beside it. The FetchContent dep (pscal-core) declares no install
# rules of its own, so only CLike's targets are installed here.
include(GNUInstallDirs)
install(TARGETS clike RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
# CLike finds these as <dir above the binary>/lib/clike, wherever --prefix points.
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/lib/clike/ DESTINATION lib/clike)
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/examples/
        DESTINATION ${CMAKE_INSTALL_DATADIR}/clike/examples)
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/docs/
        DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/README.md
        DESTINATION ${CMAKE_INSTALL_DOCDIR})

# ---- Test -------------------------------------------------------------------
# `ctest` runs the .cl conformance corpus in tests/ against the binary just built.
enable_testing()
add_test(NAME clike_tests COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/run.sh)
set_tests_properties(clike_tests PROPERTIES
    ENVIRONMENT "CLIKE_BIN=$<TARGET_FILE:clike>")
