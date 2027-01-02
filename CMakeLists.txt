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

# Archives are the same whatever the processor, but the models are much faster with the vector
# instructions of newer ones. Turn this off for a program that has to run on other computers.
option(SILPACK_NATIVE "Use every instruction that this computer has" ON)
if(SILPACK_NATIVE AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64" AND NOT CMAKE_OSX_ARCHITECTURES)
  add_compile_options(-march=native)
endif()

# What every file shares.
add_library(silpack_core
  src/core/array.cpp
  src/core/assistant.cpp
  src/core/codec.cpp
  src/core/coding/arithmetic_coder.cpp
  src/core/coding/byte_stream.cpp
  src/core/contexts/english_contexts.cpp
  src/core/contexts/shared_contexts.cpp
  src/core/contexts/tar_contexts.cpp
  src/core/contexts/plain_text_contexts.cpp
  src/core/deflate/deflate.cpp
  src/core/gif/gif.cpp
  src/core/input/english_words.cpp
  src/core/input/history.cpp
  src/core/input/letter_match.cpp
  src/core/input/tar.cpp
  src/core/input/tar_state.cpp
  src/core/input/word_state.cpp
  src/core/map.cpp
  src/core/memory.cpp
  src/core/model/context_mixing_predictor.cpp
  src/core/model/byte_network.cpp
  src/core/model/context_predictor.cpp
  src/core/model/dense_layer.cpp
  src/core/model/log_odds_correction.cpp
  src/core/model/match_model.cpp
  src/core/model/mixer.cpp
  src/core/model/mixer_layer.cpp
  src/core/model/dense_network.cpp
  src/core/model/gru_predictor.cpp
  src/core/progress.cpp
  src/core/parallel.cpp
  src/core/team.cpp
  src/core/symbols/context_mixing_symbol_model.cpp
  src/core/symbols/candidate_scorer.cpp
  src/core/symbols/field_model.cpp
  src/core/symbols/value_history.cpp
  src/core/symbols/cdf_symbol_model.cpp
  src/core/symbols/number_model.cpp
  src/core/symbols/symbol_model.cpp
  src/core/text/source_code_state.cpp
  src/core/text/markup_state.cpp
  src/core/text/pdf_page.cpp
  src/core/text/structured_text_contexts.cpp
  src/core/text/text_state.cpp
  src/core/x86/instruction.cpp
)
target_include_directories(silpack_core PUBLIC src)
option(SILPACK_SME "Use Arm SME for dense layers and recurrent gradients on Apple silicon" ON)
if(SILPACK_SME)
  target_compile_definitions(silpack_core PRIVATE SILPACK_SME=1)
endif()
find_package(Threads REQUIRED)
target_link_libraries(silpack_core PUBLIC Threads::Threads)
# -ffp-contract=off: floating point must round the same way in every build, or one
# build could not decode another's files.
# -fno-math-errno: nothing here looks at errno, and setting it keeps square roots scalar.
target_compile_options(silpack_core PUBLIC
  -Wall -Wextra -Wpedantic -Wconversion -Wshadow -ffp-contract=off -fno-math-errno)

# What is specific to particular files. The core must not depend on this.
add_library(silpack_files
  src/files/all_formats.cpp
  src/files/dickens/dickens_format.cpp
  src/files/dickens/english_model.cpp
  src/files/dickens/english_state.cpp
  src/files/dickens/line_wrap.cpp
  src/files/dickens/word_classes.cpp
  src/files/dickens/word_codes.cpp
  src/files/dickens/word_forecast.cpp
  src/files/dickens/word_cache.cpp
  src/files/mozilla/branches.cpp
  src/files/mozilla/charset_tables.cpp
  src/files/mozilla/alpha_instruction_coder.cpp
  src/files/mozilla/gif.cpp
  src/files/mozilla/got_reference_model.cpp
  src/files/mozilla/guessed_number.cpp
  src/files/mozilla/identifier_forecast.cpp
  src/files/mozilla/instruction_forecast.cpp
  src/files/mozilla/interface_coder.cpp
  src/files/mozilla/jump_hints.cpp
  src/files/mozilla/library.cpp
  src/files/mozilla/link_order.cpp
  src/files/mozilla/manifest_coder.cpp
  src/files/mozilla/mozilla_format.cpp
  src/files/mozilla/name_model.cpp
  src/files/mozilla/object_coder.cpp
  src/files/mozilla/ecoff_layout.cpp
  src/files/mozilla/mozilla_package.cpp
  src/files/mozilla/palette_pixel_coder.cpp
  src/files/mozilla/png.cpp
  src/files/mozilla/ecoff_record_coder.cpp
  src/files/mozilla/register_forecast.cpp
  src/files/mozilla/relocation_coder.cpp
  src/files/mozilla/mozilla_text_model.cpp
  src/files/mozilla/training_examples.cpp
  src/files/mozilla/type_library.cpp
  src/files/mozilla/zip.cpp
  src/files/mr/dicom.cpp
  src/files/mr/residual_histogram.cpp
  src/files/mr/local_least_squares.cpp
  src/files/mr/logistic_mixture.cpp
  src/files/mr/mr_format.cpp
  src/files/mr/noise_network.cpp
  src/files/mr/pixel_network.cpp
  src/files/mr/scanner.cpp
  src/files/mr/simulated_scan.cpp
  src/files/mr/slice_coder.cpp
  src/files/mr/split_model.cpp
  src/files/mr/wave_forecaster.cpp
  src/files/nci/molecule_layout_coder.cpp
  src/files/nci/molecule.cpp
  src/files/nci/molecule_coder.cpp
  src/files/nci/nci_format.cpp
  src/files/nci/heavy_atom_graph.cpp
  src/files/nci/smiles_coder.cpp
  src/files/nci/structure_hash.cpp
  src/files/ooffice/address_book.cpp
  src/files/ooffice/call_coder.cpp
  src/files/ooffice/call_memory.cpp
  src/files/ooffice/x86_instruction_coder.cpp
  src/files/ooffice/code_forecaster.cpp
  src/files/ooffice/code_history.cpp
  src/files/ooffice/x86_instruction_state.cpp
  src/files/ooffice/data_coder.cpp
  src/files/ooffice/data_model.cpp
  src/files/ooffice/function_table.cpp
  src/files/ooffice/jump_coder.cpp
  src/files/ooffice/machine.cpp
  src/files/ooffice/ooffice_format.cpp
  src/files/ooffice/opcode_coder.cpp
  src/files/ooffice/operand_coder.cpp
  src/files/ooffice/pe_image.cpp
  src/files/ooffice/program_coder.cpp
  src/files/ooffice/relocations.cpp
  src/files/ooffice/stack_analysis.cpp
  src/files/ooffice/jump_table_coder.cpp
  src/files/osdb/osdb_format.cpp
  src/files/osdb/test_table.cpp
  src/files/reymont/pdf_layout_coder.cpp
  src/files/reymont/novel.cpp
  src/files/reymont/pdf_frame.cpp
  src/files/reymont/pdf_writer.cpp
  src/files/reymont/reymont_format.cpp
  src/files/reymont/roman_font.cpp
  src/files/reymont/text_line.cpp
  src/files/reymont/reymont_text_model.cpp
  src/files/reymont/typesetting.cpp
  src/files/samba/character_names.cpp
  src/files/samba/code_page.cpp
  src/files/samba/code_page_coder.cpp
  src/files/samba/zlib_stream.cpp
  src/files/samba/frame_coder.cpp
  src/files/samba/samba_gif.cpp
  src/files/samba/header_list.cpp
  src/files/samba/samba_package.cpp
  src/files/samba/pdf.cpp
  src/files/samba/screenshot_pixel_coder.cpp
  src/files/samba/samba_format.cpp
  src/files/samba/screenshot.cpp
  src/files/samba/screenshot_coder.cpp
  src/files/samba/screenshot_finder.cpp
  src/files/samba/screenshot_solver.cpp
  src/files/samba/pixel_neighbor_index.cpp
  src/files/samba/samba_text_model.cpp
  src/files/sao/digit_model.cpp
  src/files/sao/proper_motion_model.cpp
  src/files/sao/sao_format.cpp
  src/files/sao/source_grid.cpp
  src/files/sao/star.cpp
  src/files/sao/star_coder.cpp
  src/files/webster/dictionary_model.cpp
  src/files/webster/entry_contexts.cpp
  src/files/webster/entry_state.cpp
  src/files/webster/lexical_forecast.cpp
  src/files/webster/line_wrapping.cpp
  src/files/webster/markup_codes.cpp
  src/files/webster/syllable_marks.cpp
  src/files/webster/word_cooccurrence_predictor.cpp
  src/files/webster/webster_format.cpp
  src/files/xray/calibration.cpp
  src/files/xray/normal_equations.cpp
  src/files/xray/image_coder.cpp
  src/files/xray/interference.cpp
  src/files/xray/network.cpp
  src/files/xray/phase_forecast.cpp
  src/files/xray/pixel_coder.cpp
  src/files/xray/regression.cpp
  src/files/xray/row_wave.cpp
  src/files/xray/residual_scale_model.cpp
  src/files/xray/stage.cpp
  src/files/xray/xray_format.cpp
  src/files/xml/data_contexts.cpp
  src/files/xml/member_order.cpp
  src/files/xml/tpc_data.cpp
  src/files/xml/word_contexts.cpp
  src/files/xml/xml_contexts.cpp
  src/files/xml/xml_document.cpp
  src/files/xml/xml_format.cpp
  src/files/xml/xml_model.cpp
  src/files/xml/xml_state.cpp
)
target_link_libraries(silpack_files PUBLIC silpack_core)

set(silpack_cli src/main.cpp src/progress_display.cpp)
# The small program is for trusted inputs only, because it has no exception handling or stack
# protection. Turn this off for a program that has both, or for debugging.
option(SILPACK_SMALL "Build the small program, for trusted inputs, where the compiler supports it" ON)
set(apple_silicon OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND
   (CMAKE_OSX_ARCHITECTURES STREQUAL "arm64" OR
    (NOT CMAKE_OSX_ARCHITECTURES AND CMAKE_SYSTEM_PROCESSOR STREQUAL "arm64")))
  set(apple_silicon ON)
endif()
set(build_small OFF)
if(SILPACK_SMALL)
  if(apple_silicon AND CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
    set(build_small ON)
  elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    # The small build passes options to LLVM through its own linker.
    include(CheckCXXSourceCompiles)
    set(CMAKE_REQUIRED_LINK_OPTIONS -fuse-ld=lld)
    check_cxx_source_compiles("int main() {}" SILPACK_HAVE_LLD)
    unset(CMAKE_REQUIRED_LINK_OPTIONS)
    set(build_small ${SILPACK_HAVE_LLD})
  endif()
endif()

# Either way the program is called silpack and is at the top of the build directory.
if(build_small)
  message(STATUS "silpack: small program, for trusted inputs only (SILPACK_SMALL=OFF for the regular one)")
  add_subdirectory(cmake/small small)
else()
  message(STATUS "silpack: regular program")
  add_executable(silpack ${silpack_cli})
  target_link_libraries(silpack PRIVATE silpack_files)
  if(apple_silicon)
    include(cmake/Compact.cmake)
  endif()
endif()

enable_testing()
add_executable(silpack_tests
  tests/tests.cpp
  tests/containers.cpp
  tests/models.cpp
  tests/executables.cpp
  tests/text.cpp
  tests/parallel.cpp
  tests/progress.cpp
  tests/gif.cpp
  tests/validation.cpp
  tests/formats.cpp
)
target_link_libraries(silpack_tests PRIVATE silpack_files)
add_test(NAME edge_cases COMMAND silpack_tests)
set(CORPUS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." CACHE PATH "Silesia inputs and reference archives")
set(corpus_files)
foreach(input IN ITEMS dickens xml mr nci osdb reymont samba sao mozilla ooffice webster x-ray)
  list(APPEND corpus_files "${CORPUS_DIR}/${input}")
  add_test(NAME ${input} COMMAND silpack_tests "${CORPUS_DIR}/${input}")
  # Several models use many gigabytes and launch their own workers.
  set_tests_properties(${input} PROPERTIES LABELS corpus RUN_SERIAL TRUE)
endforeach()
add_custom_target(verify_archives
  COMMAND silpack_tests --verify ${corpus_files}
  DEPENDS silpack_tests
  COMMENT "Compare every archive and decoded file byte for byte"
  USES_TERMINAL
  VERBATIM
)
