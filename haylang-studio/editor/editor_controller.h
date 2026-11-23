#pragma once

struct EditorFileControllerHandle;
EditorFileControllerHandle* create_editor_file_controller(void* host);
void destroy_editor_file_controller(EditorFileControllerHandle* handle);
