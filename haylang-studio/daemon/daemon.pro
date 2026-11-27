TEMPLATE = app
TARGET = qnesto-daemon
DESTDIR = $$PWD/..
QT = core
CONFIG += console c++20
CONFIG -= app_bundle

INCLUDEPATH += ../econograph ../../src

SOURCES += \
    main.cpp \
    daemon_project.cpp \
    ../econograph/econograph_engine.cpp \
    ../econograph/econograph_runner.cpp \
    ../econograph/econograph_hayserver.cpp

HEADERS += \
    daemon_project.h \
    ../econograph/econograph_engine.h \
    ../econograph/econograph_runner.h \
    ../econograph/econograph_hayclient.h \
    ../econograph/econograph_hayserver.h
