cmake_minimum_required(VERSION 4.0)
project(goldcrest LANGUAGES CXX)

# The VM and its optional "random" and "meta" modules.
# The API is src/include/goldcrest.hpp.
file(GLOB GOLDCREST_SOURCES CONFIGURE_DEPENDS src/vm/*.cpp src/optional/*.cpp)
add_library(goldcrest STATIC ${GOLDCREST_SOURCES})
target_compile_features(goldcrest PUBLIC cxx_std_26)
set_target_properties(goldcrest PROPERTIES CXX_SCAN_FOR_MODULES OFF)
target_include_directories(goldcrest PUBLIC src/include
  PRIVATE src/vm src/optional)
if(MSVC)
  target_compile_options(goldcrest PRIVATE /W3)
else()
  target_compile_options(goldcrest PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

if(NOT PROJECT_IS_TOP_LEVEL)
  return()
endif()

# Assertions, and the values as plain structs: see goldcrest_common.h. The suite
# should pass whichever way they are set.
option(GOLDCREST_ASSERTIONS "Check the VM's invariants while it runs (slow)")
option(GOLDCREST_PLAIN_VALUES "Values as structs instead of NaN-tagged doubles")
option(GOLDCREST_GC_STRESS "Collect garbage on every allocation (very slow)")
option(GOLDCREST_SEPARATE_OBJECTS "An allocation for every object, for ASan and valgrind")
target_compile_definitions(goldcrest PUBLIC
  $<$<BOOL:${GOLDCREST_ASSERTIONS}>:DEBUG>
  $<$<BOOL:${GOLDCREST_PLAIN_VALUES}>:GOLDCREST_NAN_TAGGING=0>
  $<$<BOOL:${GOLDCREST_GC_STRESS}>:GOLDCREST_DEBUG_GC_STRESS=1>
  $<$<BOOL:${GOLDCREST_SEPARATE_OBJECTS}>:GOLDCREST_DEBUG_SEPARATE_OBJECTS=1>)

# A fuzzer for AFL++ or libFuzzer, and nothing else: see test/fuzz/fuzz.cpp.
option(GOLDCREST_FUZZER "Build the fuzzer, with the VM under ASan and UBSan")
if(GOLDCREST_FUZZER)
  set(GOLDCREST_SANITIZERS address,undefined -fno-sanitize-recover=undefined -O1 -g)
  target_compile_definitions(goldcrest PUBLIC
    DEBUG GOLDCREST_DEBUG_SEPARATE_OBJECTS=1)
  target_compile_options(goldcrest PRIVATE
    -fsanitize=fuzzer-no-link,${GOLDCREST_SANITIZERS})
  add_executable(goldcrest_fuzz test/fuzz/fuzz.cpp)
  target_compile_options(goldcrest_fuzz PRIVATE
    -fsanitize=fuzzer,${GOLDCREST_SANITIZERS})
  target_link_options(goldcrest_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)
  target_link_libraries(goldcrest_fuzz PRIVATE goldcrest)
  set_target_properties(goldcrest_fuzz PROPERTIES CXX_SCAN_FOR_MODULES OFF)
  return()
endif()

# The page to try Goldcrest in the browser, built with Emscripten: see
# doc/try/try.cpp.
if(EMSCRIPTEN)
  add_executable(goldcrest_try doc/try/try.cpp)
  target_link_libraries(goldcrest_try PRIVATE goldcrest)
  # A single file also works in a page that is opened from the disk. A script that
  # wants more memory than there is ends with an exception in JavaScript.
  target_link_options(goldcrest_try PRIVATE
    -sSINGLE_FILE -sMODULARIZE -sEXPORT_NAME=loadGoldcrest -sENVIRONMENT=web,node
    -sEXPORTED_RUNTIME_METHODS=ccall -sSTACK_SIZE=4MB
    -sALLOW_MEMORY_GROWTH -sMAXIMUM_MEMORY=256MB -sABORTING_MALLOC)
  set_target_properties(goldcrest_try PROPERTIES CXX_SCAN_FOR_MODULES OFF
    RUNTIME_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/doc/site/static)
  return()
endif()

# The runner for test/: runs a script, with the API tests' foreign methods.
file(GLOB GOLDCREST_TEST_SOURCES CONFIGURE_DEPENDS test/*.cpp test/api/*.cpp)
add_executable(goldcrest_test ${GOLDCREST_TEST_SOURCES})
target_include_directories(goldcrest_test PRIVATE test test/api)
target_link_libraries(goldcrest_test PRIVATE goldcrest)
set_target_properties(goldcrest_test PROPERTIES CXX_SCAN_FOR_MODULES OFF)

enable_testing()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME suite COMMAND Python3::Interpreter ${PROJECT_SOURCE_DIR}/util/test.py --app $<TARGET_FILE:goldcrest_test>
  WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})

# goldcrest.hpp, from the host's side.
add_executable(goldcrest_hpp_test test/cpp/goldcrest_hpp.cpp)
target_link_libraries(goldcrest_hpp_test PRIVATE goldcrest)
set_target_properties(goldcrest_hpp_test PROPERTIES CXX_SCAN_FOR_MODULES OFF)
add_test(NAME goldcrest_hpp COMMAND goldcrest_hpp_test)
