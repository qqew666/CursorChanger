#define WIN32_LEAN_AND_MEAN
#include "cursor.h"
#include <setupapi.h>
#include <strsafe.h>
#include <wchar.h>
#include <wctype.h>

static const WCHAR regCursors[] = L"Control Panel\\Cursors";
static const WCHAR regSchemes[] = L"Control Panel\\Cursors\\Schemes";

const WCHAR *cursor_filename(const WCHAR *path) {
    const WCHAR *name = path;
    for (const WCHAR *part = path; *part; part++) {
        if (*part == L'\\' || *part == L'/') {
            name = part + 1;
        }
    }
    return name;
}

static BOOL make_path(WCHAR path[MAX_PATH], const WCHAR *directory, const WCHAR *name) {
    return SUCCEEDED(StringCchPrintfW(path, MAX_PATH, L"%ls\\%ls", directory, name));
}

static void filename_stem(const WCHAR *name, WCHAR stem[MAX_PATH]) {
    const WCHAR *extension = wcsrchr(name, L'.');
    while (iswdigit(*name)) {
        name++;
    }
    while (*name && !iswalnum(*name)) {
        name++;
    }
    size_t length = 0;
    for (; *name && name != extension && length + 1 < MAX_PATH; name++) {
        if (iswalnum(*name)) {
            stem[length++] = towlower(*name);
        }
    }
    stem[length] = L'\0';
}

static int role_from_filename(const WCHAR *name) {
    WCHAR stem[MAX_PATH], candidate[MAX_PATH];
    filename_stem(name, stem);
    for (int role = 0; *stem && role < CURSOR_ROLE_COUNT; role++) {
        filename_stem(cursor_roles[role].key, candidate);
        if (wcscmp(stem, candidate) == 0) {
            return role;
        }
        filename_stem(cursor_roles[role].englishName, candidate);
        if (wcscmp(stem, candidate) == 0) {
            return role;
        }
    }
    return -1;
}

DWORD import_cursor_folder(const WCHAR *folder, CursorFiles *files) {
    WCHAR pattern[MAX_PATH];
    if (!make_path(pattern, folder, L"*")) {
        return ERROR_FILENAME_EXCED_RANGE;
    }
    WIN32_FIND_DATAW entry;
    HANDLE search = FindFirstFileW(pattern, &entry);
    if (search == INVALID_HANDLE_VALUE) {
        return cursor_last_error();
    }

    unsigned matches = 0;
    DWORD ambiguous = 0;
    do {
        if ((entry.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
            !cursor_extension(entry.cFileName)) {
            continue;
        }
        int role = role_from_filename(entry.cFileName);
        if (role < 0 || (ambiguous & (1u << role))) {
            continue;
        }
        if (*files->paths[role]) {
            *files->paths[role] = L'\0';
            ambiguous |= 1u << role;
            matches--;
        } else if (make_path(files->paths[role], folder, entry.cFileName)) {
            matches++;
        } else {
            *files->paths[role] = L'\0';
        }
    } while (FindNextFileW(search, &entry));
    DWORD error = GetLastError();
    FindClose(search);
    if (error != ERROR_NO_MORE_FILES) {
        return error;
    }
    return matches ? ERROR_SUCCESS : ERROR_NOT_FOUND;
}

static DWORD find_nested(const WCHAR *folder, const WCHAR *filename, int depth,
                         WCHAR result[MAX_PATH]) {
    WCHAR pattern[MAX_PATH];
    if (!make_path(pattern, folder, L"*")) {
        return ERROR_SUCCESS;
    }
    WIN32_FIND_DATAW entry;
    HANDLE search = FindFirstFileW(pattern, &entry);
    if (search == INVALID_HANDLE_VALUE) {
        return ERROR_SUCCESS;
    }

    DWORD error = ERROR_SUCCESS;
    do {
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
            continue;
        }
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth > 0 && wcscmp(entry.cFileName, L".") && wcscmp(entry.cFileName, L"..")) {
                WCHAR subfolder[MAX_PATH];
                if (make_path(subfolder, folder, entry.cFileName)) {
                    error = find_nested(subfolder, filename, depth - 1, result);
                }
            }
        } else if (_wcsicmp(entry.cFileName, filename) == 0) {
            if (*result) {
                error = ERROR_DUP_NAME;
            } else if (!make_path(result, folder, entry.cFileName)) {
                *result = L'\0';
            }
        }
    } while (error == ERROR_SUCCESS && FindNextFileW(search, &entry));
    FindClose(search);
    return error;
}

static DWORD find_source_file(const WCHAR *folder, const WCHAR *filename, WCHAR path[MAX_PATH]) {
    if (make_path(path, folder, filename)) {
        DWORD attributes = GetFileAttributesW(path);
        if (attributes != INVALID_FILE_ATTRIBUTES &&
            !(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
            return ERROR_SUCCESS;
        }
    }
    *path = L'\0';
    DWORD error = find_nested(folder, filename, 5, path);
    if (error == ERROR_SUCCESS && !*path) {
        return ERROR_FILE_NOT_FOUND;
    }
    return error;
}

static BOOL inf_string(PINFCONTEXT line, DWORD field, WCHAR *buffer, DWORD length) {
    return SetupGetStringFieldW(line, field, buffer, length, NULL);
}

static BOOL rename_source(HINF inf, const WCHAR *section, const WCHAR *dest, WCHAR source[MAX_PATH]) {
    INFCONTEXT file;
    if (!SetupFindFirstLineW(inf, section, NULL, &file)) {
        return FALSE;
    }
    do {
        WCHAR filename[MAX_PATH];
        if (inf_string(&file, 1, filename, ARRAYSIZE(filename)) &&
            _wcsicmp(cursor_filename(filename), dest) == 0 &&
            inf_string(&file, 2, source, MAX_PATH) && cursor_extension(cursor_filename(source))) {
            return TRUE;
        }
    } while (SetupFindNextLine(&file, &file));
    return FALSE;
}

static const WCHAR *source_filename(HINF inf, const WCHAR *install, const WCHAR *dest,
                                    WCHAR source[MAX_PATH]) {
    INFCONTEXT directive;
    if (SetupFindFirstLineW(inf, install, L"CopyFiles", &directive)) {
        do {
            DWORD fields = SetupGetFieldCount(&directive);
            for (DWORD field = 1; field <= fields; field++) {
                WCHAR section[LINE_LEN];
                if (inf_string(&directive, field, section, ARRAYSIZE(section)) &&
                    *section != L'@' && rename_source(inf, section, dest, source)) {
                    return cursor_filename(source);
                }
            }
        } while (SetupFindNextMatchLineW(&directive, L"CopyFiles", &directive));
    }
    return dest;
}

static void read_scheme_row(PINFCONTEXT line, CursorFiles *scheme) {
    DWORD fields = SetupGetFieldCount(line);
    int role = 0;
    for (DWORD field = 5; field <= fields && role < CURSOR_ROLE_COUNT; field++) {
        WCHAR value[CURSOR_ROLE_COUNT * MAX_PATH];
        if (!inf_string(line, field, value, ARRAYSIZE(value))) {
            return;
        }
        WCHAR *part = value;
        do {
            WCHAR *separator = wcschr(part, L',');
            if (separator) {
                *separator = L'\0';
            }
            while (iswspace(*part)) {
                part++;
            }
            WCHAR *end = part + wcslen(part);
            while (end > part && iswspace(end[-1])) {
                *--end = L'\0';
            }
            StringCchCopyW(scheme->paths[role++], MAX_PATH, cursor_filename(part));
            part = separator ? separator + 1 : NULL;
        } while (part && role < CURSOR_ROLE_COUNT);
    }
}

static void read_registry_section(HINF inf, const WCHAR *section, CursorFiles *scheme,
                                  CursorFiles *explicitRoles, BOOL *hasScheme) {
    INFCONTEXT line;
    if (!SetupFindFirstLineW(inf, section, NULL, &line)) {
        return;
    }
    do {
        WCHAR root[16], key[64], name[MAX_PATH];
        if (!inf_string(&line, 1, root, ARRAYSIZE(root)) || _wcsicmp(root, L"HKCU") ||
            !inf_string(&line, 2, key, ARRAYSIZE(key)) ||
            !inf_string(&line, 3, name, ARRAYSIZE(name))) {
            continue;
        }
        INT flags;
        if (SetupGetIntField(&line, 4, &flags) && (flags & (FLG_ADDREG_DELVAL | FLG_ADDREG_KEYONLY))) {
            continue;
        }
        if (_wcsicmp(key, regSchemes) == 0 && !*hasScheme && *name && SetupGetFieldCount(&line) >= 5) {
            read_scheme_row(&line, scheme);
            for (int role = 0; role < CURSOR_ROLE_COUNT; role++) {
                if (cursor_extension(scheme->paths[role])) {
                    *hasScheme = TRUE;
                    break;
                }
            }
            continue;
        }
        if (_wcsicmp(key, regCursors) == 0) {
            for (int role = 0; role < CURSOR_ROLE_COUNT; role++) {
                if (_wcsicmp(name, cursor_roles[role].key) == 0) {
                    WCHAR value[2 * MAX_PATH];
                    if (inf_string(&line, 5, value, ARRAYSIZE(value)) &&
                        cursor_extension(cursor_filename(value))) {
                        StringCchCopyW(explicitRoles->paths[role], MAX_PATH, cursor_filename(value));
                    }
                    break;
                }
            }
        }
    } while (SetupFindNextLine(&line, &line));
}

static DWORD resolve_scheme(HINF inf, const WCHAR *install, const WCHAR *folder,
                            const CursorFiles *scheme, const CursorFiles *explicitRoles,
                            CursorFiles *files, WCHAR missing[MAX_PATH]) {
    int count = 0;
    for (int role = 0; role < CURSOR_ROLE_COUNT; role++) {
        const WCHAR *dest = *explicitRoles->paths[role] ? explicitRoles->paths[role] : scheme->paths[role];
        if (!*dest) {
            continue;
        }
        if (!cursor_extension(dest) || wcspbrk(dest, L":*?<>|\"")) {
            return ERROR_INVALID_DATA;
        }
        WCHAR source[MAX_PATH];
        const WCHAR *name = source_filename(inf, install, dest, source);
        if (wcspbrk(name, L":*?<>|\"")) {
            return ERROR_INVALID_DATA;
        }
        DWORD error = find_source_file(folder, name, files->paths[role]);
        if (error != ERROR_SUCCESS) {
            StringCchCopyW(missing, MAX_PATH, name);
            return error;
        }
        count++;
    }
    return count ? ERROR_SUCCESS : ERROR_NOT_FOUND;
}

DWORD import_cursor_inf(const WCHAR *path, CursorFiles *files, WCHAR missing[MAX_PATH]) {
    WCHAR folder[MAX_PATH];
    size_t length = cursor_filename(path) - path;
    if (!length || FAILED(StringCchCopyNW(folder, ARRAYSIZE(folder), path, length - 1))) {
        return ERROR_FILENAME_EXCED_RANGE;
    }
    WIN32_FILE_ATTRIBUTE_DATA attributes;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &attributes)) {
        return cursor_last_error();
    }
    if (attributes.nFileSizeHigh || attributes.nFileSizeLow > 1024u * 1024u) {
        return ERROR_INVALID_DATA;
    }

    HINF inf = SetupOpenInfFileW(path, NULL, INF_STYLE_WIN4, NULL);
    if (inf == INVALID_HANDLE_VALUE) {
        return cursor_last_error();
    }

    WCHAR install[LINE_LEN];
    CursorFiles scheme = {0}, explicitRoles = {0};
    INFCONTEXT directive;
    BOOL hasScheme = FALSE;
    DWORD error = ERROR_NOT_FOUND;
    if (SetupDiGetActualSectionToInstallW(inf, L"DefaultInstall", install,
                                          ARRAYSIZE(install), NULL, NULL) &&
        SetupFindFirstLineW(inf, install, L"AddReg", &directive)) {
        do {
            DWORD fields = SetupGetFieldCount(&directive);
            for (DWORD field = 1; field <= fields; field++) {
                WCHAR section[LINE_LEN];
                if (inf_string(&directive, field, section, ARRAYSIZE(section))) {
                    read_registry_section(inf, section, &scheme, &explicitRoles, &hasScheme);
                }
            }
        } while (SetupFindNextMatchLineW(&directive, L"AddReg", &directive));
        error = resolve_scheme(inf, install, folder, &scheme, &explicitRoles, files, missing);
    }
    SetupCloseInfFile(inf);
    return error;
}
