find_package(Qt6 REQUIRED COMPONENTS Test)

add_executable(test_channel_workflows test_channel_workflows.cpp)
target_link_libraries(test_channel_workflows PRIVATE
    Qt::Core Qt::Network Qt::Sql Qt::Test iptv_core iptv_database iptv_logic iptv_ui)
add_test(NAME channel_workflows COMMAND test_channel_workflows)

add_executable(test_stream_probe test_stream_probe.cpp)
target_link_libraries(test_stream_probe PRIVATE
    Qt::Core Qt::Network Qt::Test iptv_multimedia)
add_test(NAME stream_probe COMMAND test_stream_probe)

if(WIN32)
    tvmc_copy_ffmpeg_runtime(test_channel_workflows)
    tvmc_copy_ffmpeg_runtime(test_stream_probe)
endif()

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND AND NOT WIN32)
    # Uses the host compiler to exercise Windows discovery, not Windows linking.
    add_test(NAME windows_ffmpeg_configuration
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_windows_ffmpeg.py
            --cmake ${CMAKE_COMMAND})
endif()

find_program(NODE_EXECUTABLE node)
if(NODE_EXECUTABLE)
    add_test(NAME edit_tab_sort_and_save
        COMMAND ${NODE_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_edit_tab.js)
endif()
