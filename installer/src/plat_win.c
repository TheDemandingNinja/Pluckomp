// Windows calls the launcher needs beyond SDL: free disk and memory, a rename that replaces, HTTPS through WinHTTP
// (the system's TLS), a job object so the build tools end with the launcher, and starting the game outside that job.
#include "launcher.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <winhttp.h>
#include <share.h>

static wchar_t *wide(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = SDL_malloc(sizeof(wchar_t) * (size_t)(n > 0 ? n : 1));
    if (n <= 0 || !MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n)) w[0] = 0;
    return w;
}

static HANDLE g_job;

// Every child the launcher starts through plat_run_piped (Python, Ninja, clang) is in this job, and the job ends them when the
// launcher's last handle to it closes, that is when the launcher exits or is killed: a stopped install stops.
void plat_init(void) {
    g_job = CreateJobObjectW(NULL, NULL);
    if (!g_job) return;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info = {0};
    info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_BREAKAWAY_OK;
    SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &info, sizeof info);
    AssignProcessToJobObject(g_job, GetCurrentProcess());
}

uint64_t plat_free_disk(const char *path) {
    wchar_t *w = wide(path);
    ULARGE_INTEGER avail = {0};
    if (!GetDiskFreeSpaceExW(w, &avail, NULL, NULL)) avail.QuadPart = 0;
    SDL_free(w);
    return avail.QuadPart;
}

uint64_t plat_avail_memory(void) {
    MEMORYSTATUSEX st = {.dwLength = sizeof st};
    return GlobalMemoryStatusEx(&st) ? st.ullAvailPhys : 0;
}

uint64_t plat_total_memory(void) {
    MEMORYSTATUSEX st = {.dwLength = sizeof st};
    return GlobalMemoryStatusEx(&st) ? st.ullTotalPhys : 0;
}

// The key and value runtime/vk_dlss.c reads to load the driver's NGX core: NVIDIA's driver writes them, so without them
// DLSS cannot run and there is nothing to ask the player.
int plat_ngx_core(void) {
    wchar_t path[MAX_PATH];
    DWORD size = sizeof path;
    return RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\NVIDIA Corporation\\Global\\NGXCore", L"FullPath",
                        RRF_RT_REG_SZ, NULL, path, &size) == ERROR_SUCCESS && path[0];
}

int plat_rename(const char *from, const char *to) {
    wchar_t *a = wide(from), *b = wide(to);
    BOOL ok = MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    SDL_free(a);
    SDL_free(b);
    return ok ? 0 : -1;
}

// Windows has no executable bit: a copied program runs as it is.
int plat_make_executable(const char *path) {
    (void)path;
    return 0;
}

static void win_error(char *err, size_t cap, const char *what) {
    DWORD e = GetLastError();
    char msg[256] = "";
    FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, GetModuleHandleA("winhttp.dll"), e, 0, msg,
                   sizeof msg, NULL);
    if (!msg[0])
        FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, e, 0, msg, sizeof msg, NULL);
    for (char *p = msg; *p; p++)
        if (*p == '\r' || *p == '\n') *p = ' ';
    snprintf(err, cap, "%s failed: error %lu %s", what, (unsigned long)e, msg);
}

// The request carries the URL, our User-Agent and Accept, nothing else: no cookies, no credentials, no paths.
int plat_http_get(const char *url, const char *accept, HttpSink sink, void *ctx, char *err, size_t errcap) {
    int status = -1;
    wchar_t *wurl = wide(url);
    URL_COMPONENTS uc = {.dwStructSize = sizeof uc};
    wchar_t host[256], path[2048];
    uc.lpszHostName = host, uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path, uc.dwUrlPathLength = 2048;
    wchar_t extra[1024];
    uc.lpszExtraInfo = extra, uc.dwExtraInfoLength = 1024;
    HINTERNET ses = NULL, con = NULL, req = NULL;
    if (!WinHttpCrackUrl(wurl, 0, 0, &uc)) {
        win_error(err, errcap, "parsing the URL");
        goto out;
    }
    int https = uc.nScheme == INTERNET_SCHEME_HTTPS;
    // Plain HTTP only to this machine (a test server); everything else is HTTPS.
    if (!https && wcscmp(host, L"127.0.0.1") && wcscmp(host, L"localhost")) {
        snprintf(err, errcap, "refusing plain HTTP to another machine: %s", url);
        goto out;
    }
    wchar_t ua[64];
    swprintf(ua, 64, L"Pluckomp-Launcher/%hs", PLUCKOMP_VERSION);
    ses = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) {
        win_error(err, errcap, "WinHttpOpen");
        goto out;
    }
    WinHttpSetTimeouts(ses, 15000, 15000, 30000, 60000);
    con = WinHttpConnect(ses, host, uc.nPort, 0);
    wchar_t full[3072];
    swprintf(full, 3072, L"%ls%ls", path, extra);
    req = con ? WinHttpOpenRequest(con, L"GET", full, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                   https ? WINHTTP_FLAG_SECURE : 0)
              : NULL;
    if (!req) {
        win_error(err, errcap, "opening the request");
        goto out;
    }
    DWORD no_cookies = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    WinHttpSetOption(req, WINHTTP_OPTION_DISABLE_FEATURE, &no_cookies, sizeof no_cookies);
    wchar_t headers[256] = L"";
    if (accept) swprintf(headers, 256, L"Accept: %hs\r\n", accept);
    if (!WinHttpSendRequest(req, headers[0] ? headers : WINHTTP_NO_ADDITIONAL_HEADERS, (DWORD)-1L,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req, NULL)) {
        win_error(err, errcap, "the request");
        goto out;
    }
    DWORD code = 0, size = sizeof code;
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code,
                        &size, WINHTTP_NO_HEADER_INDEX);
    wchar_t lenbuf[32];
    DWORD lensz = sizeof lenbuf;
    uint64_t total = 0;
    if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lenbuf, &lensz,
                            WINHTTP_NO_HEADER_INDEX))
        total = wcstoull(lenbuf, NULL, 10);
    status = (int)code;
    if (code != 200) goto out;
    static char chunk[1 << 16];
    for (;;) {
        DWORD got = 0;
        if (!WinHttpReadData(req, chunk, sizeof chunk, &got)) {
            win_error(err, errcap, "reading the download");
            status = -1;
            break;
        }
        if (!got) break;
        if (sink(ctx, chunk, got, total)) {
            snprintf(err, errcap, "the download was stopped");
            status = -1;
            break;
        }
    }
out:
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    if (ses) WinHttpCloseHandle(ses);
    SDL_free(wurl);
    return status;
}

static void quote_arg(wchar_t *cmd, size_t cap, const char *arg) {
    wchar_t *w = wide(arg);
    size_t n = wcslen(cmd);
    if (n && n + 1 < cap) cmd[n++] = L' ';
    if (n + 1 < cap) cmd[n++] = L'"';
    int slashes = 0;
    for (wchar_t *p = w; *p && n + 4 < cap; p++) {
        if (*p == L'\\') {
            slashes++;
            cmd[n++] = *p;
            continue;
        }
        if (*p == L'"') {
            for (int i = 0; i <= slashes && n + 2 < cap; i++) cmd[n++] = L'\\';
        }
        slashes = 0;
        cmd[n++] = *p;
    }
    for (int i = 0; i < slashes && n + 2 < cap; i++) cmd[n++] = L'\\';
    if (n + 1 < cap) cmd[n++] = L'"';
    cmd[n] = 0;
    SDL_free(w);
}

int plat_spawn_detached(const char *exe, const char *const *args, const char *cwd, int wait, long long *exit_code) {
    static wchar_t cmd[32768];
    cmd[0] = 0;
    quote_arg(cmd, 32768, exe);
    for (int i = 0; args && args[i]; i++) quote_arg(cmd, 32768, args[i]);
    wchar_t *wexe = wide(exe), *wcwd = cwd ? wide(cwd) : NULL;
    STARTUPINFOW si = {.cb = sizeof si};
    PROCESS_INFORMATION pi;
    BOOL ok = CreateProcessW(wexe, cmd, NULL, NULL, FALSE, CREATE_BREAKAWAY_FROM_JOB | CREATE_NEW_PROCESS_GROUP, NULL,
                             wcwd, &si, &pi);
    if (!ok)   // not in a job, or the job forbids breaking away: start it plainly
        ok = CreateProcessW(wexe, cmd, NULL, NULL, FALSE, CREATE_NEW_PROCESS_GROUP, NULL, wcwd, &si, &pi);
    SDL_free(wexe);
    SDL_free(wcwd);
    if (!ok) return -1;
    if (wait) {
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(pi.hProcess, &code);
        if (exit_code) *exit_code = (long long)code;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}

struct PlatProc {
    HANDLE proc, out;
};

static int env_overridden(const wchar_t *entry, const char *const *env) {
    for (int i = 0; env && env[i]; i++) {
        const char *eq = strchr(env[i], '=');
        size_t n = eq ? (size_t)(eq - env[i]) : strlen(env[i]);
        size_t k = 0;
        while (k < n && entry[k] && towupper(entry[k]) == (wchar_t)toupper((unsigned char)env[i][k])) k++;
        if (k == n && entry[n] == L'=') return 1;
    }
    return 0;
}

// Our environment block with the entries env names replaced.
static wchar_t *env_block(const char *const *env) {
    wchar_t *base = GetEnvironmentStringsW();
    size_t cap = 0;
    for (const wchar_t *e = base; *e; e += wcslen(e) + 1) cap += wcslen(e) + 1;
    wchar_t *extra[16] = {0};
    int ne = 0;
    for (int i = 0; env && env[i] && ne < 16; i++) {
        extra[ne] = wide(env[i]);
        cap += wcslen(extra[ne++]) + 1;
    }
    wchar_t *blk = SDL_malloc(sizeof(wchar_t) * (cap + 1)), *w = blk;
    for (const wchar_t *e = base; *e; e += wcslen(e) + 1) {
        if (env_overridden(e, env)) continue;
        size_t n = wcslen(e) + 1;
        memcpy(w, e, n * sizeof(wchar_t));
        w += n;
    }
    for (int i = 0; i < ne; i++) {
        size_t n = wcslen(extra[i]) + 1;
        memcpy(w, extra[i], n * sizeof(wchar_t));
        w += n;
        SDL_free(extra[i]);
    }
    *w = 0;
    FreeEnvironmentStringsW(base);
    return blk;
}

// SDL_CreateProcess starts a console program from our GUI process with a console window of its own; CREATE_NO_WINDOW
// gives it a console without one, and Ninja and clang, started by it, inherit that console instead of opening theirs.
PlatProc *plat_run_piped(const char *const *argv, const char *cwd, const char *const *env, char *err, size_t errcap) {
    static wchar_t cmd[32768];
    cmd[0] = 0;
    for (int i = 0; argv[i]; i++) quote_arg(cmd, 32768, argv[i]);
    SECURITY_ATTRIBUTES sa = {.nLength = sizeof sa, .bInheritHandle = TRUE};
    HANDLE rd = NULL, wr = NULL;
    if (!CreatePipe(&rd, &wr, &sa, 0)) {
        snprintf(err, errcap, "CreatePipe failed (%lu)", GetLastError());
        return NULL;
    }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    STARTUPINFOW si = {.cb = sizeof si, .dwFlags = STARTF_USESTDHANDLES, .hStdInput = nul, .hStdOutput = wr,
                       .hStdError = wr};
    PROCESS_INFORMATION pi;
    wchar_t *wexe = wide(argv[0]), *wcwd = cwd ? wide(cwd) : NULL, *blk = env_block(env);
    BOOL ok = CreateProcessW(wexe, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, blk, wcwd, &si,
                             &pi);
    DWORD e = GetLastError();
    SDL_free(wexe);
    SDL_free(wcwd);
    SDL_free(blk);
    CloseHandle(wr);   // only the child holds the write end now, so the pipe ends when it does
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) {
        CloseHandle(rd);
        snprintf(err, errcap, "CreateProcess failed (%lu)", e);
        return NULL;
    }
    CloseHandle(pi.hThread);
    PlatProc *p = SDL_malloc(sizeof *p);
    p->proc = pi.hProcess;
    p->out = rd;
    return p;
}

long plat_proc_read(PlatProc *p, char *buf, size_t cap) {
    DWORD avail = 0, got = 0;
    if (!PeekNamedPipe(p->out, NULL, 0, NULL, &avail, NULL)) return -1;   // broken: every writer has exited
    if (!avail) return 0;
    if (!ReadFile(p->out, buf, avail < cap ? avail : (DWORD)cap, &got, NULL)) return -1;
    return (long)got;
}

long long plat_proc_wait(PlatProc *p) {
    WaitForSingleObject(p->proc, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(p->proc, &code);
    CloseHandle(p->proc);
    CloseHandle(p->out);
    SDL_free(p);
    return (long long)code;
}

void plat_open_folder(const char *path) {
    wchar_t *w = wide(path);
    ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL);
    SDL_free(w);
}

unsigned long plat_pid(void) { return GetCurrentProcessId(); }

int plat_wait_pid(unsigned long pid, unsigned ms) {
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)pid);
    if (!h) return 0;   // already gone
    DWORD r = WaitForSingleObject(h, ms);
    CloseHandle(h);
    return r == WAIT_OBJECT_0 ? 0 : -1;
}

FILE *plat_fopen_shared(const char *path, const char *mode) {
    wchar_t *w = wide(path), *m = wide(mode);
    FILE *f = _wfsopen(w, m, _SH_DENYNO);
    SDL_free(w);
    SDL_free(m);
    return f;
}
