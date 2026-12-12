cmake_minimum_required(VERSION 3.19)
project(TVMC VERSION 2.4.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

# 禁用QML调试
set(QT_QML_DEBUG OFF)
# Platform detection and FFmpeg discovery
include(cmake/Platform.cmake)
include(cmake/FindFFmpeg.cmake)

# ZIP exports and EPG gzip decoding use Qt's private APIs. Load their dependencies here
# so Qt can resolve them when finalizing the application and test targets.
find_package(Qt6 6.12 REQUIRED COMPONENTS
    Core CorePrivate Gui GuiPrivate Quick QuickControls2 Network NetworkPrivate Sql LinguistTools)

# QXlsx sources are versioned with TVMC; no submodule initialization is needed.
add_subdirectory(third_party/qxlsx)

# Application modules
add_subdirectory(src/core)
add_subdirectory(src/database)
add_subdirectory(src/network)
add_subdirectory(src/multimedia)
add_subdirectory(src/export)
add_subdirectory(src/logic)
add_subdirectory(src/platform)
add_subdirectory(src/ui)


qt_standard_project_setup()
# Main executable
qt_add_executable(TVMC
    WIN32 MACOSX_BUNDLE
    src/main.cpp
    resources/dbrec.qrc
)
target_compile_definitions(TVMC PRIVATE TVMC_VERSION="${PROJECT_VERSION}")

# App icon
if(APPLE)
    set(APP_ICON resources/AppIcon.icns)
    set_source_files_properties(${APP_ICON} PROPERTIES
        MACOSX_PACKAGE_LOCATION "Resources"
    )
    target_sources(TVMC PRIVATE ${APP_ICON})
    set_target_properties(TVMC PROPERTIES
        MACOSX_BUNDLE_ICON_FILE AppIcon.icns
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.iptv.tvmc"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    )
endif()

target_link_libraries(TVMC PRIVATE
    iptv_core
    iptv_database
    iptv_network
    iptv_multimedia
    iptv_export
    iptv_logic
    iptv_ui
    Qt::Core Qt::Quick Qt::QuickControls2 Qt::Sql Qt::Network
)

# Translations
qt_add_translations(TARGETS TVMC TS_FILES
    resources/translations/TVMC_zh_CN.ts
    resources/translations/TVMC_en_US.ts)

# Tests
option(BUILD_TESTS "Build unit tests" OFF)
if(BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# Install
include(GNUInstallDirs)
install(TARGETS TVMC
    BUNDLE DESTINATION .
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

if(WIN32)
    tvmc_copy_ffmpeg_runtime(TVMC)
    install(FILES ${FFMPEG_RUNTIME_DLLS} DESTINATION ${CMAKE_INSTALL_BINDIR})
    if(EXISTS "${FFMPEG_DIR}/LICENSE")
        install(FILES "${FFMPEG_DIR}/LICENSE"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/TVMC/ffmpeg")
    endif()
endif()

# Deploy script (Qt specific)
qt_generate_deploy_app_script(
    TARGET TVMC
    OUTPUT_SCRIPT deploy_script
    NO_UNSUPPORTED_PLATFORM_ERROR
)
install(SCRIPT ${deploy_script})

# Copy FFmpeg libraries into app bundle on macOS
if(APPLE)
    # Find ffmpeg library paths
    execute_process(
        COMMAND brew --prefix ffmpeg
        OUTPUT_VARIABLE FFMPEG_PREFIX
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
    )
    if(FFMPEG_PREFIX AND EXISTS "${FFMPEG_PREFIX}/lib")
        set(FFMPEG_LIB_PATH "${FFMPEG_PREFIX}/lib")
        
        # Collect all ffmpeg dylibs to copy
        file(GLOB FFMPEG_DYLIBS 
            "${FFMPEG_LIB_PATH}/libavformat*.dylib"
            "${FFMPEG_LIB_PATH}/libavcodec*.dylib"
            "${FFMPEG_LIB_PATH}/libavutil*.dylib"
            "${FFMPEG_LIB_PATH}/libswscale*.dylib"
            "${FFMPEG_LIB_PATH}/libswresample*.dylib"
        )
        
        foreach(dylib ${FFMPEG_DYLIBS})
            get_filename_component(lib_name ${dylib} NAME)
            add_custom_command(TARGET TVMC POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${dylib}"
                    "$<TARGET_BUNDLE_DIR:TVMC>/Contents/Frameworks/${lib_name}"
                COMMENT "Copying ${lib_name}"
            )
        endforeach()
        
        # Fix install names using script
        add_custom_command(TARGET TVMC POST_BUILD
            COMMAND bash "${CMAKE_SOURCE_DIR}/scripts/fix_ffmpeg_rpaths.sh"
                "$<TARGET_BUNDLE_DIR:TVMC>"
                "${FFMPEG_LIB_PATH}"
            COMMENT "Fixing FFmpeg library paths"
        )
    endif()
endif()
