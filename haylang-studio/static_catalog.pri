# SPDX-License-Identifier: LGPL-3.0-or-later
# Generates the reflection-free registration catalog for a plugin.
# Native GCC builds use C++26 annotations; clang/Emscripten builds include the
# generated file through Controller::registerStatic.
#
# The catalog is produced at qmake time so object compilation has no ordering
# dependency on a generated file. Re-run qmake after changing annotations.

catalog_source = $$_PRO_FILE_PWD_/$${CATALOG_SOURCE}
catalog_name = $${CATALOG_NAME}
isEmpty(catalog_name): catalog_name = $${TARGET}
catalog_file = $$OUT_PWD/$${catalog_name}.catalog.inc
catalog_gen = $$_PRO_FILE_PWD_/../../tools/gen_static_catalog.py

!exists($$catalog_gen): error("missing $$catalog_gen")
!exists($$catalog_source): error("missing $$catalog_source")

system(python3 $$shell_quote($$catalog_gen) $$shell_quote($$catalog_source) $$shell_quote($$catalog_file))
!exists($$catalog_file): error("failed to generate $$catalog_file")

INCLUDEPATH += $$OUT_PWD
