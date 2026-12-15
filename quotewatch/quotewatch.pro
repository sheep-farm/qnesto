# SPDX-License-Identifier: LGPL-3.0-or-later
TEMPLATE = lib
CONFIG += plugin
QMAKE_CXXFLAGS += -std=c++26 -freflection
QT += widgets network sql
INCLUDEPATH += ../src
TARGET = quotewatch
DESTDIR = $$PWD
SOURCES += \
    quotewatch.cpp \
    quote_types.cpp \
    csv_io.cpp \
    load_directive.cpp \
    hay_client.cpp \
    hayashi_widget.cpp \
    quote_store.cpp \
    yahoo_feed.cpp \
    quote_service.cpp \
    chart_view.cpp \
    ticker_dialog.cpp \
    ticker_model.cpp \
    comparison_chart.cpp \
    quote_watch_widget.cpp
HEADERS += \
    quote_types.h \
    csv_io.h \
    load_directive.h \
    hay_client.h \
    hayashi_widget.h \
    quote_store.h \
    yahoo_feed.h \
    quote_service.h \
    chart_view.h \
    ticker_dialog.h \
    ticker_model.h \
    comparison_chart.h \
    quote_watch_widget.h
DISTFILES += quotewatch.json
