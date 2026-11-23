TEMPLATE = lib
CONFIG += plugin
QMAKE_CXXFLAGS += -std=c++26 -freflection
QT += widgets
INCLUDEPATH += ../../src
TARGET = mapa
DESTDIR = $$PWD/..
SOURCES += mapa.cpp
DISTFILES += mapa.json
