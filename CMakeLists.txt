# SPDX-License-Identifier: AGPL-3.0-or-later
# test_ArchIsoBuilder: unit tests and conformance tests of the C++ core (src_ArchIsoBuilder), plus the
# developer front ends (tools/) that still drive the Python reference core.
#
#   cmake -S test_ArchIsoBuilder -B build && cmake --build build -j4 && ctest --test-dir build --output-on-failure
#
# NOTHING here builds an ISO, runs mkarchiso, pacman, sudo or qemu, mounts anything, writes outside a
# temporary folder or touches the network. Every external program is a scripted fake (C++ side) or a
# patched subprocess (Python oracle side); the file trees are produced under the build folder.
#
# Tests:
#   unit_tests                     C++ unit tests (fakes for runner and host, temp folders)
#   conformance_python_vs_cpp      reference_python (the oracle) and the C++ core run on the same offline
#                                  fixtures; stdout/stderr, the commands they would have run, the returned
#                                  data and every generated file must be identical byte for byte
#   frontend_guimodel              the GUI model of the developer front end (Python, no GTK needed)
#   reference_host_tests           (only with an archiso toolchain installed) the old Python render tests
cmake_minimum_required(VERSION 3.22)
project(archiso_creation_tests VERSION 2.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(AIC_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../src_ArchIsoBuilder" CACHE PATH
    "Path of the program repository (src_ArchIsoBuilder)")
set(AIC_DOC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../doc_ArchIsoBuilder" CACHE PATH
    "Path of the documentation repository (doc_ArchIsoBuilder)")
set(AIC_TOOLCHAIN "" CACHE PATH
    "Optional archiso toolchain root for reference_host_tests; empty = /usr")
get_filename_component(AIC_SRC_DIR "${AIC_SRC_DIR}" ABSOLUTE BASE_DIR "${CMAKE_BINARY_DIR}")
get_filename_component(AIC_DOC_DIR "${AIC_DOC_DIR}" ABSOLUTE BASE_DIR "${CMAKE_BINARY_DIR}")
if(NOT EXISTS "${AIC_SRC_DIR}/CMakeLists.txt" OR NOT EXISTS "${AIC_SRC_DIR}/profiles/videos.toml")
  message(FATAL_ERROR
    "test_ArchIsoBuilder: src_ArchIsoBuilder was not found at '${AIC_SRC_DIR}'.\n"
    "Place it next to test_ArchIsoBuilder, or pass -DAIC_SRC_DIR=/path/to/src_ArchIsoBuilder.")
endif()

add_subdirectory("${AIC_SRC_DIR}" archiso_creation_src)
find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
enable_testing()

set(AIC_TMP "${CMAKE_CURRENT_BINARY_DIR}/scratch")
file(MAKE_DIRECTORY "${AIC_TMP}")
set(AIC_FIXTURES "${CMAKE_CURRENT_SOURCE_DIR}/conformance/fixtures")

add_executable(unit_tests tests/unit_tests.cc)
target_link_libraries(unit_tests PRIVATE archiso_creation_core)
target_compile_options(unit_tests PRIVATE -Wall -Wextra)
target_compile_definitions(unit_tests PRIVATE
  AIC_TEST_TMP="${AIC_TMP}" AIC_SRC_DIR="${AIC_SRC_DIR}" AIC_FIXTURES="${AIC_FIXTURES}")
add_test(NAME unit_tests COMMAND unit_tests)

# The scenario tool: runs one conformance scenario on the C++ core against scripted fakes.
add_executable(aic_scenario tools/aic_scenario.cc)
target_link_libraries(aic_scenario PRIVATE archiso_creation_core)
target_compile_options(aic_scenario PRIVATE -Wall -Wextra)

add_test(NAME conformance_python_vs_cpp
         COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/conformance/conformance.py)
set_tests_properties(conformance_python_vs_cpp PROPERTIES
  ENVIRONMENT "AIC_SCENARIO=$<TARGET_FILE:aic_scenario>;AIC_SRC_DIR=${AIC_SRC_DIR};AIC_TMP=${AIC_TMP}/conformance;PYTHONDONTWRITEBYTECODE=1"
  TIMEOUT 600)

add_test(NAME frontend_guimodel
         COMMAND ${Python3_EXECUTABLE} -B -m unittest tests.test_guimodel -v
         WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
set_tests_properties(frontend_guimodel PROPERTIES
  ENVIRONMENT "AIC_SRC_DIR=${AIC_SRC_DIR};PYTHONDONTWRITEBYTECODE=1")

# The old Python tests that render with a REAL archiso toolchain and the real desktop source tree.
# They only render (never build an ISO, never need root); registered only when the host has them.
if(AIC_TOOLCHAIN)
  set(_aic_archiso "${AIC_TOOLCHAIN}/usr/share/archiso")
else()
  set(_aic_archiso "/usr/share/archiso")
endif()
if(IS_DIRECTORY "${_aic_archiso}")
  add_test(NAME reference_host_tests
           COMMAND ${Python3_EXECUTABLE} -B -m unittest tests.test_render -v
           WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
  set_tests_properties(reference_host_tests PROPERTIES
    ENVIRONMENT "AIC_SRC_DIR=${AIC_SRC_DIR};AIC_TOOLCHAIN=${AIC_TOOLCHAIN};PYTHONDONTWRITEBYTECODE=1")
else()
  message(STATUS "test_ArchIsoBuilder: no archiso toolchain at '${_aic_archiso}': reference_host_tests not registered "
                 "(the offline fixtures of conformance_python_vs_cpp cover the same ground).")
endif()
unset(_aic_archiso)
