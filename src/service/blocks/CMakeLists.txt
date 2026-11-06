add_library(od_service_blocks INTERFACE DataSink.hpp)
target_include_directories(od_service_blocks INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(od_service_blocks INTERFACE gnuradio4::gnuradio-core project_options)

add_subdirectory(test)
