QT += core testlib
CONFIG += c++17 console testcase
TARGET = tst_robot_controller
INCLUDEPATH += $$PWD/../src
SOURCES += $$PWD/tst_robot_controller.cpp $$PWD/../src/robot/robot_protocol.cpp $$PWD/../src/robot/robot_controller.cpp
HEADERS += $$PWD/../src/robot/robot_protocol.h $$PWD/../src/robot/robot_controller.h
