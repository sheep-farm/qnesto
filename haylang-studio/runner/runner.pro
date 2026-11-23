TEMPLATE = lib
CONFIG += plugin
QMAKE_CXXFLAGS += -std=c++26 -freflection
QT += widgets
INCLUDEPATH += ../../src
TARGET = runner
DESTDIR = $$PWD/..
SOURCES += runner.cpp
DISTFILES += runner.json
