// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
struct MenubarControllerHandle;
MenubarControllerHandle* create_menubar_controller(void* host);
void destroy_menubar_controller(MenubarControllerHandle* handle);
