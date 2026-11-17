QT += core gui widgets network testlib
CONFIG += c++17 console testcase
TARGET = tst_script_runner

INCLUDEPATH += $$PWD/../src
INCLUDEPATH += /home/light/webrtc/checkout/src/apps/webrtc_client-26-11-4/src
INCLUDEPATH += /home/light/webrtc/checkout/src/apps/webrtc_client-26-11-4/src/ipc

SOURCES += \
    $$PWD/tst_script_runner.cpp \
    $$PWD/../src/script_runner.cpp \
    $$PWD/../src/backend_client.cpp \
    $$PWD/../src/app_state.cpp \
    $$PWD/../src/command_registry.cpp

HEADERS += \
    $$PWD/../src/script_runner.h \
    $$PWD/../src/backend_client.h \
    $$PWD/../src/app_state.h \
    $$PWD/../src/command_registry.h
