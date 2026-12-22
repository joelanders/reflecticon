# check_kit: the kit on its test machine (stub/), JUCE-free and with no ROMs. See check_kit.cpp.
add_executable(check_kit check_kit.cpp stub/plugin/stub_machine.cpp ../core/panel_bake.cpp)
target_compile_options(check_kit PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/O2,-O2 -g -Wall>)
add_test(NAME check_kit COMMAND check_kit)

# resampler_check: kit::ResamplerT on its own at machines' rates: DC gain in every phase, latency(), block sizes,
# passband and stopband. No ROMs. Built by the ROM-free tests' fixture (shared/machines.cmake) where not built yet.
add_executable(resampler_check resampler_check.cpp)
target_compile_options(resampler_check PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/O2,-O2 -g -Wall>)
add_test(NAME resampler_check COMMAND resampler_check)
set_tests_properties(resampler_check PROPERTIES FIXTURES_REQUIRED kit_rom_free_built)
set_property(GLOBAL APPEND PROPERTY KIT_ROM_FREE_TARGETS resampler_check)
