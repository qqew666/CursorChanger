#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <objbase.h>
#include <string.h>
#include <strsafe.h>
#include <winhttp.h>
#include "cursor.h"
#include "resources.h"
#include "update.h"

#ifndef CURSORCHANGER_VERSION
#define CURSORCHANGER_VERSION "1.3.0"
#endif

#define BUFFER_SIZE (16 * 1024)
#define SETUP_LIMIT (16 * 1024 * 1024)
#define UPDATE_FINISHED (WM_APP + 1)

static const WCHAR manifestPath[] = L"/qqew666/CursorChanger/refs/heads/main/release/update.txt";

typedef struct {
    HINTERNET session;
    HINTERNET connection;
    HINTERNET request;
} HttpRequest;

typedef struct {
    WCHAR version[16];
    BYTE checksum[32];
} UpdatePackage;

typedef struct {
    HWND dialog;
    HANDLE thread;
    volatile LONG cancelled;
    BOOL downloading;
    BOOL available;
    DWORD error;
    UpdatePackage package;
    WCHAR installer[MAX_PATH];
} UpdateTask;

static BOOL cancelled(UpdateTask *task) {
    return InterlockedCompareExchange(&task->cancelled, 0, 0) != 0;
}

static DWORD open_request(HttpRequest *http, const WCHAR *path) {
    http->session = WinHttpOpen(L"CursorChanger/" CURSORCHANGER_VERSION,
                               WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!http->session && GetLastError() == ERROR_INVALID_PARAMETER) {
        http->session = WinHttpOpen(L"CursorChanger/" CURSORCHANGER_VERSION,
                                   WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                   WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!http->session || !WinHttpSetTimeouts(http->session, 6000, 6000, 6000, 6000)) {
        return cursor_last_error();
    }

    http->connection = WinHttpConnect(http->session, L"raw.githubusercontent.com",
                                      INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!http->connection) {
        return cursor_last_error();
    }
    http->request = WinHttpOpenRequest(http->connection, L"GET", path, NULL,
                                       WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!http->request) {
        return cursor_last_error();
    }

    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(http->request, WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects)) ||
        !WinHttpSendRequest(http->request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(http->request, NULL)) {
        return cursor_last_error();
    }

    DWORD status, length = sizeof(status);
    if (!WinHttpQueryHeaders(http->request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &length, WINHTTP_NO_HEADER_INDEX)) {
        return cursor_last_error();
    }
    return status == HTTP_STATUS_OK ? ERROR_SUCCESS : ERROR_BAD_NET_RESP;
}

static void close_request(HttpRequest *http) {
    if (http->request) {
        WinHttpCloseHandle(http->request);
    }
    if (http->connection) {
        WinHttpCloseHandle(http->connection);
    }
    if (http->session) {
        WinHttpCloseHandle(http->session);
    }
}

static const char *parse_version(const char *text, DWORD version[3]) {
    for (int part = 0; part < 3; part++) {
        if (*text < '0' || *text > '9' ||
            (*text == '0' && text[1] >= '0' && text[1] <= '9')) {
            return NULL;
        }
        version[part] = 0;
        while (*text >= '0' && *text <= '9') {
            version[part] = 10 * version[part] + (DWORD)(*text++ - '0');
            if (version[part] > 9999) {
                return NULL;
            }
        }
        if (part < 2 && *text++ != '.') {
            return NULL;
        }
    }
    return text;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return -1;
}

static DWORD parse_manifest(const char *manifest, UpdateTask *task) {
    DWORD remote[3], current[3];
    const char *hash = parse_version(manifest, remote);
    if (!hash || !parse_version(CURSORCHANGER_VERSION, current)) {
        return ERROR_INVALID_DATA;
    }
    if (*hash == '\r') {
        hash++;
    }
    if (*hash++ != '\n') {
        return ERROR_INVALID_DATA;
    }
    for (size_t i = 0; i < sizeof(task->package.checksum); i++) {
        int high = hex_digit(*hash++);
        if (high < 0) {
            return ERROR_INVALID_DATA;
        }
        int low = hex_digit(*hash++);
        if (low < 0) {
            return ERROR_INVALID_DATA;
        }
        task->package.checksum[i] = (BYTE)(high * 16 + low);
    }
    if (*hash == '\r') {
        hash++;
    }
    if (*hash == '\n') {
        hash++;
    }
    if (*hash) {
        return ERROR_INVALID_DATA;
    }

    task->available = FALSE;
    for (int part = 0; part < 3; part++) {
        if (remote[part] != current[part]) {
            task->available = remote[part] > current[part];
            break;
        }
    }
    StringCchPrintfW(task->package.version, ARRAYSIZE(task->package.version),
                     L"%lu.%lu.%lu", remote[0], remote[1], remote[2]);
    return ERROR_SUCCESS;
}

static DWORD check_update(UpdateTask *task) {
    HttpRequest http = {0};
    char manifest[128];
    DWORD length = 0;
    DWORD error = open_request(&http, manifestPath);
    ULONGLONG started = GetTickCount64();
    while (error == ERROR_SUCCESS) {
        DWORD received;
        if (cancelled(task)) {
            error = ERROR_CANCELLED;
            break;
        }
        if (GetTickCount64() - started > 15000) {
            error = ERROR_TIMEOUT;
            break;
        }
        if (!WinHttpReadData(http.request, manifest + length, sizeof(manifest) - length, &received)) {
            error = cursor_last_error();
            break;
        }
        length += received;
        if (length == sizeof(manifest)) {
            error = ERROR_INVALID_DATA;
        } else if (!received) {
            manifest[length] = '\0';
            error = memchr(manifest, '\0', length) ? ERROR_INVALID_DATA : parse_manifest(manifest, task);
            break;
        }
    }
    close_request(&http);
    return error;
}

static DWORD temp_installer(WCHAR path[MAX_PATH]) {
    WCHAR directory[MAX_PATH], id[40];
    GUID guid;
    DWORD length = GetTempPathW(ARRAYSIZE(directory), directory);
    if (!length || length >= ARRAYSIZE(directory)) {
        return ERROR_PATH_NOT_FOUND;
    }
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(&guid, id, ARRAYSIZE(id))) {
        return ERROR_GEN_FAILURE;
    }
    return SUCCEEDED(StringCchPrintfW(path, MAX_PATH, L"%lsCursorChanger-%ls.exe", directory, id))
           ? ERROR_SUCCESS : ERROR_FILENAME_EXCED_RANGE;
}

static DWORD save_response(UpdateTask *task, HINTERNET request, HANDLE file, BCRYPT_HASH_HANDLE hash) {
    BYTE buffer[BUFFER_SIZE];
    DWORD length = 0;
    ULONGLONG started = GetTickCount64();
    for (;;) {
        DWORD received, written;
        if (cancelled(task)) {
            return ERROR_CANCELLED;
        }
        if (GetTickCount64() - started > 90000) {
            return ERROR_TIMEOUT;
        }
        if (!WinHttpReadData(request, buffer, sizeof(buffer), &received)) {
            return cursor_last_error();
        }
        if (!received) {
            break;
        }
        if (length + received > SETUP_LIMIT) {
            return ERROR_FILE_TOO_LARGE;
        }
        if (BCryptHashData(hash, buffer, received, 0) != 0) {
            return ERROR_INVALID_DATA;
        }
        if (!WriteFile(file, buffer, received, &written, NULL)) {
            return cursor_last_error();
        }
        if (written != received) {
            return ERROR_WRITE_FAULT;
        }
        length += received;
    }

    BYTE checksum[sizeof(task->package.checksum)];
    if (!length || BCryptFinishHash(hash, checksum, sizeof(checksum), 0) != 0 ||
        memcmp(checksum, task->package.checksum, sizeof(checksum)) != 0) {
        return ERROR_CRC;
    }
    return ERROR_SUCCESS;
}

static DWORD download_update(UpdateTask *task) {
    WCHAR path[128], temporary[MAX_PATH];
    StringCchPrintfW(path, ARRAYSIZE(path),
                     L"/qqew666/CursorChanger/refs/tags/v%ls/release/CursorChangerSetup.exe",
                     task->package.version);
    HttpRequest http = {0};
    DWORD error = open_request(&http, path);
    if (error == ERROR_SUCCESS) {
        error = temp_installer(temporary);
    }

    HANDLE file = INVALID_HANDLE_VALUE;
    if (error == ERROR_SUCCESS) {
        file = CreateFileW(temporary, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, NULL);
        if (file == INVALID_HANDLE_VALUE) {
            error = cursor_last_error();
        } else {
            StringCchCopyW(task->installer, ARRAYSIZE(task->installer), temporary);
        }
    }

    BCRYPT_ALG_HANDLE algorithm = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    if (error == ERROR_SUCCESS) {
        if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, NULL, 0) != 0 ||
            BCryptCreateHash(algorithm, &hash, NULL, 0, NULL, 0, 0) != 0) {
            error = ERROR_INVALID_DATA;
        } else {
            error = save_response(task, http.request, file, hash);
        }
    }

    if (hash) {
        BCryptDestroyHash(hash);
    }
    if (algorithm) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
    }
    if (file != INVALID_HANDLE_VALUE) {
        CloseHandle(file);
    }
    close_request(&http);
    return error;
}

static DWORD launch_update(const WCHAR *installer) {
    WCHAR arguments[MAX_PATH + 48];
    if (FAILED(StringCchPrintfW(arguments, ARRAYSIZE(arguments),
                                L"\"%ls\" /S /UPDATE=%lu", installer, GetCurrentProcessId()))) {
        return ERROR_FILENAME_EXCED_RANGE;
    }

    STARTUPINFOW startup = { .cb = sizeof(startup) };
    PROCESS_INFORMATION process;
    if (!CreateProcessW(installer, arguments, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process)) {
        return cursor_last_error();
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return ERROR_SUCCESS;
}

static DWORD WINAPI update_worker(void *argument) {
    UpdateTask *task = argument;
    task->error = task->downloading ? download_update(task) : check_update(task);
    PostMessageW(task->dialog, UPDATE_FINISHED, 0, 0);
    return 0;
}

static void update_status(UpdateTask *task, const WCHAR *message, const WCHAR *action) {
    SetDlgItemTextW(task->dialog, ID_UPDATE_STATUS, message);
    HWND button = GetDlgItem(task->dialog, ID_UPDATE_INSTALL);
    if (action) {
        SetWindowTextW(button, action);
        EnableWindow(button, TRUE);
    } else {
        EnableWindow(button, FALSE);
    }
}

static void begin_update(UpdateTask *task) {
    task->downloading = task->available;
    update_status(task, task->downloading ? L"Скачиваем и проверяем установщик…" : L"Проверяем версию на GitHub…", NULL);
    task->thread = CreateThread(NULL, 0, update_worker, task, 0, NULL);
    if (!task->thread) {
        update_status(task, L"Не удалось начать обновление.", L"&Повторить");
    }
}

static void close_update(UpdateTask *task) {
    if (task->thread) {
        InterlockedExchange(&task->cancelled, 1);
        update_status(task, L"Отменяем запрос…", NULL);
        EnableWindow(GetDlgItem(task->dialog, IDCANCEL), FALSE);
    } else {
        EndDialog(task->dialog, IDCANCEL);
    }
}

static void finish_update(UpdateTask *task) {
    WaitForSingleObject(task->thread, INFINITE);
    CloseHandle(task->thread);
    task->thread = NULL;

    if (!cancelled(task) && task->downloading && task->error == ERROR_SUCCESS) {
        task->error = launch_update(task->installer);
        if (task->error == ERROR_SUCCESS) {
            EndDialog(task->dialog, IDOK);
            return;
        }
    }
    if (*task->installer) {
        DeleteFileW(task->installer);
        task->installer[0] = L'\0';
    }
    if (cancelled(task)) {
        EndDialog(task->dialog, IDCANCEL);
        return;
    }
    if (task->error == ERROR_CRC) {
        task->available = FALSE;
        update_status(task, L"Установщик не прошёл проверку SHA-256.", L"&Проверить снова");
        return;
    }

    if (task->error != ERROR_SUCCESS) {
        WCHAR message[104];
        StringCchPrintfW(message, ARRAYSIZE(message), L"%ls Код ошибки %lu.",
                         task->downloading ? L"Не удалось скачать или запустить обновление."
                                           : L"Не удалось проверить обновления.",
                         task->error);
        update_status(task, message, L"&Повторить");
    } else if (task->available) {
        WCHAR message[96];
        StringCchPrintfW(message, ARRAYSIZE(message), L"Доступна версия %ls. После установки программа перезапустится.",
                         task->package.version);
        update_status(task, message, L"&Установить обновление");
    } else {
        update_status(task, L"У вас актуальная версия.", L"&Проверить снова");
    }
}

static INT_PTR CALLBACK update_dialog(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    UpdateTask *task = (UpdateTask *)GetWindowLongPtrW(dialog, DWLP_USER);
    switch (message) {
    case WM_INITDIALOG:
        task = (UpdateTask *)lParam;
        task->dialog = dialog;
        SetWindowLongPtrW(dialog, DWLP_USER, lParam);
        SetDlgItemTextW(dialog, ID_UPDATE_VERSION, L"Установлена версия " CURSORCHANGER_VERSION);
        begin_update(task);
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wParam) == ID_UPDATE_INSTALL && !task->thread) {
            begin_update(task);
            return TRUE;
        }
        if (LOWORD(wParam) == IDCANCEL) {
            close_update(task);
            return TRUE;
        }
        break;
    case UPDATE_FINISHED:
        finish_update(task);
        return TRUE;
    case WM_CLOSE:
        close_update(task);
        return TRUE;
    }
    return FALSE;
}

BOOL show_update_dialog(HINSTANCE instance, HWND owner) {
    UpdateTask task = {0};
    return DialogBoxParamW(instance, MAKEINTRESOURCEW(ID_UPDATE_DIALOG), owner, update_dialog, (LPARAM)&task) == IDOK;
}
