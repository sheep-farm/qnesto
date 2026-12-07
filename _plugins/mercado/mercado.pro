# SPDX-License-Identifier: LGPL-3.0-or-later
TEMPLATE = lib
CONFIG += plugin
QMAKE_CXXFLAGS += -std=c++26 -freflection
QT += widgets qml quick quickwidgets
INCLUDEPATH += ../../src
TARGET = mercado
DESTDIR = $$PWD/..
SOURCES += mercado.cpp
RESOURCES += mercado/mercado.qrc
DISTFILES += mercado.json main.qml mercado.qrc
