/**
 * gemp_updater.c - GEMP-Updater.exe: swaps a staged update into the game's
 * folder once the game has closed, then starts the game again.
 *
 *   GEMP-Updater.exe --wait <pid> --from <staged folder> --to <game folder> --run <GEMP.exe>
 *
 * The game (port/src/update/port_update.c) has already downloaded the release,
 * checked its SHA-256 and unpacked it into <staged folder>; it starts this
 * program from a copy in Data/Updates (so the release may replace
 * GEMP-Updater.exe too) and quits. Here:
 *
 *   1. wait for the game's process to end (up to a minute)
 *   2. every staged file: the old one is renamed <name>.gemp-old, the new one
 *      moved in. Any failure puts every old file back - the game is then as
 *      it was
 *   3. the .gemp-old files and the staged folder go; the game starts again,
 *      in its folder (it toasts how the update went, port_update.c)
 *
 * Nothing under Data/ and no gemp.ini is ever in the staged folder (the game
 * refuses them when it unpacks). The log is Data/Logs/updater.log.
 * No window: the game is back within a couple of seconds.
 */
#define WIN32_LEAN_AND_MEAN
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>   /* before windows.h: its inline helpers use wcscpy */
#include <windows.h>
#include <shellapi.h>

#define MAX_FILES 512
#define OLD_SUFFIX L".gemp-old"

static FILE *sLog;

static void logf(const wchar_t *fmt, ...)
{
    va_list ap;
    SYSTEMTIME t;

    if (sLog == NULL) return;
    GetLocalTime(&t);
    fwprintf(sLog, L"%04u-%02u-%02u %02u:%02u:%02u  ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    va_start(ap, fmt);
    vfwprintf(sLog, fmt, ap);
    va_end(ap);
    fputwc(L'\n', sLog);
    fflush(sLog);
}

typedef struct
{
    wchar_t rel[MAX_PATH];
    int hadOld;      /* the game folder had this file: it was renamed aside */
    int moved;       /* the new file is in */
} Entry;

static Entry sFiles[MAX_FILES];
static int sCount;

static int collect(const wchar_t *root, const wchar_t *rel)
{
    wchar_t pat[MAX_PATH * 2];
    WIN32_FIND_DATAW fd;
    HANDLE h;

    _snwprintf(pat, MAX_PATH * 2, L"%ls\\%ls%ls*", root, rel, rel[0] ? L"\\" : L"");
    pat[MAX_PATH * 2 - 1] = 0;
    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 1;
    do
    {
        wchar_t sub[MAX_PATH];
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        _snwprintf(sub, MAX_PATH, L"%ls%ls%ls", rel, rel[0] ? L"\\" : L"", fd.cFileName);
        sub[MAX_PATH - 1] = 0;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            if (!collect(root, sub)) { FindClose(h); return 0; }
        }
        else
        {
            if (sCount >= MAX_FILES) { FindClose(h); return 0; }
            wcscpy(sFiles[sCount].rel, sub);
            sFiles[sCount].hadOld = 0;
            sFiles[sCount].moved = 0;
            sCount++;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return 1;
}

static void makeDirs(const wchar_t *path)
{
    wchar_t tmp[MAX_PATH * 2];
    wchar_t *s;

    wcsncpy(tmp, path, MAX_PATH * 2 - 1);
    tmp[MAX_PATH * 2 - 1] = 0;
    for (s = tmp; *s; s++)
    {
        if (*s == L'\\' && s > tmp && s[-1] != L':')
        {
            *s = 0;
            CreateDirectoryW(tmp, NULL);
            *s = L'\\';
        }
    }
}

static void removeTree(const wchar_t *dir)
{
    wchar_t pat[MAX_PATH * 2], sub[MAX_PATH * 2];
    WIN32_FIND_DATAW fd;
    HANDLE h;

    _snwprintf(pat, MAX_PATH * 2, L"%ls\\*", dir);
    pat[MAX_PATH * 2 - 1] = 0;
    h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            _snwprintf(sub, MAX_PATH * 2, L"%ls\\%ls", dir, fd.cFileName);
            sub[MAX_PATH * 2 - 1] = 0;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) removeTree(sub);
            else { SetFileAttributesW(sub, FILE_ATTRIBUTE_NORMAL); DeleteFileW(sub); }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir);
}

/* a file the game just let go of can stay locked for a moment (antivirus, the
 * loader): try for a few seconds */
static int moveRetry(const wchar_t *from, const wchar_t *to)
{
    int i;

    for (i = 0; i < 50; i++)
    {
        if (MoveFileExW(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) return 1;
        Sleep(100);
    }
    return 0;
}

static void paths(const wchar_t *from, const wchar_t *to, const Entry *e, wchar_t *src, wchar_t *dst, wchar_t *old)
{
    _snwprintf(src, MAX_PATH * 2, L"%ls\\%ls", from, e->rel);
    _snwprintf(dst, MAX_PATH * 2, L"%ls\\%ls", to, e->rel);
    _snwprintf(old, MAX_PATH * 2, L"%ls\\%ls" OLD_SUFFIX, to, e->rel);
    src[MAX_PATH * 2 - 1] = dst[MAX_PATH * 2 - 1] = old[MAX_PATH * 2 - 1] = 0;
}

static int swapIn(const wchar_t *from, const wchar_t *to)
{
    wchar_t src[MAX_PATH * 2], dst[MAX_PATH * 2], old[MAX_PATH * 2];
    int i;

    for (i = 0; i < sCount; i++)
    {
        Entry *e = &sFiles[i];
        paths(from, to, e, src, dst, old);
        if (GetFileAttributesW(dst) != INVALID_FILE_ATTRIBUTES)
        {
            DeleteFileW(old);
            if (!moveRetry(dst, old))
            {
                logf(L"can't move %ls aside (error %lu)", dst, GetLastError());
                return 0;
            }
            e->hadOld = 1;
        }
        makeDirs(dst);
        if (!moveRetry(src, dst))
        {
            logf(L"can't put %ls in place (error %lu)", dst, GetLastError());
            return 0;
        }
        e->moved = 1;
        logf(L"  %ls", e->rel);
    }
    return 1;
}

static void rollBack(const wchar_t *from, const wchar_t *to)
{
    wchar_t src[MAX_PATH * 2], dst[MAX_PATH * 2], old[MAX_PATH * 2];
    int i;

    for (i = sCount - 1; i >= 0; i--)
    {
        Entry *e = &sFiles[i];
        paths(from, to, e, src, dst, old);
        if (e->moved && !e->hadOld) DeleteFileW(dst);   /* a file the old game didn't have */
        if (e->hadOld && !moveRetry(old, dst)) logf(L"ROLLBACK: can't restore %ls (error %lu)", dst, GetLastError());
    }
    logf(L"rolled back: the game is as it was");
}

static void dropOld(const wchar_t *to)
{
    wchar_t src[MAX_PATH * 2], dst[MAX_PATH * 2], old[MAX_PATH * 2];
    int i;

    for (i = 0; i < sCount; i++)
    {
        if (!sFiles[i].hadOld) continue;
        paths(L"", to, &sFiles[i], src, dst, old);
        SetFileAttributesW(old, FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(old);
    }
}

static int launch(const wchar_t *to, const wchar_t *exe)
{
    wchar_t path[MAX_PATH * 2], cmd[MAX_PATH * 2 + 4];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;

    _snwprintf(path, MAX_PATH * 2, L"%ls\\%ls", to, exe);
    path[MAX_PATH * 2 - 1] = 0;
    _snwprintf(cmd, MAX_PATH * 2 + 4, L"\"%ls\"", path);
    cmd[MAX_PATH * 2 + 3] = 0;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    if (!CreateProcessW(path, cmd, NULL, NULL, FALSE, 0, NULL, to, &si, &pi))
    {
        logf(L"can't start %ls (error %lu)", path, GetLastError());
        return 0;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    logf(L"started %ls", path);
    return 1;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdLine, int show)
{
    int argc = 0, i, ok;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const wchar_t *from = NULL, *to = NULL, *run = L"GEMP.exe";
    DWORD pid = 0;

    (void) inst; (void) prev; (void) cmdLine; (void) show;
    for (i = 1; argv != NULL && i + 1 < argc; i += 2)
    {
        if (wcscmp(argv[i], L"--wait") == 0) pid = (DWORD) wcstoul(argv[i + 1], NULL, 10);
        else if (wcscmp(argv[i], L"--from") == 0) from = argv[i + 1];
        else if (wcscmp(argv[i], L"--to") == 0) to = argv[i + 1];
        else if (wcscmp(argv[i], L"--run") == 0) run = argv[i + 1];
    }
    if (from == NULL || to == NULL || wcschr(run, L'\\') != NULL || wcschr(run, L'/') != NULL)
    {
        MessageBoxW(NULL, L"GEMP-Updater is started by GoldeneyeMP when it installs an update.", L"GoldeneyeMP", MB_OK | MB_ICONINFORMATION);
        return 2;
    }
    {
        wchar_t logPath[MAX_PATH * 2];
        _snwprintf(logPath, MAX_PATH * 2, L"%ls\\Data\\Logs\\updater.log", to);
        logPath[MAX_PATH * 2 - 1] = 0;
        makeDirs(logPath);
        sLog = _wfopen(logPath, L"a");
    }
    logf(L"update from %ls into %ls", from, to);

    if (pid != 0)
    {
        HANDLE game = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if (game != NULL)
        {
            const DWORD w = WaitForSingleObject(game, 60000);
            CloseHandle(game);
            if (w != WAIT_OBJECT_0)
            {
                logf(L"the game (pid %lu) is still running after a minute: nothing changed", pid);
                MessageBoxW(NULL, L"GoldeneyeMP did not close, so the update was not installed.\n"
                                  L"Nothing was changed. Try again from SETTINGS > UPDATES.",
                            L"GoldeneyeMP update", MB_OK | MB_ICONWARNING);
                return 1;
            }
        }
        logf(L"the game has closed");
    }

    if (!collect(from, L"") || sCount == 0)
    {
        logf(L"the staged folder is empty or too big (%d files): nothing changed", sCount);
        launch(to, run);
        return 1;
    }
    ok = swapIn(from, to);
    if (!ok)
    {
        rollBack(from, to);
        MessageBoxW(NULL, L"The update could not be installed, so GoldeneyeMP was left as it was.\n"
                          L"Data\\Logs\\updater.log has the details.",
                    L"GoldeneyeMP update", MB_OK | MB_ICONWARNING);
    }
    else
    {
        dropOld(to);
        removeTree(from);
        logf(L"installed %d file(s)", sCount);
    }
    launch(to, run);
    if (sLog != NULL) fclose(sLog);
    LocalFree(argv);
    return ok ? 0 : 1;
}
