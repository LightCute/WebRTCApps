QT += core gui widgets
CONFIG += c++17 console
TARGET = qt_shm_viewer
TEMPLATE = app

include($$PWD/../common/shm_video/shm_video.pri)

INCLUDEPATH += $$PWD/src

SOURCES += src/main.cpp
