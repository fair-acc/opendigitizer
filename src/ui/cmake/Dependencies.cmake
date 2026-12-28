include(FetchContent)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DependenciesSHAs.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/CompileGr4Release.cmake)

FetchContent_Declare(
  imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG v1.92.6-docking # latest as of 2026-03-17
  EXCLUDE_FROM_ALL SYSTEM)

FetchContent_Declare(
  implot
  GIT_REPOSITORY https://github.com/epezent/implot.git
  GIT_TAG v0.17 # latest as of 2024-11-30
  PATCH_COMMAND
    git checkout -- . && git apply ${CMAKE_CURRENT_LIST_DIR}/patches/implot-imgui-1.92.6-compatibility.patch
    ${CMAKE_CURRENT_LIST_DIR}/patches/implot-tags-inside-plot.patch
    ${CMAKE_CURRENT_LIST_DIR}/patches/implot-hide-axis-text-to-fit-plot.patch
    ${CMAKE_CURRENT_LIST_DIR}/patches/implot-tick-labels-inside-frame.patch EXCLUDE_FROM_ALL SYSTEM)

FetchContent_Declare(
  implot3d
  GIT_REPOSITORY https://github.com/brenocq/implot3d.git
  GIT_TAG v0.3
  PATCH_COMMAND git checkout -- . && git apply
                ${CMAKE_CURRENT_LIST_DIR}/patches/implot3d-dynamic-tick-label-offset.patch EXCLUDE_FROM_ALL SYSTEM)

FetchContent_Declare(
  imguidatepicker
  GIT_REPOSITORY https://github.com/DnA-IntRicate/ImGuiDatePicker.git
  GIT_TAG ca5e3a20f945c221e76e6bde3b09101acf589b5c
  PATCH_COMMAND
    git checkout -- . && git apply
    ${CMAKE_CURRENT_LIST_DIR}/patches/imguidatepicker-remove-windows-only-time-function.patch && git apply
    ${CMAKE_CURRENT_LIST_DIR}/patches/imguidatepicker-draw-datepicker-inline.patch EXCLUDE_FROM_ALL SYSTEM)

FetchContent_Declare(
  imgui_toggle
  GIT_REPOSITORY https://github.com/cmdwtf/imgui_toggle.git
  GIT_TAG 7c8898099a7ed84946dcaefd910e2ef983494fa1 # latest as of 2026-10-08
  EXCLUDE_FROM_ALL SYSTEM)

FetchContent_Declare(
  imgui-node-editor
  # Upstream https://github.com/thedmd/imgui-node-editor.git
  GIT_REPOSITORY https://github.com/fair-acc/imgui-node-editor.git
  GIT_TAG 6d4f0c38558be808bb84acf14a6c851b3c990887 # latest as of 2024-03-02
  PATCH_COMMAND
    git checkout -- . && git apply ${CMAKE_CURRENT_LIST_DIR}/patches/imgui-node-editor-pin-draw-callbacks.patch
    ${CMAKE_CURRENT_LIST_DIR}/patches/imgui-node-editor-link-paths.patch EXCLUDE_FROM_ALL SYSTEM)

FetchContent_Declare(
  # needed to load images in ImGui
  stb
  GIT_REPOSITORY https://github.com/nothings/stb.git
  GIT_TAG ${GIT_SHA_STB}
  EXCLUDE_FROM_ALL SYSTEM)

FetchContent_Declare(
  # rasterizes the decorations of SVG layouts
  lunasvg
  GIT_REPOSITORY https://github.com/sammycage/lunasvg.git
  GIT_TAG ${GIT_SHA_LUNASVG}
  # a line drawn right to left or upwards has a bounding box of negative size, which asserts in a debug build
  PATCH_COMMAND git checkout -- . && git apply ${CMAKE_CURRENT_LIST_DIR}/patches/lunasvg-line-box.patch
                EXCLUDE_FROM_ALL SYSTEM)

# TODO use proper release once available
FetchContent_Declare(
  opencmw-cpp
  GIT_REPOSITORY https://github.com/fair-acc/opencmw-cpp.git
  GIT_TAG ${GIT_SHA_OPENCMW_CPP}
  EXCLUDE_FROM_ALL SYSTEM)

set(FETCH_CONTENT_UI_TARGETS
    imgui
    implot
    implot3d
    imguidatepicker
    imgui_toggle
    imgui-node-editor
    stb
    lunasvg
    opencmw-cpp)

if(OPENDIGITIZER_ENABLE_TESTING)
  FetchContent_Declare(
    ut
    GIT_REPOSITORY https://github.com/boost-ext/ut.git
    GIT_TAG ${GIT_SHA_UT}
    SYSTEM EXCLUDE_FROM_ALL)
  list(APPEND FETCH_CONTENT_UI_TARGETS ut)
endif()

# WASM dynload needs SIDE_MODULE *Plugin.wasm; static-blocklibs matches ci-latest-wasm-static.
if(EMSCRIPTEN)
  if(OD_WASM_STATIC_BLOCKLIBS)
    set(GR4_DYNAMIC_MODULES
        OFF
        CACHE BOOL "Build GR4 static block libraries for the OpenDigitizer WASM UI" FORCE)
  else()
    set(GR4_DYNAMIC_MODULES
        ON
        CACHE BOOL "Build GR4 SIDE_MODULE plugins for the OpenDigitizer WASM UI" FORCE)
  endif()
endif()

find_package(gnuradio4 4.0.0 QUIET)
if(NOT gnuradio4_FOUND)
  message(STATUS "Pre-built gnuradio4 not found, fetching and building from source...")
  FetchContent_Declare(
    gnuradio4
    GIT_REPOSITORY https://github.com/fair-acc/gnuradio4.git
    GIT_TAG ${GIT_SHA_GNURADIO4}
    OVERRIDE_FIND_PACKAGE SYSTEM EXCLUDE_FROM_ALL)
  list(APPEND FETCH_CONTENT_UI_TARGETS gnuradio4)
endif()

FetchContent_MakeAvailable(${FETCH_CONTENT_UI_TARGETS})

# find_package sets GNURADIO4_WASM_PLUGIN_FILES from the install manifest; FetchContent exposes the same basenames via
# GLOBAL property GR4_WASM_PLUGIN_FILES.
if(NOT GNURADIO4_WASM_PLUGIN_FILES)
  get_property(GNURADIO4_WASM_PLUGIN_FILES GLOBAL PROPERTY GR4_WASM_PLUGIN_FILES)
endif()

od_set_release_flags_on_gnuradio_targets("${gnuradio4_SOURCE_DIR}")

# PicoScope blocks (gr-digitizers) for local hardware dashboards; native-only (SDK + USB, not under emscripten)
if(NOT EMSCRIPTEN)
  FetchContent_Declare(
    gr-digitizers
    GIT_REPOSITORY https://github.com/fair-acc/gr-digitizers.git
    GIT_TAG ${GIT_SHA_GR_DIGITIZERS}
    EXCLUDE_FROM_ALL SYSTEM)
  FetchContent_MakeAvailable(gr-digitizers)
endif()

if(NOT EMSCRIPTEN)
  find_package(SDL3 QUIET)

  # cmake-format: off
  if(SDL3_FOUND)
    message(STATUS "SDL3 found system-wide.")
  else()
    message(STATUS "SDL3 not found system-wide; falling back to FetchContent.")
    # set(SDL3_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
    set(SDL3_DISABLE_SDL3MAIN ON CACHE BOOL "" FORCE)
    set(SDL_SHARED ON CACHE BOOL "")
    set(SDL_STATIC OFF CACHE BOOL "")

    FetchContent_Declare(
      sdl3
      OVERRIDE_FIND_PACKAGE
      GIT_REPOSITORY "https://github.com/libsdl-org/SDL"
      GIT_TAG release-3.2.16
      SYSTEM)

    FetchContent_MakeAvailable(sdl3)
  endif()
  # cmake-format: on

  find_package(SDL3 REQUIRED)
  find_package(OpenGL REQUIRED COMPONENTS OpenGL)
else() # Emscripten build
  # SDL3 comes from the Emscripten ports (-s USE_SDL=3), WebGL from the browser
endif()
message(STATUS "SDL3_FOUND: ${SDL3_FOUND}")
message(STATUS "SDL3_INCLUDE_DIRS: ${SDL3_INCLUDE_DIRS}")
message(STATUS "SDL3_LIBRARIES: ${SDL3_LIBRARIES}")

set(IMGUI_SRCS
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp)

if(ENABLE_IMGUI_TEST_ENGINE)
  # Test engine requires a special build of ImGui with special code for testing, should not be used in production
  if(NOT OPENDIGITIZER_ENABLE_TESTING)
    message(FATAL_ERROR "ENABLE_IMGUI_TEST_ENGINE does not make sense without OPENDIGITIZER_ENABLE_TESTING")
  endif()

  # v1.92.6 needs imgui with ImGuiTabBarFlags_FittingPolicyMixed
  FetchContent_Declare(
    imgui_test_engine
    GIT_REPOSITORY https://github.com/ocornut/imgui_test_engine.git
    GIT_TAG v1.92.5 # Can be bumped independently from imgui version. Docs recommend they are not too far apart
    SYSTEM)

  FetchContent_MakeAvailable(imgui_test_engine)

  # The recommended way to build the test engine is to bake it inside imgui, instead of a separate target as there's a
  # bidirectional dependency between imgui and the test engine Hence this is guarded by ENABLE_IMGUI_TEST_ENGINE, not to
  # be enabled in production.
  set(IMGUI_SRCS
      ${IMGUI_SRCS}
      ${imgui_test_engine_SOURCE_DIR}/imgui_test_engine/imgui_capture_tool.cpp
      ${imgui_test_engine_SOURCE_DIR}/imgui_test_engine/imgui_te_context.cpp
      ${imgui_test_engine_SOURCE_DIR}/imgui_test_engine/imgui_te_coroutine.cpp
      ${imgui_test_engine_SOURCE_DIR}/imgui_test_engine/imgui_te_engine.cpp
      ${imgui_test_engine_SOURCE_DIR}/imgui_test_engine/imgui_te_exporters.cpp
      ${imgui_test_engine_SOURCE_DIR}/imgui_test_engine/imgui_te_perftool.cpp
      ${imgui_test_engine_SOURCE_DIR}/imgui_test_engine/imgui_te_ui.cpp
      ${imgui_test_engine_SOURCE_DIR}/imgui_test_engine/imgui_te_utils.cpp
      ${imgui_test_engine_SOURCE_DIR}/shared/imgui_app.cpp)
endif()

list(
  APPEND
  IMGUI_SRCS
  ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp)

# imgui and implot are not CMake Projects, so we have to define their targets manually here
add_library(imgui STATIC ${IMGUI_SRCS})

if(NOT EMSCRIPTEN) # emscripten comes with its own sdl, for native we have to specify the dependency
  target_link_libraries(imgui PUBLIC SDL3::SDL3 OpenGL::GL)
endif()

target_include_directories(imgui SYSTEM BEFORE PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
# ImGui configuration changes its ABI and must reach every consumer of its headers: 32-bit vertex indices, Unicode
# planes for the notification icons
target_compile_definitions(imgui PUBLIC "ImDrawIdx=unsigned int" IMGUI_USE_WCHAR32 IMGUI_DEFINE_MATH_OPERATORS)
if(EMSCRIPTEN)
  target_compile_definitions(imgui PUBLIC IMGUI_DISABLE_FILE_FUNCTIONS)
endif()

if(ENABLE_IMGUI_TEST_ENGINE)
  target_compile_definitions(
    imgui
    PUBLIC IMGUI_ENABLE_TEST_ENGINE
           IMGUI_TEST_ENGINE_ENABLE_COROUTINE_STDTHREAD_IMPL=1
           IMGUI_TEST_ENGINE_ENABLE_STD_FUNCTION=1
           IMGUI_APP_SDL3_GL3
           IMGUI_TEST_ENGINE_ENABLE_CAPTURE)

  target_compile_options(imgui PRIVATE -Wno-old-style-cast -Wno-deprecated-enum-enum-conversion -Wno-double-promotion)

  target_include_directories(imgui SYSTEM PUBLIC ${imgui_test_engine_SOURCE_DIR})
endif()

add_library(implot STATIC ${implot_SOURCE_DIR}/implot_demo.cpp ${implot_SOURCE_DIR}/implot_items.cpp
                          ${implot_SOURCE_DIR}/implot.cpp)
target_include_directories(implot SYSTEM BEFORE PUBLIC ${implot_SOURCE_DIR})
target_link_libraries(implot PUBLIC imgui)

add_library(imguidatepicker OBJECT ${imguidatepicker_SOURCE_DIR}/ImGuiDatePicker.cpp)
target_include_directories(imguidatepicker SYSTEM BEFORE PUBLIC ${imguidatepicker_SOURCE_DIR})
target_link_libraries(imguidatepicker PUBLIC imgui $<TARGET_OBJECTS:imgui>)

add_library(
  imgui_toggle OBJECT ${imgui_toggle_SOURCE_DIR}/imgui_toggle.cpp ${imgui_toggle_SOURCE_DIR}/imgui_toggle_palette.cpp
                      ${imgui_toggle_SOURCE_DIR}/imgui_toggle_renderer.cpp)
target_include_directories(imgui_toggle SYSTEM BEFORE PUBLIC ${imgui_toggle_SOURCE_DIR})
target_link_libraries(imgui_toggle PUBLIC imgui $<TARGET_OBJECTS:imgui>)

add_library(
  implot3d STATIC
  ${implot3d_SOURCE_DIR}/implot3d.cpp
  ${implot3d_SOURCE_DIR}/implot3d_items.cpp
  ${implot3d_SOURCE_DIR}/implot3d_meshes.cpp
  ${implot3d_SOURCE_DIR}/implot3d_demo.cpp)
target_include_directories(implot3d SYSTEM BEFORE PUBLIC ${implot3d_SOURCE_DIR})
target_link_libraries(implot3d PUBLIC imgui)

add_library(
  imgui-node-editor STATIC
  ${imgui-node-editor_SOURCE_DIR}/imgui_node_editor.cpp
  ${imgui-node-editor_SOURCE_DIR}/imgui_canvas.cpp
  ${imgui-node-editor_SOURCE_DIR}/imgui_node_editor_api.cpp
  ${imgui-node-editor_SOURCE_DIR}/crude_json.cpp)
target_compile_options(imgui-node-editor PRIVATE -Wno-deprecated-declarations)
target_include_directories(imgui-node-editor SYSTEM BEFORE PUBLIC ${imgui-node-editor_SOURCE_DIR})
target_link_libraries(imgui-node-editor PUBLIC imgui)

add_library(stb INTERFACE)
target_include_directories(stb SYSTEM INTERFACE ${stb_SOURCE_DIR})
