# SPDX-License-Identifier: MIT
# Writes a C source that holds one file as a const byte array and its size.
# Usage: cmake -DIN=<file> -DOUT=<file.c> -DSYMBOL=<name> -P ShimmyEmbedFile.cmake
# The source defines `const unsigned char <SYMBOL>[]` and `const size_t <SYMBOL>_size`.
if(NOT IN OR NOT OUT OR NOT SYMBOL)
    message(FATAL_ERROR "ShimmyEmbedFile needs -DIN, -DOUT and -DSYMBOL")
endif()
file(READ "${IN}" hex HEX)
string(LENGTH "${hex}" hex_len)
math(EXPR size "${hex_len} / 2")
# 16 bytes on each line.
string(REGEX REPLACE "([0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f])"
       "\\1\n    " hex "${hex}")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
get_filename_component(name "${IN}" NAME)
file(WRITE "${OUT}.tmp"
    "/* Generated from ${name} by ShimmyEmbedFile.cmake. Do not edit. */\n"
    "#include <stddef.h>\n"
    "const unsigned char ${SYMBOL}[] = {\n    ${bytes}\n};\n"
    "const size_t ${SYMBOL}_size = ${size}u;\n")
configure_file("${OUT}.tmp" "${OUT}" COPYONLY)
file(REMOVE "${OUT}.tmp")
