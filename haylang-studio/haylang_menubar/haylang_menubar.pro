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
TARGET = haylang-menubar
DESTDIR = $$PWD/..
SOURCES += haylang_menubar.cpp
DISTFILES += haylang_menubar.json
EOF
CATALOG_NAME = haylang_menubar
CATALOG_SOURCE = haylang_menubar.cpp
include(../static_catalog.pri)
