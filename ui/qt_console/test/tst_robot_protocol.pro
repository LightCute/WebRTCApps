QT += core testlib
CONFIG += c++17 console testcase
TARGET = tst_robot_protocol
INCLUDEPATH += $$PWD/../src
SOURCES += $$PWD/tst_robot_protocol.cpp $$PWD/../src/robot/robot_protocol.cpp
HEADERS += $$PWD/../src/robot/robot_protocol.h
