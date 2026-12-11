# The TC 2290 plugin. Hosts key saved sessions on the manufacturer and plugin codes: never change them
# once released. Rflx is shared by every reflecticon plugin (the 224 first used it).
add_machine_plugin(tc2290
    PRODUCT_NAME "Reflecticon2290"
    PLUGIN_NAME "Reflecticon 2290"
    COMPANY_NAME "joelanders"
    BUNDLE_ID "net.joelanders.reflecticon.tc2290"
    MANUFACTURER_CODE Rflx
    PLUGIN_CODE Tc22
    VST3_CATEGORIES Fx Delay
    RELEASE_ROMS "TC Electronic TC 2290 firmware 28.12: the 32 KB EPROM image"
    WEB
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/tc2290_plugin.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/plugin/tc2290_machine.cpp)

# check_machine ROM_DIR: the factory presets against the firmware, typed settings read back, echoes,
# the kit's host checks, live changes and the hardware panel. JUCE-free.
add_executable(tc2290_check_machine tests/check_machine.cpp plugin/tc2290_machine.cpp)
target_compile_options(tc2290_check_machine PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/O2,-O2 -g -Wall>)
