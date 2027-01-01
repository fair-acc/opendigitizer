cmake_minimum_required(VERSION 3.28)

project(opendigitizer LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN 1)

include(ExternalProject)

# Mainly for FMT
set(CMAKE_POSITION_INDEPENDENT_CODE TRUE)

set(ROOT_BUILD_DIR ${CMAKE_BINARY_DIR})
set(PREFIX_DIR ${CMAKE_BINARY_DIR}/CMakeExternals/Prefix)
set(BUILD_DIR ${CMAKE_BINARY_DIR}/CMakeExternals/Build)
set(INSTALL_DIR ${CMAKE_BINARY_DIR}/CMakeExternals/Install)

option(USE_DWARF4 "Use DWARF-4 instead of DWARF-5 for better LLDB compatibility" OFF)
if(USE_DWARF4)
  # LLDB doesn't seem to like bleeding edge gcc debug info. Enable this if your LLDB isn't showing source. Reproduced
  # with LLDB v18, 19 and 20 against gcc 14.2.1
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -gdwarf-4")
endif()

if(PROJECT_IS_TOP_LEVEL)
  set(OD_IS_SUBPROJECT OFF)
else()
  set(OD_IS_SUBPROJECT ON)
endif()
# as a sub-project only the libraries are configured
option(OPENDIGITIZER_ENABLE_TESTING "Enable unit tests" ${PROJECT_IS_TOP_LEVEL})
set(OPENDIGITIZER_DEFAULT_TEST_TIMEOUT
    600
    CACHE STRING "Set the default time it takes for a test to fail due to timing out, in seconds")
option(OPENDIGITIZER_BUILD_SERVICE "Build the OpenDigitizer service" ${PROJECT_IS_TOP_LEVEL})
option(OPENDIGITIZER_BUILD_UI_APP "Build the OpenDigitizer UI application by default" ${PROJECT_IS_TOP_LEVEL})
option(OPENDIGITIZER_WARNINGS_AS_ERRORS "Treat OpenDigitizer compiler warnings as errors" ON)

# Set proper default for ENABLE_IMGUI_TEST_ENGINE, the idea is:

# * Release people shouldn't enable it by mistake, as it instrumentalizes ImGui
# * Developers shouldn't skip it by mistake
# * All other people should explicitly pass -DOPENDIGITIZER_ENABLE_TESTING= with their intention
if(OPENDIGITIZER_ENABLE_TESTING)
  enable_testing()
  if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(DEFAULT_ENABLE_IMGUI_TEST_ENGINE ON)
  endif()
else()
  set(DEFAULT_ENABLE_IMGUI_TEST_ENGINE OFF)
endif()

option(ENABLE_IMGUI_TEST_ENGINE "Enable ImGui Test Engine" ${DEFAULT_ENABLE_IMGUI_TEST_ENGINE})
message("OPENDIGITIZER_ENABLE_TESTING : ${OPENDIGITIZER_ENABLE_TESTING}")
message("ENABLE_IMGUI_TEST_ENGINE     : ${ENABLE_IMGUI_TEST_ENGINE}")

option(OD_WASM_STATIC_BLOCKLIBS "WASM: statically link Gr*Blocks into the main module (no SIDE_MODULE dlopen)" ON)
if(OD_WASM_STATIC_BLOCKLIBS)
  set(DEFAULT_OD_WASM_GNURADIO4_PREFIX "/opt/gnuradio4-emscripten-static")
else()
  set(DEFAULT_OD_WASM_GNURADIO4_PREFIX "/opt/gnuradio4-emscripten")
endif()
set(OD_WASM_CMAKE_OPTIONS
    ""
    CACHE STRING "Additional cmake options to pass to the emscripten ui build")
set(OD_WASM_GNURADIO4_PREFIX
    "${DEFAULT_OD_WASM_GNURADIO4_PREFIX}"
    CACHE PATH "Installed Emscripten gnuradio4 prefix for the ui-wasm ExternalProject")

include(GNUInstallDirs)
set(CMAKE_INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
set(CMAKE_INSTALL_RPATH_USE_LINK_PATH ON) # a GR4 or vendor library outside the prefix is found where it was linked

set(WITH_DOCS OFF)
set(SDL_TEST OFF)

# GR4 builds against libc++ with Clang; OD and all dependencies must use the same standard library
if(CMAKE_CXX_COMPILER MATCHES "acpp")
  message(STATUS "AdaptiveCpp: keeps libstdc++, as GR4 does")
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT EMSCRIPTEN)
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-stdlib=libc++>)
  add_link_options(-stdlib=libc++)
endif()
include(cmake/Dependencies.cmake)
if(PROJECT_IS_TOP_LEVEL)
  include(cmake/StandardProjectSettings.cmake)
  include(cmake/PreventInSourceBuilds.cmake)
  include(cmake/Cache.cmake) # enable cache system
endif()
include(cmake/CMakeRC.cmake)
add_library(opendigitizer-options INTERFACE)
# standard compiler warnings
include(cmake/CompilerWarnings.cmake)
set_project_warnings(opendigitizer-options)
# sanitizer options if supported by compiler
include(cmake/Sanitizers.cmake)
enable_sanitizers(opendigitizer-options)

if(NOT EMSCRIPTEN)
  add_subdirectory(src/acquisition)
  add_subdirectory(src/utils)
endif()

add_subdirectory(src/blocks/video)
add_subdirectory(src/blocks/localisation)
add_subdirectory(src/ui)
if(OPENDIGITIZER_ENABLE_TESTING AND NOT EMSCRIPTEN)
  add_subdirectory(src/ui/test/consumer ${CMAKE_BINARY_DIR}/src/ui/test/consumer)
endif()

option(DISABLE_WASM_BUILD "Skip building WASM UI" ${OD_IS_SUBPROJECT})

if(NOT DISABLE_WASM_BUILD)
  # FILEPATH cache would turn a bare "emcmake" into ${CMAKE_SOURCE_DIR}/emcmake.
  find_program(EMCMAKE_COMMAND emcmake)
  if(NOT EMCMAKE_COMMAND)
    message(FATAL_ERROR "emcmake not found; source emsdk_env.sh or set -DEMCMAKE_COMMAND=")
  endif()
  # BOTH: emscripten cmake otherwise ignores host CMAKE_PREFIX_PATH when finding gnuradio4. Use only the Emscripten GR4
  # prefix so find_package does not pick a native install.
  set(WASM_BUILD_DIR ${BUILD_DIR}/ui-wasm)
  string(
    REPLACE ";"
            "|"
            _wasm_cmake_prefix_path
            "${OD_WASM_GNURADIO4_PREFIX}")
  ExternalProject_Add(
    ui-wasm
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/ui
    PREFIX ${PREFIX_DIR}/ui-wasm
    LIST_SEPARATOR |
    CONFIGURE_COMMAND
      ${EMCMAKE_COMMAND} ${CMAKE_COMMAND} -G "Unix Makefiles" -S ${CMAKE_CURRENT_SOURCE_DIR}/src/ui -B
      ${BUILD_DIR}/ui-wasm -DCMAKE_PREFIX_PATH:STRING=${_wasm_cmake_prefix_path}
      -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=BOTH -DCMAKE_BUILD_TYPE:STRING=${CMAKE_BUILD_TYPE}
      -DCMAKE_MAKE_PROGRAM=${CMAKE_CURRENT_SOURCE_DIR}/emmake_make.sh
      -DCMAKE_C_COMPILER_LAUNCHER=${CMAKE_C_COMPILER_LAUNCHER}
      -DCMAKE_CXX_COMPILER_LAUNCHER=${CMAKE_CXX_COMPILER_LAUNCHER}
      -DGNURADIO_PARSE_REGISTRATIONS_TOOL_CXX_COMPLILER=${CMAKE_CXX_COMPILER}
      -DOPENDIGITIZER_WARNINGS_AS_ERRORS=${OPENDIGITIZER_WARNINGS_AS_ERRORS}
      -DOD_WASM_STATIC_BLOCKLIBS:BOOL=${OD_WASM_STATIC_BLOCKLIBS} ${OD_WASM_CMAKE_OPTIONS}
    # No --parallel here: inherits CMAKE_BUILD_PARALLEL_LEVEL from the parent build.
    BUILD_COMMAND cmake --build ${BUILD_DIR}/ui-wasm
    BINARY_DIR ${BUILD_DIR}/ui-wasm
    BUILD_ALWAYS 1
    INSTALL_COMMAND "" # skip install
    BUILD_BYPRODUCTS ${WASM_BUILD_DIR}/web/index.html ${WASM_BUILD_DIR}/web/index.js ${WASM_BUILD_DIR}/web/index.wasm)
  add_custom_command(
    TARGET ui-wasm
    POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${WASM_BUILD_DIR}/web ${ROOT_BUILD_DIR}/ui-wasm/web
    COMMENT "Copy WASM UI and SIDE_MODULE plugins to ui-wasm/web")
endif()

if(OPENDIGITIZER_BUILD_SERVICE AND NOT EMSCRIPTEN)
  add_subdirectory(src/service)
endif()

function(opendigitizer_set_test_timeout_for_directory directory desired_timeout)
  # unfortunately there is no well supported way to set the default timeout fromwithin cmakelists, see
  # https://gitlab.kitware.com/cmake/cmake/-/work_items/20450 so we expose an option and manually set the TIMEOUT of
  # every test
  get_property(
    tests
    DIRECTORY "${directory}"
    PROPERTY TESTS)
  foreach(test IN LISTS tests)
    get_test_property("${test}" TIMEOUT DIRECTORY "${directory}" timeout)
    if("${timeout}" STREQUAL "NOTFOUND")
      set_tests_properties("${test}" DIRECTORY "${directory}" PROPERTIES TIMEOUT ${desired_timeout})
    endif()
  endforeach()
  get_property(
    subdirectories
    DIRECTORY "${directory}"
    PROPERTY SUBDIRECTORIES)
  foreach(subdirectory IN LISTS subdirectories)
    opendigitizer_set_test_timeout_for_directory("${subdirectory}" ${desired_timeout})
  endforeach()
endfunction()

if(OPENDIGITIZER_ENABLE_TESTING)
  opendigitizer_set_test_timeout_for_directory("${CMAKE_CURRENT_SOURCE_DIR}" ${OPENDIGITIZER_DEFAULT_TEST_TIMEOUT})
endif()
