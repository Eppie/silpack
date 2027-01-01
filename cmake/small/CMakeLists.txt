# An opt-in, standalone executable for trusted inputs on this computer. Recompile
# the same sources in this directory so that the normal CLI, libraries and
# tests retain their exception handling, stack checks and optimization flags.
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION OFF)
foreach(part IN ITEMS core files)
  get_target_property(sources silpack_${part} SOURCES)
  list(TRANSFORM sources PREPEND "${PROJECT_SOURCE_DIR}/")
  add_library(silpack_small_${part} STATIC ${sources})
endforeach()
target_include_directories(silpack_small_core PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_compile_options(silpack_small_core PUBLIC
  "$<TARGET_PROPERTY:silpack_core,INTERFACE_COMPILE_OPTIONS>")
if(SILPACK_SME)
  target_compile_definitions(silpack_small_core PRIVATE SILPACK_SME=1)
endif()
target_link_libraries(silpack_small_core PUBLIC Threads::Threads)
target_link_libraries(silpack_small_files PUBLIC silpack_small_core)
list(TRANSFORM silpack_cli PREPEND "${PROJECT_SOURCE_DIR}/")
add_executable(silpack_small_link ${silpack_cli})
target_link_libraries(silpack_small_link PRIVATE silpack_small_files)

# Full LTO lets the outliner share instruction sequences across source files.
add_compile_definitions(SILPACK_OUTLINE=1)
target_compile_options(silpack_small_core PUBLIC
  -Oz -flto=full -fvisibility=hidden -fvisibility-inlines-hidden
  -fno-rtti -fno-exceptions -fno-stack-protector
  -fno-unwind-tables -fno-asynchronous-unwind-tables)
target_link_options(silpack_small_link PRIVATE
  -Oz -flto=full -Wl,-mllvm,-machine-outliner-reruns=4
  # Keep the hot inlining decisions made before the full-program link.
  -Wl,-mllvm,-inline-threshold=-5
  -Wl,-mllvm,-enable-machine-outliner=always -Wl,-mllvm,-outliner-benefit-threshold=12)
if(APPLE)
  target_link_options(silpack_small_link PRIVATE
    -Wl,-dead_strip -Wl,-mllvm,-homogeneous-prolog-epilog -Wl,-no_data_const
    -Wl,-no_function_starts -Wl,-no_exported_symbols)
else()
  # A fixed load address needs no relocation for each constant pointer.
  target_compile_options(silpack_small_core PUBLIC
    -fno-pie -ffunction-sections -fdata-sections)
  target_link_options(silpack_small_link PRIVATE
    -no-pie -fuse-ld=lld -Wl,--gc-sections -Wl,--icf=all -Wl,-O2
    -Wl,--hash-style=gnu -Wl,--build-id=none -Wl,--strip-all)
endif()

# Restore throughput in the inner loops. Source properties here are local to
# this subdirectory and follow the default -Oz above on the command line.
set_property(SOURCE
  ${PROJECT_SOURCE_DIR}/src/core/coding/arithmetic_coder.cpp
  ${PROJECT_SOURCE_DIR}/src/core/input/history.cpp
  ${PROJECT_SOURCE_DIR}/src/core/model/byte_network.cpp
  ${PROJECT_SOURCE_DIR}/src/core/model/context_predictor.cpp
  ${PROJECT_SOURCE_DIR}/src/core/model/dense_network.cpp
  ${PROJECT_SOURCE_DIR}/src/core/model/log_odds_correction.cpp
  ${PROJECT_SOURCE_DIR}/src/core/model/match_model.cpp
  ${PROJECT_SOURCE_DIR}/src/core/model/mixer.cpp
  ${PROJECT_SOURCE_DIR}/src/core/model/mixer_layer.cpp
  ${PROJECT_SOURCE_DIR}/src/core/parallel.cpp
  ${PROJECT_SOURCE_DIR}/src/core/symbols/candidate_scorer.cpp
  ${PROJECT_SOURCE_DIR}/src/core/symbols/cdf_symbol_model.cpp
  ${PROJECT_SOURCE_DIR}/src/core/symbols/context_mixing_symbol_model.cpp
  ${PROJECT_SOURCE_DIR}/src/core/symbols/field_model.cpp
  ${PROJECT_SOURCE_DIR}/src/core/symbols/symbol_model.cpp
  ${PROJECT_SOURCE_DIR}/src/core/symbols/value_history.cpp
  ${PROJECT_SOURCE_DIR}/src/core/team.cpp
  ${PROJECT_SOURCE_DIR}/src/files/dickens/english_model.cpp
  ${PROJECT_SOURCE_DIR}/src/files/mr/noise_network.cpp
  ${PROJECT_SOURCE_DIR}/src/files/mr/pixel_network.cpp
  ${PROJECT_SOURCE_DIR}/src/files/mr/wave_forecaster.cpp
  ${PROJECT_SOURCE_DIR}/src/files/sao/digit_model.cpp
  ${PROJECT_SOURCE_DIR}/src/files/sao/proper_motion_model.cpp
  ${PROJECT_SOURCE_DIR}/src/files/sao/sao_format.cpp
  ${PROJECT_SOURCE_DIR}/src/files/sao/source_grid.cpp
  ${PROJECT_SOURCE_DIR}/src/files/sao/star_coder.cpp
  ${PROJECT_SOURCE_DIR}/src/files/xray/image_coder.cpp
  ${PROJECT_SOURCE_DIR}/src/files/xray/interference.cpp
  ${PROJECT_SOURCE_DIR}/src/files/xray/network.cpp
  ${PROJECT_SOURCE_DIR}/src/files/xray/normal_equations.cpp
  ${PROJECT_SOURCE_DIR}/src/files/xray/phase_forecast.cpp
  ${PROJECT_SOURCE_DIR}/src/files/xray/pixel_coder.cpp
  ${PROJECT_SOURCE_DIR}/src/files/xray/regression.cpp
  ${PROJECT_SOURCE_DIR}/src/files/xray/residual_scale_model.cpp
  ${PROJECT_SOURCE_DIR}/src/files/xray/stage.cpp
  APPEND PROPERTY COMPILE_OPTIONS -O3)
set_property(SOURCE
  ${PROJECT_SOURCE_DIR}/src/core/model/context_mixing_predictor.cpp
  ${PROJECT_SOURCE_DIR}/src/core/model/dense_layer.cpp
  ${PROJECT_SOURCE_DIR}/src/core/model/gru_predictor.cpp
  ${PROJECT_SOURCE_DIR}/src/files/mozilla/instruction_forecast.cpp
  ${PROJECT_SOURCE_DIR}/src/files/mozilla/register_forecast.cpp
  ${PROJECT_SOURCE_DIR}/src/files/xray/row_wave.cpp
  APPEND PROPERTY COMPILE_OPTIONS -O2)

# The fixed tile sizes otherwise produce many copies of the same loop body.
set_property(SOURCE ${PROJECT_SOURCE_DIR}/src/files/mr/noise_network.cpp
  APPEND PROPERTY COMPILE_OPTIONS -fno-unroll-loops)

set(out "${CMAKE_CURRENT_BINARY_DIR}")
if(CMAKE_CONFIGURATION_TYPES)
  string(APPEND out "/$<CONFIG>")
endif()
if(APPLE)
  set(package
    COMMAND /usr/bin/strip -o "${out}/silpack.tmp" "$<TARGET_FILE:silpack_small_link>"
    COMMAND /usr/bin/codesign -s - -f -i silpack -P 16384 --signature-size 1 "${out}/silpack.tmp"
    COMMAND /usr/bin/codesign --verify --strict "${out}/silpack.tmp")
else()
  set(package
    COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:silpack_small_link>" "${out}/silpack.tmp")
endif()
add_custom_command(
  OUTPUT "${out}/silpack"
  ${package}
  COMMAND "${CMAKE_COMMAND}" -E rename "${out}/silpack.tmp" "${out}/silpack"
  DEPENDS silpack_small_link "${CMAKE_CURRENT_LIST_FILE}"
  VERBATIM)
add_custom_target(silpack_small DEPENDS "${out}/silpack")
