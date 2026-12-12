# SPDX-License-Identifier: LGPL-3.0-or-later
TEMPLATE = lib
CONFIG += plugin
QMAKE_CXXFLAGS += -std=c++26 -freflection
QT += widgets
INCLUDEPATH += ../../src
TARGET = plot_ext_demo
DESTDIR = $$PWD/..
SOURCES += plot_ext_demo.cpp
DISTFILES += plot_ext_demo.json
