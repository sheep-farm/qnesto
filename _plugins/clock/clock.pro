TEMPLATE = lib
CONFIG += plugin
QMAKE_CXXFLAGS += -std=c++26 -freflection
QT += widgets
INCLUDEPATH += ../../src
TARGET = clock
DESTDIR = $$PWD/..
SOURCES += clock.cpp
DISTFILES += clock.json
