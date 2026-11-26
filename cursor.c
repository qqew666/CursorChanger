#define WIN32_LEAN_AND_MEAN
#define _UNICODE
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <objbase.h>
#include <shlobj.h>
#include <strsafe.h>
#include <stddef.h>
#include <wchar.h>
#include "resources.h"

#define ARRAYSIZE_INT(a) ((int)ARRAYSIZE(a))
#define CURSOR_LIMIT (16u * 1024u * 1024u)

static const WCHAR cursorKey[] = L"Control Panel\\Cursors";
static const WCHAR appKey[] = L"Software\\CursorChanger";
static const WCHAR arrowValue[] = L"Arrow";
static const WCHAR backupValue[] = L"PreviousArrow";

static const struct {
    UINT resource;
    const WCHAR *label;
    const WCHAR *filename;
} presets[] = {
    { ID_BLUE, L"Голубая стрелка", L"blue-1.cur" },
    { ID_MINT, L"Мятная стрелка", L"mint-1.cur" },
    { ID_DARK, L"Тёмная стрелка", L"dark-1.cur" },
};

typedef struct {
    DWORD type;
    DWORD length;
    BYTE data[65536];
} ArrowSnapshot;

static HINSTANCE instance;
static HCURSOR preview;
static int selectedPreset = -1;
static WCHAR selectedFile[32768];
static WCHAR installedFile[MAX_PATH];

static DWORD last_error(void) {
    DWORD error = GetLastError();
    return error ? error : ERROR_GEN_FAILURE;
}

static void show_error(HWND dialog, const WCHAR *message, DWORD error) {
    WCHAR detail[340] = L"";
    WCHAR full[600];
    DWORD length = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                  NULL, error, 0, detail, ARRAYSIZE(detail), NULL);
    while (length && detail[length - 1] <= L' ') {
        detail[--length] = L'\0';
    }
    if (length) {
        StringCchPrintfW(full, ARRAYSIZE(full), L"%ls\n\n%ls (%lu)", message, detail, error);
    } else {
        StringCchPrintfW(full, ARRAYSIZE(full), L"%ls\n\nКод ошибки %lu.", message, error);
    }
    MessageBoxW(dialog, full, L"Курсор Windows", MB_OK | MB_ICONERROR);
}

static LSTATUS current_arrow(HKEY key, ArrowSnapshot *value) {
    ZeroMemory(value, sizeof(*value));
    value->length = sizeof(value->data);
    LSTATUS status = RegQueryValueExW(key, arrowValue, NULL, &value->type,
                                      value->data, &value->length);
    if (status == ERROR_FILE_NOT_FOUND) {
        value->type = REG_NONE;
        value->length = 0;
        return ERROR_SUCCESS;
    }
    if (status == ERROR_SUCCESS && value->type != REG_SZ && value->type != REG_EXPAND_SZ) {
        return ERROR_INVALID_DATA;
    }
    return status;
}

static LSTATUS read_backup(ArrowSnapshot *value) {
    HKEY key;
    LSTATUS status = RegOpenKeyExW(HKEY_CURRENT_USER, appKey, 0, KEY_QUERY_VALUE, &key);
    if (status != ERROR_SUCCESS) {
        return status;
    }

    DWORD type;
    DWORD length = sizeof(*value);
    status = RegQueryValueExW(key, backupValue, NULL, &type, (BYTE *)value, &length);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS) {
        return status;
    }

    const DWORD header = offsetof(ArrowSnapshot, data);
    if (type != REG_BINARY || length < header || value->length != length - header) {
        return ERROR_INVALID_DATA;
    }
    if ((value->type == REG_NONE && value->length == 0) ||
        value->type == REG_SZ || value->type == REG_EXPAND_SZ) {
        return ERROR_SUCCESS;
    }
    return ERROR_INVALID_DATA;
}

static LSTATUS save_backup(const ArrowSnapshot *value) {
    HKEY key;
    LSTATUS status = RegCreateKeyExW(HKEY_CURRENT_USER, appKey, 0, NULL, 0,
                                    KEY_SET_VALUE, NULL, &key, NULL);
    if (status == ERROR_SUCCESS) {
        status = RegSetValueExW(key, backupValue, 0, REG_BINARY, (const BYTE *)value,
                                offsetof(ArrowSnapshot, data) + value->length);
        RegCloseKey(key);
    }
    return status;
}

static LSTATUS delete_backup(void) {
    HKEY key;
    LSTATUS status = RegOpenKeyExW(HKEY_CURRENT_USER, appKey, 0, KEY_SET_VALUE, &key);
    if (status == ERROR_SUCCESS) {
        status = RegDeleteValueW(key, backupValue);
        RegCloseKey(key);
    }
    return status == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : status;
}

static LSTATUS write_arrow(HKEY key, const ArrowSnapshot *value) {
    if (value->type == REG_NONE) {
        LSTATUS status = RegDeleteValueW(key, arrowValue);
        return status == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : status;
    }
    return RegSetValueExW(key, arrowValue, 0, value->type, value->data, value->length);
}

static DWORD change_arrow(HKEY key, const ArrowSnapshot *next,
                          const ArrowSnapshot *current, BOOL *rollbackFailed) {
    LSTATUS status = write_arrow(key, next);
    if (status != ERROR_SUCCESS) {
        return status;
    }
    SetLastError(ERROR_SUCCESS);
    if (SystemParametersInfoW(SPI_SETCURSORS, 0, NULL, 0)) {
        return ERROR_SUCCESS;
    }

    DWORD error = last_error();
    if (write_arrow(key, current) != ERROR_SUCCESS ||
        !SystemParametersInfoW(SPI_SETCURSORS, 0, NULL, 0)) {
        *rollbackFailed = TRUE;
    }
    return error;
}

static DWORD cursor_directory(WCHAR directory[MAX_PATH]) {
    HRESULT result = SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE,
                                     NULL, SHGFP_TYPE_CURRENT, directory);
    if (FAILED(result)) {
        return HRESULT_FACILITY(result) == FACILITY_WIN32 ? HRESULT_CODE(result) : ERROR_PATH_NOT_FOUND;
    }
    if (FAILED(StringCchCatW(directory, MAX_PATH, L"\\CursorChanger"))) {
        return ERROR_FILENAME_EXCED_RANGE;
    }
    if (!CreateDirectoryW(directory, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
        return last_error();
    }
    return ERROR_SUCCESS;
}

static const WCHAR *cursor_extension(const WCHAR *path) {
    const WCHAR *extension = wcsrchr(path, L'.');
    if (extension && _wcsicmp(extension, L".cur") == 0) {
        return L".cur";
    }
    if (extension && _wcsicmp(extension, L".ani") == 0) {
        return L".ani";
    }
    return NULL;
}

static DWORD open_cursor(const WCHAR *path, HCURSOR *cursor) {
    const WCHAR *extension = cursor_extension(path);
    if (!extension) {
        return ERROR_INVALID_DATA;
    }

    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return last_error();
    }

    LARGE_INTEGER size;
    BYTE header[12];
    DWORD received;
    DWORD error = ERROR_SUCCESS;
    if (!GetFileSizeEx(file, &size) || !ReadFile(file, header, sizeof(header), &received, NULL)) {
        error = last_error();
    } else if (size.QuadPart > CURSOR_LIMIT || received != sizeof(header)) {
        error = ERROR_INVALID_DATA;
    } else if (extension[1] == L'c') {
        if (header[0] != 0 || header[1] != 0 || header[2] != 2 || header[3] != 0 ||
            (header[4] == 0 && header[5] == 0)) {
            error = ERROR_INVALID_DATA;
        }
    } else if (memcmp(header, "RIFF", 4) != 0 || memcmp(header + 8, "ACON", 4) != 0) {
        error = ERROR_INVALID_DATA;
    }
    CloseHandle(file);
    if (error != ERROR_SUCCESS) {
        return error;
    }

    SetLastError(ERROR_SUCCESS);
    *cursor = (HCURSOR)LoadImageW(NULL, path, IMAGE_CURSOR, 0, 0,
                                  LR_LOADFROMFILE | LR_DEFAULTSIZE);
    return *cursor ? ERROR_SUCCESS : last_error();
}

static DWORD write_preset(int index, const WCHAR *path) {
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
        return ERROR_SUCCESS;
    }

    HRSRC resource = FindResourceW(instance, MAKEINTRESOURCEW(presets[index].resource), RT_RCDATA);
    if (!resource) {
        return last_error();
    }
    DWORD size = SizeofResource(instance, resource);
    const void *data = LockResource(LoadResource(instance, resource));
    if (!size || !data) {
        return ERROR_RESOURCE_DATA_NOT_FOUND;
    }

    WCHAR temporary[MAX_PATH];
    if (FAILED(StringCchPrintfW(temporary, ARRAYSIZE(temporary), L"%ls.tmp", path))) {
        return ERROR_FILENAME_EXCED_RANGE;
    }
    HANDLE file = CreateFileW(temporary, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return last_error();
    }

    DWORD written;
    DWORD error = ERROR_SUCCESS;
    if (!WriteFile(file, data, size, &written, NULL)) {
        error = last_error();
    } else if (written != size) {
        error = ERROR_WRITE_FAULT;
    }
    CloseHandle(file);
    if (error == ERROR_SUCCESS && !MoveFileExW(temporary, path, MOVEFILE_WRITE_THROUGH)) {
        error = last_error();
    }
    if (error != ERROR_SUCCESS) {
        DeleteFileW(temporary);
    }
    return error;
}

static DWORD install_file(void) {
    if (installedFile[0] && GetFileAttributesW(installedFile) != INVALID_FILE_ATTRIBUTES) {
        return ERROR_SUCCESS;
    }
    installedFile[0] = L'\0';
    WCHAR directory[MAX_PATH];
    DWORD error = cursor_directory(directory);
    if (error != ERROR_SUCCESS) {
        return error;
    }

    WCHAR path[MAX_PATH];
    if (selectedPreset >= 0) {
        if (FAILED(StringCchPrintfW(path, ARRAYSIZE(path), L"%ls\\%ls", directory,
                                     presets[selectedPreset].filename))) {
            return ERROR_FILENAME_EXCED_RANGE;
        }
        error = write_preset(selectedPreset, path);
    } else {
        GUID id;
        WCHAR name[40];
        if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(&id, name, ARRAYSIZE_INT(name))) {
            return ERROR_GEN_FAILURE;
        }
        if (FAILED(StringCchPrintfW(path, ARRAYSIZE(path), L"%ls\\%ls%ls", directory,
                                     name, cursor_extension(selectedFile)))) {
            return ERROR_FILENAME_EXCED_RANGE;
        }
        HCURSOR source;
        error = open_cursor(selectedFile, &source);
        if (error == ERROR_SUCCESS) {
            DestroyCursor(source);
            if (!CopyFileW(selectedFile, path, TRUE)) {
                error = last_error();
            }
        }
    }
    if (error != ERROR_SUCCESS) {
        return error;
    }

    HCURSOR staged;
    error = open_cursor(path, &staged);
    if (error != ERROR_SUCCESS) {
        if (selectedPreset < 0) {
            SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
            DeleteFileW(path);
        }
        return error;
    }
    DestroyCursor(staged);
    StringCchCopyW(installedFile, ARRAYSIZE(installedFile), path);
    return ERROR_SUCCESS;
}

static void apply_cursor(HWND dialog) {
    DWORD error = install_file();
    if (error != ERROR_SUCCESS) {
        show_error(dialog, L"Не удалось сохранить файл курсора.", error);
        return;
    }

    ArrowSnapshot current, next;
    HKEY key;
    BOOL rollbackFailed = FALSE;
    LSTATUS status = RegCreateKeyExW(HKEY_CURRENT_USER, cursorKey, 0, NULL, 0,
                                   KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &key, NULL);
    if (status == ERROR_SUCCESS) {
        status = current_arrow(key, &current);
        if (status == ERROR_SUCCESS) {
            status = read_backup(&next);
            if (status == ERROR_FILE_NOT_FOUND) {
                status = save_backup(&current);
            }
        }
        if (status == ERROR_SUCCESS) {
            next.type = REG_SZ;
            next.length = (DWORD)((wcslen(installedFile) + 1) * sizeof(WCHAR));
            CopyMemory(next.data, installedFile, next.length);
            status = change_arrow(key, &next, &current, &rollbackFailed);
        }
        RegCloseKey(key);
    }

    EnableWindow(GetDlgItem(dialog, ID_RESTORE), read_backup(&next) == ERROR_SUCCESS);
    if (status != ERROR_SUCCESS) {
        show_error(dialog, rollbackFailed ? L"Windows не подтвердила смену курсора. "
                   L"Воспользуйтесь кнопкой «Восстановить прежний»."
                   : L"Не удалось установить курсор.", status);
    } else {
        SetDlgItemTextW(dialog, ID_STATUS, L"Курсор установлен и сохранён для вашей учётной записи.");
    }
}

static void restore_cursor(HWND dialog) {
    ArrowSnapshot saved, current;
    LSTATUS status = read_backup(&saved);
    HKEY key;
    BOOL rollbackFailed = FALSE;
    if (status == ERROR_SUCCESS) {
        status = RegOpenKeyExW(HKEY_CURRENT_USER, cursorKey, 0,
                              KEY_QUERY_VALUE | KEY_SET_VALUE, &key);
        if (status == ERROR_SUCCESS) {
            status = current_arrow(key, &current);
            if (status == ERROR_SUCCESS) {
                status = change_arrow(key, &saved, &current, &rollbackFailed);
            }
            RegCloseKey(key);
        }
    }
    if (status != ERROR_SUCCESS) {
        show_error(dialog, L"Не удалось восстановить прежний курсор.", status);
        return;
    }

    SetDlgItemTextW(dialog, ID_STATUS, L"Прежний курсор восстановлен.");
    status = delete_backup();
    if (status == ERROR_SUCCESS) {
        SetFocus(GetDlgItem(dialog, ID_PRESET));
        EnableWindow(GetDlgItem(dialog, ID_RESTORE), FALSE);
    } else {
        show_error(dialog, L"Курсор восстановлен, но не удалось удалить резервную копию.", status);
    }
}

static LRESULT CALLBACK preview_proc(HWND window, UINT message, WPARAM wParam,
                                    LPARAM lParam, UINT_PTR subclassId, DWORD_PTR data) {
    (void)data;
    if (message == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT && preview) {
        SetCursor(preview);
        return TRUE;
    }
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(window, preview_proc, subclassId);
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

static void show_preview(HWND dialog, HCURSOR cursor, const WCHAR *caption) {
    if (preview) {
        if (GetCursor() == preview) {
            SetCursor(LoadCursorW(NULL, IDC_ARROW));
        }
        DestroyCursor(preview);
    }
    preview = cursor;
    SetDlgItemTextW(dialog, ID_SELECTION, caption);
    InvalidateRect(GetDlgItem(dialog, ID_PREVIEW), NULL, TRUE);
    EnableWindow(GetDlgItem(dialog, ID_APPLY), TRUE);
}

static void select_preset(HWND dialog, int index) {
    if (index < 0 || index >= ARRAYSIZE_INT(presets)) {
        return;
    }
    HCURSOR cursor = (HCURSOR)LoadImageW(instance, MAKEINTRESOURCEW(presets[index].resource),
                                        IMAGE_CURSOR, 0, 0, LR_DEFAULTSIZE);
    if (!cursor) {
        SendDlgItemMessageW(dialog, ID_PRESET, CB_SETCURSEL, selectedPreset, 0);
        show_error(dialog, L"Не удалось открыть готовый курсор.", last_error());
        return;
    }
    selectedPreset = index;
    installedFile[0] = L'\0';
    show_preview(dialog, cursor, L"");
}

static void browse_cursor(HWND dialog) {
    WCHAR path[ARRAYSIZE(selectedFile)] = L"";
    OPENFILENAMEW picker = {
        .lStructSize = sizeof(picker), .hwndOwner = dialog,
        .lpstrFilter = L"Файлы курсоров (*.cur, *.ani)\0*.cur;*.ani\0",
        .lpstrFile = path, .nMaxFile = ARRAYSIZE(path),
        .lpstrTitle = L"Выберите файл курсора",
        .Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST |
                 OFN_NOCHANGEDIR | OFN_HIDEREADONLY | OFN_DONTADDTORECENT,
    };
    if (!GetOpenFileNameW(&picker)) {
        DWORD error = CommDlgExtendedError();
        if (error) {
            show_error(dialog, L"Не удалось открыть окно выбора файла.", error);
        }
        return;
    }

    HCURSOR cursor;
    DWORD error = open_cursor(path, &cursor);
    if (error != ERROR_SUCCESS) {
        show_error(dialog, L"Не удалось открыть курсор. Выберите исправный файл .cur или .ani.", error);
        return;
    }

    selectedPreset = -1;
    installedFile[0] = L'\0';
    StringCchCopyW(selectedFile, ARRAYSIZE(selectedFile), path);
    SendDlgItemMessageW(dialog, ID_PRESET, CB_SETCURSEL, (WPARAM)-1, 0);
    show_preview(dialog, cursor, path + picker.nFileOffset);
    SetFocus(GetDlgItem(dialog, ID_APPLY));
}

static INT_PTR CALLBACK main_dialog(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_INITDIALOG: {
        HICON icon = LoadIconW(instance, MAKEINTRESOURCEW(ID_ICON));
        SendMessageW(dialog, WM_SETICON, ICON_BIG, (LPARAM)icon);
        SendMessageW(dialog, WM_SETICON, ICON_SMALL, (LPARAM)icon);
        SetWindowSubclass(GetDlgItem(dialog, ID_PREVIEW), preview_proc, 1, 0);
        for (int i = 0; i < ARRAYSIZE_INT(presets); i++) {
            SendDlgItemMessageW(dialog, ID_PRESET, CB_ADDSTRING, 0, (LPARAM)presets[i].label);
        }
        ArrowSnapshot backup;
        BOOL saved = read_backup(&backup) == ERROR_SUCCESS;
        EnableWindow(GetDlgItem(dialog, ID_RESTORE), saved);
        EnableWindow(GetDlgItem(dialog, ID_APPLY), FALSE);
        SetDlgItemTextW(dialog, ID_STATUS, saved ? L"Сохранена предыдущая настройка курсора." : L"");
        SendDlgItemMessageW(dialog, ID_PRESET, CB_SETCURSEL, 0, 0);
        select_preset(dialog, 0);
        return TRUE;
    }

    case WM_DRAWITEM:
        if (wParam == ID_PREVIEW) {
            const DRAWITEMSTRUCT *item = (const DRAWITEMSTRUCT *)lParam;
            FillRect(item->hDC, &item->rcItem, GetSysColorBrush(COLOR_WINDOW));
            if (preview) {
                const RECT *box = &item->rcItem;
                int size = (box->bottom - box->top) * 2 / 3;
                DrawIconEx(item->hDC, (box->left + box->right - size) / 2,
                           (box->top + box->bottom - size) / 2,
                           preview, size, size, 0, NULL, DI_NORMAL);
            }
            return TRUE;
        }
        break;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case ID_PRESET:
            if (HIWORD(wParam) == CBN_SELCHANGE) {
                select_preset(dialog, (int)SendDlgItemMessageW(dialog, ID_PRESET, CB_GETCURSEL, 0, 0));
            }
            return TRUE;
        case ID_BROWSE:
            browse_cursor(dialog);
            return TRUE;
        case ID_APPLY:
            if (preview) {
                apply_cursor(dialog);
            }
            return TRUE;
        case ID_RESTORE:
            restore_cursor(dialog);
            return TRUE;
        case IDCANCEL:
            EndDialog(dialog, 0);
            return TRUE;
        }
        break;

    case WM_CLOSE:
        EndDialog(dialog, 0);
        return TRUE;
    }
    return FALSE;
}

int WINAPI wWinMain(HINSTANCE executable, HINSTANCE previous, PWSTR arguments, int show) {
    (void)previous;
    (void)arguments;
    (void)show;
    instance = executable;
    HANDLE mutex = CreateMutexW(NULL, FALSE, L"Local\\CursorChanger-1");
    DWORD error = GetLastError();
    if (!mutex) {
        show_error(NULL, L"Не удалось запустить программу.", error);
        return 1;
    }
    if (error == ERROR_ALREADY_EXISTS) {
        HWND window = FindWindowW(MAKEINTRESOURCEW(32770), L"Курсор Windows");
        if (window) {
            ShowWindow(window, SW_RESTORE);
            SetForegroundWindow(GetLastActivePopup(window));
        }
        CloseHandle(mutex);
        return 0;
    }

    INITCOMMONCONTROLSEX controls = { sizeof(controls), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&controls);
    INT_PTR result = DialogBoxParamW(instance, MAKEINTRESOURCEW(ID_MAIN), NULL, main_dialog, 0);
    if (result == -1) {
        show_error(NULL, L"Не удалось открыть главное окно.", last_error());
    }
    if (preview) {
        DestroyCursor(preview);
    }
    CloseHandle(mutex);
    return result == -1 ? 1 : 0;
}
