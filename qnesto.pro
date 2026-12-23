# SPDX-License-Identifier: LGPL-3.0-or-later
QT += widgets

wasm {
    QMAKE_CXXFLAGS += -std=c++20
} else {
    QMAKE_CXXFLAGS += -std=c++26 -freflection
}
TARGET = qnesto
TEMPLATE = app
VERSION = 0.1.0

LOOM = external/loomchannel
INCLUDEPATH += $$LOOM/include src

SOURCES += \
    $$LOOM/src/bus.cpp \
    $$LOOM/src/channel.cpp \
    $$LOOM/src/ordered_channel.cpp \
    src/app_theme.cpp \
    src/execution_coordinator.cpp \
    src/theme_editor.cpp \
    src/icons.cpp \
    src/main.cpp \
    src/main_window.cpp \
    src/host/host_api.cpp \
    src/host/plugin_loader.cpp \
    src/host/plugin_manager.cpp \

HEADERS += \
    $$LOOM/include/loomchannel/any_helpers.hpp \
    $$LOOM/include/loomchannel/bus.hpp \
    $$LOOM/include/loomchannel/channel.hpp \
    $$LOOM/include/loomchannel/connection.hpp \
    $$LOOM/include/loomchannel/constraint.hpp \
    $$LOOM/include/loomchannel/message_event.hpp \
    $$LOOM/include/loomchannel/ordered_channel.hpp \
    $$LOOM/include/loomchannel/subscriber.hpp \
    src/main_window.h \
    src/app_theme.h \
    src/execution_coordinator.h \
    src/theme_editor.h \
    src/host/host_api.h \
    src/host/plugin_loader.h \
    src/host/plugin_manager.h \
    src/sdk/qnesto_contract.h \
    src/sdk/qnesto_plugin.h \
    src/sdk/qnesto_menu.h \
    src/sdk/qnesto_plot.h \
    src/sdk/qnesto_plot_ext.h \

wasm {
    DEFINES += QNESTO_STATIC_PLUGINS
    # Registration catalog for the reflection-free build (see
    # tools/gen_static_catalog.py). Generated at qmake time so compilation
    # has no ordering dependency on a generated file.
    CATALOGS = haylang_menubar editor runner econograph
    for(catalog, CATALOGS) {
        catalog_source = $$PWD/haylang-studio/$${catalog}/$${catalog}.cpp
        catalog_file = $$OUT_PWD/$${catalog}.catalog.inc
        !exists($$catalog_source): error("missing $$catalog_source")
        system(python3 $$PWD/tools/gen_static_catalog.py $$shell_quote($$catalog_source) $$shell_quote($$catalog_file))
        !exists($$catalog_file): error("failed to generate $$catalog_file")
    }
    INCLUDEPATH += $$OUT_PWD
    # Dialogs and file pickers use nested event loops.
    QMAKE_LFLAGS += -sASYNCIFY
    INCLUDEPATH += haylang-studio/econograph haylang-studio/editor \
                   haylang-studio/runner haylang-studio/haylang_menubar
    SOURCES += \
        src/host/static_plugins.cpp \
        haylang-studio/haylang_menubar/haylang_menubar.cpp \
        haylang-studio/editor/editor.cpp \
        haylang-studio/common/data_chart.cpp \
        haylang-studio/runner/runner.cpp \
        haylang-studio/econograph/econograph.cpp \
        haylang-studio/econograph/econograph_engine.cpp \
        haylang-studio/econograph/econograph_canvas.cpp \
        haylang-studio/econograph/econograph_runner.cpp \
        haylang-studio/econograph/econograph_daemonclient.cpp \
        haylang-studio/econograph/econograph_inspector.cpp \
        haylang-studio/econograph/econograph_runtime.cpp \
        haylang-studio/econograph/econograph_liveview.cpp \
        haylang-studio/econograph/econograph_graphview.cpp \
        haylang-studio/econograph/econograph_daemon.cpp \
        haylang-studio/econograph/econograph_haywasm.cpp \
        haylang-studio/ggnative/ggnative.cpp \
        haylang-studio/ggnative/ggnative_data.cpp \
        haylang-studio/ggnative/ggnative_data_bins.cpp \
        haylang-studio/ggnative/ggnative_util.cpp \
        haylang-studio/ggnative/ggnative_facets.cpp \
        haylang-studio/ggnative/ggnative_stats.cpp \
        haylang-studio/ggnative/ggnative_layers.cpp \
        haylang-studio/ggnative/ggnative_layers_basic.cpp \
        haylang-studio/ggnative/ggnative_layers_stats.cpp \
        haylang-studio/ggnative/ggnative_layers_annotations.cpp \
        haylang-studio/ggnative/ggnative_extensions.cpp \
        haylang-studio/plot_ext_demo/plot_ext_demo.cpp \
        haylang-studio/ggnative/ggnative_legend.cpp
    HEADERS += \
        src/host/static_plugins.h \
        haylang-studio/editor/editor_controller.h \
        haylang-studio/common/data_chart.h \
        haylang-studio/econograph/econograph_engine.h \
        haylang-studio/econograph/econograph_canvas.h \
        haylang-studio/econograph/econograph_runner.h \
        haylang-studio/econograph/econograph_daemonclient.h \
        haylang-studio/econograph/econograph_codeeditor.h \
        haylang-studio/econograph/econograph_inspector.h \
        haylang-studio/econograph/econograph_runtime.h \
        haylang-studio/econograph/econograph_liveview.h \
        haylang-studio/econograph/econograph_graphview.h \
        haylang-studio/econograph/econograph_daemon.h \
        haylang-studio/ggnative/ggnative_types.h \
        haylang-studio/ggnative/ggnative_data.h \
        haylang-studio/ggnative/ggnative_data_bins.h \
        haylang-studio/ggnative/ggnative_util.h \
        haylang-studio/ggnative/ggnative_facets.h \
        haylang-studio/ggnative/ggnative_stats.h \
        haylang-studio/ggnative/ggnative_layers.h \
        haylang-studio/ggnative/ggnative_extensions.h \
        haylang-studio/ggnative/ggnative_legend.h \
        haylang-studio/econograph/econograph_haywasm.h \
        haylang-studio/econograph/econograph_hayclient.h
}

DISTFILES += \
    README.md \
    themes/README.md \
    themes/default.json
