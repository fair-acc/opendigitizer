if(NOT TARGET microtex)
  set(BUILD_STATIC
      ON
      CACHE BOOL "" FORCE)
  set(HAVE_LOG
      OFF
      CACHE BOOL "" FORCE)
  # 1 is GLYPH_RENDER_TYPE_PATH: glyphs arrive as outlines, so no typeface is loaded and plutovg fills them, holes
  # intact
  set(GLYPH_RENDER_TYPE
      1
      CACHE STRING "" FORCE)
  FetchContent_Declare(
    microtex
    GIT_REPOSITORY https://github.com/NanoMichael/MicroTeX.git
    GIT_TAG ${GIT_SHA_MICROTEX}
    # `strtod` and `strtol` are used without `<cstdlib>`, which libc++ no longer brings in
    PATCH_COMMAND git checkout -- . && git apply ${CMAKE_CURRENT_LIST_DIR}/microtex-cstdlib.patch SYSTEM
                  EXCLUDE_FROM_ALL)
  FetchContent_MakeAvailable(microtex)
  # upstream is not warning-clean; -Werror would stop the build on code this project does not maintain
  target_compile_options(microtex PRIVATE -w)
  target_include_directories(microtex SYSTEM PUBLIC $<BUILD_INTERFACE:${microtex_SOURCE_DIR}/lib>)
  if(EMSCRIPTEN)
    target_compile_options(microtex PRIVATE -pthread)
  endif()
endif()

# Fira Math (SIL OFL 1.1, firamath/LICENSE.txt) as MicroTeX ships it beside its `lib`, also when a parent project
# provided the target
get_target_property(_microtex_lib_dir microtex SOURCE_DIR)
cmake_path(
  SET
  _fira_math_dir
  NORMALIZE
  "${_microtex_lib_dir}/../res/firamath")
cmrc_add_resource_library(
  opendigitizer-formula-font
  NAMESPACE
  formula_font
  WHENCE
  ${_fira_math_dir}
  ${_fira_math_dir}/FiraMath-Regular.clm2)

add_library(opendigitizer-formula STATIC Formula.cpp)
target_include_directories(opendigitizer-formula PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
                                                        $<INSTALL_INTERFACE:include>)
target_link_libraries(
  opendigitizer-formula
  PRIVATE microtex
          opendigitizer-formula-font
          plutovg::plutovg
          opendigitizer-options)

if(OPENDIGITIZER_ENABLE_TESTING)
  add_executable(qa_Formula test/qa_Formula.cpp)
  target_link_libraries(qa_Formula PRIVATE ut opendigitizer-formula opendigitizer-options)
  add_test(NAME qa_Formula COMMAND qa_Formula)
endif()
