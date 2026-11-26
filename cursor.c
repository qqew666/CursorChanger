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
#include "cursor.h"
#include "library.h"
#include "update.h"

#define ARRAYSIZE_INT(a) ((int)ARRAYSIZE(a))
#define CURSOR_LIMIT (16u * 1024u * 1024u)

static const struct {
    UINT resource;
    const WCHAR *label;
    const WCHAR *filename;
} presets[] = {
    { ID_BLUE, L"Голубая стрелка", L"blue-1.cur" },
    { ID_MINT, L"Мятная стрелка", L"mint-1.cur" },
    { ID_DARK, L"Тёмная стрелка", L"dark-1.cur" },
};

static HINSTANCE instance;
static HCURSOR preview;
static int selectedPreset = -1;
static WCHAR selectedFile[32768];
static WCHAR installedFile[MAX_PATH];

DWORD cursor_last_error(void) {
    DWORD error = GetLastError();
    return error ? error : ERROR_GEN_FAILURE;
}

void show_error(HWND dialog, const WCHAR *message, DWORD error) {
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

DWORD cursor_directory(WCHAR directory[MAX_PATH]) {
    HRESULT result = SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE,
                                     NULL, SHGFP_TYPE_CURRENT, directory);
    if (FAILED(result)) {
        return HRESULT_FACILITY(result) == FACILITY_WIN32 ? HRESULT_CODE(result) : ERROR_PATH_NOT_FOUND;
    }
    if (FAILED(StringCchCatW(directory, MAX_PATH, L"\\CursorChanger"))) {
        return ERROR_FILENAME_EXCED_RANGE;
    }
    if (!CreateDirectoryW(directory, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
        return cursor_last_error();
    }
    return ERROR_SUCCESS;
}

const WCHAR *cursor_extension(const WCHAR *path) {
    const WCHAR *extension = wcsrchr(path, L'.');
    if (extension && _wcsicmp(extension, L".cur") == 0) {
        return L".cur";
    }
    if (extension && _wcsicmp(extension, L".ani") == 0) {
        return L".ani";
    }
    return NULL;
}

DWORD open_cursor(const WCHAR *path, HCURSOR *cursor) {
    const WCHAR *extension = cursor_extension(path);
    if (!extension) {
        return ERROR_INVALID_DATA;
    }

    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return cursor_last_error();
    }

    LARGE_INTEGER size;
    BYTE header[12];
    DWORD received;
    DWORD error = ERROR_SUCCESS;
    if (!GetFileSizeEx(file, &size) || !ReadFile(file, header, sizeof(header), &received, NULL)) {
        error = cursor_last_error();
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
    return *cursor ? ERROR_SUCCESS : cursor_last_error();
}

static DWORD write_cursor_resource(UINT resourceId, const WCHAR *path) {
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
        return ERROR_SUCCESS;
    }

    HRSRC resource = FindResourceW(instance, MAKEINTRESOURCEW(resourceId), RT_RCDATA);
    if (!resource) {
        return cursor_last_error();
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
        return cursor_last_error();
    }

    DWORD written;
    DWORD error = ERROR_SUCCESS;
    if (!WriteFile(file, data, size, &written, NULL)) {
        error = cursor_last_error();
    } else if (written != size) {
        error = ERROR_WRITE_FAULT;
    }
    CloseHandle(file);
    if (error == ERROR_SUCCESS && !MoveFileExW(temporary, path, MOVEFILE_WRITE_THROUGH)) {
        error = cursor_last_error();
    }
    if (error != ERROR_SUCCESS) {
        DeleteFileW(temporary);
    }
    return error;
}

static void remove_staged_file(const WCHAR *path) {
    SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(path);
}

DWORD validate_cursor_file(const WCHAR *path) {
    HCURSOR cursor;
    DWORD error = open_cursor(path, &cursor);
    if (error == ERROR_SUCCESS) {
        DestroyCursor(cursor);
    }
    return error;
}

static DWORD stage_cursor(const WCHAR *source, const WCHAR *directory, WCHAR path[MAX_PATH]) {
    DWORD error = validate_cursor_file(source);
    if (error != ERROR_SUCCESS) {
        return error;
    }

    GUID id;
    WCHAR name[40], target[MAX_PATH];
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(&id, name, ARRAYSIZE_INT(name))) {
        return ERROR_GEN_FAILURE;
    }
    if (FAILED(StringCchPrintfW(target, ARRAYSIZE(target), L"%ls\\%ls%ls", directory,
                                 name, cursor_extension(source)))) {
        return ERROR_FILENAME_EXCED_RANGE;
    }
    if (!CopyFileW(source, target, TRUE)) {
        return cursor_last_error();
    }
    error = validate_cursor_file(target);
    if (error != ERROR_SUCCESS) {
        remove_staged_file(target);
        return error;
    }
    StringCchCopyW(path, MAX_PATH, target);
    return ERROR_SUCCESS;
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
    if (selectedPreset < 0) {
        return stage_cursor(selectedFile, directory, installedFile);
    }

    WCHAR path[MAX_PATH];
    if (FAILED(StringCchPrintfW(path, ARRAYSIZE(path), L"%ls\\%ls", directory,
                                 presets[selectedPreset].filename))) {
        return ERROR_FILENAME_EXCED_RANGE;
    }
    error = write_cursor_resource(presets[selectedPreset].resource, path);
    if (error == ERROR_SUCCESS) {
        error = validate_cursor_file(path);
    }
    if (error == ERROR_SUCCESS) {
        StringCchCopyW(installedFile, ARRAYSIZE(installedFile), path);
    }
    return error;
}

static void update_restore_button(HWND dialog) {
    EnableWindow(GetDlgItem(dialog, ID_RESTORE), cursor_backup_available());
}

static void apply_cursor(HWND dialog) {
    DWORD error = install_file();
    if (error != ERROR_SUCCESS) {
        show_error(dialog, L"Не удалось сохранить файл курсора.", error);
        return;
    }

    CursorFiles files = {0};
    StringCchCopyW(files.paths[ARROW_ROLE], MAX_PATH, installedFile);
    BOOL rollbackFailed;
    error = apply_cursor_files(&files, &rollbackFailed);
    update_restore_button(dialog);
    if (error != ERROR_SUCCESS) {
        show_error(dialog, rollbackFailed ? L"Не удалось полностью вернуть настройки. "
                   L"Воспользуйтесь кнопкой «Восстановить прежние»."
                   : L"Не удалось установить курсор.", error);
    } else {
        SetDlgItemTextW(dialog, ID_STATUS, L"Основной указатель установлен.");
    }
}

static void restore_cursor(HWND dialog) {
    BOOL restored, rollbackFailed;
    DWORD error = restore_cursor_files(&restored, &rollbackFailed);
    if (restored) {
        SetDlgItemTextW(dialog, ID_STATUS, L"Прежние указатели восстановлены.");
        SetFocus(GetDlgItem(dialog, ID_PRESET));
    }
    update_restore_button(dialog);
    if (error != ERROR_SUCCESS) {
        const WCHAR *message = restored ? L"Указатели восстановлены. Не удалось удалить резервную копию."
                              : rollbackFailed ? L"Часть настроек восстановлена. Попробуйте ещё раз."
                              : L"Не удалось восстановить прежние указатели.";
        show_error(dialog, message, error);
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
        show_error(dialog, L"Не удалось открыть готовый курсор.", cursor_last_error());
        return;
    }
    selectedPreset = index;
    installedFile[0] = L'\0';
    show_preview(dialog, cursor, L"");
}

static const WCHAR cursorFilter[] = L"Файлы курсоров (*.cur, *.ani)\0*.cur;*.ani\0";

static BOOL browse_file(HWND dialog, const WCHAR *filter, const WCHAR *title,
                        WCHAR *path, DWORD length) {
    path[0] = L'\0';
    OPENFILENAMEW picker = {
        .lStructSize = sizeof(picker), .hwndOwner = dialog,
        .lpstrFilter = filter, .lpstrFile = path, .nMaxFile = length,
        .lpstrTitle = title,
        .Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST |
                 OFN_NOCHANGEDIR | OFN_HIDEREADONLY | OFN_DONTADDTORECENT,
    };
    if (GetOpenFileNameW(&picker)) {
        return TRUE;
    }
    DWORD error = CommDlgExtendedError();
    if (error) {
        show_error(dialog, L"Не удалось открыть окно выбора файла.", error);
    }
    return FALSE;
}

static void browse_cursor(HWND dialog) {
    WCHAR path[ARRAYSIZE(selectedFile)];
    if (!browse_file(dialog, cursorFilter, L"Выберите файл курсора", path, ARRAYSIZE(path))) {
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
    show_preview(dialog, cursor, cursor_filename(path));
    SetFocus(GetDlgItem(dialog, ID_APPLY));
}

typedef struct {
    CursorFiles files;
    DWORD aeroRoles;
} PackSelection;

static BOOL is_aero_cursor(const PackSelection *pack, int role) {
    return (pack->aeroRoles & (1u << role)) != 0;
}

static BOOL has_pack_cursor(const PackSelection *pack, int role) {
    return *pack->files.paths[role] || is_aero_cursor(pack, role);
}

static int selected_role(HWND dialog) {
    return ListView_GetNextItem(GetDlgItem(dialog, ID_PACK_ROLES), -1, LVNI_SELECTED);
}

static void update_role_buttons(HWND dialog, const PackSelection *pack) {
    int role = selected_role(dialog);
    EnableWindow(GetDlgItem(dialog, ID_PACK_ASSIGN), role >= 0);
    EnableWindow(GetDlgItem(dialog, ID_PACK_CLEAR), role >= 0 && has_pack_cursor(pack, role));
}

static void update_pack_dialog(HWND dialog, const PackSelection *pack) {
    HWND list = GetDlgItem(dialog, ID_PACK_ROLES);
    int count = 0;
    for (int role = 0; role < CURSOR_ROLE_COUNT; role++) {
        const WCHAR *path = pack->files.paths[role];
        const WCHAR *caption = is_aero_cursor(pack, role) ? L"Frutiger Aero" :
                              *path ? cursor_filename(path) : L"—";
        ListView_SetItemText(list, role, 1, (LPWSTR)caption);
        count += has_pack_cursor(pack, role);
    }
    WCHAR status[80];
    StringCchPrintfW(status, ARRAYSIZE(status), L"Назначено %d из %d указателей.", count, CURSOR_ROLE_COUNT);
    SetDlgItemTextW(dialog, ID_PACK_STATUS, status);
    update_role_buttons(dialog, pack);
    EnableWindow(GetDlgItem(dialog, ID_PACK_APPLY), count != 0);
    EnableWindow(GetDlgItem(dialog, ID_PACK_SAVE), count != 0);
}

static void browse_pack_inf(HWND dialog, PackSelection *pack) {
    WCHAR path[MAX_PATH];
    if (!browse_file(dialog, L"Файлы схем курсоров (*.inf)\0*.inf\0",
                      L"Откройте INF из папки с курсорами", path, ARRAYSIZE(path))) {
        return;
    }
    CursorFiles imported = {0};
    WCHAR missing[MAX_PATH] = L"";
    DWORD error = import_cursor_inf(path, &imported, missing);
    if (error != ERROR_SUCCESS) {
        WCHAR message[MAX_PATH + 100];
        if (*missing) {
            StringCchPrintfW(message, ARRAYSIZE(message),
                             error == ERROR_DUP_NAME ? L"В папке пака несколько файлов «%ls»."
                                                    : L"В папке пака не найден файл «%ls».", missing);
        } else {
            StringCchCopyW(message, ARRAYSIZE(message), L"Не удалось прочитать схему из INF.");
        }
        show_error(dialog, message, error);
        return;
    }
    *pack = (PackSelection){ .files = imported };
    update_pack_dialog(dialog, pack);
}

static void browse_pack_folder(HWND dialog, PackSelection *pack) {
    HRESULT initialized = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (FAILED(initialized)) {
        show_error(dialog, L"Не удалось открыть выбор папки.", HRESULT_CODE(initialized));
        return;
    }
    BROWSEINFOW picker = {
        .hwndOwner = dialog, .lpszTitle = L"Выберите папку с файлами .cur и .ani",
        .ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE,
    };
    PIDLIST_ABSOLUTE item = SHBrowseForFolderW(&picker);
    if (item) {
        WCHAR folder[MAX_PATH];
        CursorFiles imported = {0};
        DWORD error = SHGetPathFromIDListW(item, folder) ? import_cursor_folder(folder, &imported)
                                                        : ERROR_PATH_NOT_FOUND;
        if (error == ERROR_SUCCESS) {
            *pack = (PackSelection){ .files = imported };
            update_pack_dialog(dialog, pack);
        } else if (error == ERROR_NOT_FOUND) {
            MessageBoxW(dialog, L"По именам файлов не удалось определить роли. "
                        L"Выберите роль в списке и нажмите «Назначить файл».",
                        L"Пак курсоров", MB_OK | MB_ICONINFORMATION);
        } else {
            show_error(dialog, L"Не удалось прочитать папку с курсорами.", error);
        }
        CoTaskMemFree(item);
    }
    CoUninitialize();
}

static void assign_pack_cursor(HWND dialog, PackSelection *pack) {
    int role = selected_role(dialog);
    WCHAR path[MAX_PATH];
    if (role < 0 || !browse_file(dialog, cursorFilter, cursor_roles[role].title, path, ARRAYSIZE(path))) {
        return;
    }

    DWORD error = validate_cursor_file(path);
    if (error == ERROR_SUCCESS) {
        StringCchCopyW(pack->files.paths[role], MAX_PATH, path);
        pack->aeroRoles &= ~(1u << role);
        update_pack_dialog(dialog, pack);
    } else {
        show_error(dialog, L"Не удалось открыть курсор. Выберите исправный файл .cur или .ani.", error);
    }
}

static DWORD stage_aero_cursor(int role, const WCHAR *directory, WCHAR path[MAX_PATH]) {
    UINT resource = ID_AERO_FIRST + role;
    const WCHAR *extension = resource == ID_AERO_APP_STARTING || resource == ID_AERO_WAIT ? L".ani" : L".cur";
    if (FAILED(StringCchPrintfW(path, MAX_PATH, L"%ls\\FrutigerAero-1-%ls%ls",
                               directory, cursor_roles[role].key, extension))) {
        return ERROR_FILENAME_EXCED_RANGE;
    }
    DWORD error = write_cursor_resource(resource, path);
    return error == ERROR_SUCCESS ? validate_cursor_file(path) : error;
}

static void save_current_pack(HWND dialog, const PackSelection *pack) {
    CursorFiles files = pack->files;
    if (pack->aeroRoles) {
        WCHAR directory[MAX_PATH];
        DWORD error = cursor_directory(directory);
        for (int role = 0; error == ERROR_SUCCESS && role < CURSOR_ROLE_COUNT; role++) {
            if (is_aero_cursor(pack, role)) {
                error = stage_aero_cursor(role, directory, files.paths[role]);
            }
        }
        if (error != ERROR_SUCCESS) {
            show_error(dialog, L"Не удалось подготовить встроенные курсоры.", error);
            return;
        }
    }
    if (save_pack_to_library(instance, dialog, &files)) {
        SetDlgItemTextW(dialog, ID_PACK_STATUS, L"Пак сохранён.");
    }
}

static void apply_pack(HWND dialog, const PackSelection *pack) {
    WCHAR directory[MAX_PATH];
    DWORD error = cursor_directory(directory);
    if (error != ERROR_SUCCESS) {
        show_error(dialog, L"Не удалось открыть папку для установки курсоров.", error);
        return;
    }

    CursorFiles staged = {0};
    BOOL created[CURSOR_ROLE_COUNT] = {FALSE}, rollbackFailed = FALSE;
    int role;
    for (role = 0; role < CURSOR_ROLE_COUNT; role++) {
        if (is_aero_cursor(pack, role)) {
            error = stage_aero_cursor(role, directory, staged.paths[role]);
            if (error != ERROR_SUCCESS) {
                break;
            }
            continue;
        }
        const WCHAR *source = pack->files.paths[role];
        if (!*source) {
            continue;
        }
        int duplicate = 0;
        while (duplicate < role && _wcsicmp(pack->files.paths[duplicate], source) != 0) {
            duplicate++;
        }
        if (duplicate < role) {
            StringCchCopyW(staged.paths[role], MAX_PATH, staged.paths[duplicate]);
        } else {
            error = stage_cursor(source, directory, staged.paths[role]);
            if (error != ERROR_SUCCESS) {
                break;
            }
            created[role] = TRUE;
        }
    }
    if (error == ERROR_SUCCESS) {
        error = apply_cursor_files(&staged, &rollbackFailed);
    }
    if (error == ERROR_SUCCESS) {
        EndDialog(dialog, IDOK);
        return;
    }
    if (!rollbackFailed) {
        for (int i = 0; i < CURSOR_ROLE_COUNT; i++) {
            if (created[i]) {
                remove_staged_file(staged.paths[i]);
            }
        }
    }

    if (role < CURSOR_ROLE_COUNT) {
        WCHAR message[MAX_PATH + 100];
        const WCHAR *name = is_aero_cursor(pack, role) ? cursor_roles[role].title :
                            cursor_filename(pack->files.paths[role]);
        StringCchPrintfW(message, ARRAYSIZE(message), L"Не удалось сохранить курсор «%ls».", name);
        show_error(dialog, message, error);
    } else {
        show_error(dialog, rollbackFailed ? L"Не удалось полностью вернуть настройки. "
                   L"Закройте окно и нажмите «Восстановить прежние»." : L"Не удалось установить пак.", error);
    }
}

static INT_PTR CALLBACK pack_dialog(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    PackSelection *pack = (PackSelection *)GetWindowLongPtrW(dialog, DWLP_USER);
    switch (message) {
    case WM_INITDIALOG: {
        pack = (PackSelection *)lParam;
        SetWindowLongPtrW(dialog, DWLP_USER, lParam);
        HWND list = GetDlgItem(dialog, ID_PACK_ROLES);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        RECT box;
        GetClientRect(list, &box);
        LVCOLUMNW column = {
            .mask = LVCF_TEXT | LVCF_WIDTH, .pszText = L"Роль указателя", .cx = box.right * 43 / 100,
        };
        ListView_InsertColumn(list, 0, &column);
        column.pszText = L"Курсор";
        column.cx = box.right - column.cx - GetSystemMetrics(SM_CXVSCROLL);
        ListView_InsertColumn(list, 1, &column);
        for (int role = 0; role < CURSOR_ROLE_COUNT; role++) {
            LVITEMW item = { .mask = LVIF_TEXT, .iItem = role, .pszText = (LPWSTR)cursor_roles[role].title };
            ListView_InsertItem(list, &item);
        }
        ListView_SetItemState(list, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        update_pack_dialog(dialog, pack);
        return TRUE;
    }
    case WM_NOTIFY: {
        const NMHDR *notice = (const NMHDR *)lParam;
        if (notice->idFrom == ID_PACK_ROLES) {
            if (notice->code == NM_DBLCLK) {
                if (((const NMITEMACTIVATE *)lParam)->iItem >= 0) {
                    assign_pack_cursor(dialog, pack);
                }
            } else if (notice->code == LVN_ITEMCHANGED) {
                const NMLISTVIEW *change = (const NMLISTVIEW *)lParam;
                if ((change->uChanged & LVIF_STATE) &&
                    ((change->uNewState ^ change->uOldState) & LVIS_SELECTED)) {
                    update_role_buttons(dialog, pack);
                }
            }
        }
        break;
    }
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case ID_PACK_AERO:
            *pack = (PackSelection){ .aeroRoles = (1u << CURSOR_ROLE_COUNT) - 1 };
            update_pack_dialog(dialog, pack);
            SetFocus(GetDlgItem(dialog, ID_PACK_APPLY));
            return TRUE;
        case ID_PACK_INF:
            browse_pack_inf(dialog, pack);
            return TRUE;
        case ID_PACK_FOLDER:
            browse_pack_folder(dialog, pack);
            return TRUE;
        case ID_PACK_LIBRARY: {
            CursorFiles saved = {0};
            if (open_pack_from_library(instance, dialog, &saved)) {
                *pack = (PackSelection){ .files = saved };
                update_pack_dialog(dialog, pack);
            }
            return TRUE;
        }
        case ID_PACK_SAVE:
            save_current_pack(dialog, pack);
            return TRUE;
        case ID_PACK_ASSIGN:
            assign_pack_cursor(dialog, pack);
            return TRUE;
        case ID_PACK_CLEAR: {
            int role = selected_role(dialog);
            if (role >= 0) {
                *pack->files.paths[role] = L'\0';
                pack->aeroRoles &= ~(1u << role);
                update_pack_dialog(dialog, pack);
            }
            return TRUE;
        }
        case ID_PACK_APPLY:
            apply_pack(dialog, pack);
            return TRUE;
        case IDCANCEL:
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
        BOOL saved = cursor_backup_available();
        update_restore_button(dialog);
        EnableWindow(GetDlgItem(dialog, ID_APPLY), FALSE);
        SetDlgItemTextW(dialog, ID_STATUS, saved ? L"Сохранены предыдущие настройки указателей." : L"");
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
        case ID_UPDATE:
            if (show_update_dialog(instance, dialog)) {
                EndDialog(dialog, 0);
            }
            return TRUE;
        case ID_PACK: {
            PackSelection pack = {0};
            INT_PTR result = DialogBoxParamW(instance, MAKEINTRESOURCEW(ID_PACK_DIALOG),
                                              dialog, pack_dialog, (LPARAM)&pack);
            update_restore_button(dialog);
            if (result == IDOK) {
                SetDlgItemTextW(dialog, ID_STATUS, L"Пак курсоров установлен.");
            } else if (result == -1) {
                show_error(dialog, L"Не удалось открыть окно пака.", cursor_last_error());
            }
            return TRUE;
        }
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

    INITCOMMONCONTROLSEX controls = { sizeof(controls), ICC_STANDARD_CLASSES | ICC_LISTVIEW_CLASSES };
    InitCommonControlsEx(&controls);
    INT_PTR result = DialogBoxParamW(instance, MAKEINTRESOURCEW(ID_MAIN), NULL, main_dialog, 0);
    if (result == -1) {
        show_error(NULL, L"Не удалось открыть главное окно.", cursor_last_error());
    }
    if (preview) {
        DestroyCursor(preview);
    }
    CloseHandle(mutex);
    return result == -1 ? 1 : 0;
}
