/* Operating-system layer: Linux/macOS (POSIX), Windows (Win32) and WebAssembly
 * (POSIX through WASI or Emscripten, without processes or a terminal).
 * Compiler extensions used elsewhere (__atomic_*, the AVX2 probe, per-function
 * target attributes) are isolated in compat.h. The sources are C99 plus those
 * GCC/Clang extensions, not strict C99, and they are not built with MSVC. */
#ifndef SMOLMOE_PLATFORM_H
#define SMOLMOE_PLATFORM_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

typedef struct MappedFile {
    const unsigned char *data;
    uint64_t size;
    void *handle[3];
    /* The file as it was opened: its volume (device), its number on it, its
     * size and its last write. A rewrite, a copy or another file gives other
     * values. All zero when the system gave none. */
    uint64_t stamp[4];
} MappedFile;

/* Read-only shared mapping of a whole file. Dies on failure. On Windows the
 * file is opened without write sharing, so it cannot be modified while mapped. */
void map_file(const char *path, MappedFile *out);
/* Same, but reports failure (message in err) instead of exiting. */
int try_map_file(const char *path, MappedFile *out, char *err, size_t errlen);
void unmap_file(MappedFile *m);
/* Asks the system to start reading [p, p + n) of a mapping now, in the
 * background, so a later access does not stop on page faults one page at a
 * time (PrefetchVirtualMemory on Windows 8+, madvise(MADV_WILLNEED) on POSIX).
 * Only a hint: does nothing where unsupported. */
void prefetch_range(const void *p, size_t n);
/* Tells the system this process is done with [p, p + n) of a read-only file
 * mapping for now: the pages leave its working set but stay in the file cache
 * while memory allows, and a later access reads them again. Keeps a pass over
 * a file larger than the free RAM from crowding out everything else
 * (VirtualUnlock on Windows, madvise(MADV_DONTNEED) on POSIX). Only a hint. */
void release_range(const void *p, size_t n);

/* Atomically replaces `to` with `from` (rename; MoveFileEx on Windows). Returns 1 on success. */
int replace_file(const char *from, const char *to);

/* fopen() that accepts UTF-8 paths on every platform. */
FILE *open_file(const char *path, const char *mode);
/* Reads a regular file (UTF-8 path), also one another program is writing: whole up to `max` bytes, otherwise its last
 * `max` (or one more, to start at an even offset), with its first bytes in head. Never a directory, a pipe or a device, which may not
 * end. Returns 1; or 0 with a reason in err. The caller frees data. */
typedef struct FileTail {
    unsigned char *data;
    size_t n;
    unsigned char head[8]; /* set when cut */
    int cut;               /* data is only the end of the file */
    uint64_t size;
} FileTail;
int read_file_tail(const char *path, size_t max, FileTail *out, char *err, size_t errlen);

/* An environment variable in UTF-8 (on Windows, read wide). Returns 0 when it is not set, 1 when out holds the
 * whole value, 2 when the value was longer than cap and out holds only its start (never a split UTF-8 sequence). */
int env_utf8(const char *name, char *out, size_t cap);
/* This computer's name in UTF-8 (the DNS host name), or "esta máquina" when the system does not say. */
void machine_name(char *out, size_t cap);
int same_file(const char *a, const char *b);
const char *self_executable_path(void);
/* Marks a file executable (chmod 0755); no-op on Windows. */
void make_executable(const char *path);

/* Creates every missing directory along path. Returns 1 on success. */
int ensure_directory(const char *path);
/* The per-user cache directory, without a trailing slash. 0 when there is
 * nowhere persistent to put one (no home directory, or WebAssembly). */
int user_cache_dir(char *buf, size_t cap);
uint32_t process_id(void);

double now_seconds(void);
uint64_t rss_peak_bytes(void);
typedef struct ProcessCounters {
    uint64_t minor_faults, major_faults, page_faults, io_read_bytes;
    int split_faults_valid, page_faults_valid, io_read_valid;
} ProcessCounters;
/* Lifetime process counters. Missing fields are marked invalid, never estimated. */
ProcessCounters process_counters(void);
uint32_t cpu_logical_count(void);
uint32_t cpu_physical_cores(void);
/* The machine's memory in bytes, or 0 when the system does not say. */
uint64_t physical_memory_bytes(void);

/* Reads one line of user input as UTF-8 (the Windows console is read as UTF-16
 * and converted). Strips the line ending. Returns its length, or -1 at EOF.
 * A line longer than cap-1 bytes is cut at a character boundary, the rest of
 * it is discarded and *truncated is set. */
int read_line_utf8(char *buf, size_t cap, int *truncated);

/* Converts argv to UTF-8 and sets stdout to binary/UTF-8 on Windows. */
void platform_init(int *argc, char ***argv);
/* Windows: the console output code page before platform_init switched it to
 * UTF-8, so a child program can run with the user's own; 0 when nothing was
 * switched (and always 0 elsewhere). */
unsigned console_original_codepage(void);

#endif
