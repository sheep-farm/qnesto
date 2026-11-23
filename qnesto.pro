QT += widgets

QMAKE_CXXFLAGS += -std=c++26 -freflection
TARGET = qnesto
TEMPLATE = app
VERSION = 0.1.0

LOOM = external/loomchannel
INCLUDEPATH += $$LOOM/include src

SOURCES += \
    $$LOOM/src/bus.cpp \
    $$LOOM/src/channel.cpp \
    $$LOOM/src/ordered_channel.cpp \
    src/app_theme.cpp \
    src/icons.cpp \
    src/main.cpp \
    src/main_window.cpp \
    src/host/host_api.cpp \
    src/host/plugin_loader.cpp \
    src/host/plugin_manager.cpp \

HEADERS += \
    $$LOOM/include/loomchannel/any_helpers.hpp \
    $$LOOM/include/loomchannel/bus.hpp \
    $$LOOM/include/loomchannel/channel.hpp \
    $$LOOM/include/loomchannel/connection.hpp \
    $$LOOM/include/loomchannel/constraint.hpp \
    $$LOOM/include/loomchannel/message_event.hpp \
    $$LOOM/include/loomchannel/ordered_channel.hpp \
    $$LOOM/include/loomchannel/subscriber.hpp \
    src/main_window.h \
    src/host/host_api.h \
    src/host/plugin_loader.h \
    src/host/plugin_manager.h \
    src/sdk/qnesto_contract.h \
    src/sdk/qnesto_plugin.h \
    src/sdk/qnesto_menu.h \

DISTFILES += \
    README.md \
