add_library(
  od_gnuradio_worker
  INTERFACE
  GnuRadioAcquisitionWorker.hpp
  GnuRadioFlowgraphWorker.hpp)
target_include_directories(od_gnuradio_worker INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/.)
target_link_libraries(
  od_gnuradio_worker
  INTERFACE od_acquisition
            majordomo
            disruptor
            od_service_blocks
            gnuradio4::GrBasicBlocksShared
            gnuradio4::GrCoreBlocksShared
            project_options)

add_subdirectory(test)

add_executable(cli-signal-subscribe cli-signal-subscribe.cpp)
target_link_libraries(
  cli-signal-subscribe
  PRIVATE core
          client
          od_acquisition
          opendigitizer-options
          project_options)
