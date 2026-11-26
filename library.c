#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <strsafe.h>
#include <wchar.h>
#include <wctype.h>
#include "library.h"
#include "resources.h"

#define MAX_PACK_NAME 64

static const WCHAR packPrefix[] = L"Pack-";

typedef struct {
    WCHAR directory[MAX_PATH];
    const CursorFiles *files;
} SavePack;

typedef struct {
    WCHAR directory[MAX_PATH];
    CursorFiles *files;
} OpenPack;

static DWORD library_directory(WCHAR directory[MAX_PATH]) {
    DWORD error = cursor_directory(directory);
    if (error != ERROR_SUCCESS) {
        return error;
    }
    if (FAILED(StringCchCatW(directory, MAX_PATH, L"\\Packs"))) {
        return ERROR_FILENAME_EXCED_RANGE;
    }
    if (CreateDirectoryW(directory, NULL)) {
        return ERROR_SUCCESS;
    }
    error = cursor_last_error();
    if (error == ERROR_ALREADY_EXISTS) {
        DWORD attributes = GetFileAttributesW(directory);
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
            return ERROR_SUCCESS;
        }
    }
    return error;
}

static BOOL valid_pack_name(const WCHAR *name) {
    size_t length = wcslen(name);
    if (!length || length > MAX_PACK_NAME || iswspace(*name) ||
        iswspace(name[length - 1]) || name[length - 1] == L'.') {
        return FALSE;
    }
    for (const WCHAR *letter = name; *letter; letter++) {
        if (*letter < L' ' || wcschr(L"<>:\"/\\|?*", *letter)) {
            return FALSE;
        }
    }
    return TRUE;
}

static DWORD named_directory(const WCHAR *library, const WCHAR *name, WCHAR directory[MAX_PATH]) {
    if (!valid_pack_name(name)) {
        return ERROR_INVALID_NAME;
    }
    return SUCCEEDED(StringCchPrintfW(directory, MAX_PATH, L"%ls\\%ls%ls", library, packPrefix, name))
           ? ERROR_SUCCESS : ERROR_FILENAME_EXCED_RANGE;
}

static DWORD create_draft(const WCHAR *library, WCHAR draft[MAX_PATH]) {
    GUID guid;
    WCHAR identifier[40];
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(&guid, identifier, ARRAYSIZE(identifier))) {
        return ERROR_GEN_FAILURE;
    }
    if (FAILED(StringCchPrintfW(draft, MAX_PATH, L"%ls\\.draft-%ls", library, identifier))) {
        return ERROR_FILENAME_EXCED_RANGE;
    }
    return CreateDirectoryW(draft, NULL) ? ERROR_SUCCESS : cursor_last_error();
}

static DWORD copy_pack(const WCHAR *draft, const CursorFiles *files, CursorFiles *copied) {
    int count = 0;
    for (int role = 0; role < CURSOR_ROLE_COUNT; role++) {
        const WCHAR *source = files->paths[role];
        if (!*source) {
            continue;
        }
        DWORD error = validate_cursor_file(source);
        if (error != ERROR_SUCCESS) {
            return error;
        }
        WCHAR target[MAX_PATH];
        if (FAILED(StringCchPrintfW(target, ARRAYSIZE(target), L"%ls\\%ls%ls", draft,
                                    cursor_roles[role].key, cursor_extension(source)))) {
            return ERROR_FILENAME_EXCED_RANGE;
        }
        StringCchCopyW(copied->paths[role], MAX_PATH, target);
        if (!CopyFileW(source, target, TRUE)) {
            return cursor_last_error();
        }
        error = validate_cursor_file(target);
        if (error != ERROR_SUCCESS) {
            return error;
        }
        count++;
    }
    return count ? ERROR_SUCCESS : ERROR_INVALID_DATA;
}

static DWORD save_named_pack(const SavePack *pack, const WCHAR *name) {
    WCHAR target[MAX_PATH], draft[MAX_PATH];
    DWORD error = named_directory(pack->directory, name, target);
    if (error != ERROR_SUCCESS) {
        return error;
    }
    if (GetFileAttributesW(target) != INVALID_FILE_ATTRIBUTES) {
        return ERROR_ALREADY_EXISTS;
    }
    error = create_draft(pack->directory, draft);
    if (error != ERROR_SUCCESS) {
        return error;
    }

    CursorFiles copied = {0};
    error = copy_pack(draft, pack->files, &copied);
    if (error == ERROR_SUCCESS && !MoveFileExW(draft, target, MOVEFILE_WRITE_THROUGH)) {
        error = cursor_last_error();
    }
    if (error != ERROR_SUCCESS) {
        for (int role = 0; role < CURSOR_ROLE_COUNT; role++) {
            if (*copied.paths[role]) {
                SetFileAttributesW(copied.paths[role], FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(copied.paths[role]);
            }
        }
        RemoveDirectoryW(draft);
    }
    return error;
}

static INT_PTR CALLBACK save_dialog(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    const SavePack *pack = (const SavePack *)GetWindowLongPtrW(dialog, DWLP_USER);
    switch (message) {
    case WM_INITDIALOG:
        SetWindowLongPtrW(dialog, DWLP_USER, lParam);
        SendDlgItemMessageW(dialog, ID_PACK_NAME, EM_SETLIMITTEXT, MAX_PACK_NAME, 0);
        EnableWindow(GetDlgItem(dialog, IDOK), FALSE);
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wParam) == ID_PACK_NAME && HIWORD(wParam) == EN_CHANGE) {
            WCHAR name[MAX_PACK_NAME + 1];
            GetDlgItemTextW(dialog, ID_PACK_NAME, name, ARRAYSIZE(name));
            EnableWindow(GetDlgItem(dialog, IDOK), *name != L'\0');
            return TRUE;
        }
        if (LOWORD(wParam) == IDOK) {
            WCHAR name[MAX_PACK_NAME + 1];
            GetDlgItemTextW(dialog, ID_PACK_NAME, name, ARRAYSIZE(name));
            DWORD error = save_named_pack(pack, name);
            if (error == ERROR_SUCCESS) {
                EndDialog(dialog, IDOK);
            } else if (error == ERROR_INVALID_NAME) {
                MessageBoxW(dialog, L"Введите название до 64 символов. Уберите специальные символы "
                            L"и пробелы в начале и конце.", L"Сохранить пак", MB_OK | MB_ICONINFORMATION);
            } else if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS) {
                MessageBoxW(dialog, L"Пак с таким названием уже есть. Введите другое название.",
                            L"Сохранить пак", MB_OK | MB_ICONINFORMATION);
            } else {
                show_error(dialog, L"Не удалось сохранить пак.", error);
            }
            return TRUE;
        }
        if (LOWORD(wParam) == IDCANCEL) {
            EndDialog(dialog, IDCANCEL);
            return TRUE;
        }
        break;
    case WM_CLOSE:
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

static DWORD list_library_packs(HWND list, const WCHAR *directory) {
    WCHAR pattern[MAX_PATH];
    if (FAILED(StringCchPrintfW(pattern, ARRAYSIZE(pattern), L"%ls\\%ls*", directory, packPrefix))) {
        return ERROR_FILENAME_EXCED_RANGE;
    }
    WIN32_FIND_DATAW entry;
    HANDLE search = FindFirstFileW(pattern, &entry);
    if (search == INVALID_HANDLE_VALUE) {
        DWORD error = cursor_last_error();
        return error == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : error;
    }

    DWORD error = ERROR_SUCCESS;
    do {
        const WCHAR *name = entry.cFileName + ARRAYSIZE(packPrefix) - 1;
        if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
            !(entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
            _wcsnicmp(entry.cFileName, packPrefix, ARRAYSIZE(packPrefix) - 1) == 0 &&
            valid_pack_name(name) &&
            SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)name) < 0) {
            error = ERROR_NOT_ENOUGH_MEMORY;
            break;
        }
    } while (FindNextFileW(search, &entry));
    if (error == ERROR_SUCCESS && GetLastError() != ERROR_NO_MORE_FILES) {
        error = cursor_last_error();
    }
    FindClose(search);
    return error;
}

static void open_selected_pack(HWND dialog, const OpenPack *pack) {
    HWND list = GetDlgItem(dialog, ID_LIBRARY_PACKS);
    LRESULT index = SendMessageW(list, LB_GETCURSEL, 0, 0);
    if (index == LB_ERR) {
        return;
    }
    WCHAR name[MAX_PACK_NAME + 1], directory[MAX_PATH];
    LRESULT length = SendMessageW(list, LB_GETTEXTLEN, index, 0);
    if (length < 1 || length > MAX_PACK_NAME ||
        SendMessageW(list, LB_GETTEXT, index, (LPARAM)name) == LB_ERR) {
        return;
    }
    CursorFiles imported = {0};
    DWORD error = named_directory(pack->directory, name, directory);
    if (error == ERROR_SUCCESS) {
        DWORD attributes = GetFileAttributesW(directory);
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            error = cursor_last_error();
        } else if (!(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            error = ERROR_INVALID_DATA;
        } else {
            error = import_cursor_folder(directory, &imported);
        }
    }
    if (error == ERROR_SUCCESS) {
        *pack->files = imported;
        EndDialog(dialog, IDOK);
    } else {
        show_error(dialog, L"Не удалось открыть сохранённый пак.", error);
    }
}

static INT_PTR CALLBACK library_dialog(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    const OpenPack *pack = (const OpenPack *)GetWindowLongPtrW(dialog, DWLP_USER);
    switch (message) {
    case WM_INITDIALOG: {
        pack = (const OpenPack *)lParam;
        SetWindowLongPtrW(dialog, DWLP_USER, lParam);
        HWND list = GetDlgItem(dialog, ID_LIBRARY_PACKS);
        DWORD error = list_library_packs(list, pack->directory);
        if (error != ERROR_SUCCESS) {
            show_error(dialog, L"Не удалось прочитать сохранённые паки.", error);
        }
        BOOL hasPacks = SendMessageW(list, LB_GETCOUNT, 0, 0) > 0;
        EnableWindow(GetDlgItem(dialog, IDOK), hasPacks);
        if (hasPacks) {
            SendMessageW(list, LB_SETCURSEL, 0, 0);
        } else {
            SetDlgItemTextW(dialog, ID_LIBRARY_STATUS, L"Сохранённых паков пока нет.");
        }
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK ||
            (LOWORD(wParam) == ID_LIBRARY_PACKS && HIWORD(wParam) == LBN_DBLCLK)) {
            open_selected_pack(dialog, pack);
            return TRUE;
        }
        if (LOWORD(wParam) == IDCANCEL) {
            EndDialog(dialog, IDCANCEL);
            return TRUE;
        }
        break;
    case WM_CLOSE:
        EndDialog(dialog, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

BOOL save_pack_to_library(HINSTANCE instance, HWND owner, const CursorFiles *files) {
    SavePack pack = { .files = files };
    DWORD error = library_directory(pack.directory);
    if (error != ERROR_SUCCESS) {
        show_error(owner, L"Не удалось открыть папку сохранённых паков.", error);
        return FALSE;
    }
    return DialogBoxParamW(instance, MAKEINTRESOURCEW(ID_SAVE_PACK_DIALOG), owner, save_dialog, (LPARAM)&pack) == IDOK;
}

BOOL open_pack_from_library(HINSTANCE instance, HWND owner, CursorFiles *files) {
    OpenPack pack = { .files = files };
    DWORD error = library_directory(pack.directory);
    if (error != ERROR_SUCCESS) {
        show_error(owner, L"Не удалось открыть папку сохранённых паков.", error);
        return FALSE;
    }
    return DialogBoxParamW(instance, MAKEINTRESOURCEW(ID_LIBRARY_DIALOG), owner, library_dialog, (LPARAM)&pack) == IDOK;
}
