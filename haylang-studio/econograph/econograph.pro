# SPDX-License-Identifier: LGPL-3.0-or-later
TEMPLATE = lib
CONFIG += plugin
wasm {
    QMAKE_CXXFLAGS += -std=c++20
} else {
    QMAKE_CXXFLAGS += -std=c++26 -freflection
}
QT += widgets
!wasm: QT += network svg
INCLUDEPATH += ../../src
TARGET = econograph
DESTDIR = $$PWD/..
SOURCES += econograph.cpp econograph_engine.cpp econograph_canvas.cpp econograph_runner.cpp econograph_daemonclient.cpp econograph_hayserver.cpp econograph_inspector.cpp econograph_runtime.cpp econograph_liveview.cpp econograph_graphview.cpp econograph_daemon.cpp ../common/hay_dap_client.cpp ../common/hay_debug_session.cpp ../common/data_chart.cpp
HEADERS += econograph_engine.h econograph_theme.h econograph_canvas.h econograph_runner.h econograph_daemonclient.h econograph_codeeditor.h ../common/hay_dap_client.h ../common/hay_debug_session.h ../common/code_editor.h ../common/editor_appearance.h econograph_hayserver.h econograph_inspector.h econograph_runtime.h econograph_liveview.h econograph_graphview.h econograph_daemon.h ../common/data_chart.h
DISTFILES += econograph.json

CATALOG_NAME = econograph
CATALOG_SOURCE = econograph.cpp
include(../static_catalog.pri)
