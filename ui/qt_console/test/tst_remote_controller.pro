QT += core testlib
CONFIG += c++17 console testcase
TARGET = tst_remote_controller

INCLUDEPATH += $$PWD/../src

SOURCES += \
    $$PWD/tst_remote_controller.cpp \
    $$PWD/../src/remote/remote_protocol.cpp \
    $$PWD/../src/remote/remote_controller.cpp

HEADERS += \
    $$PWD/../src/remote/remote_protocol.h \
    $$PWD/../src/remote/remote_controller.h
