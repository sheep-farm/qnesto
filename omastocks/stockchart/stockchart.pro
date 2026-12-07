# SPDX-License-Identifier: LGPL-3.0-or-later
TEMPLATE = lib
CONFIG += plugin
QMAKE_CXXFLAGS += -std=c++26 -freflection
QT += widgets quickwidgets quick qml network
INCLUDEPATH += ../../src
TARGET = stockchart
DESTDIR = $$PWD/..
SOURCES += stockchart.cpp YahooFinance.cpp
HEADERS += YahooFinance.h Stock.h
RESOURCES += stockchart.qrc
DISTFILES += stockchart.json
EOF