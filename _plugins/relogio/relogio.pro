# SPDX-License-Identifier: LGPL-3.0-or-later
TEMPLATE = lib
CONFIG += plugin
QMAKE_CXXFLAGS += -std=c++26 -freflection
QT += widgets quickwidgets quick qml
INCLUDEPATH += ../../src
TARGET = relogio
DESTDIR = $$PWD/..
SOURCES += relogio.cpp
RESOURCES += relogio/relogio.qrc
DISTFILES += relogio.json
