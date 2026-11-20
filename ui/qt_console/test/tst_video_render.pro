QT += core gui widgets testlib
CONFIG += c++17 console testcase
TARGET = tst_video_render

INCLUDEPATH += $$PWD/../src

include($$PWD/../../common/shm_video/shm_video.pri)

SOURCES += \
    $$PWD/tst_video_render.cpp \
    $$PWD/../src/video_stage.cpp

HEADERS += \
    $$PWD/../src/video_stage.h
