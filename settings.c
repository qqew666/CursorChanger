#define WIN32_LEAN_AND_MEAN
#include "cursor.h"
#include <stddef.h>
#include <stdlib.h>
#include <wchar.h>

const CursorRole cursor_roles[CURSOR_ROLE_COUNT] = {
    { L"Arrow", L"Основной указатель", L"Normal Select" },
    { L"Help", L"Выбор справки", L"Help Select" },
    { L"AppStarting", L"Фоновый режим", L"Working in Background" },
    { L"Wait", L"Занято", L"Busy" },
    { L"Crosshair", L"Графическое выделение", L"Precision Select" },
    { L"IBeam", L"Выделение текста", L"Text Select" },
    { L"NWPen", L"Рукописный ввод", L"Handwriting" },
    { L"No", L"Недоступно", L"Unavailable" },
    { L"SizeNS", L"Вертикальный размер", L"Vertical Resize" },
    { L"SizeWE", L"Горизонтальный размер", L"Horizontal Resize" },
    { L"SizeNWSE", L"Диагональ вниз вправо", L"Diagonal Resize 1" },
    { L"SizeNESW", L"Диагональ вверх вправо", L"Diagonal Resize 2" },
    { L"SizeAll", L"Перемещение", L"Move" },
    { L"UpArrow", L"Особое выделение", L"Alternate Select" },
    { L"Hand", L"Выбор ссылки", L"Link Select" },
    { L"Pin", L"Выбор местоположения", L"Location Select" },
    { L"Person", L"Выбор пользователя", L"Person Select" },
};

static const WCHAR cursorKey[] = L"Control Panel\\Cursors";
static const WCHAR appKey[] = L"Software\\CursorChanger";
static const WCHAR backupName[] = L"PreviousCursors";
static const WCHAR legacyName[] = L"PreviousArrow";

typedef struct {
    DWORD type;
    DWORD length;
    BYTE data[65536];
} RegistryValue;

typedef struct {
    DWORD roles;
    RegistryValue entries[CURSOR_ROLE_COUNT];
} CursorSnapshot;

enum { BACKUP_VERSION = 1, VALUE_HEADER = offsetof(RegistryValue, data) };
#define ROLE_BIT(role) (1u << (role))

static BOOL valid_value(const RegistryValue *value) {
    return value->length <= sizeof(value->data) &&
           ((value->type == REG_NONE && value->length == 0) ||
            value->type == REG_SZ || value->type == REG_EXPAND_SZ);
}

static LSTATUS current_value(HKEY key, int role, RegistryValue *value) {
    value->length = sizeof(value->data);
    LSTATUS status = RegQueryValueExW(key, cursor_roles[role].key, NULL, &value->type,
                                      value->data, &value->length);
    if (status == ERROR_FILE_NOT_FOUND) {
        value->type = REG_NONE;
        value->length = 0;
        return ERROR_SUCCESS;
    }
    return status == ERROR_SUCCESS && !valid_value(value) ? ERROR_INVALID_DATA : status;
}

static LSTATUS capture(HKEY key, DWORD roles, CursorSnapshot *snapshot) {
    snapshot->roles = roles;
    for (int role = 0; role < CURSOR_ROLE_COUNT; role++) {
        if ((roles & ROLE_BIT(role)) != 0) {
            LSTATUS status = current_value(key, role, &snapshot->entries[role]);
            if (status != ERROR_SUCCESS) {
                return status;
            }
        }
    }
    return ERROR_SUCCESS;
}

static LSTATUS read_legacy(HKEY key, CursorSnapshot *snapshot) {
    RegistryValue *arrow = &snapshot->entries[ARROW_ROLE];
    DWORD type;
    DWORD length = sizeof(*arrow);
    LSTATUS status = RegQueryValueExW(key, legacyName, NULL, &type, (BYTE *)arrow, &length);
    if (status != ERROR_SUCCESS) {
        return status;
    }
    if (type != REG_BINARY || length < VALUE_HEADER ||
        arrow->length != length - VALUE_HEADER || !valid_value(arrow)) {
        return ERROR_INVALID_DATA;
    }
    snapshot->roles = ROLE_BIT(ARROW_ROLE);
    return ERROR_SUCCESS;
}

static LSTATUS decode_backup(const BYTE *bytes, DWORD length, CursorSnapshot *snapshot) {
    DWORD header[2];
    if (length < sizeof(header)) {
        return ERROR_INVALID_DATA;
    }
    memcpy(header, bytes, sizeof(header));
    if (header[0] != BACKUP_VERSION || !header[1] || header[1] >= ROLE_BIT(CURSOR_ROLE_COUNT)) {
        return ERROR_INVALID_DATA;
    }

    DWORD offset = sizeof(header);
    for (int role = 0; role < CURSOR_ROLE_COUNT; role++) {
        if ((header[1] & ROLE_BIT(role)) == 0) {
            continue;
        }
        RegistryValue *value = &snapshot->entries[role];
        if (length - offset < VALUE_HEADER) {
            return ERROR_INVALID_DATA;
        }
        memcpy(value, bytes + offset, VALUE_HEADER);
        offset += VALUE_HEADER;
        if (!valid_value(value) || value->length > length - offset) {
            return ERROR_INVALID_DATA;
        }
        memcpy(value->data, bytes + offset, value->length);
        offset += value->length;
    }
    if (offset != length) {
        return ERROR_INVALID_DATA;
    }
    snapshot->roles = header[1];
    return ERROR_SUCCESS;
}

static LSTATUS read_backup(HKEY key, CursorSnapshot *snapshot) {
    DWORD type, length;
    LSTATUS status = RegQueryValueExW(key, backupName, NULL, &type, NULL, &length);
    if (status == ERROR_FILE_NOT_FOUND) {
        return read_legacy(key, snapshot);
    }
    if (status != ERROR_SUCCESS) {
        return status;
    }
    if (type != REG_BINARY || !length || length > sizeof(*snapshot) + sizeof(DWORD)) {
        return ERROR_INVALID_DATA;
    }
    BYTE *bytes = malloc(length);
    if (!bytes) {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    status = RegQueryValueExW(key, backupName, NULL, &type, bytes, &length);
    if (status == ERROR_SUCCESS) {
        status = type == REG_BINARY ? decode_backup(bytes, length, snapshot) : ERROR_INVALID_DATA;
    }
    free(bytes);
    return status;
}

static LSTATUS save_backup(HKEY key, const CursorSnapshot *snapshot) {
    DWORD length = 2 * sizeof(DWORD);
    for (int role = 0; role < CURSOR_ROLE_COUNT; role++) {
        if ((snapshot->roles & ROLE_BIT(role)) != 0) {
            length += VALUE_HEADER + snapshot->entries[role].length;
        }
    }
    BYTE *bytes = malloc(length);
    if (!bytes) {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    const DWORD header[] = { BACKUP_VERSION, snapshot->roles };
    memcpy(bytes, header, sizeof(header));
    DWORD offset = sizeof(header);
    for (int role = 0; role < CURSOR_ROLE_COUNT; role++) {
        if ((snapshot->roles & ROLE_BIT(role)) != 0) {
            const RegistryValue *value = &snapshot->entries[role];
            DWORD size = VALUE_HEADER + value->length;
            memcpy(bytes + offset, value, size);
            offset += size;
        }
    }
    LSTATUS status = RegSetValueExW(key, backupName, 0, REG_BINARY, bytes, length);
    free(bytes);
    return status;
}

static LSTATUS delete_value(HKEY key, const WCHAR *name) {
    LSTATUS status = RegDeleteValueW(key, name);
    return status == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : status;
}

static LSTATUS write_value(HKEY key, int role, const RegistryValue *value) {
    const WCHAR *name = cursor_roles[role].key;
    return value->type == REG_NONE ? delete_value(key, name) :
           RegSetValueExW(key, name, 0, value->type, value->data, value->length);
}

static DWORD change_cursors(HKEY key, const CursorSnapshot *target,
                            const CursorSnapshot *current, BOOL *rollbackFailed) {
    DWORD changed = 0;
    DWORD error = ERROR_SUCCESS;
    for (int role = 0; role < CURSOR_ROLE_COUNT; role++) {
        if ((target->roles & ROLE_BIT(role)) != 0) {
            error = write_value(key, role, &target->entries[role]);
            if (error != ERROR_SUCCESS) {
                break;
            }
            changed |= ROLE_BIT(role);
        }
    }
    if (error == ERROR_SUCCESS) {
        SetLastError(ERROR_SUCCESS);
        if (SystemParametersInfoW(SPI_SETCURSORS, 0, NULL, 0)) {
            return ERROR_SUCCESS;
        }
        error = cursor_last_error();
    }

    for (int role = 0; role < CURSOR_ROLE_COUNT; role++) {
        if ((changed & ROLE_BIT(role)) != 0 &&
            write_value(key, role, &current->entries[role]) != ERROR_SUCCESS) {
            *rollbackFailed = TRUE;
        }
    }
    if (changed) {
        SystemParametersInfoW(SPI_SETCURSORS, 0, NULL, 0);
    }
    return error;
}

BOOL cursor_backup_available(void) {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, appKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return FALSE;
    }
    BOOL hasBackup = RegQueryValueExW(key, backupName, NULL, NULL, NULL, NULL) == ERROR_SUCCESS ||
                     RegQueryValueExW(key, legacyName, NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
    RegCloseKey(key);
    return hasBackup;
}

DWORD apply_cursor_files(const CursorFiles *files, BOOL *rollbackFailed) {
    *rollbackFailed = FALSE;
    CursorSnapshot *snapshots = calloc(3, sizeof(*snapshots));
    if (!snapshots) {
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    CursorSnapshot *current = &snapshots[0], *target = &snapshots[1], *backup = &snapshots[2];
    for (int role = 0; role < CURSOR_ROLE_COUNT; role++) {
        const WCHAR *file = files->paths[role];
        if (*file) {
            RegistryValue *value = &target->entries[role];
            value->type = REG_SZ;
            value->length = (DWORD)((wcslen(file) + 1) * sizeof(WCHAR));
            memcpy(value->data, file, value->length);
            target->roles |= ROLE_BIT(role);
        }
    }

    HKEY key = NULL, backupKey = NULL;
    LSTATUS status = target->roles ? RegCreateKeyExW(HKEY_CURRENT_USER, cursorKey, 0, NULL, 0,
                         KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &key, NULL) : ERROR_INVALID_DATA;
    if (status == ERROR_SUCCESS) {
        status = capture(key, target->roles, current);
    }
    if (status == ERROR_SUCCESS) {
        status = RegCreateKeyExW(HKEY_CURRENT_USER, appKey, 0, NULL, 0,
                                 KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &backupKey, NULL);
    }
    if (status == ERROR_SUCCESS) {
        status = read_backup(backupKey, backup);
        if (status == ERROR_FILE_NOT_FOUND) {
            status = ERROR_SUCCESS;
        }
    }
    if (status == ERROR_SUCCESS && (target->roles & ~backup->roles)) {
        for (int role = 0; role < CURSOR_ROLE_COUNT; role++) {
            if ((target->roles & ~backup->roles & ROLE_BIT(role)) != 0) {
                const RegistryValue *value = &current->entries[role];
                memcpy(&backup->entries[role], value, VALUE_HEADER + value->length);
            }
        }
        backup->roles |= target->roles;
        status = save_backup(backupKey, backup);
    }
    if (status == ERROR_SUCCESS) {
        status = change_cursors(key, target, current, rollbackFailed);
    }

    if (backupKey) {
        RegCloseKey(backupKey);
    }
    if (key) {
        RegCloseKey(key);
    }
    free(snapshots);
    return status;
}

DWORD restore_cursor_files(BOOL *restored, BOOL *rollbackFailed) {
    *restored = FALSE;
    *rollbackFailed = FALSE;
    CursorSnapshot *snapshots = calloc(2, sizeof(*snapshots));
    if (!snapshots) {
        return ERROR_NOT_ENOUGH_MEMORY;
    }

    CursorSnapshot *current = &snapshots[0], *backup = &snapshots[1];
    HKEY key = NULL, backupKey = NULL;
    LSTATUS status = RegOpenKeyExW(HKEY_CURRENT_USER, appKey, 0,
                                   KEY_QUERY_VALUE | KEY_SET_VALUE, &backupKey);
    if (status == ERROR_SUCCESS) {
        status = read_backup(backupKey, backup);
    }
    if (status == ERROR_SUCCESS) {
        status = RegCreateKeyExW(HKEY_CURRENT_USER, cursorKey, 0, NULL, 0,
                                 KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &key, NULL);
    }
    if (status == ERROR_SUCCESS) {
        status = capture(key, backup->roles, current);
    }
    if (status == ERROR_SUCCESS) {
        status = change_cursors(key, backup, current, rollbackFailed);
    }
    if (status == ERROR_SUCCESS) {
        *restored = TRUE;
        status = delete_value(backupKey, legacyName);
        if (status == ERROR_SUCCESS) {
            status = delete_value(backupKey, backupName);
        }
    }

    if (backupKey) {
        RegCloseKey(backupKey);
    }
    if (key) {
        RegCloseKey(key);
    }
    free(snapshots);
    return status;
}
