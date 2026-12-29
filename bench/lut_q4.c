/* Research only: a T-MAC-inspired (arXiv 2407.00088) lookup-table matvec for
 * signed 4-bit weights and int8 activations, against a fused unpack-and-multiply.
 *
 * Scalar microbenchmark. It does not use NEON/AVX table lookups, threads,
 * tiling or the paper's table quantization, so it says nothing about what a
 * SIMD implementation would do. The Q4 layouts here are independent of the
 * production Q8 / Q5 formats and nothing here links against the runtime.
 *
 * Math: u = w + 8 is in 0..15, u = sum_b 2^b u_b. For a group of 4 activations,
 * T[m] = sum of a[k] over the set bits k of m. Then for one row
 *     dot(w, a) = sum_groups sum_b 2^b T[plane_b] - 8 * sum(a)
 * which is exact in integers.
 *
 * Build (auto-vectorization off, so both kernels really are scalar):
 *   cc -std=c99 -O3 -Wall -Wextra -Wpedantic -Werror -Wshadow
 *      -Wstrict-prototypes -Wconversion -fno-vectorize -fno-slp-vectorize
 *      bench/lut_q4.c -o lut_q4
 * (GCC: use -fno-tree-vectorize instead of the last two flags.)
 *
 * Usage: lut_q4 [--quick] [--shape ROWS COLS]      JSON on stdout.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define GROUP 4
#define TABLE 16
/* |sum_b 2^b T| <= cols * 128 * 15 must fit int32. */
#define MAX_COLS ((size_t)1 << 20)
#define MAX_ROWS ((size_t)1 << 20)
#define MAX_WEIGHTS ((size_t)1 << 26) /* total allocation for weights and two layouts is at most 128 MiB */
#define VECTORS 4
#define MAX_SAMPLES 9

typedef struct {
    size_t rows, cols, groups;
    int8_t *weights;     /* rows * cols, each in -8..7: source and reference */
    uint8_t *nibbles;    /* rows * cols/2, two's complement, low nibble first */
    uint16_t *planes;    /* rows * groups; bits 4b..4b+3 hold bit plane b of w+8 */
    int8_t *acts;        /* VECTORS * cols */
    int16_t *tables;     /* VECTORS * groups * TABLE */
    int32_t sums[VECTORS];
    int32_t *out;        /* rows */
} Bench;

static volatile uint32_t g_sink;

static void *alloc_array(size_t a, size_t b, size_t size) {
    void *p;
    if (!a || !b || !size || a > SIZE_MAX / b || a * b > SIZE_MAX / size) {
        fprintf(stderr, "lut_q4: allocation size overflow\n");
        exit(1);
    }
    p = calloc(a * b, size);
    if (!p) {
        fprintf(stderr, "lut_q4: out of memory\n");
        exit(1);
    }
    return p;
}

static void pack_nibbles(Bench *s, size_t v) {
    size_t r, c;
    (void)v;
    for (r = 0; r < s->rows; r++) {
        const int8_t *w = s->weights + r * s->cols;
        uint8_t *p = s->nibbles + r * (s->cols / 2);
        for (c = 0; c < s->cols; c += 2)
            p[c / 2] = (uint8_t)(((unsigned)w[c] & 15u) | (((unsigned)w[c + 1] & 15u) << 4));
    }
}

static void pack_planes(Bench *s, size_t v) {
    size_t r, g;
    (void)v;
    for (r = 0; r < s->rows; r++) {
        const int8_t *w = s->weights + r * s->cols;
        for (g = 0; g < s->groups; g++) {
            unsigned bits = 0, k, b;
            for (k = 0; k < GROUP; k++) {
                unsigned u = (unsigned)(w[g * GROUP + k] + 8);
                for (b = 0; b < 4; b++) bits |= ((u >> b) & 1u) << (4u * b + k);
            }
            s->planes[r * s->groups + g] = (uint16_t)bits;
        }
    }
}

static void build_table(Bench *s, size_t v) {
    const int8_t *a = s->acts + v * s->cols;
    int16_t *t = s->tables + v * s->groups * TABLE;
    int32_t sum = 0;
    size_t g;
    for (g = 0; g < s->groups; g++, a += GROUP, t += TABLE) {
        unsigned k, m;
        t[0] = 0;
        for (k = 0; k < GROUP; k++) {
            sum += a[k];
            for (m = 0; m < (1u << k); m++) t[(1u << k) + m] = (int16_t)(t[m] + a[k]);
        }
    }
    s->sums[v] = sum;
}

static void matvec_nibbles(Bench *s, size_t v) {
    const int8_t *a = s->acts + v * s->cols;
    size_t r, c, half = s->cols / 2;
    for (r = 0; r < s->rows; r++) {
        const uint8_t *p = s->nibbles + r * half;
        int32_t acc = 0;
        for (c = 0; c < half; c++) {
            int lo = (int)((p[c] & 15u) ^ 8u) - 8;
            int hi = (int)((unsigned)(p[c] >> 4) ^ 8u) - 8;
            acc += lo * a[2 * c] + hi * a[2 * c + 1];
        }
        s->out[r] = acc;
    }
}

static void matvec_lut(Bench *s, size_t v) {
    const int16_t *tables = s->tables + v * s->groups * TABLE;
    int32_t correction = 8 * s->sums[v];
    size_t r, g;
    for (r = 0; r < s->rows; r++) {
        const uint16_t *p = s->planes + r * s->groups;
        const int16_t *t = tables;
        int32_t acc = 0;
        for (g = 0; g < s->groups; g++, t += TABLE) {
            unsigned bits = p[g];
            acc += t[bits & 15u] + 2 * t[(bits >> 4) & 15u] +
                   4 * t[(bits >> 8) & 15u] + 8 * t[bits >> 12];
        }
        s->out[r] = acc - correction;
    }
}

typedef void (*Phase)(Bench *, size_t);
enum { PACK_NIB, PACK_PLANES, TABLES, MV_NIB, MV_LUT, PHASES };
static const char *const PHASE_NAMES[PHASES] = {
    "pack_nibbles", "pack_bitplanes", "lut_table_build", "matvec_nibbles", "matvec_lut"
};
/* Volatile: every call is opaque, so repeats cannot be merged or dropped. */
static Phase volatile g_phases[PHASES] = {
    pack_nibbles, pack_planes, build_table, matvec_nibbles, matvec_lut
};

static double run(Bench *s, int phase, size_t reps) {
    clock_t start = clock(), stop;
    size_t i;
    for (i = 0; i < reps; i++) {
        size_t v = i % VECTORS, probe = i % s->rows;
        g_phases[phase](s, v);
        if (phase == PACK_NIB) g_sink += s->nibbles[probe * (s->cols / 2)];
        else if (phase == PACK_PLANES) g_sink += s->planes[probe * s->groups];
        else if (phase == TABLES) g_sink += (uint32_t)s->tables[v * s->groups * TABLE + 15] + (uint32_t)s->sums[v];
        else g_sink += (uint32_t)s->out[probe];
    }
    stop = clock();
    if (start == (clock_t)-1 || stop == (clock_t)-1) {
        fprintf(stderr, "lut_q4: clock() unavailable\n");
        exit(1);
    }
    return (double)(stop - start) / (double)CLOCKS_PER_SEC;
}

static int cmp_double(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* Compares both kernels with a plain int8 dot product on every row and vector. */
static size_t check_parity(Bench *s) {
    size_t v, r, c, checked = 0;
    for (v = 0; v < VECTORS; v++) {
        int kernel;
        build_table(s, v);
        for (kernel = MV_NIB; kernel <= MV_LUT; kernel++) {
            memset(s->out, 0x55, s->rows * sizeof *s->out);
            g_phases[kernel](s, v);
            for (r = 0; r < s->rows; r++) {
                int64_t ref = 0;
                for (c = 0; c < s->cols; c++)
                    ref += (int64_t)s->weights[r * s->cols + c] * s->acts[v * s->cols + c];
                if (ref != s->out[r]) {
                    fprintf(stderr, "lut_q4: mismatch %s vector %zu row %zu: got %ld want %ld\n",
                            PHASE_NAMES[kernel], v, r, (long)s->out[r], (long)ref);
                    exit(1);
                }
                checked++;
            }
        }
    }
    return checked;
}

static uint32_t next_random(uint32_t *x) {
    *x ^= *x << 13;
    *x ^= *x >> 17;
    *x ^= *x << 5;
    return *x;
}

static void bench_shape(size_t rows, size_t cols, int samples, double min_seconds, int last) {
    Bench s;
    uint32_t seed = 0x9e3779b9u;
    size_t reps[PHASES], i, checked;
    double ns[PHASES][MAX_SAMPLES], med[PHASES];
    int p, n;

    memset(&s, 0, sizeof s);
    s.rows = rows;
    s.cols = cols;
    s.groups = cols / GROUP;
    s.weights = alloc_array(rows, cols, sizeof *s.weights);
    s.nibbles = alloc_array(rows, cols / 2, sizeof *s.nibbles);
    s.planes = alloc_array(rows, s.groups, sizeof *s.planes);
    s.acts = alloc_array(VECTORS, cols, sizeof *s.acts);
    s.tables = alloc_array(VECTORS * TABLE, s.groups, sizeof *s.tables);
    s.out = alloc_array(rows, 1, sizeof *s.out);

    for (i = 0; i < rows * cols; i++) s.weights[i] = (int8_t)((int)(next_random(&seed) >> 28) - 8);
    /* Vectors 0 and 1 are random; 2 and 3 are the extremes. So are rows 0 and 1. */
    for (i = 0; i < VECTORS * cols; i++) s.acts[i] = (int8_t)((int)(next_random(&seed) >> 24) - 128);
    memset(s.acts + 2 * cols, -128, cols);
    memset(s.acts + 3 * cols, 127, cols);
    memset(s.weights, -8, cols);
    if (rows > 1) memset(s.weights + cols, 7, cols);

    pack_nibbles(&s, 0);
    pack_planes(&s, 0);
    checked = check_parity(&s); /* also leaves all VECTORS tables built */

    for (p = 0; p < PHASES; p++) {
        run(&s, p, VECTORS); /* warm */
        for (reps[p] = 1; run(&s, p, reps[p]) < min_seconds && reps[p] < ((size_t)1 << 30); reps[p] *= 2) {}
    }
    /* Phases are interleaved within a sample so that drift hits all of them. */
    for (n = 0; n < samples; n++)
        for (p = 0; p < PHASES; p++)
            ns[p][n] = run(&s, p, reps[p]) * 1e9 / (double)reps[p];
    checked += check_parity(&s);

    printf("    {\"rows\": %zu, \"cols\": %zu, \"parity_rows_checked\": %zu, \"parity\": \"exact\",\n",
           rows, cols, checked);
    printf("     \"bytes\": {\"nibbles\": %zu, \"bitplanes\": %zu, \"lut_tables_per_vector\": %zu},\n",
           rows * (cols / 2), rows * s.groups * sizeof *s.planes, s.groups * TABLE * sizeof *s.tables);
    printf("     \"phases\": {\n");
    for (p = 0; p < PHASES; p++) {
        double sorted[MAX_SAMPLES];
        memcpy(sorted, ns[p], (size_t)samples * sizeof *sorted);
        qsort(sorted, (size_t)samples, sizeof *sorted, cmp_double);
        med[p] = sorted[samples / 2];
        printf("       \"%s\": {\"reps_per_sample\": %zu, \"median_ns\": %.1f, \"samples_ns\": [",
               PHASE_NAMES[p], reps[p], med[p]);
        for (n = 0; n < samples; n++) printf("%s%.1f", n ? ", " : "", ns[p][n]);
        printf("]}%s\n", p + 1 < PHASES ? "," : "");
    }
    printf("     },\n");
    /* > 1 means the LUT path is faster; packing is a one-time cost and left out. */
    printf("     \"speedup_matvec_only\": %.3f, \"speedup_with_table_build\": %.3f}%s\n",
           med[MV_NIB] / med[MV_LUT], med[MV_NIB] / (med[TABLES] + med[MV_LUT]), last ? "" : ",");

    free(s.weights);
    free(s.nibbles);
    free(s.planes);
    free(s.acts);
    free(s.tables);
    free(s.out);
}

static size_t parse_dim(const char *text, size_t max) {
    char *end;
    unsigned long v = strtoul(text, &end, 10);
    if (text[0] < '0' || text[0] > '9' || *end || !v || v > max) {
        fprintf(stderr, "lut_q4: bad dimension '%s' (1..%zu)\n", text, max);
        exit(2);
    }
    return (size_t)v;
}

int main(int argc, char **argv) {
    /* Qwen2.5 FFN: 0.5B hidden 896 / intermediate 4864 (up and down), 1.5B 1536 / 8960. */
    size_t shapes[3][2] = {{4864, 896}, {896, 4864}, {8960, 1536}};
    size_t count = 3, i;
    int quick = 0, samples, a;

    for (a = 1; a < argc; a++) {
        if (!strcmp(argv[a], "--quick")) {
            quick = 1;
        } else if (!strcmp(argv[a], "--shape") && argc - a > 2) {
            shapes[0][0] = parse_dim(argv[a + 1], MAX_ROWS);
            shapes[0][1] = parse_dim(argv[a + 2], MAX_COLS);
            count = 1;
            a += 2;
        } else {
            fprintf(stderr, "usage: %s [--quick] [--shape ROWS COLS]\n", argv[0]);
            return 2;
        }
    }
    for (i = 0; i < count; i++) {
        if (shapes[i][1] % GROUP) {
            fprintf(stderr, "lut_q4: cols must be a multiple of %d\n", GROUP);
            return 2;
        }
        if (shapes[i][0] > MAX_WEIGHTS / shapes[i][1]) {
            fprintf(stderr, "lut_q4: matrix exceeds %zu weights\n", MAX_WEIGHTS);
            return 2;
        }
    }
    samples = quick ? 3 : MAX_SAMPLES;

    printf("{\n  \"benchmark\": \"lut_q4\", \"kind\": \"scalar microbenchmark\",\n");
    printf("  \"note\": \"research only; Q4 layouts independent of production Q8/Q5; single thread; "
           "build with auto-vectorization disabled\",\n");
    printf("  \"timer\": \"C99 clock() (CPU time)\", \"quick\": %s, \"samples\": %d, \"group\": %d,\n",
           quick ? "true" : "false", samples, GROUP);
    printf("  \"results\": [\n");
    for (i = 0; i < count; i++)
        bench_shape(shapes[i][0], shapes[i][1], samples, quick ? 0.002 : 0.05, i + 1 == count);
    printf("  ]\n}\n");
    return ferror(stdout) ? 1 : 0;
}
