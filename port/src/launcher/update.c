/*
 * update.c: updates from the releases on GitHub.
 *
 * A release whose tag is not this build's PORT_VERSION (CMakeLists.txt) is an update:
 * "Beta 2" is the tag beta-2. It has a .zip with launcher.exe, roguetrip.exe and
 * psx.dll, in it or in one folder in it. Files next to them are installed too,
 * folders are not. roguetrip.ini and the saves are never touched.
 * There is one for each build: the one for Debug has "Debug" in its name.
 *
 * Windows lets a running program's file be renamed, not replaced: each old file is
 * moved aside, and back if anything goes wrong.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>
#include <shellapi.h>
#include <winhttp.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "update.h"

#ifndef UPDATE_API /* these two can be given to the compiler, for tests */
#define UPDATE_API   "https://api.github.com/repos/fmil95/roguetrip-pc/releases?per_page=1"
#define UPDATE_FILES "https://github.com/fmil95/roguetrip-pc/releases/download/"
#endif

#define WORK_DIR "roguetrip-update"
#define ASIDE    ".before-update"
#define FILES    64

static HWND window;
static char base[MAX_PATH];
static char version[64], url[1024], error[256];
static unsigned long zip_size;

const char *update_version(void)
{
    return version;
}

const char *update_error(void)
{
    return error;
}

static int fail(const char *why)
{
    snprintf(error, sizeof(error), "%s", why);
    return 0;
}

/* ---- downloading ---------------------------------------------------------------- */

/* Gets an address into a file (with progress) or, without one, into text. Returns the
 * number of bytes, or -1. */
static long download(const char *address, FILE *f, char *text, int size)
{
    WCHAR wide[1024], host[256];
    URL_COMPONENTS u;
    HINTERNET session = NULL, connection = NULL, request = NULL;
    DWORD status = 0, n = sizeof(status);
    long total = -1;

    memset(&u, 0, sizeof(u));
    u.dwStructSize = sizeof(u);
    u.lpszHostName = host;
    u.dwHostNameLength = 256;
    u.dwUrlPathLength = (DWORD)-1; /* points into wide: the path and what follows it */
    if (MultiByteToWideChar(CP_UTF8, 0, address, -1, wide, 1024) == 0 || !WinHttpCrackUrl(wide, 0, 0, &u))
    {
        fail("The address of the update is not valid.");
        return -1;
    }
    session = WinHttpOpen(L"launcher", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, NULL, NULL, 0);
    if (session != NULL)
    {
        connection = WinHttpConnect(session, host, u.nPort, 0);
    }
    if (connection != NULL)
    {
        request = WinHttpOpenRequest(connection, L"GET", u.lpszUrlPath, NULL, NULL, NULL,
                                     u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    }
    if (request == NULL || !WinHttpSendRequest(request, NULL, 0, NULL, 0, 0, 0) || !WinHttpReceiveResponse(request, NULL) ||
        !WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &n, NULL))
    {
        fail("Could not reach GitHub. Is there an internet connection?");
    }
    else if (status != 200)
    {
        snprintf(error, sizeof(error), "GitHub did not answer as expected (%lu). Try again later.", status);
    }
    else
    {
        static char chunk[64 * 1024];
        int shown = -1;

        for (total = 0;;)
        {
            if (!WinHttpReadData(request, chunk, sizeof(chunk), &n))
            {
                fail("The download was interrupted.");
                total = -1;
                break;
            }
            if (n == 0)
            {
                break;
            }
            if (f != NULL ? fwrite(chunk, 1, n, f) != n : total + (long)n >= size)
            {
                fail(f != NULL ? "Could not write the download." : "GitHub's answer is too long.");
                total = -1;
                break;
            }
            if (f == NULL)
            {
                memcpy(text + total, chunk, n);
                text[total + n] = 0;
            }
            total += n;
            if (f != NULL && zip_size != 0 && (int)(total * 100.0 / zip_size) != shown)
            {
                shown = (int)(total * 100.0 / zip_size);
                PostMessageA(window, WM_UPDATE, UPDATE_PROGRESS, min(shown, 100));
            }
        }
    }
    if (request != NULL) WinHttpCloseHandle(request);
    if (connection != NULL) WinHttpCloseHandle(connection);
    if (session != NULL) WinHttpCloseHandle(session);
    return total;
}

/* ---- the newest release ------------------------------------------------------------ */

/* The value after "key": in JSON, or NULL. Text in a string cannot look like a key: its
 * quotes have a \ before them. */
static const char *json_value(const char *p, const char *key)
{
    char quoted[64];

    snprintf(quoted, sizeof(quoted), "\"%s\"", key);
    while (p != NULL && (p = strstr(p, quoted)) != NULL)
    {
        p += strlen(quoted);
        p += strspn(p, " \r\n\t");
        if (*p == ':')
        {
            p++;
            return p + strspn(p, " \r\n\t");
        }
    }
    return NULL;
}

/* A string's value. 0 if it is none, or too long. */
static int json_string(const char *p, char *out, size_t size)
{
    size_t n;

    out[0] = 0;
    if (p == NULL || *p != '"' || (n = strcspn(p + 1, "\"\\")) >= size || p[1 + n] != '"')
    {
        return 0;
    }
    memcpy(out, p + 1, n);
    out[n] = 0;
    return 1;
}

/* A tag has no spaces or parentheses: "Beta (hotfix 1)" and beta-hotfix-1 are the same. */
static int same_version(const char *a, const char *b)
{
    for (;; a++, b++)
    {
        int x, y;

        a += strspn(a, "()");
        b += strspn(b, "()");
        if (*a == 0 || *b == 0)
        {
            return *a == *b;
        }
        x = *a == ' ' ? '-' : tolower((unsigned char)*a);
        y = *b == ' ' ? '-' : tolower((unsigned char)*b);

        if (x != y)
        {
            return 0;
        }
    }
}

static int for_this_build(const char *name)
{
    size_t n = strlen(name), i;

    for (i = 0; i + 5 <= n && _strnicmp(name + i, "debug", 5) != 0; i++)
    {
    }
    return (i + 5 <= n) == (_stricmp(PORT_BUILD, "Debug") == 0);
}

/* UPDATE_CURRENT, UPDATE_FOUND or UPDATE_FAILED */
static int look(void)
{
    static char text[1024 * 1024];
    const char *p;

    text[0] = 0;
    if (download(UPDATE_API, NULL, text, sizeof(text)) < 0)
    {
        return UPDATE_FAILED;
    }
    p = text + strspn(text, " \r\n\t");
    if (*p != '[')
    {
        fail("GitHub's answer was not understood.");
        return UPDATE_FAILED;
    }
    if (p[1 + strspn(p + 1, " \r\n\t")] == ']')
    {
        return UPDATE_CURRENT; /* no releases yet */
    }
    if (!json_string(json_value(text, "tag_name"), version, sizeof(version)))
    {
        fail("GitHub's answer was not understood.");
        return UPDATE_FAILED;
    }
    if (same_version(version, PORT_VERSION))
    {
        return UPDATE_CURRENT;
    }
    /* each file: its "size", and after it its "browser_download_url" */
    for (p = json_value(text, "assets"); (p = json_value(p, "size")) != NULL;)
    {
        size_t n;

        zip_size = strtoul(p, NULL, 10);
        if (!json_string(json_value(p, "browser_download_url"), url, sizeof(url)))
        {
            break;
        }
        n = strlen(url);
        if (n > 4 && _stricmp(url + n - 4, ".zip") == 0 && strncmp(url, UPDATE_FILES, strlen(UPDATE_FILES)) == 0 &&
            for_this_build(strrchr(url, '/') + 1))
        {
            return UPDATE_FOUND;
        }
    }
    snprintf(error, sizeof(error), "Version %s has no .zip file for this build (%s).", version, PORT_BUILD);
    return UPDATE_FAILED;
}

static unsigned __stdcall check_thread(void *unused)
{
    (void)unused;
    PostMessageA(window, WM_UPDATE, look(), 0);
    return 0;
}

/* ---- installing ------------------------------------------------------------------ */

static int exists(const char *path)
{
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

static void delete_work_dir(void)
{
    char path[MAX_PATH + 2];
    SHFILEOPSTRUCTA op;

    memset(path, 0, sizeof(path)); /* a list of paths, which ends with an empty one */
    if (snprintf(path, MAX_PATH, "%s" WORK_DIR, base) >= MAX_PATH || !exists(path))
    {
        return;
    }
    memset(&op, 0, sizeof(op));
    op.wFunc = FO_DELETE;
    op.pFrom = path;
    op.fFlags = FOF_SILENT | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_NOCONFIRMMKDIR;
    SHFileOperationA(&op);
}

/* Windows' own tar reads .zip files. */
static int unpack(const char *work)
{
    char tar[MAX_PATH], command[] = "tar -xf update.zip -C files";
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    DWORD code = 1;

    GetSystemDirectoryA(tar, MAX_PATH - 16);
    strcat(tar, "\\tar.exe");
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    if (!CreateProcessA(tar, command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, work, &si, &pi))
    {
        return fail("Could not unpack the update: this Windows has no tar.exe.");
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0 ? 1 : fail("Could not unpack the update.");
}

static int is_update(const char *dir)
{
    static const char *const needed[] = {"launcher.exe", "roguetrip.exe", "psx.dll"};
    char path[MAX_PATH];
    int i;

    for (i = 0; i < 3; i++)
    {
        if (snprintf(path, sizeof(path), "%s\\%s", dir, needed[i]) >= (int)sizeof(path) || !exists(path))
        {
            return 0;
        }
    }
    return 1;
}

/* The folder with the new files: the .zip's own, or one in it. */
static int find_files(char *dir, int size)
{
    char pattern[MAX_PATH], sub[MAX_PATH];
    WIN32_FIND_DATAA found;
    HANDLE h;
    int ok = is_update(dir);

    if (ok || snprintf(pattern, sizeof(pattern), "%s\\*", dir) >= (int)sizeof(pattern) ||
        (h = FindFirstFileA(pattern, &found)) == INVALID_HANDLE_VALUE)
    {
        return ok ? 1 : fail("The update is not complete.");
    }
    do
    {
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && found.cFileName[0] != '.' &&
            snprintf(sub, sizeof(sub), "%s\\%s", dir, found.cFileName) < (int)sizeof(sub))
        {
            ok = is_update(sub);
        }
    } while (!ok && FindNextFileA(h, &found));
    FindClose(h);
    if (!ok)
    {
        return fail("The update is not complete.");
    }
    snprintf(dir, size, "%s", sub);
    return 1;
}

/* A virus scanner can hold a new file for a moment. */
static int move_file(const char *from, const char *to)
{
    int i;

    for (i = 0; i < 20; i++)
    {
        if (MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING))
        {
            return 1;
        }
        Sleep(100);
    }
    return 0;
}

static int replace_files(const char *dir)
{
    static char names[FILES][MAX_PATH];
    char pattern[MAX_PATH], from[MAX_PATH], to[MAX_PATH], aside[MAX_PATH];
    WIN32_FIND_DATAA found;
    HANDLE h;
    int i, n = 0, ok = 1;

    snprintf(pattern, sizeof(pattern), "%s\\*", dir);
    h = FindFirstFileA(pattern, &found);
    if (h == INVALID_HANDLE_VALUE)
    {
        return fail("The update is not complete.");
    }
    do
    {
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || _stricmp(found.cFileName, "roguetrip.ini") == 0)
        {
            continue;
        }
        ok = n < FILES && strlen(base) + strlen(found.cFileName) + sizeof(ASIDE) <= MAX_PATH;
        if (ok)
        {
            strcpy(names[n++], found.cFileName);
        }
    } while (ok && FindNextFileA(h, &found));
    FindClose(h);
    if (!ok)
    {
        return fail("The update has too many files, or names too long for this folder.");
    }
    for (i = 0; i < n && ok; i++)
    {
        int had;

        snprintf(from, sizeof(from), "%s\\%s", dir, names[i]);
        snprintf(to, sizeof(to), "%s%s", base, names[i]);
        snprintf(aside, sizeof(aside), "%s%s" ASIDE, base, names[i]);
        had = exists(to);
        if (!had)
        {
            DeleteFileA(aside); /* an older one: not to be put back */
        }
        ok = !had || move_file(to, aside);
        if (ok && !move_file(from, to))
        {
            ok = 0;
            if (had)
            {
                move_file(aside, to);
            }
        }
    }
    if (ok)
    {
        return 1;
    }
    for (i -= 2; i >= 0; i--) /* those before the one that failed */
    {
        snprintf(to, sizeof(to), "%s%s", base, names[i]);
        snprintf(aside, sizeof(aside), "%s%s" ASIDE, base, names[i]);
        if (exists(aside))
        {
            move_file(aside, to);
        }
        else
        {
            DeleteFileA(to);
        }
    }
    return fail("Could not replace the game's files. The version you had is still there.\n\n"
                "Close the game if it is running, and check that its folder can be written to.");
}

static int install(void)
{
    char work[MAX_PATH], path[MAX_PATH];
    FILE *f;
    long n;

    if (snprintf(work, sizeof(work), "%s" WORK_DIR, base) >= MAX_PATH - 32)
    {
        return fail("The path of the game's folder is too long.");
    }
    delete_work_dir();
    snprintf(path, sizeof(path), "%s\\files", work);
    if (!CreateDirectoryA(work, NULL) || !CreateDirectoryA(path, NULL))
    {
        return fail("Could not write to the game's folder.");
    }
    snprintf(path, sizeof(path), "%s\\update.zip", work);
    f = fopen(path, "wb");
    if (f == NULL)
    {
        return fail("Could not write to the game's folder.");
    }
    n = download(url, f, NULL, 0);
    if (fclose(f) != 0 && n >= 0)
    {
        return fail("Could not write the download.");
    }
    if (n < 0)
    {
        return 0;
    }
    if ((unsigned long)n != zip_size)
    {
        return fail("The download was interrupted.");
    }
    snprintf(path, sizeof(path), "%s\\files", work);
    return unpack(work) && find_files(path, sizeof(path)) && replace_files(path);
}

static unsigned __stdcall install_thread(void *unused)
{
    int ok = install();

    (void)unused;
    delete_work_dir();
    PostMessageA(window, WM_UPDATE, ok ? UPDATE_DONE : UPDATE_FAILED, 0);
    return 0;
}

/* ---- for the launcher -------------------------------------------------------------- */

static void start(HWND hwnd, unsigned(__stdcall *thread)(void *))
{
    HANDLE h;

    window = hwnd;
    h = (HANDLE)_beginthreadex(NULL, 0, thread, NULL, 0, NULL);
    if (h == NULL)
    {
        fail("Could not start the update.");
        PostMessageA(hwnd, WM_UPDATE, UPDATE_FAILED, 0);
        return;
    }
    CloseHandle(h);
}

void update_check(HWND hwnd)
{
    start(hwnd, check_thread);
}

void update_install(HWND hwnd, const char *dir)
{
    snprintf(base, sizeof(base), "%s", dir);
    start(hwnd, install_thread);
}

void update_clean(const char *dir)
{
    char path[MAX_PATH];
    WIN32_FIND_DATAA found;
    HANDLE h;

    if (snprintf(path, sizeof(path), "%s*" ASIDE, dir) >= (int)sizeof(path) ||
        (h = FindFirstFileA(path, &found)) == INVALID_HANDLE_VALUE)
    {
        return;
    }
    do
    {
        if (snprintf(path, sizeof(path), "%s%s", dir, found.cFileName) < (int)sizeof(path))
        {
            DeleteFileA(path);
        }
    } while (FindNextFileA(h, &found));
    FindClose(h);
}
