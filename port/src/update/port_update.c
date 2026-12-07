/**
 * port_update.c - the updater: GitHub's releases, the download, the hand-off
 * to GEMP-Updater.exe (see port_update.h for the whole flow).
 *
 * Kept off ultra64.h: it needs <windows.h>, WinHTTP and BCrypt.
 *
 *   GE_NOUPDATE=1          no check at all (tests)
 *   GE_UPDATE_AUTO=1|2     tests: install what is found (2: and restart into it)
 *   GE_UPDATE_API=<url>    another releases list (a fork, or a local test
 *                          server: plain http is allowed only here)
 */
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include "port_overlay.h"
#include "port_update.h"

extern void portConLogf(const char *fmt, ...);              /* port_console.c: the log */
extern const char *portVersionString(void);                 /* sysstubs.c: "v1.2.0" or "" */
extern const char *portVersionLabel(void);                  /* sysstubs.c: "v1.2.0" / "DEV ..." */
extern int portVideoUpdateAlpha(void);                      /* video.c: [display] update_alpha */
extern void portRequestQuit(void);                          /* video.c */

#if defined(_WIN32) && !defined(__EMSCRIPTEN__)

#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include "puff.h"

#define UPD_REPO_API   "https://api.github.com/repos/InfinityMP/GoldeneyeMP/releases?per_page=30"
#define UPD_ASSET      "GoldeneyeMP-windows-x86.zip"
#define UPD_UPDATER    "GEMP-Updater.exe"
#define UPD_DIR        "Data\\Updates"
#define UPD_MARKER     "Data\\Updates\\updated-from.txt"   /* the version that asked for the update */
#define UPD_MAX_ZIP    (256LL * 1024 * 1024)

static CRITICAL_SECTION sLock;
static volatile LONG sLockReady;
static PortUpdateInfo sInfo;           /* under sLock */
static char sAssetUrl[512];            /* the chosen release's zip, under sLock */
static char sAssetSha[65];             /* its SHA-256, lowercase hex; "" = GitHub gave none */
static long long sAssetSize;
static volatile LONG sBusy;            /* a worker thread runs */
static volatile LONG sCancel;
static char sGameDir[MAX_PATH];        /* where GEMP.exe is, with a trailing backslash */
static char sGameExe[MAX_PATH];        /* its file name */

static void lockInit(void)
{
    if (InterlockedCompareExchange(&sLockReady, 1, 0) == 0)
    {
        InitializeCriticalSection(&sLock);
        InterlockedExchange(&sLockReady, 2);
    }
    while (sLockReady != 2)
    {
        Sleep(0);
    }
}

static void setState(int state)
{
    EnterCriticalSection(&sLock);
    sInfo.state = state;
    LeaveCriticalSection(&sLock);
}

static void setError(int state, const char *fmt, ...)
{
    char line[160];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    EnterCriticalSection(&sLock);
    sInfo.state = state;
    snprintf(sInfo.error, sizeof(sInfo.error), "%s", line);
    LeaveCriticalSection(&sLock);
    portConLogf("ge: update: %s\n", line);
}

static void setProgress(long long done, long long size)
{
    EnterCriticalSection(&sLock);
    sInfo.done = done;
    sInfo.size = size;
    LeaveCriticalSection(&sLock);
}

static void gamePaths(void)
{
    char path[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, path, sizeof(path));
    char *slash;

    if (n == 0 || n >= sizeof(path))
    {
        snprintf(sGameDir, sizeof(sGameDir), ".\\");
        snprintf(sGameExe, sizeof(sGameExe), "GEMP.exe");
        return;
    }
    slash = strrchr(path, '\\');
    snprintf(sGameExe, sizeof(sGameExe), "%s", (slash != NULL) ? slash + 1 : path);
    if (slash != NULL)
    {
        slash[1] = '\0';
        snprintf(sGameDir, sizeof(sGameDir), "%s", path);
    }
    else
    {
        snprintf(sGameDir, sizeof(sGameDir), ".\\");
    }
}

static void inGame(char *out, size_t cap, const char *rel)
{
    snprintf(out, cap, "%s%s", sGameDir, rel);
}

/* ---- versions ------------------------------------------------------------------------- */

typedef struct
{
    int ok;
    int major, minor, patch;
    int rc;   /* INT_MAX for a final release: v1.0.0-rc9 < v1.0.0 */
} Ver;

static Ver parseVer(const char *s)
{
    Ver v = { 0, 0, 0, 0, INT_MAX };
    int n = 0, rc = 0;
    char tail;

    if (s == NULL || s[0] != 'v')
    {
        return v;
    }
    if (sscanf(s, "v%d.%d.%d%n", &v.major, &v.minor, &v.patch, &n) != 3)
    {
        return v;
    }
    if (s[n] == '\0')
    {
        v.ok = 1;
    }
    else if (sscanf(s + n, "-rc%d%c", &rc, &tail) == 1 && rc >= 0)
    {
        v.rc = rc;
        v.ok = 1;
    }
    return v;
}

static int cmpVer(Ver a, Ver b)
{
    if (a.major != b.major) return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
    if (a.rc != b.rc) return a.rc < b.rc ? -1 : 1;
    return 0;
}

/* ---- HTTPS (WinHTTP) ------------------------------------------------------------------ */

typedef int (*SinkFn)(void *ctx, const void *data, DWORD len);   /* 0 = stop */

static int httpGet(const char *url, int apiHeaders, SinkFn sink, void *ctx, long long *lengthOut,
                   char *err, size_t errCap)
{
    WCHAR wurl[1024], host[256], path[1024];
    URL_COMPONENTS uc;
    HINTERNET ses = NULL, con = NULL, req = NULL;
    DWORD status = 0, len = sizeof(status);
    int ok = 0, secure;

    err[0] = '\0';
    if (MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, 1024) == 0)
    {
        snprintf(err, errCap, "bad address");
        return 0;
    }
    memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 1024;
    uc.dwExtraInfoLength = 1;   /* the query stays on the path */
    if (!WinHttpCrackUrl(wurl, 0, 0, &uc))
    {
        snprintf(err, errCap, "bad address");
        return 0;
    }
    secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
    /* the system's proxy settings (Windows 8.1+), else WinHTTP's own */
    ses = WinHttpOpen(L"GoldeneyeMP-updater", 4 /* WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY */, WINHTTP_NO_PROXY_NAME,
                      WINHTTP_NO_PROXY_BYPASS, 0);
    if (ses == NULL)
    {
        ses = WinHttpOpen(L"GoldeneyeMP-updater", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                          WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (ses == NULL)
    {
        snprintf(err, errCap, "no network (WinHTTP %lu)", (unsigned long) GetLastError());
        return 0;
    }
    WinHttpSetTimeouts(ses, 10000, 10000, 15000, 30000);
    con = WinHttpConnect(ses, host, uc.nPort, 0);
    if (con != NULL)
    {
        WCHAR full[1100];
        _snwprintf(full, 1100, L"%ls%ls", path, (uc.lpszExtraInfo != NULL && uc.dwExtraInfoLength > 0) ? uc.lpszExtraInfo : L"");
        full[1099] = 0;
        req = WinHttpOpenRequest(con, L"GET", full, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                 secure ? WINHTTP_FLAG_SECURE : 0);
    }
    if (req == NULL)
    {
        snprintf(err, errCap, "can't reach %ls", host);
        goto done;
    }
    if (!WinHttpSendRequest(req, apiHeaders ? L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n"
                                            : WINHTTP_NO_ADDITIONAL_HEADERS,
                            (DWORD) -1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
        || !WinHttpReceiveResponse(req, NULL))
    {
        const DWORD e = GetLastError();
        snprintf(err, errCap, (e == ERROR_WINHTTP_TIMEOUT) ? "no answer from %ls" : "can't reach %ls (%lu)", host,
                 (unsigned long) e);
        goto done;
    }
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &len, WINHTTP_NO_HEADER_INDEX);
    if (status != 200)
    {
        snprintf(err, errCap, (status == 403 || status == 429) ? "GitHub is busy (HTTP %lu), try again later"
                                                                : "HTTP %lu from the server", (unsigned long) status);
        goto done;
    }
    if (lengthOut != NULL)
    {
        WCHAR num[32];
        DWORD nl = sizeof(num);
        *lengthOut = -1;
        if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, num, &nl,
                                WINHTTP_NO_HEADER_INDEX))
        {
            *lengthOut = _wtoi64(num);
        }
    }
    for (;;)
    {
        BYTE buf[16384];
        DWORD got = 0;
        if (!WinHttpReadData(req, buf, sizeof(buf), &got))
        {
            snprintf(err, errCap, "the download broke off (%lu)", (unsigned long) GetLastError());
            goto done;
        }
        if (got == 0)
        {
            break;
        }
        if (!sink(ctx, buf, got))
        {
            if (err[0] == '\0')
            {
                snprintf(err, errCap, "stopped");
            }
            goto done;
        }
    }
    ok = 1;
done:
    if (req != NULL) WinHttpCloseHandle(req);
    if (con != NULL) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return ok;
}

/* the releases list, in memory */
typedef struct
{
    char *data;
    size_t len, cap;
} MemBuf;

static int memSink(void *ctx, const void *data, DWORD len)
{
    MemBuf *m = (MemBuf *) ctx;

    if (m->len + len + 1 > m->cap)
    {
        size_t cap = (m->cap == 0) ? 65536 : m->cap * 2;
        char *p;
        while (cap < m->len + len + 1) cap *= 2;
        if (cap > 8u * 1024 * 1024) return 0;   /* far more than a releases list */
        p = (char *) realloc(m->data, cap);
        if (p == NULL) return 0;
        m->data = p;
        m->cap = cap;
    }
    memcpy(m->data + m->len, data, len);
    m->len += len;
    m->data[m->len] = '\0';
    return 1;
}

/* ---- JSON: just enough to walk GitHub's releases list -------------------------------- */

static const char *jWs(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

/* p at '"': the string into out (escapes reduced; out may be NULL), past it */
static const char *jString(const char *p, char *out, size_t cap)
{
    size_t j = 0;

    if (*p != '"') return NULL;
    p++;
    while (*p != '\0' && *p != '"')
    {
        char c = *p++;
        if (c == '\\')
        {
            c = *p++;
            switch (c)
            {
                case 'n': c = '\n'; break;
                case 'r': c = '\r'; break;
                case 't': c = ' '; break;
                case 'b': case 'f': c = ' '; break;
                case 'u':
                {   /* only ASCII survives; the rest reads '?' */
                    unsigned v = 0;
                    int k;
                    for (k = 0; k < 4 && *p != '\0'; k++, p++)
                    {
                        const char h = *p;
                        v = v * 16 + (unsigned) ((h >= '0' && h <= '9') ? h - '0' : (h >= 'a' && h <= 'f') ? h - 'a' + 10
                                               : (h >= 'A' && h <= 'F') ? h - 'A' + 10 : 0);
                    }
                    c = (v >= 0x20 && v < 0x7F) ? (char) v : '?';
                    break;
                }
                case '\0': return NULL;
                default: break;   /* \" \\ \/ */
            }
        }
        if (out != NULL && j + 1 < cap) out[j++] = c;
    }
    if (out != NULL && cap > 0) out[j] = '\0';
    return (*p == '"') ? p + 1 : NULL;
}

static const char *jSkip(const char *p);

static const char *jSkipContainer(const char *p, char open, char close)
{
    p = jWs(p + 1);
    if (*p == close) return p + 1;
    for (;;)
    {
        if (open == '{')
        {
            p = jString(jWs(p), NULL, 0);
            if (p == NULL) return NULL;
            p = jWs(p);
            if (*p != ':') return NULL;
            p++;
        }
        p = jSkip(p);
        if (p == NULL) return NULL;
        p = jWs(p);
        if (*p == ',') { p++; continue; }
        if (*p == close) return p + 1;
        return NULL;
    }
}

static const char *jSkip(const char *p)
{
    p = jWs(p);
    switch (*p)
    {
        case '"': return jString(p, NULL, 0);
        case '{': return jSkipContainer(p, '{', '}');
        case '[': return jSkipContainer(p, '[', ']');
        case '\0': return NULL;
        default:
            while (*p != '\0' && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\r' && *p != '\n') p++;
            return p;
    }
}

/* p at a value: a string's text, or a bare literal's ("true", "1234") */
static const char *jScalar(const char *p, char *out, size_t cap)
{
    p = jWs(p);
    if (*p == '"') return jString(p, out, cap);
    {
        const char *e = jSkip(p);
        size_t n;
        if (e == NULL) return NULL;
        n = (size_t) (e - p);
        if (n >= cap) n = cap - 1;
        memcpy(out, p, n);
        out[n] = '\0';
        return e;
    }
}

typedef struct
{
    char tag[32];
    char date[16];
    int draft, prerelease;
    char notes[1024];
    char url[512];
    char sha[65];
    long long size;
} Release;

/* p at an asset object: keeps it when it is the Windows zip */
static const char *readAsset(const char *p, Release *r)
{
    char name[96] = "", url[512] = "", digest[96] = "", size[24] = "", key[32];

    p = jWs(p + 1);
    while (*p != '}')
    {
        p = jString(jWs(p), key, sizeof(key));
        if (p == NULL) return NULL;
        p = jWs(p);
        if (*p++ != ':') return NULL;
        if (strcmp(key, "name") == 0) p = jScalar(p, name, sizeof(name));
        else if (strcmp(key, "browser_download_url") == 0) p = jScalar(p, url, sizeof(url));
        else if (strcmp(key, "digest") == 0) p = jScalar(p, digest, sizeof(digest));
        else if (strcmp(key, "size") == 0) p = jScalar(p, size, sizeof(size));
        else p = jSkip(p);
        if (p == NULL) return NULL;
        p = jWs(p);
        if (*p == ',') p = jWs(p + 1);
        else if (*p != '}') return NULL;
    }
    if (_stricmp(name, UPD_ASSET) == 0)
    {
        snprintf(r->url, sizeof(r->url), "%s", url);
        r->size = _atoi64(size);
        r->sha[0] = '\0';
        if (strncmp(digest, "sha256:", 7) == 0 && strlen(digest + 7) == 64)
        {
            int i;
            for (i = 0; i < 64; i++) r->sha[i] = (char) tolower((unsigned char) digest[7 + i]);
            r->sha[64] = '\0';
        }
    }
    return p + 1;
}

/* p at a release object */
static const char *readRelease(const char *p, Release *r)
{
    char key[32], lit[16];

    memset(r, 0, sizeof(*r));
    p = jWs(p + 1);
    while (*p != '}')
    {
        p = jString(jWs(p), key, sizeof(key));
        if (p == NULL) return NULL;
        p = jWs(p);
        if (*p++ != ':') return NULL;
        if (strcmp(key, "tag_name") == 0) p = jScalar(p, r->tag, sizeof(r->tag));
        else if (strcmp(key, "published_at") == 0) { p = jScalar(p, r->date, sizeof(r->date)); r->date[10] = '\0'; }
        else if (strcmp(key, "body") == 0) p = jScalar(p, r->notes, sizeof(r->notes));
        else if (strcmp(key, "draft") == 0) { p = jScalar(p, lit, sizeof(lit)); r->draft = strcmp(lit, "true") == 0; }
        else if (strcmp(key, "prerelease") == 0) { p = jScalar(p, lit, sizeof(lit)); r->prerelease = strcmp(lit, "true") == 0; }
        else if (strcmp(key, "assets") == 0)
        {
            p = jWs(p);
            if (*p != '[') return NULL;
            p = jWs(p + 1);
            while (p != NULL && *p != ']')
            {
                if (*p != '{') return NULL;
                p = readAsset(p, r);
                if (p == NULL) return NULL;
                p = jWs(p);
                if (*p == ',') p = jWs(p + 1);
            }
            if (p == NULL) return NULL;
            p++;
        }
        else p = jSkip(p);
        if (p == NULL) return NULL;
        p = jWs(p);
        if (*p == ',') p = jWs(p + 1);
        else if (*p != '}') return NULL;
    }
    return p + 1;
}

/* release notes as the page shows them: markdown marks dropped, blank runs folded */
static void plainNotes(const char *in, char *out, size_t cap)
{
    size_t j = 0;
    int nl = 0;

    for (; *in != '\0' && j + 1 < cap; in++)
    {
        const char c = *in;
        if (c == '\r' || c == '#' || c == '*' || c == '`' || c == '_') continue;
        if (c == '\n')
        {
            if (++nl > 2) continue;
        }
        else
        {
            nl = 0;
        }
        out[j++] = c;
    }
    while (j > 0 && (out[j - 1] == '\n' || out[j - 1] == ' ')) j--;
    out[j] = '\0';
}

/* ---- the check ------------------------------------------------------------------------ */

static DWORD WINAPI checkThread(LPVOID unused)
{
    const char *api = getenv("GE_UPDATE_API");
    const int alpha = portVideoUpdateAlpha() != 0;
    const Ver mine = parseVer(portVersionString());
    MemBuf m = { NULL, 0, 0 };
    char err[160];
    Release best, r;
    Ver bestV = { 0 };
    const char *p;
    int found = 0;

    (void) unused;
    if (api == NULL || api[0] == '\0' || strncmp(api, "http", 4) != 0)
    {
        api = UPD_REPO_API;
    }
    EnterCriticalSection(&sLock);
    sInfo.alpha = alpha;
    LeaveCriticalSection(&sLock);
    if (!httpGet(api, 1, memSink, &m, NULL, err, sizeof(err)))
    {
        setError(PORT_UPD_CHECK_FAILED, "MI6 is unreachable: %s", err);
        free(m.data);
        InterlockedExchange(&sBusy, 0);
        return 0;
    }
    p = jWs(m.data);
    if (*p != '[')
    {
        setError(PORT_UPD_CHECK_FAILED, "the release list is unreadable");
        free(m.data);
        InterlockedExchange(&sBusy, 0);
        return 0;
    }
    p = jWs(p + 1);
    memset(&best, 0, sizeof(best));
    while (p != NULL && *p == '{')
    {
        Ver v;
        p = readRelease(p, &r);
        if (p == NULL) break;
        p = jWs(p);
        if (*p == ',') p = jWs(p + 1);
        v = parseVer(r.tag);
        if (r.draft || !v.ok || r.url[0] == '\0') continue;
        if (!alpha && (v.rc != INT_MAX || r.prerelease)) continue;   /* stable: vX.Y.Z only */
        if (!found || cmpVer(v, bestV) > 0)
        {
            best = r;
            bestV = v;
            found = 1;
        }
    }
    free(m.data);

    EnterCriticalSection(&sLock);
    if (found)
    {
        snprintf(sInfo.latest, sizeof(sInfo.latest), "%s", best.tag);
        sInfo.latestRc = bestV.rc != INT_MAX;
        snprintf(sInfo.published, sizeof(sInfo.published), "%s", best.date);
        plainNotes(best.notes, sInfo.notes, sizeof(sInfo.notes));
        snprintf(sAssetUrl, sizeof(sAssetUrl), "%s", best.url);
        snprintf(sAssetSha, sizeof(sAssetSha), "%s", best.sha);
        sAssetSize = best.size;
    }
    else
    {
        sInfo.latest[0] = '\0';
        sInfo.notes[0] = '\0';
    }
    /* a dev build is offered any release; a release only a newer one */
    sInfo.state = (found && (!mine.ok || cmpVer(bestV, mine) > 0)) ? PORT_UPD_AVAILABLE : PORT_UPD_UPTODATE;
    LeaveCriticalSection(&sLock);
    portConLogf("ge: update: this is %s; the newest %s release is %s%s\n", portVersionLabel(), alpha ? "alpha" : "stable",
                found ? best.tag : "(none)", (sInfo.state == PORT_UPD_AVAILABLE) ? " - available" : "");
    InterlockedExchange(&sBusy, 0);
    return 0;
}

/* ---- files ---------------------------------------------------------------------------- */

static void makeDirs(const char *path)   /* every folder of a file's path */
{
    char tmp[MAX_PATH];
    char *s;

    snprintf(tmp, sizeof(tmp), "%s", path);
    for (s = tmp; *s != '\0'; s++)
    {
        if ((*s == '\\' || *s == '/') && s > tmp && s[-1] != ':')
        {
            const char keep = *s;
            *s = '\0';
            CreateDirectoryA(tmp, NULL);
            *s = keep;
        }
    }
}

static void removeTree(const char *dir)
{
    char pat[MAX_PATH], sub[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE h;

    snprintf(pat, sizeof(pat), "%s\\*", dir);
    h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
            snprintf(sub, sizeof(sub), "%s\\%s", dir, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) removeTree(sub);
            else
            {
                SetFileAttributesA(sub, FILE_ATTRIBUTE_NORMAL);
                DeleteFileA(sub);
            }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryA(dir);
}

/* ---- download + SHA-256 --------------------------------------------------------------- */

typedef struct
{
    HANDLE file;
    BCRYPT_HASH_HANDLE hash;
    long long done, size;
    int tooBig;
} DownCtx;

static int downSink(void *ctx, const void *data, DWORD len)
{
    DownCtx *d = (DownCtx *) ctx;
    DWORD wrote = 0;

    if (sCancel) return 0;
    if (d->done + len > UPD_MAX_ZIP) { d->tooBig = 1; return 0; }
    if (!WriteFile(d->file, data, len, &wrote, NULL) || wrote != len) return 0;
    if (BCryptHashData(d->hash, (PUCHAR) data, len, 0) != 0) return 0;
    d->done += len;
    setProgress(d->done, d->size);
    return 1;
}

/* ---- unpacking (zip: stored or deflate, through puff) ---------------------------------- */

static unsigned sCrcTab[256];

static unsigned crc32Of(const unsigned char *p, size_t n)
{
    unsigned c = 0xFFFFFFFFu;

    if (sCrcTab[1] == 0)
    {
        unsigned i, k;
        for (i = 0; i < 256; i++)
        {
            unsigned v = i;
            for (k = 0; k < 8; k++) v = (v & 1) ? 0xEDB88320u ^ (v >> 1) : v >> 1;
            sCrcTab[i] = v;
        }
    }
    while (n--) c = sCrcTab[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

static unsigned rd16(const unsigned char *p) { return p[0] | (p[1] << 8); }
static unsigned rd32(const unsigned char *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned) p[3] << 24); }

/* a name the update may write: relative, no "..", and never the player's own
 * files (gemp.ini, Data/ - Data/shaders_base.txt is the game's, it ships) */
static int safeName(char *name)
{
    char *s;

    for (s = name; *s != '\0'; s++)
    {
        if (*s == '/') *s = '\\';
        if (*s == ':' || (unsigned char) *s < 0x20) return 0;
    }
    if (name[0] == '\\' || name[0] == '\0') return 0;
    if (strstr(name, "..") != NULL) return 0;
    if (_stricmp(name, "gemp.ini") == 0) return 0;
    if (_strnicmp(name, "Data\\", 5) == 0 && _stricmp(name, "Data\\shaders_base.txt") != 0) return 0;
    return 1;
}

static int unpack(const unsigned char *zip, size_t len, const char *stage, char *err, size_t errCap)
{
    size_t eocd = 0, at;
    unsigned count, i, cdOff, sawExe = 0;
    long long files = 0;

    if (len < 22) { snprintf(err, errCap, "the download is not a zip"); return 0; }
    for (at = len - 22; ; at--)
    {
        if (rd32(zip + at) == 0x06054b50u) { eocd = at; break; }
        if (at == 0 || len - at > 65557) { snprintf(err, errCap, "the download is not a zip"); return 0; }
    }
    count = rd16(zip + eocd + 10);
    cdOff = rd32(zip + eocd + 16);
    for (i = 0, at = cdOff; i < count; i++)
    {
        char name[MAX_PATH], out[MAX_PATH];
        unsigned method, flags, crc, csize, usize, nlen, xlen, clen, lho, lnlen, lxlen;
        const unsigned char *src;
        unsigned char *buf;
        unsigned long dlen, slen;
        HANDLE f;
        DWORD wrote;

        if (at + 46 > len || rd32(zip + at) != 0x02014b50u) { snprintf(err, errCap, "the zip is damaged"); return 0; }
        flags = rd16(zip + at + 8);
        method = rd16(zip + at + 10);
        crc = rd32(zip + at + 16);
        csize = rd32(zip + at + 20);
        usize = rd32(zip + at + 24);
        nlen = rd16(zip + at + 28);
        xlen = rd16(zip + at + 30);
        clen = rd16(zip + at + 32);
        lho = rd32(zip + at + 42);
        if (nlen >= sizeof(name) - 1 || at + 46 + nlen > len) { snprintf(err, errCap, "the zip is damaged"); return 0; }
        memcpy(name, zip + at + 46, nlen);
        name[nlen] = '\0';
        at += 46 + nlen + xlen + clen;
        if (nlen > 0 && (name[nlen - 1] == '/' || name[nlen - 1] == '\\')) continue;   /* a folder */
        if (!safeName(name))
        {
            portConLogf("ge: update: skipped %s (not the game's to replace)\n", name);
            continue;
        }
        if (flags & 1) { snprintf(err, errCap, "the zip is encrypted"); return 0; }
        if (method != 0 && method != 8) { snprintf(err, errCap, "the zip uses an unknown packing (%u)", method); return 0; }
        if (lho + 30 > len || rd32(zip + lho) != 0x04034b50u) { snprintf(err, errCap, "the zip is damaged"); return 0; }
        lnlen = rd16(zip + lho + 26);
        lxlen = rd16(zip + lho + 28);
        if ((size_t) lho + 30 + lnlen + lxlen + csize > len) { snprintf(err, errCap, "the zip is damaged"); return 0; }
        src = zip + lho + 30 + lnlen + lxlen;
        buf = (unsigned char *) malloc(usize ? usize : 1);
        if (buf == NULL) { snprintf(err, errCap, "out of memory"); return 0; }
        if (method == 0)
        {
            if (csize != usize) { free(buf); snprintf(err, errCap, "the zip is damaged"); return 0; }
            memcpy(buf, src, usize);
        }
        else
        {
            dlen = usize;
            slen = csize;
            if (puff(buf, &dlen, src, &slen) != 0 || dlen != usize)
            {
                free(buf);
                snprintf(err, errCap, "%s would not unpack", name);
                return 0;
            }
        }
        if (crc32Of(buf, usize) != crc)
        {
            free(buf);
            snprintf(err, errCap, "%s is damaged (CRC)", name);
            return 0;
        }
        snprintf(out, sizeof(out), "%s\\%s", stage, name);
        makeDirs(out);
        f = CreateFileA(out, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f == INVALID_HANDLE_VALUE || !WriteFile(f, buf, usize, &wrote, NULL) || wrote != usize)
        {
            if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
            free(buf);
            snprintf(err, errCap, "can't write %s (%lu)", out, (unsigned long) GetLastError());
            return 0;
        }
        CloseHandle(f);
        free(buf);
        if (_stricmp(name, "GEMP.exe") == 0) sawExe = 1;
        setProgress(++files, count);
        if (sCancel) { snprintf(err, errCap, "stopped"); return 0; }
    }
    if (!sawExe) { snprintf(err, errCap, "the zip has no GEMP.exe"); return 0; }
    portConLogf("ge: update: %lld file(s) unpacked into %s\n", files, stage);
    return 1;
}

/* ---- the install ---------------------------------------------------------------------- */

static int readWhole(const char *path, unsigned char **out, size_t *len)
{
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    LARGE_INTEGER sz;
    DWORD got;

    *out = NULL;
    if (f == INVALID_HANDLE_VALUE) return 0;
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart > UPD_MAX_ZIP || (*out = (unsigned char *) malloc((size_t) sz.QuadPart + 1)) == NULL
        || !ReadFile(f, *out, (DWORD) sz.QuadPart, &got, NULL) || got != (DWORD) sz.QuadPart)
    {
        CloseHandle(f);
        free(*out);
        *out = NULL;
        return 0;
    }
    CloseHandle(f);
    *len = (size_t) sz.QuadPart;
    return 1;
}

static DWORD WINAPI installThread(LPVOID unused)
{
    char url[512], sha[65], tag[32], zipPath[MAX_PATH], part[MAX_PATH], stage[MAX_PATH], err[160], hex[65];
    BCRYPT_ALG_HANDLE alg = NULL;
    DownCtx d;
    UCHAR digest[32];
    unsigned char *zip = NULL;
    size_t zipLen = 0;
    int i, ok;

    (void) unused;
    EnterCriticalSection(&sLock);
    snprintf(url, sizeof(url), "%s", sAssetUrl);
    snprintf(sha, sizeof(sha), "%s", sAssetSha);
    snprintf(tag, sizeof(tag), "%s", sInfo.latest);
    sInfo.state = PORT_UPD_DOWNLOADING;
    sInfo.done = 0;
    sInfo.size = sAssetSize;
    sInfo.error[0] = '\0';
    LeaveCriticalSection(&sLock);

    if (strlen(sha) != 64)
    {   /* no checksum, no install: nothing else says the file is the one released */
        setError(PORT_UPD_FAILED, "GitHub published no SHA-256 for %s, so it can't be checked", tag);
        goto out;
    }
    inGame(zipPath, sizeof(zipPath), UPD_DIR "\\");
    makeDirs(zipPath);
    snprintf(zipPath + strlen(zipPath), sizeof(zipPath) - strlen(zipPath), "%s.zip", tag);
    snprintf(part, sizeof(part), "%s.part", zipPath);
    inGame(stage, sizeof(stage), UPD_DIR "\\");
    snprintf(stage + strlen(stage), sizeof(stage) - strlen(stage), "%s", tag);

    memset(&d, 0, sizeof(d));
    d.size = sAssetSize;
    d.file = CreateFileA(part, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (d.file == INVALID_HANDLE_VALUE)
    {
        setError(PORT_UPD_FAILED, "can't write %s (%lu)", part, (unsigned long) GetLastError());
        goto out;
    }
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) != 0
        || BCryptCreateHash(alg, &d.hash, NULL, 0, NULL, 0, 0) != 0)
    {
        CloseHandle(d.file);
        setError(PORT_UPD_FAILED, "Windows has no SHA-256 here");
        goto out;
    }
    portConLogf("ge: update: downloading %s (%lld bytes)\n", url, sAssetSize);
    ok = httpGet(url, 0, downSink, &d, NULL, err, sizeof(err));
    CloseHandle(d.file);
    BCryptFinishHash(d.hash, digest, sizeof(digest), 0);
    BCryptDestroyHash(d.hash);
    if (!ok)
    {
        DeleteFileA(part);
        if (sCancel)
        {
            portConLogf("ge: update: download stopped by the player\n");
            setState(PORT_UPD_AVAILABLE);
        }
        else
        {
            setError(PORT_UPD_FAILED, d.tooBig ? "the download is far too big" : "download failed: %s", err);
        }
        goto out;
    }

    setState(PORT_UPD_VERIFYING);
    for (i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", digest[i]);
    if (strcmp(hex, sha) != 0)
    {
        DeleteFileA(part);
        portConLogf("ge: update: SHA-256 %s, GitHub says %s\n", hex, sha);
        setError(PORT_UPD_FAILED, "the download doesn't match GitHub's SHA-256 - not installed");
        goto out;
    }
    DeleteFileA(zipPath);
    MoveFileA(part, zipPath);
    portConLogf("ge: update: SHA-256 checks out (%s)\n", hex);

    EnterCriticalSection(&sLock);
    sInfo.state = PORT_UPD_EXTRACTING;
    sInfo.done = 0;
    sInfo.size = 0;
    LeaveCriticalSection(&sLock);
    removeTree(stage);
    CreateDirectoryA(stage, NULL);
    if (!readWhole(zipPath, &zip, &zipLen))
    {
        setError(PORT_UPD_FAILED, "can't read %s back", zipPath);
        goto out;
    }
    if (!unpack(zip, zipLen, stage, err, sizeof(err)))
    {
        free(zip);
        removeTree(stage);
        if (sCancel) setState(PORT_UPD_AVAILABLE);
        else setError(PORT_UPD_FAILED, "%s", err);
        goto out;
    }
    free(zip);
    DeleteFileA(zipPath);
    setState(PORT_UPD_READY);
    portConLogf("ge: update: %s is staged; the swap needs a restart\n", tag);
out:
    if (alg != NULL) BCryptCloseAlgorithmProvider(alg, 0);
    InterlockedExchange(&sCancel, 0);
    InterlockedExchange(&sBusy, 0);
    return 0;
}

/* ---- the API -------------------------------------------------------------------------- */

static int sStarted, sOff;
static char sFailedTag[32];   /* the update this start came back from without: not offered by itself again */

static void startWorker(LPTHREAD_START_ROUTINE fn)
{
    HANDLE t;

    if (InterlockedCompareExchange(&sBusy, 1, 0) != 0) return;
    t = CreateThread(NULL, 0, fn, NULL, 0, NULL);
    if (t == NULL)
    {
        InterlockedExchange(&sBusy, 0);
        return;
    }
    CloseHandle(t);
}

void portUpdateStart(void)
{
    char dir[MAX_PATH];
    const char *e = getenv("GE_NOUPDATE");

    lockInit();
    if (sStarted) return;
    sStarted = 1;
    gamePaths();
    EnterCriticalSection(&sLock);
    snprintf(sInfo.current, sizeof(sInfo.current), "%s", portVersionLabel());
    sInfo.dev = portVersionString()[0] == '\0';
    sInfo.alpha = portVideoUpdateAlpha() != 0;
    sInfo.state = PORT_UPD_IDLE;
    LeaveCriticalSection(&sLock);
    if (e != NULL && e[0] == '1')
    {
        sOff = 1;
        setState(PORT_UPD_UNSUPPORTED);
        portConLogf("ge: update: off (GE_NOUPDATE=1)\n");
        return;
    }
    /* what an earlier update left: the staged files went in (or were
     * abandoned), the updater's running copy is done with */
    {
        char marker[MAX_PATH];
        inGame(marker, sizeof(marker), UPD_MARKER);
        if (GetFileAttributesA(marker) == INVALID_FILE_ATTRIBUTES)
        {
            inGame(dir, sizeof(dir), UPD_DIR);
            removeTree(dir);
        }
    }
    setState(PORT_UPD_CHECKING);
    startWorker(checkThread);
}

void portUpdateCheck(void)
{
    int state;

    lockInit();
    if (sOff || !sStarted) return;
    EnterCriticalSection(&sLock);
    state = sInfo.state;
    LeaveCriticalSection(&sLock);
    if (state == PORT_UPD_DOWNLOADING || state == PORT_UPD_VERIFYING || state == PORT_UPD_EXTRACTING
        || state == PORT_UPD_READY || state == PORT_UPD_RESTARTING)
        return;
    if (InterlockedCompareExchange(&sBusy, 0, 0) != 0) return;
    setState(PORT_UPD_CHECKING);
    startWorker(checkThread);
}

void portUpdateInstall(void)
{
    int state;

    lockInit();
    if (sOff || !sStarted) return;
    EnterCriticalSection(&sLock);
    state = sInfo.state;
    LeaveCriticalSection(&sLock);
    if (state != PORT_UPD_AVAILABLE && state != PORT_UPD_FAILED) return;
    if (sAssetUrl[0] == '\0') return;
    InterlockedExchange(&sCancel, 0);
    startWorker(installThread);
}

void portUpdateCancel(void)
{
    InterlockedExchange(&sCancel, 1);
}

void portUpdateGet(PortUpdateInfo *out)
{
    lockInit();
    EnterCriticalSection(&sLock);
    *out = sInfo;
    LeaveCriticalSection(&sLock);
    if (!sStarted)
    {
        out->state = PORT_UPD_IDLE;
        snprintf(out->current, sizeof(out->current), "%s", portVersionLabel());
        out->dev = portVersionString()[0] == '\0';
    }
}

int portUpdateLaunchSwap(void)
{
    char tag[32], stage[MAX_PATH], runner[MAX_PATH], src[MAX_PATH], marker[MAX_PATH], cmd[2048];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    FILE *f;

    lockInit();
    EnterCriticalSection(&sLock);
    if (sInfo.state != PORT_UPD_READY)
    {
        LeaveCriticalSection(&sLock);
        return 0;
    }
    snprintf(tag, sizeof(tag), "%s", sInfo.latest);
    LeaveCriticalSection(&sLock);

    inGame(stage, sizeof(stage), UPD_DIR "\\");
    snprintf(stage + strlen(stage), sizeof(stage) - strlen(stage), "%s", tag);
    /* the updater runs from a copy: the zip may carry a new GEMP-Updater.exe,
     * and a running exe can't be replaced. The release's own copy if it has one */
    snprintf(src, sizeof(src), "%s\\" UPD_UPDATER, stage);
    if (GetFileAttributesA(src) == INVALID_FILE_ATTRIBUTES)
    {
        inGame(src, sizeof(src), UPD_UPDATER);
    }
    inGame(runner, sizeof(runner), UPD_DIR "\\GEMP-Updater-run.exe");
    if (!CopyFileA(src, runner, FALSE))
    {
        setError(PORT_UPD_FAILED, "can't start the updater: %s is missing", UPD_UPDATER);
        return 0;
    }
    inGame(marker, sizeof(marker), UPD_MARKER);
    f = fopen(marker, "w");
    if (f != NULL)
    {
        fprintf(f, "%s\n%s\n", portVersionLabel(), tag);
        fclose(f);
    }
    /* the game folder without its trailing backslash: "C:\x\" would end the
     * quoted argument with \" */
    {
        char dir[MAX_PATH];
        size_t n;
        snprintf(dir, sizeof(dir), "%s", sGameDir);
        n = strlen(dir);
        if (n > 3 && dir[n - 1] == '\\') dir[n - 1] = '\0';
        snprintf(cmd, sizeof(cmd), "\"%s\" --wait %lu --from \"%s\" --to \"%s\" --run \"%s\"", runner,
                 (unsigned long) GetCurrentProcessId(), stage, dir, sGameExe);
    }
    /* the updater starts the game again with this environment: a test switch
     * must not install a second time (it would never stop if the release
     * were this same build) */
    SetEnvironmentVariableA("GE_UPDATE_AUTO", NULL);
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    if (!CreateProcessA(runner, cmd, NULL, NULL, FALSE, 0, NULL, sGameDir, &si, &pi))
    {
        DeleteFileA(marker);
        setError(PORT_UPD_FAILED, "can't start the updater (%lu)", (unsigned long) GetLastError());
        return 0;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    setState(PORT_UPD_RESTARTING);
    portConLogf("ge: update: %s runs; the game closes for the swap to %s\n", UPD_UPDATER, tag);
    return 1;
}

void portUpdateTick(void)
{
    static int toldResult, toldNew;
    PortUpdateInfo u;

    if (!sStarted || sOff) return;
    if (!toldResult)
    {   /* the game just came back from an update (or from a failed one) */
        char marker[MAX_PATH], from[48] = "", want[32] = "";
        FILE *f;
        toldResult = 1;
        inGame(marker, sizeof(marker), UPD_MARKER);
        f = fopen(marker, "r");
        if (f != NULL)
        {
            char line[64];
            if (fgets(line, sizeof(line), f)) { line[strcspn(line, "\r\n")] = '\0'; snprintf(from, sizeof(from), "%s", line); }
            if (fgets(line, sizeof(line), f)) { line[strcspn(line, "\r\n")] = '\0'; snprintf(want, sizeof(want), "%s", line); }
            fclose(f);
            DeleteFileA(marker);
            {
                char dir[MAX_PATH];
                inGame(dir, sizeof(dir), UPD_DIR);
                removeTree(dir);   /* the staged copy, the updater's copy */
            }
            if (strcmp(portVersionString(), want) == 0)
            {
                char text[128];
                snprintf(text, sizeof(text), "GoldeneyeMP is now %s (was %s).", want, from);
                portOverlayToast("MISSION ACCOMPLISHED", text, PORT_OVERLAY_TOP_RIGHT, 7.0f);
                portConLogf("ge: update: now %s (was %s)\n", want, from);
            }
            else
            {
                snprintf(sFailedTag, sizeof(sFailedTag), "%s", want);
                portOverlayToast("UPDATE FAILED", "The game is unchanged. Data/Logs/updater.log says why.", PORT_OVERLAY_TOP_RIGHT, 9.0f);
                portConLogf("ge: update: still %s after an update to %s - see Data/Logs/updater.log\n", portVersionLabel(), want);
            }
        }
    }
    portUpdateGet(&u);
    if ((portVideoUpdateAlpha() != 0) != (u.alpha != 0)
        && (u.state == PORT_UPD_UPTODATE || u.state == PORT_UPD_AVAILABLE || u.state == PORT_UPD_CHECK_FAILED))
    {   /* the channel changed on the UPDATES page: ask again */
        portUpdateCheck();
        return;
    }
    {   /* tests: GE_UPDATE_AUTO=1 installs, 2 also restarts into it */
        const char *a = getenv("GE_UPDATE_AUTO");
        static int autoDone;
        if (a != NULL && (a[0] == '1' || a[0] == '2') && !autoDone && strcmp(u.latest, sFailedTag) != 0)
        {
            if (u.state == PORT_UPD_AVAILABLE)
            {
                portUpdateInstall();
            }
            else if (u.state == PORT_UPD_READY && a[0] == '2')
            {
                static int wait;
                if (++wait > 180 && portUpdateLaunchSwap())   /* a few seconds of the card first */
                {
                    autoDone = 1;
                    portRequestQuit();
                }
            }
        }
    }
    if (!toldNew && u.state == PORT_UPD_AVAILABLE)
    {
        toldNew = 1;
        if (!u.dev && strcmp(u.latest, sFailedTag) != 0)
        {   /* releases announce it; dev builds only show it on the page */
            char text[128];
            snprintf(text, sizeof(text), "GoldeneyeMP %s%s is out. SETTINGS > UPDATES installs it.", u.latest,
                     u.latestRc ? " (alpha)" : "");
            portOverlayToast("NEW ORDERS FROM MI6", text, PORT_OVERLAY_TOP_RIGHT, 9.0f);
        }
    }
}

#else   /* no updater on this platform */

void portUpdateStart(void) {}
void portUpdateCheck(void) {}
void portUpdateInstall(void) {}
void portUpdateCancel(void) {}
int portUpdateLaunchSwap(void) { return 0; }
void portUpdateTick(void) {}
void portUpdateGet(PortUpdateInfo *out)
{
    memset(out, 0, sizeof(*out));
    out->state = PORT_UPD_UNSUPPORTED;
    snprintf(out->current, sizeof(out->current), "%s", portVersionLabel());
    out->dev = portVersionString()[0] == '\0';
    out->alpha = portVideoUpdateAlpha() != 0;
}

#endif
