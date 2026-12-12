add_library(time_analogclocklib STATIC clock_core.c)
target_include_directories(time_analogclocklib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
add_dependencies(time_analogclocklib xdk)
