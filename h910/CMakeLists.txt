# The H910 plugin. Hosts key saved sessions on the manufacturer and plugin codes: never change them once
# released. Rflx is shared by every reflecticon plugin (the 224 first used it). The unit has no ROMs.
add_machine_plugin(h910
    PRODUCT_NAME "ReflecticonH910"
    PLUGIN_NAME "Reflecticon H910"
    COMPANY_NAME "joelanders"
    BUNDLE_ID "net.joelanders.reflecticon.h910"
    MANUFACTURER_CODE Rflx
    PLUGIN_CODE H910
    VST3_CATEGORIES Fx "Pitch Shift" Delay
    RELEASE_ROMS "none: the unit has no ROMs"
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/h910_plugin.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/h910_machine.cpp)

# check_machine [REF_FILE]: the machine through the kit's generic host checks and its own (the core against
# reference numbers from the H910 research project's Python model, delays and pitch ratios heard as the
# owner's manual gives them, the front panel, presets). JUCE-free; needs no ROMs.
add_executable(h910_check_machine tests/check_machine.cpp plugin/h910_machine.cpp)
target_compile_options(h910_check_machine PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/O2,-O2 -g -Wall>)
# The unit has no ROMs, so CI runs it on every pull request (without REF_FILE: the comparison with the Python model
# needs the research project's reference file, so that part runs locally).
add_test(NAME h910_check_machine COMMAND h910_check_machine)
