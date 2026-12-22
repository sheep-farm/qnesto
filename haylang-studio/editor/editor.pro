# SPDX-License-Identifier: LGPL-3.0-or-later
TEMPLATE = lib
CONFIG += plugin
wasm {
    QMAKE_CXXFLAGS += -std=c++20
} else {
    QMAKE_CXXFLAGS += -std=c++26 -freflection
}
QT += widgets
INCLUDEPATH += ../../src
TARGET = editor
DESTDIR = $$PWD/..
SOURCES += editor.cpp ../common/hay_dap_client.cpp ../common/hay_debug_session.cpp ../common/data_chart.cpp
HEADERS += ../common/hay_dap_client.h ../common/hay_debug_session.h ../common/code_editor.h ../common/editor_appearance.h ../common/data_chart.h
DISTFILES += editor.json

CATALOG_NAME = editor
CATALOG_SOURCE = editor.cpp
include(../static_catalog.pri)
