# SPDX-License-Identifier: LGPL-3.0-or-later
TEMPLATE = lib
CONFIG += plugin
QMAKE_CXXFLAGS += -std=c++26 -freflection
QT += widgets network sql
INCLUDEPATH += ../../src
TARGET = stockdaemon
DESTDIR = $$PWD/..
SOURCES += stockdaemon.cpp YahooFinance.cpp
HEADERS += YahooFinance.h Stock.h
DISTFILES += stockdaemon.json
