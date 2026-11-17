QT += core gui widgets network testlib
CONFIG += c++17 console testcase
TARGET = tst_command_registry

INCLUDEPATH += $$PWD/../src
INCLUDEPATH += /home/light/webrtc/checkout/src/apps/webrtc_client-26-11-4/src
INCLUDEPATH += /home/light/webrtc/checkout/src/apps/webrtc_client-26-11-4/src/ipc

SOURCES += \
    $$PWD/tst_command_registry.cpp \
    $$PWD/../src/command_registry.cpp

HEADERS += \
    $$PWD/../src/command_registry.h
