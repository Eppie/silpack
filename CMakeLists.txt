cmake_minimum_required(VERSION 3.20)
project(silpack LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Lets the compiler inline across files, which makes a few percent of difference.
include(CheckIPOSupported)
check_ipo_supported(RESULT CAN_INLINE_ACROSS_FILES OUTPUT IGNORED LANGUAGES CXX)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ${CAN_INLINE_ACROSS_FILES})

# What every file shares.
add_library(silpack_core
  src/core/codec.cpp
  src/core/coding/arithmetic_coder.cpp
  src/core/contexts/shared_contexts.cpp
  src/core/contexts/tar_contexts.cpp
  src/core/contexts/text_contexts.cpp
  src/core/file_format.cpp
  src/core/input/history.cpp
  src/core/input/tar.cpp
  src/core/input/tar_state.cpp
  src/core/input/word_state.cpp
  src/core/model/blended_predictor.cpp
  src/core/model/context_predictor.cpp
  src/core/model/match_model.cpp
  src/core/model/mixer.cpp
  src/core/model/mixer_layer.cpp
  src/core/symbols/blended_symbol_model.cpp
  src/core/symbols/guided_model.cpp
  src/core/symbols/number_model.cpp
  src/core/symbols/symbol_model.cpp
)
target_include_directories(silpack_core PUBLIC src)
# -ffp-contract=off: floating point must round the same way in every build, or one
# build could not decode another's files.
target_compile_options(silpack_core PUBLIC
  -Wall -Wextra -Wpedantic -Wconversion -Wshadow -ffp-contract=off)

# What is specific to particular files. The core must not depend on this.
add_library(silpack_files
  src/files/all_formats.cpp
  src/files/mozilla/charset_tables.cpp
  src/files/mozilla/code_coder.cpp
  src/files/mozilla/deflate.cpp
  src/files/mozilla/gif.cpp
  src/files/mozilla/guessed_number.cpp
  src/files/mozilla/jump_hints.cpp
  src/files/mozilla/library.cpp
  src/files/mozilla/link_order.cpp
  src/files/mozilla/manifest_coder.cpp
  src/files/mozilla/mozilla_format.cpp
  src/files/mozilla/name_model.cpp
  src/files/mozilla/object_coder.cpp
  src/files/mozilla/object_file.cpp
  src/files/mozilla/package.cpp
  src/files/mozilla/picture_coder.cpp
  src/files/mozilla/record_coder.cpp
  src/files/mozilla/relocation_coder.cpp
  src/files/mozilla/text_model.cpp
  src/files/mozilla/zip.cpp
  src/files/nci/layout_coder.cpp
  src/files/nci/molecule.cpp
  src/files/nci/molecule_coder.cpp
  src/files/nci/nci_format.cpp
  src/files/nci/skeleton.cpp
  src/files/nci/smiles_coder.cpp
  src/files/sao/motion_model.cpp
  src/files/sao/sao_format.cpp
  src/files/sao/source_grid.cpp
  src/files/sao/star.cpp
  src/files/sao/star_coder.cpp
  src/files/xml/data_contexts.cpp
  src/files/xml/member_order.cpp
  src/files/xml/player_record.cpp
  src/files/xml/tpc_data.cpp
  src/files/xml/tpc_state.cpp
  src/files/xml/value_history.cpp
  src/files/xml/word_contexts.cpp
  src/files/xml/xml_contexts.cpp
  src/files/xml/xml_document.cpp
  src/files/xml/xml_format.cpp
  src/files/xml/xml_model.cpp
  src/files/xml/xml_state.cpp
)
target_link_libraries(silpack_files PUBLIC silpack_core)

add_executable(silpack src/main.cpp)
target_link_libraries(silpack PRIVATE silpack_files)

enable_testing()
add_executable(silpack_tests tests/tests.cpp)
target_link_libraries(silpack_tests PRIVATE silpack_files)
add_test(NAME edge_cases COMMAND silpack_tests)
add_test(NAME xml COMMAND silpack_tests "${CMAKE_CURRENT_SOURCE_DIR}/../xml")
add_test(NAME nci COMMAND silpack_tests "${CMAKE_CURRENT_SOURCE_DIR}/../nci")
add_test(NAME sao COMMAND silpack_tests "${CMAKE_CURRENT_SOURCE_DIR}/../sao")
add_test(NAME mozilla COMMAND silpack_tests "${CMAKE_CURRENT_SOURCE_DIR}/../mozilla")
