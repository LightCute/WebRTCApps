QT += core testlib
CONFIG += c++17 console testcase
TARGET = tst_remote_protocol

INCLUDEPATH += $$PWD/../src

SOURCES += \
    $$PWD/tst_remote_protocol.cpp \
    $$PWD/../src/remote/remote_protocol.cpp

HEADERS += \
    $$PWD/../src/remote/remote_protocol.h
