# SPDX-License-Identifier: LGPL-3.0-or-later
TEMPLATE = lib
CONFIG += plugin
CONFIG -= app_bundle
QMAKE_CXXFLAGS += -std=c++26 -freflection
QT += widgets
QT += network svg
INCLUDEPATH += ../../../src ../
TARGET = econograph_probe
DESTDIR = $$PWD/build
SOURCES += probe.cpp \
           ../econograph_engine.cpp \
           ../econograph_hayserver.cpp \
           ../econograph_canvas.cpp \
           ../econograph_runner.cpp \
           ../econograph_daemonclient.cpp \
           ../econograph_inspector.cpp \
           ../econograph_runtime.cpp \
           ../econograph_liveview.cpp \
           ../econograph_graphview.cpp \
           ../../common/data_chart.cpp
HEADERS += ../econograph_engine.h \
           ../econograph_hayserver.h \
           ../econograph_canvas.h \
           ../econograph_runner.h \
           ../econograph_daemonclient.h \
           ../econograph_inspector.h \
           ../econograph_runtime.h \
           ../econograph_liveview.h \
           ../econograph_graphview.h \
           ../../common/data_chart.h
DISTFILES += probe.json
