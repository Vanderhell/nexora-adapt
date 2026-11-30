# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.16)
project(nexora-adapt VERSION 0.1.0 LANGUAGES C)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(NEXORA_BUILD_TESTS "Build selected deterministic regression tests" OFF)
option(NEXORA_BUILD_EXAMPLES "Build the examples" OFF)
option(NEXORA_BUILD_BENCHMARKS "Build benchmarks (not run by default)" OFF)
option(NEXORA_BUILD_RESEARCH "Build historical experimental components and campaigns" OFF)

add_library(nexora_adapt
  src/adaptive_automata.c
  src/aa_compact_sequence.c
)
add_library(nexora::adapt ALIAS nexora_adapt)
add_library(adaptive_automata ALIAS nexora_adapt)
add_library(aa_compact_sequence ALIAS nexora_adapt)
set_target_properties(nexora_adapt PROPERTIES EXPORT_NAME adapt INTERFACE_NEXORA_LICENSE "Apache-2.0")
target_include_directories(nexora_adapt
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_compile_features(nexora_adapt PUBLIC c_std_11)
if(MSVC)
  target_compile_options(nexora_adapt PRIVATE /W4 /WX)
else()
  target_compile_options(nexora_adapt PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

if(NEXORA_BUILD_TESTS)
  include(CTest)
  if(BUILD_TESTING)
    add_executable(nexora_adapt_test_test_adaptive_automata tests/test_adaptive_automata.c tests/reference_trie.c)
    target_link_libraries(nexora_adapt_test_test_adaptive_automata PRIVATE nexora_adapt)
    if(MSVC)
      target_compile_options(nexora_adapt_test_test_adaptive_automata PRIVATE /UNDEBUG /W4 /WX)
    else()
      target_compile_options(nexora_adapt_test_test_adaptive_automata PRIVATE -UNDEBUG -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME nexora_adapt_test_adaptive_automata COMMAND nexora_adapt_test_test_adaptive_automata)
  endif()
endif()

if(NEXORA_BUILD_EXAMPLES)
  foreach(example minimal application_fixed_memory)
    add_executable(nexora_adapt_example_${example} examples/${example}.c)
    target_link_libraries(nexora_adapt_example_${example} PRIVATE nexora_adapt)
  endforeach()
  if(NEXORA_BUILD_TESTS AND BUILD_TESTING)
    add_test(NAME nexora_adapt_example_minimal COMMAND nexora_adapt_example_minimal)
    add_test(NAME nexora_adapt_example_application COMMAND nexora_adapt_example_application_fixed_memory)
  endif()
endif()

if(NEXORA_BUILD_BENCHMARKS)
  add_executable(nexora_adapt_benchmark bench/bench_adaptive_automata.c)
  target_link_libraries(nexora_adapt_benchmark PRIVATE nexora_adapt)
endif()

if(NEXORA_BUILD_RESEARCH)
  add_library(nexora_adapt_union_merge experimental/aa_union_merge.c)
  add_library(nexora_adapt_generalization experimental/aa_generalization.c)
  add_library(nexora_adapt_subsequence experimental/aa_subsequence.c)
  add_library(nexora_adapt_relational experimental/aa_relational.c)
  add_library(nexora_adapt_stream_relation experimental/aa_stream_relation.c)
  add_library(nexora_adapt_hierarchical experimental/aa_hierarchical.c)
  add_library(nexora_adapt_representation experimental/aa_representation.c)
  add_library(nexora_adapt_structural_repr experimental/aa_structural_repr.c)
  target_include_directories(nexora_adapt_union_merge PUBLIC include experimental)
  target_include_directories(nexora_adapt_generalization PUBLIC include experimental)
  target_include_directories(nexora_adapt_subsequence PUBLIC include experimental)
  target_include_directories(nexora_adapt_relational PUBLIC include experimental)
  target_include_directories(nexora_adapt_stream_relation PUBLIC include experimental)
  target_include_directories(nexora_adapt_hierarchical PUBLIC include experimental)
  target_include_directories(nexora_adapt_representation PUBLIC include experimental)
  target_include_directories(nexora_adapt_structural_repr PUBLIC experimental)
endif()

install(TARGETS nexora_adapt
  EXPORT NEXORAadaptTargets
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT NEXORAadaptTargets
  FILE nexora-adaptTargets.cmake
  NAMESPACE nexora::
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/nexora-adapt
)
configure_package_config_file(
  cmake/nexora-adaptConfig.cmake.in
  ${CMAKE_CURRENT_BINARY_DIR}/nexora-adaptConfig.cmake
  INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/nexora-adapt
)
write_basic_package_version_file(
  ${CMAKE_CURRENT_BINARY_DIR}/nexora-adaptConfigVersion.cmake
  VERSION ${PROJECT_VERSION}
  COMPATIBILITY SameMajorVersion
)
install(FILES
  ${CMAKE_CURRENT_BINARY_DIR}/nexora-adaptConfig.cmake
  ${CMAKE_CURRENT_BINARY_DIR}/nexora-adaptConfigVersion.cmake
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/nexora-adapt
)
