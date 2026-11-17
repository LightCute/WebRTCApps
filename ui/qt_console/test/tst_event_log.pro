QT += core gui widgets testlib
CONFIG += c++17 console testcase
TARGET = tst_event_log

INCLUDEPATH += $$PWD/../src
INCLUDEPATH += /home/light/webrtc/checkout/src/apps/webrtc_client-26-11-4/src
INCLUDEPATH += /home/light/webrtc/checkout/src/apps/webrtc_client-26-11-4/src/ipc

SOURCES += \
    $$PWD/tst_event_log.cpp \
    $$PWD/../src/event_log_model.cpp \
    $$PWD/../src/raw_console.cpp \
    $$PWD/../src/command_registry.cpp

HEADERS += \
    $$PWD/../src/event_log_model.h \
    $$PWD/../src/raw_console.h
