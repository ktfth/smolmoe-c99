#if !defined(_WIN32)
#  define _POSIX_C_SOURCE 200809L
#  define _DEFAULT_SOURCE 1
#  define _DARWIN_C_SOURCE 1
#  define _FILE_OFFSET_BITS 64
#endif

#include "platform.h"
#include "util.h"

#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <shellapi.h>
#  include <psapi.h>
#  include <io.h>
#  include <fcntl.h>
#else
#  include <fcntl.h>
#  include <sys/mman.h>
#  if !defined(__wasm__)
#    include <pthread.h>
#    include <sys/resource.h>
#  endif
#  include <sys/stat.h>
#  include <time.h>
#  include <unistd.h>
#  if defined(__APPLE__)
#    include <mach-o/dyld.h>
#    include <sys/sysctl.h>
#  endif
#endif

#define PATH_CAPACITY 4096

/* Removes a trailing "\n" or "\r\n"; returns the new length. */
static int strip_line_end(char *buf, size_t n) {
    while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = 0;
    return (int)n;
}

/* Length of buf[0..n) without a trailing incomplete UTF-8 sequence. */
static size_t utf8_complete(const char *buf, size_t n) {
    size_t back;
    for (back = 1; back <= 3 && back <= n; ++back) {
        unsigned char c = (unsigned char)buf[n - back];
        size_t need;
        if ((c & 0xc0) == 0x80) continue;
        need = (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : (c & 0xf8) == 0xf0 ? 4 : 1;
        return back < need ? n - back : n;
    }
    return n;
}

/* An overlong line is cut at a character boundary and the rest of it is
 * discarded, so it never turns into extra messages. */
static int read_stream_line(char *buf, size_t cap, int *truncated) {
    size_t n;
    *truncated = 0;
    if (!fgets(buf, (int)cap, stdin)) return -1;
    n = strlen(buf);
    if (n && buf[n - 1] != '\n' && !feof(stdin)) {
        int ch;
        *truncated = 1;
        while ((ch = getchar()) != EOF && ch != '\n') {}
        n = utf8_complete(buf, n);
        buf[n] = 0;
    }
    return strip_line_end(buf, n);
}

#if defined(_WIN32)

static wchar_t *widen(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    wchar_t *w;
    if (n <= 0) die("not valid UTF-8: %s", s);
    w = (wchar_t *)malloc((size_t)n * sizeof(*w));
    if (!w) die("allocation failed");
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n);
    return w;
}

static char *narrow(const wchar_t *w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s;
    if (n <= 0) die("cannot convert command line to UTF-8");
    s = (char *)malloc((size_t)n);
    if (!s) die("allocation failed");
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
    return s;
}

/* System message in UTF-8, written into buf (the ANSI API would use the local
 * code page). The buffer belongs to the caller, so two threads can fail at once. */
static void win_error(char *buf, size_t buflen) {
    wchar_t wide[256];
    char *text;
    int len;
    DWORD n;
    if (!buflen) return;
    buf[0] = 0;
    if (buflen > 2147483647u) buflen = 2147483647u;
    n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, GetLastError(), 0, wide,
                       (DWORD)(sizeof(wide) / sizeof(*wide)), NULL);
    if (!n) {
        snprintf(buf, buflen, "unknown Windows error");
        return;
    }
    len = WideCharToMultiByte(CP_UTF8, 0, wide, (int)n, buf, (int)buflen - 1, NULL, NULL);
    if (len <= 0) {
        snprintf(buf, buflen, "unknown Windows error");
        return;
    }
    buf[len] = 0;
    text = trim(buf);
    if (text != buf) memmove(buf, text, strlen(text) + 1);
}

int try_map_file(const char *path, MappedFile *m, char *err, size_t errlen) {
    wchar_t *w = widen(path);
    HANDLE file = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    LARGE_INTEGER size;
    HANDLE mapping = NULL;
    void *view = NULL;
    char detail[512];
    free(w);
    memset(m, 0, sizeof(*m));
    if (file == INVALID_HANDLE_VALUE) {
        win_error(detail, sizeof(detail));
        snprintf(err, errlen, "cannot open %s: %s", path, detail);
        return 0;
    }
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0) snprintf(err, errlen, "empty or unreadable file: %s", path);
    else if ((uint64_t)size.QuadPart > (uint64_t)SIZE_MAX)
        snprintf(err, errlen, "file too large to map on this platform: %s", path);
    else if (!(mapping = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL))) {
        win_error(detail, sizeof(detail));
        snprintf(err, errlen, "cannot map %s: %s", path, detail);
    } else if (!(view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0))) {
        win_error(detail, sizeof(detail));
        snprintf(err, errlen, "cannot map view of %s: %s", path, detail);
    }
    if (!view) {
        if (mapping) CloseHandle(mapping);
        CloseHandle(file);
        return 0;
    }
    m->data = (const unsigned char *)view;
    m->size = (uint64_t)size.QuadPart;
    {
        BY_HANDLE_FILE_INFORMATION info;
        if (GetFileInformationByHandle(file, &info)) {
            m->stamp[0] = info.dwVolumeSerialNumber;
            m->stamp[1] = (uint64_t)info.nFileIndexHigh << 32 | info.nFileIndexLow;
            m->stamp[2] = m->size;
            m->stamp[3] = (uint64_t)info.ftLastWriteTime.dwHighDateTime << 32 | info.ftLastWriteTime.dwLowDateTime;
        }
    }
    m->handle[0] = view;
    m->handle[1] = mapping;
    m->handle[2] = file;
    return 1;
}

int read_file_tail(const char *path, size_t max, FileTail *out, char *err, size_t errlen) {
    wchar_t *w = widen(path);
    /* Shared with everyone: a log is usually open for writing in the program it is about. */
    HANDLE file = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    LARGE_INTEGER size, at;
    DWORD got = 0;
    int ok = 0;
    free(w);
    memset(out, 0, sizeof(*out));
    if (file == INVALID_HANDLE_VALUE) {
        win_error(err, errlen);
        return 0;
    }
    if (GetFileType(file) != FILE_TYPE_DISK || !GetFileSizeEx(file, &size)) {
        snprintf(err, errlen, "não é um arquivo comum");
        CloseHandle(file);
        return 0;
    }
    out->size = (uint64_t)size.QuadPart;
    out->n = out->size > max ? max : (size_t)out->size;
    out->cut = out->size > max;
    at.QuadPart = (LONGLONG)((out->size - out->n) & ~(uint64_t)1);
    out->n = (size_t)(out->size - (uint64_t)at.QuadPart); /* one more byte when the start was odd */
    out->cut = at.QuadPart > 0;
    out->data = (unsigned char *)malloc(out->n + 1);
    if (!out->data) snprintf(err, errlen, "sem memória");
    else if ((out->cut && (!ReadFile(file, out->head, sizeof(out->head), &got, NULL) || got != sizeof(out->head))) ||
             !SetFilePointerEx(file, at, NULL, FILE_BEGIN) || !ReadFile(file, out->data, (DWORD)out->n, &got, NULL))
        win_error(err, errlen);
    else ok = 1;
    CloseHandle(file);
    out->n = got; /* it may have shrunk since */
    if (!ok) free(out->data), out->data = NULL;
    return ok;
}

int replace_file(const char *from, const char *to) {
    wchar_t *wf = widen(from), *wt = widen(to);
    BOOL ok = MoveFileExW(wf, wt, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    free(wf);
    free(wt);
    return ok != 0;
}

/* PrefetchVirtualMemory exists from Windows 8; looked up at run time so the
 * program still starts on Windows 7, where prefetch_range does nothing. */
typedef struct PrefetchEntry {
    PVOID address;
    SIZE_T bytes;
} PrefetchEntry;
typedef BOOL(WINAPI *PrefetchFn)(HANDLE, ULONG_PTR, PrefetchEntry *, ULONG);

static PrefetchFn prefetch;
static INIT_ONCE prefetch_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK find_prefetch(PINIT_ONCE once, PVOID arg, PVOID *ctx) {
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    FARPROC found = kernel ? GetProcAddress(kernel, "PrefetchVirtualMemory") : NULL;
    (void)once;
    (void)arg;
    (void)ctx;
    memcpy(&prefetch, &found, sizeof(prefetch));
    return TRUE;
}

/* Expert prefetch calls this from worker threads: the lookup runs once, and
 * InitOnceExecuteOnce publishes it to every thread. */
void prefetch_range(const void *p, size_t n) {
    PrefetchEntry entry;
    if (!p || !n) return;
    InitOnceExecuteOnce(&prefetch_once, find_prefetch, NULL, NULL);
    if (!prefetch) return;
    entry.address = (PVOID)p;
    entry.bytes = n;
    prefetch(GetCurrentProcess(), 1, &entry, 0);
}

/* On pages that are not locked, VirtualUnlock removes them from the working
 * set and fails with ERROR_NOT_LOCKED, which is the documented intent here. */
void release_range(const void *p, size_t n) {
    if (p && n) VirtualUnlock((LPVOID)p, n);
}

void unmap_file(MappedFile *m) {
    if (m->handle[0]) UnmapViewOfFile(m->handle[0]);
    if (m->handle[1]) CloseHandle((HANDLE)m->handle[1]);
    if (m->handle[2]) CloseHandle((HANDLE)m->handle[2]);
    memset(m, 0, sizeof(*m));
}

FILE *open_file(const char *path, const char *mode) {
    wchar_t *wp = widen(path), *wm = widen(mode);
    FILE *f = _wfopen(wp, wm);
    free(wp);
    free(wm);
    return f;
}

void machine_name(char *out, size_t cap) {
    wchar_t wide[256];
    DWORD n = 256;
    out[0] = 0;
    if (cap && GetComputerNameExW(ComputerNameDnsHostname, wide, &n) && n &&
        WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, (int)cap, NULL, NULL) > 0)
        return;
    snprintf(out, cap, "esta máquina");
}

/* The wide variable, so a value like "produção" arrives in UTF-8 and not in the ANSI code page getenv uses. A value
 * of any length is read whole (a buffer too small is left untouched by the API, which returns the size it needs),
 * converted, then cut to cap without splitting a UTF-8 sequence. */
int env_utf8(const char *name, char *out, size_t cap) {
    wchar_t *wn = widen(name), *value = NULL;
    char *utf8;
    DWORD size = 0, n;
    int bytes, cut;
    size_t keep;
    if (!cap) {
        free(wn);
        return 0;
    }
    out[0] = 0;
    for (;;) {
        SetLastError(0);
        n = GetEnvironmentVariableW(wn, value, size);
        if (n == 0) {
            int absent = GetLastError() == ERROR_ENVVAR_NOT_FOUND;
            free(wn);
            free(value);
            return !absent; /* present and empty, or absent */
        }
        if (n < size) break; /* read whole: n characters, without the terminator */
        free(value);
        size = n; /* the size it needs, terminator included; it may grow again before the next call */
        value = (wchar_t *)malloc((size_t)size * sizeof(*value));
        if (!value) die("allocation failed");
    }
    free(wn);
    bytes = WideCharToMultiByte(CP_UTF8, 0, value, -1, NULL, 0, NULL, NULL);
    utf8 = bytes > 0 ? (char *)malloc((size_t)bytes) : NULL;
    cut = !utf8; /* not converted: the caller gets nothing, which is not the value */
    if (utf8 && WideCharToMultiByte(CP_UTF8, 0, value, -1, utf8, bytes, NULL, NULL) > 0) {
        keep = strlen(utf8);
        if (keep >= cap) {
            cut = 1;
            keep = cap - 1;
            while (keep && ((unsigned char)utf8[keep] & 0xC0) == 0x80) --keep; /* never split a sequence */
        }
        memcpy(out, utf8, keep);
        out[keep] = 0;
    }
    free(utf8);
    free(value);
    return cut ? 2 : 1;
}

static int file_identity(const char *path, BY_HANDLE_FILE_INFORMATION *info) {
    wchar_t *w = widen(path);
    HANDLE h = CreateFileW(w, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    int ok;
    free(w);
    if (h == INVALID_HANDLE_VALUE) return 0;
    ok = GetFileInformationByHandle(h, info) != 0;
    CloseHandle(h);
    return ok;
}

int same_file(const char *a, const char *b) {
    BY_HANDLE_FILE_INFORMATION x, y;
    if (!a || !b) return 0;
    if (!strcmp(a, b)) return 1;
    return file_identity(a, &x) && file_identity(b, &y) &&
           x.dwVolumeSerialNumber == y.dwVolumeSerialNumber &&
           x.nFileIndexHigh == y.nFileIndexHigh && x.nFileIndexLow == y.nFileIndexLow;
}

const char *self_executable_path(void) {
    static char *path;
    wchar_t buf[PATH_CAPACITY];
    DWORD n;
    if (path) return path;
    n = GetModuleFileNameW(NULL, buf, PATH_CAPACITY);
    if (!n || n >= PATH_CAPACITY) return NULL;
    path = narrow(buf);
    return path;
}

void make_executable(const char *path) {
    (void)path;
}

double now_seconds(void) {
    static LARGE_INTEGER frequency;
    LARGE_INTEGER counter;
    if (!frequency.QuadPart && !QueryPerformanceFrequency(&frequency)) die("no performance counter");
    QueryPerformanceCounter(&counter);
    return (double)counter.QuadPart / (double)frequency.QuadPart;
}

uint64_t rss_peak_bytes(void) {
    PROCESS_MEMORY_COUNTERS counters;
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters))) return 0;
    return (uint64_t)counters.PeakWorkingSetSize;
}

uint32_t cpu_logical_count(void) {
    DWORD n = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    return n ? (uint32_t)n : 1;
}

uint32_t cpu_physical_cores(void) {
    DWORD length = 0, offset = 0;
    unsigned char *buffer;
    uint32_t cores = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, NULL, &length);
    if (!length) return cpu_logical_count();
    buffer = (unsigned char *)malloc(length);
    if (!buffer) return cpu_logical_count();
    if (GetLogicalProcessorInformationEx(RelationProcessorCore,
                                         (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buffer, &length)) {
        while (offset < length) {
            PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX info =
                (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)(buffer + offset);
            if (info->Relationship == RelationProcessorCore) ++cores;
            offset += info->Size;
        }
    }
    free(buffer);
    return cores ? cores : cpu_logical_count();
}

uint64_t physical_memory_bytes(void) {
    MEMORYSTATUSEX s;
    s.dwLength = sizeof(s);
    return GlobalMemoryStatusEx(&s) ? (uint64_t)s.ullTotalPhys : 0;
}


/* Drops one character (both halves of a surrogate pair) from the end. */
static size_t drop_last_char(const wchar_t *w, size_t n) {
    if (n >= 2 && w[n - 1] >= 0xdc00 && w[n - 1] <= 0xdfff && w[n - 2] >= 0xd800 && w[n - 2] <= 0xdbff) return n - 2;
    return n - 1;
}

/* Console input is collected as UTF-16 for the whole line and converted once,
 * so surrogate pairs and CR/LF split across reads stay intact. A line that
 * does not fit is cut at a character boundary and reported as truncated. */
int read_line_utf8(char *buf, size_t cap, int *truncated) {
    static wchar_t *wide;
    static size_t wide_cap;
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode;
    size_t n = 0;
    int newline = 0, bytes;
    if (cap < 8) die("internal error: line buffer too small");
    if (!GetConsoleMode(in, &mode)) return read_stream_line(buf, cap, truncated);
    *truncated = 0;
    if (wide_cap < cap) { /* one UTF-16 unit per output byte is always enough */
        free(wide);
        wide = (wchar_t *)malloc(cap * sizeof(*wide));
        if (!wide) die("allocation failed");
        wide_cap = cap;
    }
    while (!newline) {
        wchar_t chunk[512];
        DWORD got = 0, k;
        if (!ReadConsoleW(in, chunk, (DWORD)(sizeof(chunk) / sizeof(*chunk)), &got, NULL) || !got) {
            if (!n) return -1;
            break;
        }
        if (!n && chunk[0] == 0x1a) return -1; /* Ctrl+Z */
        for (k = 0; k < got && !newline; ++k) {
            if (chunk[k] == L'\n') newline = 1;
            else if (chunk[k] == L'\r') continue;
            else if (n < wide_cap) wide[n++] = chunk[k];
            else *truncated = 1;
        }
    }
    if (n && wide[n - 1] >= 0xd800 && wide[n - 1] <= 0xdbff) --n; /* dangling high surrogate */
    bytes = n ? WideCharToMultiByte(CP_UTF8, 0, wide, (int)n, NULL, 0, NULL, NULL) : 0;
    if (bytes > (int)cap - 1) { /* shrink proportionally, then character by character */
        n = (size_t)((uint64_t)n * (cap - 1) / (uint64_t)bytes);
        if (n && wide[n - 1] >= 0xd800 && wide[n - 1] <= 0xdbff) --n;
        *truncated = 1;
    }
    for (;;) {
        if (!n) { buf[0] = 0; return 0; }
        bytes = WideCharToMultiByte(CP_UTF8, 0, wide, (int)n, buf, (int)cap - 1, NULL, NULL);
        if (bytes > 0) break;
        n = drop_last_char(wide, n);
        *truncated = 1;
    }
    buf[bytes] = 0;
    return bytes;
}

static UINT original_output_cp;

static void restore_console(void) {
    if (original_output_cp) SetConsoleOutputCP(original_output_cp);
}

unsigned console_original_codepage(void) {
    return original_output_cp != CP_UTF8 ? (unsigned)original_output_cp : 0;
}

static int make_directory_one(const char *path) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    wchar_t *w;
    DWORD attr;
    BOOL ok;
    if (n <= 0) return 0;
    w = (wchar_t *)malloc((size_t)n * sizeof(*w));
    if (!w) return 0;
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, w, n)) {
        free(w);
        return 0;
    }
    ok = CreateDirectoryW(w, NULL);
    if (!ok && GetLastError() == ERROR_ALREADY_EXISTS) {
        attr = GetFileAttributesW(w);
        ok = attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
    }
    free(w);
    return ok != 0;
}

void platform_init(int *argc, char ***argv) {
    int n, i;
    LPWSTR *wide = CommandLineToArgvW(GetCommandLineW(), &n);
    char **out;
    if (!wide) die("cannot read command line");
    out = (char **)calloc((size_t)n + 1, sizeof(*out));
    if (!out) die("allocation failed");
    for (i = 0; i < n; ++i) out[i] = narrow(wide[i]);
    LocalFree(wide);
    *argc = n;
    *argv = out;
    _setmode(_fileno(stdout), _O_BINARY);
    /* 0 when no console is attached (pipes, services): nothing to change. */
    original_output_cp = GetConsoleOutputCP();
    if (original_output_cp && original_output_cp != CP_UTF8) {
        SetConsoleOutputCP(CP_UTF8);
        atexit(restore_console);
    }
}

#else /* POSIX */

/* WebAssembly has no shared mappings: its mmap reads a private copy. */
#if defined(__wasm__)
#  define MAP_MODE MAP_PRIVATE
#else
#  define MAP_MODE MAP_SHARED
#endif

int try_map_file(const char *path, MappedFile *m, char *err, size_t errlen) {
    /* O_NONBLOCK: opening a FIFO with no writer would block forever; fstat then refuses it. */
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    struct stat st;
    void *p = MAP_FAILED;
    memset(m, 0, sizeof(*m));
    if (fd < 0) {
        snprintf(err, errlen, "cannot open %s: %s", path, strerror(errno));
        return 0;
    }
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0)
        snprintf(err, errlen, "not a readable non-empty regular file: %s", path);
    else if ((uint64_t)st.st_size > (uint64_t)SIZE_MAX)
        snprintf(err, errlen, "file too large to map on this platform: %s", path);
    else if ((p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_MODE, fd, 0)) == MAP_FAILED)
        snprintf(err, errlen, "cannot map %s: %s", path, strerror(errno));
    close(fd);
    if (p == MAP_FAILED) return 0;
    m->data = (const unsigned char *)p;
    m->size = (uint64_t)st.st_size;
    m->stamp[0] = (uint64_t)st.st_dev;
    m->stamp[1] = (uint64_t)st.st_ino;
    m->stamp[2] = m->size;
    m->stamp[3] = (uint64_t)st.st_mtime;
    return 1;
}

int read_file_tail(const char *path, size_t max, FileTail *out, char *err, size_t errlen) {
    /* O_NONBLOCK: a FIFO with no writer would block the open; fstat then refuses it. */
    int fd = open(path, O_RDONLY | O_NONBLOCK), ok = 0;
    struct stat st;
    size_t got = 0;
    off_t start;
    memset(out, 0, sizeof(*out));
    if (fd < 0) {
        snprintf(err, errlen, "%s", strerror(errno));
        return 0;
    }
    if (fstat(fd, &st) || !S_ISREG(st.st_mode)) {
        snprintf(err, errlen, "não é um arquivo comum");
        close(fd);
        return 0;
    }
    out->size = (uint64_t)st.st_size;
    out->n = out->size > max ? max : (size_t)out->size;
    out->cut = out->size > max;
    start = (off_t)((out->size - out->n) & ~(uint64_t)1);
    out->n = (size_t)(out->size - (uint64_t)start); /* one more byte when the start was odd */
    out->cut = start > 0;
    out->data = (unsigned char *)malloc(out->n + 1);
    if (!out->data) snprintf(err, errlen, "sem memória");
    else if (out->cut && pread(fd, out->head, sizeof(out->head), 0) != (ssize_t)sizeof(out->head))
        snprintf(err, errlen, "%s", strerror(errno));
    else {
        ok = 1;
        while (got < out->n) {
            ssize_t r = pread(fd, out->data + got, out->n - got, start + (off_t)got);
            if (r < 0 && errno == EINTR) continue;
            if (r < 0) {
                snprintf(err, errlen, "%s", strerror(errno));
                ok = 0;
            }
            if (r <= 0) break; /* it may have shrunk since */
            got += (size_t)r;
        }
    }
    close(fd);
    out->n = got;
    if (!ok) free(out->data), out->data = NULL;
    return ok;
}

int replace_file(const char *from, const char *to) {
    return rename(from, to) == 0; /* atomic replacement on POSIX */
}

#if !defined(__wasm__)
/* Worker threads prefetch and release: the page size is read once, and
 * pthread_once publishes it to every thread. */
static size_t page_bytes;
static pthread_once_t page_once = PTHREAD_ONCE_INIT;

static void find_page(void) {
    long size = sysconf(_SC_PAGESIZE);
    page_bytes = size > 0 ? (size_t)size : 4096u;
}
#endif

void prefetch_range(const void *p, size_t n) {
#if defined(__wasm__)
    (void)p;
    (void)n;
#else
    uintptr_t start, end, page;
    if (!p || !n) return;
    pthread_once(&page_once, find_page);
    page = (uintptr_t)page_bytes;
    start = (uintptr_t)p & ~(page - 1);
    end = (uintptr_t)p + n;
    madvise((void *)start, (size_t)(end - start), MADV_WILLNEED);
#endif
}

/* The mapping is read-only and file-backed, so dropped pages come back from the file. */
void release_range(const void *p, size_t n) {
#if defined(__wasm__)
    (void)p;
    (void)n;
#else
    uintptr_t start, end, page;
    if (!p || !n) return;
    pthread_once(&page_once, find_page);
    page = (uintptr_t)page_bytes;
    start = (uintptr_t)p & ~(page - 1);
    end = (uintptr_t)p + n;
    madvise((void *)start, (size_t)(end - start), MADV_DONTNEED);
#endif
}

void unmap_file(MappedFile *m) {
    if (m->data) munmap((void *)m->data, (size_t)m->size);
    memset(m, 0, sizeof(*m));
}

FILE *open_file(const char *path, const char *mode) {
    return fopen(path, mode);
}

void machine_name(char *out, size_t cap) {
#if !defined(__wasm__)
    if (cap > 1 && !gethostname(out, cap - 1) && out[0]) {
        out[cap - 1] = 0;
        return;
    }
#endif
    snprintf(out, cap, "esta máquina");
}

int env_utf8(const char *name, char *out, size_t cap) {
    const char *v = getenv(name);
    size_t keep;
    int cut = 0;
    if (!cap) return 0;
    out[0] = 0;
    if (!v) return 0;
    keep = strlen(v);
    if (keep >= cap) {
        cut = 1;
        keep = cap - 1;
        while (keep && ((unsigned char)v[keep] & 0xC0) == 0x80) --keep; /* never split a UTF-8 sequence */
    }
    memcpy(out, v, keep);
    out[keep] = 0;
    return cut ? 2 : 1;
}

int same_file(const char *a, const char *b) {
    struct stat x, y;
    if (!a || !b) return 0;
    if (!strcmp(a, b)) return 1;
    return !stat(a, &x) && !stat(b, &y) && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}

const char *self_executable_path(void) {
    static char path[PATH_CAPACITY];
#if defined(__APPLE__)
    uint32_t size = sizeof(path);
    if (path[0]) return path;
    return _NSGetExecutablePath(path, &size) == 0 ? path : NULL;
#elif defined(__wasm__)
    (void)path; /* a WebAssembly module is not a file the runtime can reopen */
    return NULL;
#else
    ssize_t n;
    if (path[0]) return path;
    n = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (n <= 0) return NULL;
    path[n] = 0;
    return path;
#endif
}

void make_executable(const char *path) {
#if defined(__wasm__)
    (void)path; /* no file modes */
#else
    if (chmod(path, 0755)) die("cannot make %s executable: %s", path, strerror(errno));
#endif
}

double now_seconds(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) die("clock_gettime failed");
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

uint64_t rss_peak_bytes(void) {
#if defined(__wasm__)
    /* Linear memory only grows: its size is the peak. */
    return (uint64_t)__builtin_wasm_memory_size(0) * 65536u;
#else
    struct rusage r;
    if (getrusage(RUSAGE_SELF, &r)) return 0;
#  if defined(__APPLE__)
    return (uint64_t)r.ru_maxrss;
#  else
    return (uint64_t)r.ru_maxrss * 1024;
#  endif
#endif
}

uint32_t cpu_logical_count(void) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (uint32_t)n : 1;
}

uint32_t cpu_physical_cores(void) {
#if defined(__APPLE__)
    int cores = 0;
    size_t size = sizeof(cores);
    if (sysctlbyname("hw.physicalcpu", &cores, &size, NULL, 0) == 0 && cores > 0) return (uint32_t)cores;
    return cpu_logical_count();
#else
    /* A CPU is the first thread of its core when its sibling list starts with itself. */
    uint32_t logical = cpu_logical_count(), cpu, cores = 0;
    for (cpu = 0; cpu < logical; ++cpu) {
        char name[128];
        unsigned first;
        FILE *f;
        snprintf(name, sizeof(name), "/sys/devices/system/cpu/cpu%u/topology/thread_siblings_list", cpu);
        f = fopen(name, "r");
        if (!f) return logical;
        if (fscanf(f, "%u", &first) == 1 && first == cpu) ++cores;
        fclose(f);
    }
    return cores ? cores : logical;
#endif
}

uint64_t physical_memory_bytes(void) {
#if defined(__wasm__)
    return 0;
#elif defined(__APPLE__)
    uint64_t bytes = 0;
    size_t size = sizeof(bytes);
    return sysctlbyname("hw.memsize", &bytes, &size, NULL, 0) == 0 ? bytes : 0;
#else
    long pages = sysconf(_SC_PHYS_PAGES), size = sysconf(_SC_PAGESIZE);
    return pages > 0 && size > 0 ? (uint64_t)pages * (uint64_t)size : 0;
#endif
}


int read_line_utf8(char *buf, size_t cap, int *truncated) {
    return read_stream_line(buf, cap, truncated);
}

void platform_init(int *argc, char ***argv) {
    (void)argc;
    (void)argv;
}

unsigned console_original_codepage(void) {
    return 0;
}

static int make_directory_one(const char *path) {
    struct stat st;
    if (mkdir(path, 0700) == 0) return 1;
    if (errno != EEXIST) return 0;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

#endif

static int volume_root(const char *path) {
    if (!path[0]) return 1;
    if ((path[0] == '/' || path[0] == '\\') && !path[1]) return 1;
    if (((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) && path[1] == ':' && !path[2])
        return 1;
    return 0;
}

int ensure_directory(const char *path) {
    char buf[PATH_CAPACITY];
    size_t n, i;
    if (!path || !path[0]) return 0;
    n = strlen(path);
    if (n >= sizeof(buf)) return 0;
    memcpy(buf, path, n + 1);
    for (i = 1; i <= n; ++i) {
        if (i != n && buf[i] != '/' && buf[i] != '\\') continue;
        buf[i] = 0;
        if (!volume_root(buf) && !make_directory_one(buf)) return 0;
        if (i < n) buf[i] = '/';
    }
    return 1;
}

int user_cache_dir(char *buf, size_t cap) {
#if defined(__wasm__)
    (void)buf;
    (void)cap;
    return 0;
#elif defined(_WIN32)
    const char *p = getenv("LOCALAPPDATA");
    int wrote;
    if (!p || !p[0]) p = getenv("USERPROFILE");
    if (!p || !p[0]) return 0;
    wrote = snprintf(buf, cap, "%s", p);
    return wrote > 0 && (size_t)wrote < cap;
#else
    const char *xdg = getenv("XDG_CACHE_HOME"), *home;
    int wrote;
    if (xdg && xdg[0]) {
        wrote = snprintf(buf, cap, "%s", xdg);
        return wrote > 0 && (size_t)wrote < cap;
    }
    home = getenv("HOME");
    if (!home || !home[0]) return 0;
    wrote = snprintf(buf, cap, "%s/.cache", home);
    return wrote > 0 && (size_t)wrote < cap;
#endif
}

uint32_t process_id(void) {
#if defined(_WIN32)
    return (uint32_t)GetCurrentProcessId();
#elif defined(__wasm__)
    /* WASI deprecates getpid(), and the system-prompt cache is off here. */
    return 1;
#else
    return (uint32_t)getpid();
#endif
}

ProcessCounters process_counters(void) {
    ProcessCounters out = {0};
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS counters;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, (DWORD)sizeof(counters))) {
        out.page_faults = counters.PageFaultCount;
        out.page_faults_valid = 1;
    }
#elif !defined(__wasm__)
    struct rusage counters;
    if (getrusage(RUSAGE_SELF, &counters) == 0 && counters.ru_minflt >= 0 && counters.ru_majflt >= 0) {
        out.minor_faults = (uint64_t)counters.ru_minflt;
        out.major_faults = (uint64_t)counters.ru_majflt;
        out.page_faults = out.minor_faults + out.major_faults;
        out.split_faults_valid = out.page_faults_valid = 1;
    }
#  if defined(__linux__)
    {
        FILE *file = fopen("/proc/self/io", "r");
        char line[128];
        if (file) {
            while (fgets(line, sizeof(line), file)) {
                if (sscanf(line, "read_bytes: %" SCNu64, &out.io_read_bytes) == 1) {
                    out.io_read_valid = 1;
                    break;
                }
            }
            fclose(file);
        }
    }
#  endif
#endif
    return out;
}

void map_file(const char *path, MappedFile *m) {
    char err[PATH_CAPACITY + 256];
    if (!try_map_file(path, m, err, sizeof(err))) die("%s", err);
}
