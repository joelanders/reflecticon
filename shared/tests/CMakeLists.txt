# check_kit: the kit on its test machine (stub/), JUCE-free and with no ROMs. See check_kit.cpp.
add_executable(check_kit check_kit.cpp stub/plugin/stub_machine.cpp ../core/panel_bake.cpp)
target_compile_options(check_kit PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/O2,-O2 -g -Wall>)
add_test(NAME check_kit COMMAND check_kit)
add_executable(bridge_response bridge_response.cpp)   # the rate bridge's passband and alias rejection
target_compile_options(bridge_response PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/O2,-O2 -Wall>)
add_test(NAME bridge_response COMMAND bridge_response)
