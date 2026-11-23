TEMPLATE = lib
CONFIG += plugin
QMAKE_CXXFLAGS += -std=c++26 -freflection
QT += widgets
INCLUDEPATH += ../../src
TARGET = editor
DESTDIR = $$PWD/..
SOURCES += editor.cpp
DISTFILES += editor.json
