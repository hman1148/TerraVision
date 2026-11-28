# Embeds a binary file (compiled SPIR-V) as a uint32_t array in a C++ header.
file(READ ${IN} hex HEX)
string(LENGTH "${hex}" len)
math(EXPR words "${len} / 8")
set(body "")
set(i 0)
while(i LESS len)
  # SPIR-V is little-endian 32-bit words; emit bytes and reinterpret, which keeps this endian-safe on x86/ARM LE.
  string(SUBSTRING "${hex}" ${i} 2 byte)
  string(APPEND body "0x${byte},")
  math(EXPR i "${i} + 2")
endwhile()
file(WRITE ${OUT} "#pragma once\n#include <cstddef>\nalignas(4) static const unsigned char ${SYM}_spv[] = {${body}};\nstatic const size_t ${SYM}_spv_size = sizeof(${SYM}_spv);\n")
