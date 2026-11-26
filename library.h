#ifndef CURSOR_CHANGER_LIBRARY_H
#define CURSOR_CHANGER_LIBRARY_H

#include "cursor.h"

BOOL save_pack_to_library(HINSTANCE instance, HWND owner, const CursorFiles *files);
BOOL open_pack_from_library(HINSTANCE instance, HWND owner, CursorFiles *files);

#endif
