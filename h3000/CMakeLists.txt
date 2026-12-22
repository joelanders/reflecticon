# The H3000 plugin. Hosts key saved sessions on the manufacturer and plugin codes: never change them
# once released. Rflx is shared by every reflecticon plugin (the 224 first used it).
add_library(h3000_core STATIC
    core/board.cpp
    core/cpu6809.cpp
    core/dsp.cpp
    ../shared/chips/tms32010/tms32010.cpp)
set_target_properties(h3000_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(h3000_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/core)
target_compile_options(h3000_core PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/O2,-O2>)

add_machine_plugin(h3000
    PRODUCT_NAME "ReflecticonH3000"
    PLUGIN_NAME "Reflecticon H3000"
    COMPANY_NAME "joelanders"
    BUNDLE_ID "net.joelanders.reflecticon.h3000"
    MANUFACTURER_CODE Rflx
    PLUGIN_CODE H3k0
    VST3_CATEGORIES Fx "Pitch Shift" Reverb
    RELEASE_ROMS "Eventide H3000 SE 2.16: the OS EPROM (U53, SEROM1 2.16) and the effect EPROMs SEROM2, SEROM3 and the S-V 2.16 studio & presets ROM"
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/h3000_plugin.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/h3000_machine.cpp
    LINK h3000_core
    MIDI_INPUT)

# check_machine ROM_DIR: program loads through the keys, the panel, MIDI, the kit's host checks. JUCE-free.
add_executable(h3000_check_machine tests/check_machine.cpp plugin/h3000_machine.cpp)
target_link_libraries(h3000_check_machine PRIVATE h3000_core)
target_compile_options(h3000_check_machine PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/O2,-O2 -g -Wall>)
