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
TARGET = runner
DESTDIR = $$PWD/..
SOURCES += runner.cpp
DISTFILES += runner.json

CATALOG_NAME = runner
CATALOG_SOURCE = runner.cpp
include(../static_catalog.pri)
