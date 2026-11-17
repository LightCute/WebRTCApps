QT += core gui testlib
CONFIG += c++17 console testcase
TARGET = tst_device_label

INCLUDEPATH += $$PWD/../src

SOURCES += \
    $$PWD/tst_device_label.cpp \
    $$PWD/../src/device_label.cpp

HEADERS += \
    $$PWD/../src/device_label.h
