QT += core testlib
CONFIG += c++17 console testcase
TARGET = tst_robot_serial
INCLUDEPATH += $$PWD/../src
SOURCES += $$PWD/tst_robot_serial.cpp $$PWD/../src/robot/robot_serial.cpp
HEADERS += $$PWD/../src/robot/robot_serial.h
