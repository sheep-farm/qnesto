// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

struct EditorFileControllerHandle;
EditorFileControllerHandle* create_editor_file_controller(void* host);
void destroy_editor_file_controller(EditorFileControllerHandle* handle);
