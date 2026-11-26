#ifndef CURSOR_CHANGER_H
#define CURSOR_CHANGER_H

#include <windows.h>

enum { ARROW_ROLE = 0, CURSOR_ROLE_COUNT = 17 };

typedef struct {
    const WCHAR *key;
    const WCHAR *title;
    const WCHAR *englishName;
} CursorRole;

typedef struct {
    WCHAR paths[CURSOR_ROLE_COUNT][MAX_PATH];
} CursorFiles;

extern const CursorRole cursor_roles[CURSOR_ROLE_COUNT];

DWORD cursor_last_error(void);
void show_error(HWND dialog, const WCHAR *message, DWORD error);
DWORD cursor_directory(WCHAR directory[MAX_PATH]);
const WCHAR *cursor_extension(const WCHAR *path);
DWORD open_cursor(const WCHAR *path, HCURSOR *cursor);
DWORD validate_cursor_file(const WCHAR *path);

DWORD import_cursor_inf(const WCHAR *path, CursorFiles *files, WCHAR missing[MAX_PATH]);
DWORD import_cursor_folder(const WCHAR *folder, CursorFiles *files);
const WCHAR *cursor_filename(const WCHAR *path);

BOOL cursor_backup_available(void);
DWORD apply_cursor_files(const CursorFiles *files, BOOL *rollbackFailed);
DWORD restore_cursor_files(BOOL *restored, BOOL *rollbackFailed);

#endif
