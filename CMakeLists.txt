cmake_minimum_required(VERSION 3.20)
project(xmlpack LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_library(xmlpack_core
  src/arithmetic_coder.cpp
  src/codec.cpp
  src/contexts/byte_contexts.cpp
  src/contexts/data_contexts.cpp
  src/contexts/word_contexts.cpp
  src/contexts/xml_contexts.cpp
  src/document/document.cpp
  src/document/player_record.cpp
  src/document/tar_state.cpp
  src/document/tpc_data.cpp
  src/document/tpc_state.cpp
  src/document/value_history.cpp
  src/document/word_state.cpp
  src/document/xml_state.cpp
  src/model/blended_predictor.cpp
  src/model/context_predictor.cpp
  src/model/match_model.cpp
  src/model/mixer.cpp
  src/predictor.cpp
  src/tar.cpp
  src/transforms.cpp
)
target_include_directories(xmlpack_core PUBLIC src)
# -ffp-contract=off: floating point must round the same way in every build, or one
# build could not decode another's files.
target_compile_options(xmlpack_core PUBLIC
  -Wall -Wextra -Wpedantic -Wconversion -Wshadow -ffp-contract=off)

add_executable(xmlpack src/main.cpp)
target_link_libraries(xmlpack PRIVATE xmlpack_core)

enable_testing()
add_executable(xmlpack_tests tests/tests.cpp)
target_link_libraries(xmlpack_tests PRIVATE xmlpack_core)
add_test(NAME edge_cases COMMAND xmlpack_tests)
add_test(NAME xml COMMAND xmlpack_tests "${CMAKE_CURRENT_SOURCE_DIR}/../xml")
