TEMPLATE = lib
CONFIG += plugin
wasm {
    QMAKE_CXXFLAGS += -std=c++20
} else {
    QMAKE_CXXFLAGS += -std=c++26 -freflection
}
QT += widgets
INCLUDEPATH += ../../src
TARGET = editor
DESTDIR = $$PWD/..
SOURCES += editor.cpp hay_dap_client.cpp
HEADERS += hay_dap_client.h
DISTFILES += editor.json

CATALOG_NAME = editor
CATALOG_SOURCE = editor.cpp
include(../static_catalog.pri)
