# SPDX-License-Identifier: LGPL-3.0-or-later
TEMPLATE = lib
CONFIG += plugin
QMAKE_CXXFLAGS += -std=c++26 -freflection
QT += widgets
INCLUDEPATH += ../../src
TARGET = ggnative
DESTDIR = $$PWD/..
SOURCES += \
    ggnative.cpp \
    ggnative_data.cpp \
    ggnative_data_bins.cpp \
    ggnative_util.cpp \
    ggnative_facets.cpp \
    ggnative_stats.cpp \
    ggnative_layers.cpp \
    ggnative_layers_basic.cpp \
    ggnative_layers_stats.cpp \
    ggnative_layers_annotations.cpp \
    ggnative_extensions.cpp \
    ggnative_legend.cpp
HEADERS += \
    ggnative_types.h \
    ggnative_data.h \
    ggnative_data_bins.h \
    ggnative_util.h \
    ggnative_facets.h \
    ggnative_stats.h \
    ggnative_layers.h \
    ggnative_extensions.h \
    ggnative_legend.h
DISTFILES += ggnative.json
