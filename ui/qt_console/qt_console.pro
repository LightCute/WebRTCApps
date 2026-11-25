QT += core gui widgets network
CONFIG += c++17
TARGET = qt_console
TEMPLATE = app

WEBSRC = /home/light/webrtc/checkout/src

INCLUDEPATH += $$PWD/src
INCLUDEPATH += $$WEBSRC/apps/webrtc_client-26-11-4/src
INCLUDEPATH += $$WEBSRC/apps/webrtc_client-26-11-4/src/ipc

include($$PWD/../common/shm_video/shm_video.pri)

SOURCES += \
    $$PWD/src/main.cpp \
    $$PWD/src/main_window.cpp \
    $$PWD/src/theme.cpp \
    $$PWD/src/backend_client.cpp \
    $$PWD/src/command_registry.cpp \
    $$PWD/src/app_state.cpp \
    $$PWD/src/event_log_model.cpp \
    $$PWD/src/raw_console.cpp \
    $$PWD/src/sparkline.cpp \
    $$PWD/src/stats_controller.cpp \
    $$PWD/src/video_stage.cpp \
    $$PWD/src/script_runner.cpp \
    $$PWD/src/session_bar.cpp \
    $$PWD/src/device_label.cpp \
    $$PWD/src/panels/connection_panel.cpp \
    $$PWD/src/panels/video_panel.cpp \
    $$PWD/src/panels/audio_panel.cpp \
    $$PWD/src/panels/diagnostics_panel.cpp \
    $$PWD/src/panels/diagnostics_pages.cpp \
    $$PWD/src/panels/remote_devices_panel.cpp \
    $$PWD/src/remote/remote_protocol.cpp \
    $$PWD/src/remote/remote_controller.cpp \
    $$PWD/src/remote/remote_agent.cpp \
    $$PWD/src/robot/robot_protocol.cpp \
    $$PWD/src/robot/robot_serial.cpp \
    $$PWD/src/robot/robot_controller.cpp \
    $$PWD/src/robot/robot_agent.cpp

HEADERS += \
    $$PWD/src/main_window.h \
    $$PWD/src/theme.h \
    $$PWD/src/backend_client.h \
    $$PWD/src/command_registry.h \
    $$PWD/src/app_state.h \
    $$PWD/src/event_log_model.h \
    $$PWD/src/raw_console.h \
    $$PWD/src/sparkline.h \
    $$PWD/src/stats_controller.h \
    $$PWD/src/video_stage.h \
    $$PWD/src/script_runner.h \
    $$PWD/src/session_bar.h \
    $$PWD/src/device_label.h \
    $$PWD/src/panels/connection_panel.h \
    $$PWD/src/panels/video_panel.h \
    $$PWD/src/panels/audio_panel.h \
    $$PWD/src/panels/diagnostics_panel.h \
    $$PWD/src/panels/diagnostics_pages.h \
    $$PWD/src/panels/remote_devices_panel.h \
    $$PWD/src/remote/remote_protocol.h \
    $$PWD/src/remote/remote_controller.h \
    $$PWD/src/remote/remote_agent.h \
    $$PWD/src/robot/robot_protocol.h \
    $$PWD/src/robot/robot_serial.h \
    $$PWD/src/robot/robot_controller.h \
    $$PWD/src/robot/robot_agent.h

# 板卡运行时是 Ubuntu Qt + Mesa Panfrost；buildroot sysroot 的 Mali 库
# （libmali-g610-x11）会在全局符号表里劫持 EGL，导致 wayland-egl 初始化失败。
# qmake 会在 .pro 之后追加 sysroot 的 -lmali*，所以用 --as-needed 让链接器
# 丢弃这些未被引用的库，避免 DT_NEEDED 里出现 libmali。
QMAKE_LFLAGS += -Wl,--as-needed

# 交叉 sysroot 的 Qt 带 libmali NEEDED；显式剔除，运行时用板卡 Ubuntu Qt + Mesa EGL。
LIBS -= -lmali-hook -lmali-hook-injector -lmali
QMAKE_LFLAGS += -Wl,--allow-shlib-undefined
