#pragma once
struct MenubarControllerHandle;
MenubarControllerHandle* create_menubar_controller(void* host);
void destroy_menubar_controller(MenubarControllerHandle* handle);
