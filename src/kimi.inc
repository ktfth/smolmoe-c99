/* Text decoder for the fixed 0.40B profile in scripts/smoe/kimi.ts.
 * Included by model.c to share the checked loaders, GEMV/GEMM and logits.
 * A token advances the six recurrent states and the two causal caches once.
 * The expensive vocabulary projection still runs over a batch. */

typedef struct KimiResidual {
    const float *norm, *proj;
} KimiResidual;

typedef struct KimiLayer {
    KimiResidual attn, ffn;
    const float *attn_norm, *ffn_norm;
    QMat g, o;
    /* KDA */
    QMat q, k, v, fa, fb, beta;
    const float *conv[3], *a_log, *dt, *o_norm;
    /* MLA */
    QMat qa, qb, kva, kvb;
    const float *qa_norm, *kva_norm;
    /* Dense in layer 0, shared + two of eight routed experts elsewhere. */
    Expert shared, experts[8];
    QMat router, down, up;
    const float *bias, *latent_norm;
} KimiLayer;

typedef struct KimiState {
    float history[3][3][256];
    float delta[8][32][32];
} KimiState;

typedef struct KimiKV {
    float key[8][96], value[8][64];
} KimiKV;

typedef struct KimiModel {
    KimiLayer layers[8];
    KimiResidual output;
    KimiState states[6];
    KimiKV *cache;
    uint32_t next;
} KimiModel;

static size_t kimi_cache_bytes(uint32_t context) {
    return add_size(6 * sizeof(KimiState), mul_size(context, 2 * sizeof(KimiKV)));
}

static void kimi_load_layer(KimiLayer *w, const ModelFile *f, uint32_t i, Memory *mem) {
    char name[TENSOR_NAME_SIZE];
    uint32_t e;
    int mla = i % 4 == 3;
#define KM(s, r, c) qmat(f, layer_name(name, i, s), r, c)
#define KVEC(s, n) fvec(f, layer_name(name, i, s), n, mem)
    w->attn_norm = KVEC("attn_norm", 1024);
    w->ffn_norm = KVEC("ffn_norm", 1024);
    w->attn.norm = KVEC("attn_res_norm", 1024);
    w->attn.proj = KVEC("attn_res_proj", 1024);
    w->ffn.norm = KVEC("ffn_res_norm", 1024);
    w->ffn.proj = KVEC("ffn_res_proj", 1024);
    w->g = KM("g", mla ? 512 : 256, 1024);
    w->o = KM("o", 1024, mla ? 512 : 256);
    if (mla) {
        w->qa = KM("qa", 256, 1024);
        w->qa_norm = KVEC("qa_norm", 256);
        w->qb = KM("qb", 768, 256);
        w->kva = KM("kva", 160, 1024);
        w->kva_norm = KVEC("kva_norm", 128);
        w->kvb = KM("kvb", 1024, 128);
    } else {
        w->q = KM("q", 256, 1024);
        w->k = KM("k", 256, 1024);
        w->v = KM("v", 256, 1024);
        w->conv[0] = KVEC("q_conv", 1024);
        w->conv[1] = KVEC("k_conv", 1024);
        w->conv[2] = KVEC("v_conv", 1024);
        w->fa = KM("fa", 32, 1024);
        w->fb = KM("fb", 256, 32);
        w->beta = KM("beta", 8, 1024);
        w->a_log = KVEC("a_log", 8);
        w->dt = KVEC("dt", 256);
        w->o_norm = KVEC("o_norm", 32);
    }
    w->shared = expert_weights(f, 1024, i ? 256 : 2048, i, "s", 0);
    if (i) {
        w->router = KM("router", 8, 1024);
        w->bias = KVEC("bias", 8);
        w->down = KM("latent_down", 512, 1024);
        w->up = KM("latent_up", 1024, 512);
        w->latent_norm = KVEC("latent_norm", 512);
        for (e = 0; e < 8; ++e) w->experts[e] = expert_weights(f, 512, 256, i, "e", e);
    }
#undef KM
#undef KVEC
}

static void kimi_init(Model *m, const ModelFile *f, Memory *mem) {
    uint32_t i;
    KimiModel *k;
    if (f->count - f->blobs != 380) sm_fail(SM_ERR_FORMAT, "Kimi tensor count does not match config");
    m->kimi = k = (KimiModel *)mem_alloc(mem, 1, sizeof(*k));
    if (!k) return;
    m->embed = qmat(f, "embed", 163840, 1024);
    m->head = qmat(f, "lm_head", 163840, 1024);
    m->final_norm = fvec(f, "final_norm", 1024, mem);
    k->output.norm = fvec(f, "res_norm", 1024, mem);
    k->output.proj = fvec(f, "res_proj", 1024, mem);
    for (i = 0; i < 8 && !sm_failed(); ++i) kimi_load_layer(&k->layers[i], f, i, mem);
    if (sm_failed()) return;
    k->cache = (KimiKV *)buffer(mem, 2, m->context, sizeof(KimiKV));
    m->scores = (float *)mem_alloc(mem, m->context, sizeof(float));
    m->x = (float *)buffer(mem, m->batch, 1024, sizeof(float));
    m->xn = (float *)buffer(mem, m->batch, 1024, sizeof(float));
    m->xd = (float *)buffer(mem, m->batch, m->nb_dim, sizeof(float));
    m->xq = (int8_t *)buffer(mem, m->batch, 1024, 1);
    m->logits = (float *)buffer(mem, m->logit_rows, m->c.vocab, sizeof(float));
    m->pack_stride = gemm_scratch_bytes(m->nb_hidden);
    m->pack = (unsigned char *)mem_alloc(mem, pool_threads(m->pool), m->pack_stride);
    m->checkpoint = f->base;
    m->checkpoint_bytes = f->size;
}

static void kimi_project(Model *m, const QMat *w, const float *x, float *out) {
    float d[2048 / QK];
    int8_t q[2048];
    MatItem a = item(w, NULL, out);
    if (sm_failed()) return;
    if (quantize_q8(x, w->cols, d, q)) sm_fail(SM_ERR_NUMERIC, "invalid Kimi activation");
    matmul(m, &a, 1, d, q, 1);
}

static float kimi_sigmoid(float x) { return 1.0f / (1.0f + exp_det(-x)); }

static void kimi_softmax(float *s, uint32_t n) {
    uint32_t j;
    float max = s[0], sum = 0;
    for (j = 1; j < n; ++j) if (s[j] > max) max = s[j];
    for (j = 0; j < n; ++j) sum += (s[j] = exp_det(s[j] - max));
    if (!(sum > 0)) sm_fail(SM_ERR_NUMERIC, "invalid Kimi attention scores");
    for (j = 0; j < n; ++j) s[j] /= sum;
}

/* Attend to completed blocks plus the running sum. The values are unnormalized. */
static void kimi_mix(const KimiResidual *r, const float *const *blocks, uint32_t n, float *out) {
    float scores[3], tmp[1024];
    uint32_t b, j;
    for (b = 0; b < n; ++b) {
        if (rmsnorm(blocks[b], r->norm, tmp, 1024, 1e-5f)) sm_fail(SM_ERR_NUMERIC, "invalid AttnRes input");
        scores[b] = dot_f32(tmp, r->proj, 1024);
    }
    kimi_softmax(scores, n);
    for (j = 0; j < 1024; ++j) {
        float x = 0;
        for (b = 0; b < n; ++b) x += scores[b] * blocks[b][j];
        out[j] = x;
    }
}

/* The last 32 key coordinates are shared between heads. This checkpoint
 * concatenates them without rotating, and uses the same 96-wide score scale. */
static void kimi_mla(Model *m, const KimiLayer *w, KimiKV *cache, uint32_t pos, const float *x, float *out) {
    float qa[256], kva[160], q[768], kv[1024], gate[512], y[512] = {0};
    uint32_t h, j, t;
    kimi_project(m, &w->qa, x, qa);
    kimi_project(m, &w->kva, x, kva);
    kimi_project(m, &w->g, x, gate);
    if (sm_failed()) return;
    if (rmsnorm(qa, w->qa_norm, qa, 256, 1e-6f) || rmsnorm(kva, w->kva_norm, kva, 128, 1e-6f))
        sm_fail(SM_ERR_NUMERIC, "invalid MLA projection");
    kimi_project(m, &w->qb, qa, q);
    kimi_project(m, &w->kvb, kva, kv);
    if (sm_failed()) return;
    for (h = 0; h < 8; ++h) {
        float *v = y + h * 64;
        memcpy(cache[pos].key[h], kv + h * 128, 64 * sizeof(float));
        memcpy(cache[pos].key[h] + 64, kva + 128, 32 * sizeof(float));
        memcpy(cache[pos].value[h], kv + h * 128 + 64, 64 * sizeof(float));
        for (t = 0; t <= pos; ++t)
            m->scores[t] = dot_f32(q + h * 96, cache[t].key[h], 96) * (1.0f / sqrtf(96.0f));
        kimi_softmax(m->scores, pos + 1);
        if (sm_failed()) return;
        for (t = 0; t <= pos; ++t)
            for (j = 0; j < 64; ++j) v[j] += m->scores[t] * cache[t].value[h][j];
    }
    for (j = 0; j < 512; ++j) y[j] *= kimi_sigmoid(gate[j]);
    kimi_project(m, &w->o, y, out);
}

static void kimi_convolve(float hist[3][256], const float *kernel, float *x) {
    uint32_t j;
    for (j = 0; j < 256; ++j) {
        const float *w = kernel + 4 * j;
        float y = hist[0][j] * w[0] + hist[1][j] * w[1] + hist[2][j] * w[2] + x[j] * w[3];
        hist[0][j] = hist[1][j];
        hist[1][j] = hist[2][j];
        hist[2][j] = x[j];
        x[j] = y * kimi_sigmoid(y);
    }
}

static void kimi_kda(Model *m, const KimiLayer *w, KimiState *state, const float *x, float *out) {
    float q[256], k[256], v[256], f[32], g[256], beta[8], gate[256], y[256] = {0};
    uint32_t h, i, j;
    kimi_project(m, &w->q, x, q);
    kimi_project(m, &w->k, x, k);
    kimi_project(m, &w->v, x, v);
    kimi_project(m, &w->fa, x, f);
    kimi_project(m, &w->fb, f, g);
    kimi_project(m, &w->beta, x, beta);
    kimi_project(m, &w->g, x, gate);
    if (sm_failed()) return;
    kimi_convolve(state->history[0], w->conv[0], q);
    kimi_convolve(state->history[1], w->conv[1], k);
    kimi_convolve(state->history[2], w->conv[2], v);
    for (h = 0; h < 8; ++h) {
        uint32_t b = h * 32;
        float (*s)[32] = state->delta[h];
        float qscale = 1.0f / sqrtf((dot_f32(q + b, q + b, 32) + 1e-6f) * 32);
        float kscale = 1.0f / sqrtf(dot_f32(k + b, k + b, 32) + 1e-6f);
        float rate = exp_det(w->a_log[h]), update = kimi_sigmoid(beta[h]);
        /* Decay each key row, predict v, then write the gated error. */
        for (i = 0; i < 32; ++i) {
            float z = g[b + i] + w->dt[b + i];
            float decay = exp_det(-rate * (fmaxf(z, 0) + log1pf(exp_det(-fabsf(z)))));
            q[b + i] *= qscale;
            k[b + i] *= kscale;
            for (j = 0; j < 32; ++j) {
                s[i][j] *= decay;
                v[b + j] -= s[i][j] * k[b + i];
            }
        }
        for (i = 0; i < 32; ++i)
            for (j = 0; j < 32; ++j) {
                s[i][j] += k[b + i] * update * v[b + j];
                y[b + j] += q[b + i] * s[i][j];
            }
        if (rmsnorm(y + b, w->o_norm, y + b, 32, 1e-5f)) sm_fail(SM_ERR_NUMERIC, "invalid KDA state");
    }
    for (j = 0; j < 256; ++j) y[j] *= kimi_sigmoid(gate[j]);
    kimi_project(m, &w->o, y, out);
}

static void kimi_expert(Model *m, const Expert *e, const float *x, float *out) {
    float gate[2048], up[2048];
    uint32_t j;
    double clock = clock_start(m);
    kimi_project(m, &e->gate, x, gate);
    kimi_project(m, &e->up, x, up);
    if (sm_failed()) return;
    lap(m, PHASE_FFN_UP, &clock);
    /* SiTU bounds both branches before multiplication. */
    for (j = 0; j < e->gate.rows; ++j)
        up[j] = 4 * tanhf(gate[j] / 4) * kimi_sigmoid(gate[j]) * (25 * tanhf(up[j] / 25));
    lap(m, PHASE_ACTIVATION, &clock);
    kimi_project(m, &e->down, up, out);
    lap(m, PHASE_FFN_DOWN, &clock);
    ++m->expert_calls;
}

static void kimi_ffn(Model *m, const KimiLayer *w, uint32_t layer, const float *x, float *out) {
    float scores[8], choice[8], latent[512], sum[512] = {0}, tmp[1024];
    uint32_t sel[2], i, j;
    double clock;
    kimi_expert(m, &w->shared, x, out);
    if (sm_failed() || !layer) return;
    clock = clock_start(m);
    kimi_project(m, &w->router, x, scores);
    kimi_project(m, &w->down, x, latent);
    if (sm_failed()) return;
    /* Bias only affects selection. Weight the two outputs in latent space. */
    for (j = 0; j < 8; ++j) {
        scores[j] = kimi_sigmoid(scores[j]);
        choice[j] = scores[j] + w->bias[j];
    }
    for (i = 0; i < 2; ++i) {
        uint32_t best = 0;
        for (j = 1; j < 8; ++j) if (choice[j] > choice[best]) best = j;
        sel[i] = best;
        choice[best] = -INFINITY;
        if (m->routed_activations) ++m->routed_activations[layer * 8 + best];
    }
    lap(m, PHASE_ROUTING, &clock);
    for (i = 0; i < 2; ++i) {
        float weight = scores[sel[i]] / (scores[sel[0]] + scores[sel[1]] + 1e-20f);
        kimi_expert(m, &w->experts[sel[i]], latent, tmp);
        if (sm_failed()) return;
        for (j = 0; j < 512; ++j) sum[j] += weight * tmp[j];
    }
    clock = clock_start(m);
    if (rmsnorm(sum, w->latent_norm, sum, 512, 1e-5f)) sm_fail(SM_ERR_NUMERIC, "invalid latent expert input");
    kimi_project(m, &w->up, sum, tmp);
    if (!sm_failed()) add_rows(out, tmp, 1024);
    lap(m, PHASE_FFN_DOWN, &clock);
}

static void kimi_forward(Model *m, uint32_t n, uint32_t pos) {
    KimiModel *k = m->kimi;
    uint32_t t, i;
    if (!pos) {
        memset(k->states, 0, sizeof(k->states));
        k->next = 0;
    }
    if (pos != k->next) sm_fail(SM_ERR_STATE, "Kimi KDA needs contiguous positions");
    k->next = UINT32_MAX; /* A failed update requires a fresh prompt. */
    for (t = 0; t < n; ++t) {
        float *x = m->x + (size_t)t * 1024;
        float first[1024], second[1024], tmp[1024], out[1024];
        const float *blocks[] = {x, first, second};
        for (i = 0; i < 8; ++i) {
            KimiLayer *w = &k->layers[i];
            uint32_t block = i / 4;
            float *sum = block ? second : first;
            double clock = clock_start(m), start = m->layer_seconds ? now_seconds() : 0;
            if (!i) memcpy(tmp, x, sizeof(tmp));
            else kimi_mix(&w->attn, blocks, 2 + (i - 1) / 4, tmp);
            if (sm_failed()) return;
            if (rmsnorm(tmp, w->attn_norm, tmp, 1024, m->c.eps)) sm_fail(SM_ERR_NUMERIC, "invalid Kimi input");
            lap(m, PHASE_NORM, &clock);
            if (i % 4 == 3) kimi_mla(m, w, k->cache + block * m->context, pos + t, tmp, out);
            else kimi_kda(m, w, &k->states[i - block], tmp, out);
            if (sm_failed()) return;
            lap(m, PHASE_ATTENTION, &clock);
            if (i % 4) add_rows(sum, out, 1024);
            else memcpy(sum, out, sizeof(out));
            kimi_mix(&w->ffn, blocks, 2 + block, tmp);
            if (sm_failed()) return;
            if (rmsnorm(tmp, w->ffn_norm, tmp, 1024, m->c.eps)) sm_fail(SM_ERR_NUMERIC, "invalid Kimi FFN input");
            lap(m, PHASE_RESIDUAL, &clock);
            kimi_ffn(m, w, i, tmp, out);
            if (sm_failed()) return;
            add_rows(sum, out, 1024);
            if (m->layer_seconds) m->layer_seconds[i] += now_seconds() - start;
        }
        kimi_mix(&k->output, blocks, 3, x);
        if (sm_failed()) return;
    }
    k->next = pos + n;
}
