# writes the size of WASM into HTML's od-wasm-bytes, the total od-splash.js counts the runtime's download against
file(SIZE "${WASM}" _bytes)
file(READ "${HTML}" _html)
string(
  REPLACE "@OD_WASM_BYTES@"
          "${_bytes}"
          _html
          "${_html}")
file(WRITE "${HTML}" "${_html}")
