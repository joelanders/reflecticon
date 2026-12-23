# cmake -DOPS=m68kops.c -P check_ops.cmake: is this the opcode table m68kmake should write from m68k_in.c? A compiler
# that gets the generator wrong gives a table that compiles and then crashes at boot (dppro/CMakeLists.txt).
# After a change to m68k_in.c or m68kmake.c, put in the hash printed here once the table is known to be good.
file(READ "${OPS}" text)
string(REPLACE "\r" "" text "${text}")
string(SHA256 got "${text}")
set(want 5e415a469aa9caf2cbd26812d5e186916a7b9d8a6c834416506dc44cdec55d77)
if(NOT got STREQUAL want)
    file(REMOVE "${OPS}")
    message(FATAL_ERROR "m68kmake wrote an unexpected opcode table (SHA-256 ${got}, expected ${want})")
endif()
