/* Linux only. make ASM_DOT=1 test-asm [ASM_ARGS=--long|--bench] */
#define _GNU_SOURCE
#include "kernels.h"
#include <immintrin.h>
#include <linux/perf_event.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define SEED 0x51a801u
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
static uint32_t state = SEED;
static uint32_t random32(void) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

static uint32_t bits(float x) {
    uint32_t u;
    memcpy(&u, &x, 4);
    return u;
}

static void fill(int q5, unsigned char *w, float *d, int8_t *x, unsigned n) {
    unsigned b, j, step = q5 ? 22u : 36u;
    for (b = 0; b < n; ++b, w += step, x += 32) {
        d[b] = (float)(random32() % 65536) * 0x1p-20f;
        if (q5) {
            uint16_t h = (uint16_t)random32();
            if ((h & 0x7c00) == 0x7c00) h ^= 0x0400;
            memcpy(w, &h, 2);
        } else {
            float s = (float)(random32() % 65536) * 0x1p-19f;
            memcpy(w, &s, 4);
        }
        for (j = q5 ? 2u : 4u; j < step; ++j) w[j] = (unsigned char)random32();
        for (j = 0; j < 32; ++j) x[j] = (int8_t)((int)(random32() % 255) - 127);
    }
}

static void hex(const void *p, unsigned n) {
    const unsigned char *a = p;
    while (n--) fprintf(stderr, "%02x", *a++);
}

static void compare(int q5, unsigned index, const unsigned char *w, const float *d, const int8_t *x, unsigned n) {
    DotQ8 ref = q5 ? dot_q5_scalar : dot_q8_scalar;
    DotQ8 f[] = {q5 ? dot_q5 : dot_q8, q5 ? dot_q5_asm : dot_q8_asm, dot_q5_asm2};
    unsigned i, j, step = q5 ? 22u : 36u;
    uint32_t want = bits(ref(w, d, x, n));
    for (i = 0; i < (q5 ? 3u : 2u); ++i) {
        if (bits(f[i](w, d, x, n)) == want) continue;
        /* First divergent prefix, including every byte needed for replay. */
        for (j = 0; j <= n; ++j) {
            uint32_t a = bits(ref(w, d, x, j)), b = bits(f[i](w, d, x, j));
            if (a == b) continue;
            fprintf(stderr, "seed=%x Q%d index=%u fn=%u nb=%u expected=%08x got=%08x w=",
                    SEED, q5 ? 5 : 8, index, i, j, a, b);
            hex(w, j * step);
            fprintf(stderr, " xd="); hex(d, j * 4);
            fprintf(stderr, " xq="); hex(x, j * 32);
            fputc('\n', stderr);
            exit(1);
        }
        exit(1);
    }
}

static unsigned char *guard(size_t page) {
    unsigned char *p = mmap(NULL, page * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(p != MAP_FAILED && !mprotect(p + page, page, PROT_NONE));
    return p + page;
}

/* Only lane 2 contributes, with 128 * 2^116 * 16 = 2^127.
 * The required reduction is exact. Doubling lane 2 in a discarded
 * SIMD lane would nevertheless raise overflow and inexact in MXCSR. */
static void check_reduction_flags(int q5) {
    unsigned char w[4 * 2 * Q8_BLOCK_BYTES] = {0};
    int8_t x[4 * 2 * QK] = {0};
    float d[4 * 2] = {0x1p116f}, scale = 128.0f;
    uint16_t half = 0x5800;
    unsigned csr = _mm_getcsr(), i;
    DotQ8 f[] = {q5 ? dot_q5_scalar : dot_q8_scalar, q5 ? dot_q5 : dot_q8,
                 q5 ? dot_q5_asm : dot_q8_asm, dot_q5_asm2};
    if (q5) memcpy(w, &half, 2);
    else {
        memcpy(w, &scale, 4);
        w[4 + 8] = 0xf0;
    }
    x[8] = -1;
    for (i = 0; i < (q5 ? 4u : 3u); ++i) {
        _mm_setcsr(csr & ~(unsigned)_MM_EXCEPT_MASK);
        float value = f[i](w, d, x, 2);
        unsigned flags = _mm_getcsr() & _MM_EXCEPT_MASK;
        _mm_setcsr(csr);
        if (flags || value != 0x1p127f) {
            fprintf(stderr, "Q%d fn=%u reduction: value=%a MXCSR flags=%#x\n", q5 ? 5 : 8, i, (double)value, flags);
            exit(1);
        }
    }
    /* GEMM has its own reduction for four rows and for prefill tiles. */
    GemmQ8 gemm = q5 ? gemm_q5 : gemm_q8;
    for (unsigned ntok = 1; ntok <= 4; ntok *= 4) {
        float out[16];
        _mm_setcsr(csr & ~(unsigned)_MM_EXCEPT_MASK);
        gemm(w, 2 * (q5 ? Q5_BLOCK_BYTES : Q8_BLOCK_BYTES), d, x, 4, ntok, 2, out, 4, NULL);
        unsigned flags = _mm_getcsr() & _MM_EXCEPT_MASK;
        _mm_setcsr(csr);
        CHECK(!flags && out[0] == 0x1p127f);
        for (i = 1; i < 4 * ntok; ++i) CHECK(out[i] == 0.0f);
    }
}

static void differential(int q5, unsigned total) {
    const unsigned sizes[] = {0, 1, 31, 32, 33, 63, 64, 65};
    size_t page = (size_t)sysconf(_SC_PAGESIZE);
    unsigned char *we = guard(page), *xe = guard(page), *de = guard(page);
    unsigned step = q5 ? 22u : 36u, i, j, n;
    float input[65];
    state = SEED;
    check_reduction_flags(q5);
    for (i = 0; i < sizeof(sizes) / sizeof(*sizes); ++i) {
        unsigned cols = sizes[i];
        unsigned char *w = we - cols * step;
        float *d = (float *)de - cols;
        int8_t *x = (int8_t *)xe - cols * 32;
        fill(q5, w, d, x, cols);
        compare(q5, i, w, d, x, cols);
        if (!cols) continue;
        n = (cols + 31) / 32;
        for (j = 0; j < cols; ++j) input[j] = (float)((int)j - 19);
        CHECK(!quantize_q8_scalar(input, cols, d, x));
        for (j = cols; j < n * 32; ++j) CHECK(!x[j]);
        compare(q5, i, w, d, x, n);
    }
    for (i = 0; i < 40; ++i) {
        unsigned char *w = we - step;
        float d = i == 0 ? -0.0f : i == 1 ? 0x1p-120f : 1.0f;
        int8_t *x = (int8_t *)xe - 32;
        float scale = i == 1 ? 0x1p-20f : 1.0f;
        uint16_t h = i == 1 ? 0x8001 : 0xbc00;
        uint32_t mask = i >= 8 ? 1u << (i - 8) : i == 4 ? UINT32_MAX : 0;
        memset(w, i == 4 ? 255 : q5 ? 0 : 128, step);
        if (q5) {
            memcpy(w, &h, 2);
            memcpy(w + 2, &mask, 4);
        } else memcpy(w, &scale, 4);
        if (i == 5) {
            if (q5) memset(w + 2, 0xaa, 4);
            else for (j = 0; j < 32; j += 2) w[4 + j] = 127;
        }
        if (i == 6) memset(w, 0, step);
        if (i == 7) d = 0.0f;
        for (j = 0; j < 32; ++j)
            x[j] = (int8_t)(i == 0 ? 0 : i == 2 ? 127 : i == 3 ? -127 : (j & 1) ? 127 : -127);
        for (j = 0; j < 4; ++j) {
            unsigned csr = _mm_getcsr();
            _mm_setcsr((csr & ~0x6000u) | (j << 13));
            compare(q5, i, w, &d, x, 1);
            CHECK((_mm_getcsr() & 0x6000u) == (j << 13));
            _mm_setcsr(csr);
        }
    }
    for (i = 0; i < total; i += n) {
        unsigned char *w = we - 3200 + i % 64;
        int8_t *x = (int8_t *)xe - 3200 + (i * 7) % 64;
        float *d = (float *)de - 100 + i % 16;
        n = 1 + random32() % 81;
        fill(q5, w, d, x, n);
        compare(q5, i, w, d, x, n);
    }
    CHECK(!munmap(we - page, page * 2));
    CHECK(!munmap(xe - page, page * 2));
    CHECK(!munmap(de - page, page * 2));
    printf("Q%d: %u random blocks + edges OK\n", q5 ? 5 : 8, i);
}

static double ns(void) {
    struct timespec t;
    CHECK(!clock_gettime(CLOCK_MONOTONIC_RAW, &t));
    return (double)t.tv_sec * 1e9 + (double)t.tv_nsec;
}

static uint64_t cycles(int fd) {
    uint64_t c;
    return fd >= 0 && read(fd, &c, sizeof(c)) == sizeof(c) ? c : 0;
}

/* Same activation reused across rows, as in decode. */
static void bench(int q5, int wide, int unroll) {
    const unsigned nb = 32, rows = wide ? 32768u : 16u, loops = wide ? 4u : 8192u;
    const unsigned stride = nb * (q5 ? 22u : 36u);
    unsigned char *w = malloc(rows * stride);
    float d[nb];
    int8_t x[nb * 32];
    DotQ8 f[] = {q5 ? dot_q5 : dot_q8, q5 ? (unroll ? dot_q5_asm2 : dot_q5_asm) : dot_q8_asm};
    struct perf_event_attr attr = {.type = PERF_TYPE_HARDWARE, .size = sizeof(attr),
        .config = PERF_COUNT_HW_CPU_CYCLES, .exclude_kernel = 1, .exclude_hv = 1};
    int fd = (int)syscall(SYS_perf_event_open, &attr, 0, -1, -1, 0);
    unsigned p, a, i, r, want = 0;
    CHECK(w);
    state = SEED;
    for (r = 0; r < rows; ++r) fill(q5, w + r * stride, d, x, nb);
    for (p = 0; p <= 9; ++p) for (a = 0; a < 2; ++a) {
        unsigned k = a ^ (p & 1u), sum = 0;
        double count = (double)loops * rows * nb;
        uint64_t start = cycles(fd), end;
        double t = ns();
        for (i = 0; i < loops; ++i)
            for (r = 0; r < rows; ++r)
                sum = sum * 16777619u ^ bits(f[k](w + r * stride, d, x, nb));
        t = ns() - t;
        end = cycles(fd);
        if (!p && !a) want = sum;
        CHECK(sum == want);
        if (!p) continue;
        printf("Q%d %s %u %u %u %.6f %.6f %08x\n", q5 ? 5 : 8, wide ? "stream" : "L1",
               unroll ? 2u : 1u, p, k, t / count, end > start ? (double)(end - start) / count : 0, sum);
    }
    free(w);
    if (fd >= 0) close(fd);
}

int main(int argc, char **argv) {
    unsigned total = argc == 2 && !strcmp(argv[1], "--long") ? 1000000u : 10000u;
    int q5, wide;
    kernels_select(1);
    CHECK(!strcmp(kernels_try_asm(0), "disabled: --scalar") && dot_q8 == dot_q8_scalar);
    kernels_set_fast(1);
    kernels_select(0);
    CHECK(!strcmp(kernels_try_asm(1), "disabled: --fast") && dot_q5 != dot_q5_asm2);
    kernels_set_fast(0);
#ifdef SM_DOT_TEST
    mask_avx2 = 1;
    kernels_select(0);
    CHECK(!strcmp(kernels_try_asm(0), "disabled: no AVX2/YMM") && dot_q8 == dot_q8_scalar && dot_q5 == dot_q5_scalar);
    mask_avx2 = 0;
    mask_f16c = 1;
    kernels_select(0);
    kernels_try_asm(0);
    CHECK(dot_q5 == dot_q5_scalar && (dot_q8 == dot_q8_asm) == !!__builtin_cpu_supports("avx2"));
    mask_f16c = 0;
#endif
    for (q5 = 0; q5 <= 1; ++q5) {
        kernels_select(0);
        kernels_try_asm(0);
        if (q5 ? dot_q5 != dot_q5_asm : dot_q8 != dot_q8_asm) {
            printf("SKIP Q%d: ISA unavailable\n", q5 ? 5 : 8);
            continue;
        }
        kernels_select(0);
        if (argc == 2 && !strcmp(argv[1], "--bench")) {
            for (wide = 0; wide <= 1; ++wide) {
                bench(q5, wide, 0);
                if (q5) bench(q5, wide, 1);
            }
        } else {
            unsigned csr = _mm_getcsr();
            differential(q5, total);
            CHECK(!((_mm_getcsr() ^ csr) & ~63u));
        }
    }
    return 0;
}
