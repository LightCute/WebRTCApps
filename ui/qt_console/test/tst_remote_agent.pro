QT += core testlib
CONFIG += c++17 console testcase
TARGET = tst_remote_agent

INCLUDEPATH += $$PWD/../src

SOURCES += \
    $$PWD/tst_remote_agent.cpp \
    $$PWD/../src/app_state.cpp \
    $$PWD/../src/remote/remote_protocol.cpp \
    $$PWD/../src/remote/remote_agent.cpp

HEADERS += \
    $$PWD/../src/app_state.h \
    $$PWD/../src/remote/remote_protocol.h \
    $$PWD/../src/remote/remote_agent.h
