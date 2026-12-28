add_library(opendigitizer-markdown STATIC Markdown.cpp)
target_include_directories(opendigitizer-markdown PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
                                                         $<INSTALL_INTERFACE:include>)
target_link_libraries(opendigitizer-markdown PRIVATE opendigitizer-options)

if(OPENDIGITIZER_ENABLE_TESTING)
  foreach(_test IN ITEMS qa_Markdown qa_Number qa_Slice)
    add_executable(${_test} test/${_test}.cpp)
    target_link_libraries(${_test} PRIVATE ut opendigitizer-markdown opendigitizer-options)
    add_test(NAME ${_test} COMMAND ${_test})
  endforeach()
endif()
