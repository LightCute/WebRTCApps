QT += core gui testlib
CONFIG += c++17 console testcase
TARGET = tst_stats_controller

INCLUDEPATH += $$PWD/../src

SOURCES += \
    $$PWD/tst_stats_controller.cpp \
    $$PWD/../src/stats_controller.cpp

HEADERS += \
    $$PWD/../src/stats_controller.h
