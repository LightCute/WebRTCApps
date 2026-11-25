QT += core testlib
CONFIG += c++17 console testcase
TARGET = tst_robot_agent
INCLUDEPATH += $$PWD/../src
SOURCES += $$PWD/tst_robot_agent.cpp $$PWD/../src/robot/robot_protocol.cpp $$PWD/../src/robot/robot_serial.cpp $$PWD/../src/robot/robot_agent.cpp
HEADERS += $$PWD/../src/robot/robot_protocol.h $$PWD/../src/robot/robot_serial.h $$PWD/../src/robot/robot_agent.h
