// Linux calls the launcher needs beyond SDL, the counterpart of plat_win.c: free disk and memory, a rename that
// replaces, HTTPS through the system's libcurl (loaded at run time, so the launcher needs no curl headers to build
// and runs wherever libcurl.so.4 is), build tools in a process group of their own that ends with the launcher, and
// starting the game in a session of its own so that it outlives the launcher.
#define _GNU_SOURCE   // pipe2
#include "launcher.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

// ---- the build tools' process groups
//
// Windows puts every build tool in a job that ends them when the launcher's last handle to it closes. Here each tool
// the launcher starts (plat_run_piped) leads a process group of its own, which its children (Ninja, clang) join; the
// launcher ends those groups when it exits normally or on SIGINT, SIGTERM or SIGHUP. Killed with SIGKILL it cannot:
// then the tool itself gets SIGKILL from the kernel (PR_SET_PDEATHSIG), and Ninja, writing into the pipe nobody reads
// any more, ends on SIGPIPE at its next line, leaving the compiles already running to finish on their own.

#define MAX_GROUPS 8
static volatile pid_t g_groups[MAX_GROUPS];

static void end_groups(void) {
    for (int i = 0; i < MAX_GROUPS; i++)
        if (g_groups[i] > 0) kill(-g_groups[i], SIGKILL);
}

static void on_signal(int sig) {
    end_groups();
    signal(sig, SIG_DFL);
    raise(sig);
}

void plat_init(void) {
    atexit(end_groups);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGHUP, on_signal);
    // A pipe whose reader has gone must fail a write, not end the launcher.
    signal(SIGPIPE, SIG_IGN);
}

static void track(pid_t pgid, int add) {
    for (int i = 0; i < MAX_GROUPS; i++)
        if (add ? g_groups[i] == 0 : g_groups[i] == pgid) {
            g_groups[i] = add ? pgid : 0;
            return;
        }
}

// ---- disk, memory, files

uint64_t plat_free_disk(const char *path) {
    struct statvfs st;
    return statvfs(path, &st) ? 0 : (uint64_t)st.f_bavail * (uint64_t)st.f_frsize;
}

// A /proc/meminfo field in bytes (the file counts kB).
static uint64_t meminfo(const char *field) {
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return 0;
    char line[256];
    size_t n = strlen(field);
    uint64_t kb = 0;
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, field, n) && line[n] == ':') {
            kb = strtoull(line + n + 1, NULL, 10);
            break;
        }
    fclose(f);
    return kb * 1024;
}

// MemAvailable: what the kernel estimates can be had without swapping, page cache included, the counterpart of
// Windows' ullAvailPhys.
uint64_t plat_avail_memory(void) { return meminfo("MemAvailable"); }

uint64_t plat_total_memory(void) { return meminfo("MemTotal"); }

// The game's DLSS on Linux loads libnvidia-ngx.so.1 and NVIDIA's libnvidia-ngx-dlss.so.<version> (runtime/vk_dlss.c);
// the launcher does not download the latter yet, so it offers no DLSS here and the game upscales with FSR.
int plat_ngx_core(void) { return 0; }

int plat_rename(const char *from, const char *to) { return rename(from, to) ? -1 : 0; }

int plat_make_executable(const char *path) { return chmod(path, 0755) ? -1 : 0; }

FILE *plat_fopen_shared(const char *path, const char *mode) { return fopen(path, mode); }

void plat_open_folder(const char *path) {
    // SDL runs xdg-open, which opens the desktop's file manager on a folder path.
    if (!SDL_OpenURL(path)) launcher_log("cannot open %s: %s", path, SDL_GetError());
}

unsigned long plat_pid(void) { return (unsigned long)getpid(); }

int plat_wait_pid(unsigned long pid, unsigned ms) {
    for (unsigned waited = 0;; waited += 50) {
        if (kill((pid_t)pid, 0) && errno == ESRCH) return 0;
        if (waited >= ms) return -1;
        SDL_Delay(50);
    }
}

// ---- HTTPS through libcurl
//
// The few libcurl calls used, declared here from curl/curl.h, whose option and info numbers are a stable ABI.

typedef void CURL;
struct curl_slist;
typedef int CURLcode;
#define CURLE_OK 0
#define CURL_GLOBAL_DEFAULT 3L
#define CURLOPT_WRITEDATA 10001
#define CURLOPT_URL 10002
#define CURLOPT_USERAGENT 10018
#define CURLOPT_HTTPHEADER 10023
#define CURLOPT_WRITEFUNCTION 20011
#define CURLOPT_LOW_SPEED_LIMIT 19
#define CURLOPT_LOW_SPEED_TIME 20
#define CURLOPT_FOLLOWLOCATION 52
#define CURLOPT_CONNECTTIMEOUT 78
#define CURLOPT_NOSIGNAL 99
#define CURLOPT_PROTOCOLS_STR 10318        // libcurl 7.85 and later; older ones refuse it and the URL check stands
#define CURLOPT_REDIR_PROTOCOLS_STR 10319
#define CURLINFO_RESPONSE_CODE 0x200002
#define CURLINFO_CONTENT_LENGTH_DOWNLOAD_T 0x60000F

static struct {
    int tried, ok;
    CURLcode (*global_init)(long);
    CURL *(*easy_init)(void);
    CURLcode (*easy_setopt)(CURL *, int, ...);
    CURLcode (*easy_perform)(CURL *);
    CURLcode (*easy_getinfo)(CURL *, int, ...);
    void (*easy_cleanup)(CURL *);
    const char *(*easy_strerror)(CURLcode);
    struct curl_slist *(*slist_append)(struct curl_slist *, const char *);
    void (*slist_free_all)(struct curl_slist *);
} curl;

static int load_curl(void) {
    if (curl.tried) return curl.ok;
    curl.tried = 1;
    void *lib = dlopen("libcurl.so.4", RTLD_NOW | RTLD_LOCAL);
    if (!lib) lib = dlopen("libcurl-gnutls.so.4", RTLD_NOW | RTLD_LOCAL);
    if (!lib) return 0;
#define SYM(f, name) (*(void **)&curl.f = dlsym(lib, name))
    curl.ok = SYM(global_init, "curl_global_init") && SYM(easy_init, "curl_easy_init") &&
              SYM(easy_setopt, "curl_easy_setopt") && SYM(easy_perform, "curl_easy_perform") &&
              SYM(easy_getinfo, "curl_easy_getinfo") && SYM(easy_cleanup, "curl_easy_cleanup") &&
              SYM(easy_strerror, "curl_easy_strerror") && SYM(slist_append, "curl_slist_append") &&
              SYM(slist_free_all, "curl_slist_free_all");
#undef SYM
    if (curl.ok) curl.ok = curl.global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
    return curl.ok;
}

typedef struct {
    CURL *h;
    HttpSink sink;
    void *ctx;
    int stopped;
} Transfer;

static size_t on_body(char *p, size_t size, size_t n, void *ud) {
    Transfer *t = ud;
    long code = 0;
    curl.easy_getinfo(t->h, CURLINFO_RESPONSE_CODE, &code);
    if (code != 200) return size * n;   // an error page: read and dropped, the status says what happened
    long long total = -1;
    curl.easy_getinfo(t->h, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &total);
    if (t->sink(t->ctx, p, size * n, total > 0 ? (uint64_t)total : 0)) {
        t->stopped = 1;
        return 0;   // ends the transfer with CURLE_WRITE_ERROR
    }
    return size * n;
}

// The request carries the URL, our User-Agent and Accept, nothing else: no cookies, no credentials (no .netrc), no
// paths. libcurl follows GitHub's redirect from the release asset to its download host, over HTTPS only.
int plat_http_get(const char *url, const char *accept, HttpSink sink, void *ctx, char *err, size_t errcap) {
    if (!load_curl()) {
        snprintf(err, errcap, "the launcher downloads through libcurl, and libcurl.so.4 was not found: install your "
                              "distribution's libcurl package (libcurl4t64 on Ubuntu 24.04 and Linux Mint 22)");
        return -1;
    }
    int https = !strncmp(url, "https://", 8);
    // Plain HTTP only to this machine (a test server); everything else is HTTPS.
    if (!https && strncmp(url, "http://127.0.0.1", 16) && strncmp(url, "http://localhost", 16)) {
        snprintf(err, errcap, "refusing plain HTTP to another machine: %s", url);
        return -1;
    }
    Transfer t = {curl.easy_init(), sink, ctx, 0};
    if (!t.h) {
        snprintf(err, errcap, "curl_easy_init failed");
        return -1;
    }
    char ua[64], hdr[256];
    snprintf(ua, sizeof ua, "Pluckomp-Launcher/%s", PLUCKOMP_VERSION);
    struct curl_slist *headers = NULL;
    if (accept) {
        snprintf(hdr, sizeof hdr, "Accept: %s", accept);
        headers = curl.slist_append(NULL, hdr);
    }
    curl.easy_setopt(t.h, CURLOPT_URL, url);
    curl.easy_setopt(t.h, CURLOPT_USERAGENT, ua);
    if (headers) curl.easy_setopt(t.h, CURLOPT_HTTPHEADER, headers);
    curl.easy_setopt(t.h, CURLOPT_NOSIGNAL, 1L);   // a worker thread: no SIGALRM for name lookups
    curl.easy_setopt(t.h, CURLOPT_FOLLOWLOCATION, 1L);
    curl.easy_setopt(t.h, CURLOPT_PROTOCOLS_STR, https ? "https" : "http,https");
    curl.easy_setopt(t.h, CURLOPT_REDIR_PROTOCOLS_STR, "https");
    // WinHTTP's timeouts in plat_win.c: 15 s to connect; a transfer stalled for a minute fails.
    curl.easy_setopt(t.h, CURLOPT_CONNECTTIMEOUT, 15L);
    curl.easy_setopt(t.h, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl.easy_setopt(t.h, CURLOPT_LOW_SPEED_TIME, 60L);
    curl.easy_setopt(t.h, CURLOPT_WRITEFUNCTION, on_body);
    curl.easy_setopt(t.h, CURLOPT_WRITEDATA, &t);
    CURLcode rc = curl.easy_perform(t.h);
    long code = 0;
    curl.easy_getinfo(t.h, CURLINFO_RESPONSE_CODE, &code);
    int status = (int)code;
    if (t.stopped) {
        snprintf(err, errcap, "the download was stopped");
        status = -1;
    } else if (rc != CURLE_OK && (code == 200 || code == 0)) {
        snprintf(err, errcap, "the request failed: %s", curl.easy_strerror(rc));
        status = -1;
    }
    if (headers) curl.slist_free_all(headers);
    curl.easy_cleanup(t.h);
    return status;
}

// ---- processes

// The child's half of a fork, before exec: only calls that are safe in a forked copy of a threaded process.
static void child_exec(const char *exe, char *const *argv, const char *cwd, char *const *envp) {
    if (cwd && chdir(cwd)) _exit(127);
    signal(SIGPIPE, SIG_DFL);
    signal(SIGINT, SIG_DFL);
    signal(SIGTERM, SIG_DFL);
    signal(SIGHUP, SIG_DFL);
    // SDL blocks these and more in the threads it makes, and tasks.c forks on one. The mask would outlast execve, and
    // the game would ignore SIGTERM. Only now, so that on_signal cannot run in the child.
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);
    execve(exe, argv, envp ? envp : environ);
    _exit(127);
}

int plat_spawn_detached(const char *exe, const char *const *args, const char *cwd, int wait, long long *exit_code) {
    const char *argv[64];
    int n = 0;
    argv[n++] = exe;
    for (int i = 0; args && args[i] && n < 63; i++) argv[n++] = args[i];
    argv[n] = NULL;
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        setsid();   // a session of its own: the game outlives the launcher and its signals
        child_exec(exe, (char *const *)argv, cwd, NULL);
    }
    if (!wait) return 0;
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
    }
    long long code = WIFEXITED(st) ? WEXITSTATUS(st) : WIFSIGNALED(st) ? 128 + WTERMSIG(st) : -1;
    if (WIFEXITED(st) && WEXITSTATUS(st) == 127) {
        // execve failed: the file is not there or not executable. The game itself does not exit with 127.
        if (access(exe, X_OK)) return -1;
    }
    if (WIFSIGNALED(st)) launcher_log("%s ended on signal %d", exe, WTERMSIG(st));
    if (exit_code) *exit_code = code;
    return 0;
}

struct PlatProc {
    pid_t pid;
    int out;
};

static int env_overridden(const char *entry, const char *const *env) {
    for (int i = 0; env && env[i]; i++) {
        const char *eq = strchr(env[i], '=');
        size_t n = eq ? (size_t)(eq - env[i]) : strlen(env[i]);
        if (!strncmp(entry, env[i], n) && entry[n] == '=') return 1;
    }
    return 0;
}

PlatProc *plat_run_piped(const char *const *argv, const char *cwd, const char *const *env, char *err, size_t errcap) {
    if (access(argv[0], X_OK)) {
        snprintf(err, errcap, "%s: %s", argv[0], strerror(errno));
        return NULL;
    }
    // Our environment with the entries env names replaced, made before the fork.
    size_t ne = 0, nx = 0;
    while (environ[ne]) ne++;
    while (env && env[nx]) nx++;
    char **envp = malloc(sizeof(char *) * (ne + nx + 1)), **w = envp;
    for (size_t i = 0; i < ne; i++)
        if (!env_overridden(environ[i], env)) *w++ = environ[i];
    for (size_t i = 0; i < nx; i++) *w++ = (char *)env[i];
    *w = NULL;
    int fds[2];
    if (pipe2(fds, O_CLOEXEC)) {
        snprintf(err, errcap, "pipe failed: %s", strerror(errno));
        free(envp);
        return NULL;
    }
    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid < 0) {
        snprintf(err, errcap, "fork failed: %s", strerror(errno));
        close(fds[0]);
        close(fds[1]);
        free(envp);
        return NULL;
    }
    if (pid == 0) {
        setpgid(0, 0);
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != parent) _exit(127);   // the launcher ended before the line above took effect
        int nul = open("/dev/null", O_RDONLY);
        if (nul >= 0) dup2(nul, 0);
        dup2(fds[1], 1);
        dup2(fds[1], 2);
        child_exec(argv[0], (char *const *)argv, cwd, envp);
    }
    setpgid(pid, pid);   // also here, so the group exists before the launcher could end it
    track(pid, 1);
    free(envp);
    close(fds[1]);   // only the child holds the write end now, so the pipe ends when it and its children do
    fcntl(fds[0], F_SETFL, fcntl(fds[0], F_GETFL) | O_NONBLOCK);
    PlatProc *p = malloc(sizeof *p);
    p->pid = pid;
    p->out = fds[0];
    return p;
}

long plat_proc_read(PlatProc *p, char *buf, size_t cap) {
    ssize_t got = read(p->out, buf, cap);
    if (got > 0) return (long)got;
    if (got == 0) return -1;   // every writer has exited
    return errno == EAGAIN || errno == EINTR ? 0 : -1;
}

long long plat_proc_wait(PlatProc *p) {
    int st = 0;
    while (waitpid(p->pid, &st, 0) < 0 && errno == EINTR) {
    }
    // Anything the tool left running in its group ends with it, as Windows' job would end it with the launcher.
    kill(-p->pid, SIGKILL);
    track(p->pid, 0);
    close(p->out);
    free(p);
    if (WIFEXITED(st)) return WEXITSTATUS(st);
    return WIFSIGNALED(st) ? 128 + WTERMSIG(st) : -1;
}
