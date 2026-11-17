QT += core gui widgets testlib
CONFIG += c++17 console testcase
TARGET = tst_video_stage

INCLUDEPATH += $$PWD/../src

SOURCES += \
    $$PWD/tst_video_stage.cpp \
    $$PWD/../src/video_stage.cpp

HEADERS += \
    $$PWD/../src/video_stage.h
