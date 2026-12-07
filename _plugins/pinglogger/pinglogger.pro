# SPDX-License-Identifier: LGPL-3.0-or-later
TEMPLATE = lib
CONFIG += plugin
QMAKE_CXXFLAGS += -std=c++26 -freflection
QT += widgets
INCLUDEPATH += ../../src
TARGET = pinglogger
DESTDIR = $$PWD/..
SOURCES += pinglogger.cpp
DISTFILES += pinglogger.json
