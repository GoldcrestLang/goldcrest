cmake_minimum_required(VERSION 4.0)
project(wren LANGUAGES CXX)

# The VM and its optional "random" and "meta" modules.
# The API is src/include/wren.hpp.
file(GLOB WREN_SOURCES CONFIGURE_DEPENDS src/vm/*.cpp src/optional/*.cpp)
add_library(wren STATIC ${WREN_SOURCES})
target_compile_features(wren PUBLIC cxx_std_26)
set_target_properties(wren PROPERTIES CXX_SCAN_FOR_MODULES OFF)
target_include_directories(wren PUBLIC src/include PRIVATE src/vm src/optional)
if(MSVC)
  target_compile_options(wren PRIVATE /W3)
else()
  target_compile_options(wren PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

if(NOT PROJECT_IS_TOP_LEVEL)
  return()
endif()

# Assertions, and the values as plain structs: see wren_common.h. The suite
# should pass whichever way they are set.
option(WREN_ASSERTIONS "Check the VM's invariants while it runs (slow)")
option(WREN_PLAIN_VALUES "Values as structs instead of NaN-tagged doubles")
option(WREN_GC_STRESS "Collect garbage on every allocation (very slow)")
option(WREN_SEPARATE_OBJECTS "An allocation for every object, for ASan and valgrind")
target_compile_definitions(wren PUBLIC
  $<$<BOOL:${WREN_ASSERTIONS}>:DEBUG>
  $<$<BOOL:${WREN_PLAIN_VALUES}>:WREN_NAN_TAGGING=0>
  $<$<BOOL:${WREN_GC_STRESS}>:WREN_DEBUG_GC_STRESS=1>
  $<$<BOOL:${WREN_SEPARATE_OBJECTS}>:WREN_DEBUG_SEPARATE_OBJECTS=1>)

# A fuzzer for AFL++ or libFuzzer, and nothing else: see test/fuzz/fuzz.cpp.
option(WREN_FUZZER "Build the fuzzer, with the VM under ASan and UBSan")
if(WREN_FUZZER)
  set(WREN_SANITIZERS address,undefined -fno-sanitize-recover=undefined -O1 -g)
  target_compile_definitions(wren PUBLIC DEBUG WREN_DEBUG_SEPARATE_OBJECTS=1)
  target_compile_options(wren PRIVATE -fsanitize=fuzzer-no-link,${WREN_SANITIZERS})
  add_executable(wren_fuzz test/fuzz/fuzz.cpp)
  target_compile_options(wren_fuzz PRIVATE -fsanitize=fuzzer,${WREN_SANITIZERS})
  target_link_options(wren_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)
  target_link_libraries(wren_fuzz PRIVATE wren)
  set_target_properties(wren_fuzz PROPERTIES CXX_SCAN_FOR_MODULES OFF)
  return()
endif()

# The runner for test/: runs a script, with the API tests' foreign methods.
file(GLOB WREN_TEST_SOURCES CONFIGURE_DEPENDS test/*.cpp test/api/*.cpp)
add_executable(wren_test ${WREN_TEST_SOURCES})
target_include_directories(wren_test PRIVATE test test/api)
target_link_libraries(wren_test PRIVATE wren)
set_target_properties(wren_test PROPERTIES CXX_SCAN_FOR_MODULES OFF)

enable_testing()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME suite COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/util/test.py --app $<TARGET_FILE:wren_test>
  WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})

# wren.hpp, from the host's side.
add_executable(wren_hpp_test test/cpp/wren_hpp.cpp)
target_link_libraries(wren_hpp_test PRIVATE wren)
set_target_properties(wren_hpp_test PROPERTIES CXX_SCAN_FOR_MODULES OFF)
add_test(NAME wren_hpp COMMAND wren_hpp_test)
