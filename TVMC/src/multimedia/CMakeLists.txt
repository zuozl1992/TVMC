add_library(iptv_multimedia STATIC
    stream_info.h
    stream_info.cpp
    video_decoder.h
    video_decoder.cpp
    stream_probe.h
    stream_probe.cpp
    scanner_stream_probe.h
    scanner_stream_probe.cpp
    direct_udp_input.h
    direct_udp_input.cpp
    ffmpeg_utils.h
    ffmpeg_utils.cpp
)

target_include_directories(iptv_multimedia PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(iptv_multimedia PUBLIC
    Qt::Core
    Qt::Network
    iptv_core
    FFmpeg::avformat
    FFmpeg::avcodec
    FFmpeg::avutil
    FFmpeg::swscale
)
