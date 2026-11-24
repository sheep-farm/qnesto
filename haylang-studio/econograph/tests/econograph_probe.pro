TEMPLATE = lib
CONFIG += plugin
CONFIG -= app_bundle
QMAKE_CXXFLAGS += -std=c++26 -freflection
QT += widgets
INCLUDEPATH += ../../../src ../
TARGET = econograph_probe
DESTDIR = $$PWD/build
SOURCES += probe.cpp \
           ../econograph_engine.cpp \
           ../econograph_hayserver.cpp \
           ../econograph_canvas.cpp \
           ../econograph_inspector.cpp
HEADERS += ../econograph_engine.h \
           ../econograph_hayserver.h \
           ../econograph_canvas.h \
           ../econograph_inspector.h
DISTFILES += probe.json
