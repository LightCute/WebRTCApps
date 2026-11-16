QT += core gui widgets
CONFIG += c++17 console
TARGET = qt_shm_viewer
TEMPLATE = app

WEBSRC = /home/light/webrtc/checkout/src

INCLUDEPATH += $$PWD/src
INCLUDEPATH += $$WEBSRC/apps/webrtc_client-26-11-4/src
INCLUDEPATH += $$WEBSRC/third_party/libyuv/include

SOURCES += \
    src/main.cpp \
    src/shm_video_reader.cpp \
    src/shm_video_source.cpp \
    src/video_widget.cpp

HEADERS += \
    src/shm_video_reader.h \
    src/shm_video_source.h \
    src/video_widget.h

contains(QT_ARCH, arm64)|contains(QT_ARCH, aarch64) {
    LIBS += /home/light/work/webrtc_monitor/lib_x64/libyuv_arm64.a
} else {
    LIBS += /home/light/work/webrtc_monitor/lib_x64/libyuv_x64.a
}
LIBS += -lpthread -lrt
