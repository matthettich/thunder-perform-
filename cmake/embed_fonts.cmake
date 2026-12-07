# cmake -DINPUT=<font file> -DSYMBOL=<c identifier> -DOUT=<header to write> -P cmake/embed_fonts.cmake
# Embeds a binary file as an inline C array. Used for the bundled fonts (app/fonts/) so every platform
# renders the same glyphs with no runtime file to find.
file(READ "${INPUT}" _hex HEX)
string(REGEX MATCHALL "[0-9a-fA-F][0-9a-fA-F]" _bytes "${_hex}")
list(LENGTH _bytes _n)
set(_body "")
set(_i 0)
foreach(_b IN LISTS _bytes)
  string(APPEND _body "0x${_b},")
  math(EXPR _i "${_i} + 1")
  math(EXPR _rem "${_i} % 24")
  if(_rem EQUAL 0)
    string(APPEND _body "\n")
  endif()
endforeach()
get_filename_component(_name "${INPUT}" NAME)
file(WRITE "${OUT}" "// Generated from ${_name} by cmake/embed_fonts.cmake. Do not edit; regenerate by reconfiguring.
inline constexpr unsigned char ${SYMBOL}[] = {\n${_body}\n};\ninline constexpr unsigned int ${SYMBOL}Size = sizeof(${SYMBOL});\n")
message(STATUS "embedded ${_name} (${_n} bytes) -> ${OUT}")
