QT += core gui widgets testlib
CONFIG += c++17 console testcase
TARGET = tst_app_state

INCLUDEPATH += $$PWD/../src

SOURCES += \
    $$PWD/tst_app_state.cpp \
    $$PWD/../src/app_state.cpp

HEADERS += \
    $$PWD/../src/app_state.h
