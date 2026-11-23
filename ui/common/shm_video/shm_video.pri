# SHM 视频读取/渲染共用模块（qt_shm_viewer 与 qt_console 共用）。
# 依赖后端 ABI 头 media/shm_video_common.h 与 libyuv。

WEBSRC = /home/light/webrtc/checkout/src

INCLUDEPATH += $$PWD
INCLUDEPATH += $$WEBSRC/apps/webrtc_client-26-11-4/src
INCLUDEPATH += $$WEBSRC/third_party/libyuv/include

SOURCES += \
    $$PWD/shm_video_reader.cpp \
    $$PWD/shm_video_source.cpp \
    $$PWD/dma_buf_source.cpp \
    $$WEBSRC/apps/webrtc_client-26-11-4/src/media/rockchip/gst_dma_ack.cc \
    $$PWD/video_widget.cpp \
    $$PWD/video_gl_widget.cpp \
    $$PWD/video_canvas.cpp

HEADERS += \
    $$PWD/shm_video_reader.h \
    $$PWD/shm_video_source.h \
    $$PWD/dma_buf_source.h \
    $$PWD/video_widget.h \
    $$PWD/video_gl_widget.h \
    $$PWD/video_canvas.h \
    $$PWD/video_view.h \
    $$PWD/rate_meter.h

contains(QT_ARCH, arm64)|contains(QT_ARCH, aarch64) {
    LIBS += /home/light/work/webrtc_monitor/lib_x64/libyuv_arm64.a
} else {
    LIBS += /home/light/work/webrtc_monitor/lib_x64/libyuv_x64.a
}
LIBS += -lpthread -lrt
