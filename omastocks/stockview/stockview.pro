# SPDX-License-Identifier: LGPL-3.0-or-later
TEMPLATE = lib
CONFIG += plugin
QMAKE_CXXFLAGS += -std=c++26 -freflection
QT += widgets sql
INCLUDEPATH += ../../src
TARGET = stockview
DESTDIR = $$PWD/..
SOURCES += stockview.cpp
DISTFILES += stockview.json
