# Build a separate local executable on Apple silicon. The normal link keeps its symbols.
set(packager "${CMAKE_CURRENT_LIST_DIR}/compact.py")
set(compact_dir "${CMAKE_CURRENT_BINARY_DIR}/compact")
if(CMAKE_CONFIGURATION_TYPES)
  string(APPEND compact_dir "/$<CONFIG>")
endif()

# Static builds have no clients of the executable's C++ symbols. Keep the
# symbols locally for debugging. Exporting weak template instantiations also
# adds their names to the dynamic loader's fixup tables.
if(NOT BUILD_SHARED_LIBS)
  target_link_options(silpack PRIVATE "LINKER:-no_exported_symbols")
endif()

add_custom_command(
  OUTPUT "${compact_dir}/silpack"
  COMMAND python3 "${packager}" "$<TARGET_FILE:silpack>" "${compact_dir}/silpack"
  DEPENDS silpack "${packager}"
  VERBATIM)
add_custom_target(silpack_compact DEPENDS "${compact_dir}/silpack")
