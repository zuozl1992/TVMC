find_package(Qt6 REQUIRED COMPONENTS Test)

add_executable(test_database_migration test_database_migration.cpp)
target_link_libraries(test_database_migration PRIVATE Qt::Test iptv_database)
add_test(NAME database_migration COMMAND test_database_migration)

add_executable(test_update_service test_update_service.cpp)
target_link_libraries(test_update_service PRIVATE Qt::Test iptv_network)
add_test(NAME update_service COMMAND test_update_service)

add_executable(test_channel_workflows test_channel_workflows.cpp)
target_link_libraries(test_channel_workflows PRIVATE
    Qt::Core Qt::Network Qt::Sql Qt::Test iptv_core iptv_database iptv_logic iptv_ui)
add_test(NAME channel_workflows COMMAND test_channel_workflows)

add_executable(test_stream_probe test_stream_probe.cpp)
target_link_libraries(test_stream_probe PRIVATE
    Qt::Core Qt::Network Qt::Test iptv_multimedia)
add_test(NAME stream_probe COMMAND test_stream_probe)

add_executable(test_scan_files test_scan_files.cpp)
target_link_libraries(test_scan_files PRIVATE Qt::Test iptv_export iptv_logic)
add_test(NAME scan_files COMMAND test_scan_files)

add_executable(test_logging test_logging.cpp)
target_link_libraries(test_logging PRIVATE Qt::Test Qt::CorePrivate iptv_core)
add_test(NAME logging COMMAND test_logging)

add_executable(test_file_dialogs test_file_dialogs.cpp ../resources/dbrec.qrc)
target_link_libraries(test_file_dialogs PRIVATE Qt::Test iptv_ui)
add_dependencies(test_file_dialogs TVMC_lrelease)
target_compile_definitions(test_file_dialogs PRIVATE
    TVMC_TEST_VERSION="${PROJECT_VERSION}"
    TVMC_TEST_TRANSLATION_DIR="${CMAKE_BINARY_DIR}")
add_test(NAME file_dialogs COMMAND test_file_dialogs)
set_tests_properties(file_dialogs PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")

if(WIN32)
    tvmc_copy_ffmpeg_runtime(test_channel_workflows)
    tvmc_copy_ffmpeg_runtime(test_stream_probe)
    tvmc_copy_ffmpeg_runtime(test_file_dialogs)
endif()

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME translations
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_translations.py
            --lupdate $<TARGET_FILE:Qt6::lupdate>)
endif()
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
