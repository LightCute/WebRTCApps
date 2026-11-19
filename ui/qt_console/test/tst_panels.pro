QT += core gui widgets testlib
CONFIG += c++17 console testcase
TARGET = tst_panels

INCLUDEPATH += $$PWD/../src

SOURCES += \
    $$PWD/tst_panels.cpp \
    $$PWD/../src/app_state.cpp \
    $$PWD/../src/device_label.cpp \
    $$PWD/../src/session_bar.cpp \
    $$PWD/../src/panels/connection_panel.cpp \
    $$PWD/../src/panels/video_panel.cpp \
    $$PWD/../src/panels/audio_panel.cpp

HEADERS += \
    $$PWD/../src/app_state.h \
    $$PWD/../src/session_bar.h \
    $$PWD/../src/panels/connection_panel.h \
    $$PWD/../src/panels/video_panel.h \
    $$PWD/../src/panels/audio_panel.h
