# Build a separate local executable on Apple silicon. The normal link keeps its symbols.
set(packager "${CMAKE_CURRENT_LIST_DIR}/compact.py")
set(compact_dir "${CMAKE_CURRENT_BINARY_DIR}/compact")
if(CMAKE_CONFIGURATION_TYPES)
  string(APPEND compact_dir "/$<CONFIG>")
endif()
set(exports "${compact_dir}/exports.txt")

# Derive the export list from this build. Hiding everything also changes code
# and data addresses for weak definitions, including the progress counters.
add_custom_command(
  OUTPUT "${exports}"
  COMMAND python3 "${packager}" exports "$<TARGET_FILE:silpack>" "${exports}"
  DEPENDS silpack "${packager}"
  VERBATIM)

add_executable(silpack_compact_link EXCLUDE_FROM_ALL ${silpack_cli} "${exports}")
target_link_libraries(silpack_compact_link PRIVATE silpack_files)
target_link_options(silpack_compact_link PRIVATE
  "LINKER:-dead_strip" "LINKER:-exported_symbols_list,${exports}")
set_property(TARGET silpack_compact_link APPEND PROPERTY LINK_DEPENDS "${exports}")

add_custom_command(
  OUTPUT "${compact_dir}/silpack"
  COMMAND python3 "${packager}" package "$<TARGET_FILE:silpack>"
          "$<TARGET_FILE:silpack_compact_link>" "${compact_dir}/silpack"
  DEPENDS silpack silpack_compact_link "${packager}" "${exports}"
  VERBATIM)
add_custom_target(silpack_compact DEPENDS "${compact_dir}/silpack")
