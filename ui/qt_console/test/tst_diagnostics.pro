QT += core gui widgets testlib
CONFIG += c++17 console testcase
TARGET = tst_diagnostics

INCLUDEPATH += $$PWD/../src

SOURCES += \
    $$PWD/tst_diagnostics.cpp \
    $$PWD/../src/app_state.cpp \
    $$PWD/../src/device_label.cpp \
    $$PWD/../src/sparkline.cpp \
    $$PWD/../src/stats_controller.cpp \
    $$PWD/../src/panels/diagnostics_pages.cpp \
    $$PWD/../src/panels/diagnostics_panel.cpp

HEADERS += \
    $$PWD/../src/app_state.h \
    $$PWD/../src/device_label.h \
    $$PWD/../src/sparkline.h \
    $$PWD/../src/stats_controller.h \
    $$PWD/../src/panels/diagnostics_pages.h \
    $$PWD/../src/panels/diagnostics_panel.h
