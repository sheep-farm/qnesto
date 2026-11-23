TEMPLATE = lib
CONFIG += plugin
QMAKE_CXXFLAGS += -std=c++26 -freflection
QT += widgets
INCLUDEPATH += ../../src
TARGET = hello
DESTDIR = $$PWD/..
SOURCES += hello.cpp
DISTFILES += hello.json
