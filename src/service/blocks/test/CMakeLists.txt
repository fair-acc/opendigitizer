add_executable(qa_DataSink qa_DataSink.cpp)
target_link_libraries(
  qa_DataSink
  PRIVATE ut
          gnuradio4::GrTestingBlocksShared
          gnuradio4::gr-basic
          gnuradio4::gnuradio-core
          od_service_blocks
          opendigitizer-options)
add_test(NAME qa_DataSink COMMAND qa_DataSink)
