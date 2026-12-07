# SPDX-License-Identifier: LGPL-3.0-or-later
TEMPLATE = lib
CONFIG += plugin
QMAKE_CXXFLAGS += -std=c++26 -freflection
QT += widgets
INCLUDEPATH += ../../src
TARGET = menubar
DESTDIR = $$PWD/..
SOURCES += menubar.cpp menubar_controller.cpp
DISTFILES += menubar.json
