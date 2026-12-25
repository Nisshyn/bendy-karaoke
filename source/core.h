/* fhwords: how much of a line of a song somebody really sang. The parts without Windows and without onnxruntime in them:
 * sound -> what the recognizer wants to see, and what the recognizer says -> which of the words were in there. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* ---- sound ---- */
enum { GIGA, NEMO };                    /* GigaAM v3 (Russian), NeMo Parakeet 110M (English) */
typedef struct { int kind, mel, bins, frame; float *win, *cs, *bank; int *from, *to; } Ear;

/* 24000 samples a second -> 16000, and always about as loud */
static int slower(const int16_t *in, int n, float *out) {
    enum { K = 24 };
    static float fir[2][2 * K]; static int ready;
    if (!ready) {
        for (int ph = 0; ph < 2; ph++) {
            double sum = 0;
            for (int i = 0; i < 2 * K; i++) {
                double x = i - (K - 1) - ph * 0.5, c = 7700.0 / 12000, w = 0.5 + 0.5 * cos(M_PI * x / K);
                double s = fabs(x) < 1e-9 ? c : sin(M_PI * c * x) / (M_PI * x);
                fir[ph][i] = (float)(fabs(x) < K ? s * w : 0); sum += fir[ph][i];
            }
            for (int i = 0; i < 2 * K; i++) fir[ph][i] /= (float)sum;
        }
        ready = 1;
    }
    int m = (int)((int64_t)n * 2 / 3);
    double e = 0; int loud = 0;
    for (int j = 0; j < m; j++) {
        int a = j * 3 / 2, ph = j & 1; float s = 0;
        const int lo = a - (K - 1);
        for (int i = 0; i < 2 * K; i++) { int q = lo + i; if (q >= 0 && q < n) s += in[q] * fir[ph][i]; }
        out[j] = s / 32768.f;
    }
    /* the loudness of the parts where there's something at all */
    for (int j = 0; j + 320 <= m; j += 320) {
        double q = 0; for (int i = 0; i < 320; i++) q += out[j + i] * out[j + i];
        if (q / 320 > 1e-6) { e += q / 320; loud++; }
    }
    if (loud) {
        float g = (float)(0.08 / sqrt(e / loud)); if (g > 40) g = 40;
        for (int j = 0; j < m; j++) { float v = out[j] * g; out[j] = v > 1 ? 1 : v < -1 ? -1 : v; }
    }
    return m;
}
static double mel_kaldi(double f) { return 1127.0 * log(1 + f / 700.0); }
static double mel_slaney(double f) { return f < 1000 ? f * 3 / 200 : 15 + 27 * log(f / 1000) / log(6.4); }
static double hz_slaney(double m) { return m < 15 ? m * 200 / 3 : 1000 * exp((m - 15) * log(6.4) / 27); }
static int ear_init(Ear *e, int kind) {
    memset(e, 0, sizeof *e);
    e->kind = kind; e->frame = 400; e->mel = kind == GIGA ? 64 : 80;
    int N = kind == GIGA ? 400 : 512; e->bins = N / 2 + (kind == NEMO);
    e->win = malloc(400 * sizeof(float)); e->cs = malloc((size_t)e->bins * 400 * 2 * sizeof(float));
    e->bank = calloc((size_t)e->mel * e->bins, sizeof(float)); e->from = calloc(e->mel, sizeof(int)); e->to = calloc(e->mel, sizeof(int));
    if (!e->win || !e->cs || !e->bank || !e->from || !e->to) return 0;
    for (int i = 0; i < 400; i++) e->win[i] = (float)(0.5 - 0.5 * cos(2 * M_PI * i / 399));
    for (int k = 0; k < e->bins; k++) for (int i = 0; i < 400; i++) {
        double a = 2 * M_PI * ((int64_t)k * i % N) / N;
        e->cs[(k * 2) * 400 + i] = (float)(cos(a) * e->win[i]); e->cs[(k * 2 + 1) * 400 + i] = (float)(sin(a) * e->win[i]);
    }
    for (int m = 0; m < e->mel; m++) {
        e->from[m] = e->bins; e->to[m] = 0;
        for (int k = 0; k < e->bins; k++) {
            double f = 16000.0 * k / N, w;
            if (kind == GIGA) {
                double d = mel_kaldi(8000) / (e->mel + 1), l = m * d, c = l + d, r = c + d, x = mel_kaldi(f);
                w = x > l && x < r ? (x <= c ? (x - l) / d : (r - x) / d) : 0;
            } else {
                double d = mel_slaney(8000) / (e->mel + 1), l = hz_slaney(m * d), c = hz_slaney((m + 1) * d), r = hz_slaney((m + 2) * d);
                w = f > l && f < r ? (f <= c ? (f - l) / (c - l) : (r - f) / (r - c)) * 2 / (r - l) : 0;
            }
            if (w > 0) { e->bank[m * e->bins + k] = (float)w; if (k < e->from[m]) e->from[m] = k; e->to[m] = k + 1; }
        }
    }
    return 1;
}
static void ear_free(Ear *e) { free(e->win); free(e->cs); free(e->bank); free(e->from); free(e->to); memset(e, 0, sizeof *e); }
/* out = mel rows of T, returns T */
static int ear_run(const Ear *e, const float *x, int n, float **out) {
    int T = e->kind == GIGA ? (n >= 400 ? 1 + (n - 400) / 160 : 0) : (n + 80) / 160;
    float *o = T > 0 ? malloc((size_t)T * e->mel * sizeof(float)) : NULL, *pw = malloc(e->bins * sizeof(float));
    if (!o || !pw) { free(o); free(pw); *out = NULL; return 0; }
    float fr[400];
    for (int t = 0; t < T; t++) {
        /* (the second one mirrors what's missing at both ends) */
        int at = e->kind == GIGA ? t * 160 : t * 160 + 80 - 200;
        for (int i = 0; i < 400; i++) {
            int q = at + i;
            while (q < 0 || q >= n) q = q < 0 ? -q - 1 : 2 * n - 1 - q;
            fr[i] = x[q];
        }
        if (e->kind == NEMO) { for (int i = 399; i > 0; i--) fr[i] -= 0.97f * fr[i - 1]; fr[0] -= 0.97f * fr[0]; }
        for (int k = 0; k < e->bins; k++) {
            const float *c = e->cs + (size_t)k * 2 * 400, *s = c + 400; float a = 0, b = 0;
            for (int i = 0; i < 400; i++) { a += fr[i] * c[i]; b += fr[i] * s[i]; }
            pw[k] = a * a + b * b;
        }
        for (int m = 0; m < e->mel; m++) {
            float s = 0; const float *w = e->bank + (size_t)m * e->bins;
            for (int k = e->from[m]; k < e->to[m]; k++) s += pw[k] * w[k];
            o[(size_t)m * T + t] = logf(s < 1.1920929e-07f ? 1.1920929e-07f : s);
        }
    }
    free(pw);
    if (e->kind == NEMO) for (int m = 0; m < e->mel; m++) {
        float *r = o + (size_t)m * T; double a = 0, v = 0;
        for (int t = 0; t < T; t++) a += r[t];
        a /= T;
        for (int t = 0; t < T; t++) v += (r[t] - a) * (r[t] - a);
        v = sqrt(v / (T > 1 ? T - 1 : 1)) + 1e-5;
        for (int t = 0; t < T; t++) r[t] = (float)((r[t] - a) / v);
    }
    *out = o; return T;
}

/* ---- letters ---- */
#define TLEN 24
typedef struct { int n, blank; struct Tok { uint16_t s[TLEN]; uint8_t len, start, fill; const char *raw; int rawlen; } *t; } Vocab;     /* (raw = in the text it was read from, that has to stay) */
static int utf8(const unsigned char **p) {
    const unsigned char *s = *p; int c = *s;
    if (!c) return 0;
    if (c < 0x80) { *p = s + 1; return c; }
    int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1; c &= 0x3F >> n;
    for (int i = 1; i <= n; i++) { if ((s[i] & 0xC0) != 0x80) { *p = s + i; return 0xFFFD; } c = c << 6 | (s[i] & 0x3F); }
    *p = s + n + 1; return c;
}
/* small letters, 0 = not a letter */
static int letter(int c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) return c;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c == 0x401 || c == 0x451) return 0x435;             /* yo is written as ye */
    if (c >= 0x430 && c <= 0x44F) return c;
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;
    if (c >= 0xDF && c <= 0xFF && c != 0xF7) return c;
    return 0;
}
/* a line each: "what it says" blank "number" */
static int vocab_read(Vocab *v, const char *txt, int size) {
    memset(v, 0, sizeof *v); v->t = calloc(size, sizeof *v->t); v->blank = -1;
    if (!v->t) return 0;
    const char *p = txt;
    while (*p) {
        const char *e = strchr(p, '\n'); if (!e) e = p + strlen(p);
        const char *q = e; while (q > p && q[-1] != ' ') q--;
        if (q > p) {
            int id = atoi(q);
            char w[96]; int l = (int)(q - 1 - p); if (l < 0) l = 0; if (l > 95) l = 95;
            memcpy(w, p, l); w[l] = 0;
            if (id >= 0 && id < size) {
                struct Tok *t = &v->t[id]; t->raw = p; t->rawlen = l;
                if (!strcmp(w, "<blk>") || !strcmp(w, "<blank>")) { v->blank = id; t->fill = 1; }
                else if (w[0] == '<') t->fill = 0;
                else {
                    const unsigned char *u = (const unsigned char *)w; int c, odd = 0;
                    while ((c = utf8(&u))) {
                        if (c == 0x2581) { t->start = 1; continue; }
                        c = letter(c); if (c) { if (t->len < TLEN) t->s[t->len++] = (uint16_t)c; } else odd = 1;
                    }
                    /* (commas and blanks between words are as good as nothing at all) */
                    if (!t->len) t->fill = 1; else if (odd) { t->len = 0; }
                }
                if (id >= v->n) v->n = id + 1;
            }
        }
        p = *e ? e + 1 : e;
    }
    return v->blank >= 0;
}
typedef struct { uint16_t s[32]; int len; } Word;
/* what there is to sing. An apostrophe is part of the word, but nobody has to hear it */
static int words_read(const char *txt, Word *w, int most) {
    const unsigned char *p = (const unsigned char *)txt; int n = 0, c, in = 0;
    while ((c = utf8(&p))) {
        int l = letter(c);
        if (l) {
            if (!in) { if (n >= most) break; w[n].len = 0; n++; in = 1; }
            if (w[n - 1].len < 32) w[n - 1].s[w[n - 1].len++] = (uint16_t)l;
        } else if (c != '\'' && c != 0x2019 && c != 0x2018) in = 0;
    }
    return n;
}

/* ---- was it in there? ----
 * The best way to find the words, in their order, in what the recognizer has to say about every moment (lp = T rows of V log probabilities).
 * A word can be left out, and between words there can be anything, but both have their price. conf = how sure it is of each word, 0..1; at = when (row). */
typedef struct { float skip, skip_letter, other, inside; } Rules;
static const Rules RULES = {4.0f, 1.5f, -1.6f, -3.0f};
typedef struct { int from, to, id, word, len; } Edge;
static int judge(const float *lp, int T, int V, const Vocab *v, const Word *w, int W, const Rules *R, float *conf, float *at, float *cost) {
    for (int i = 0; i < W; i++) { conf[i] = 0; if (at) at[i] = -1; if (cost) cost[i] = 0; }
    if (T < 1 || W < 1) return 1;
    int nodes = 1, cap = 0, E = 0; int *first = malloc((W + 1) * sizeof(int));
    if (!first) return 0;
    /* node: how far into the words. Word i goes from first[i] to first[i + 1] */
    for (int i = 0; i < W; i++) { first[i] = nodes - 1; nodes += w[i].len; } first[W] = nodes - 1;
    Edge *ed = NULL; int ok = 1;
    for (int i = 0; i < W && ok; i++) for (int p = 0; p < w[i].len && ok; p++) for (int k = 0; k < v->n; k++) {
        const struct Tok *t = &v->t[k];
        if (!t->len || t->fill || t->len > w[i].len - p || (t->start && p)) continue;
        int m = 1; for (int q = 0; q < t->len; q++) if (t->s[q] != w[i].s[p + q]) { m = 0; break; }
        if (!m) continue;
        if (E == cap) { cap = cap ? cap * 2 : 1024; Edge *n = realloc(ed, cap * sizeof *ed); if (!n) { ok = 0; break; } ed = n; }
        ed[E++] = (Edge){first[i] + p, first[i] + p + t->len, k, i, t->len};
    }
    int S = nodes + E;
    float *now = malloc(S * sizeof(float)), *nx = malloc(S * sizeof(float)), *in = malloc(nodes * sizeof(float));
    int *inb = malloc(nodes * sizeof(int)), *back = malloc((size_t)(T + 1) * S * sizeof(int)), *bound = calloc(nodes, sizeof(int));
    if (!ok || !now || !nx || !in || !inb || !back || !bound) { ok = 0; goto done; }
    const float NO = -1e9f;
    for (int i = 0; i <= W; i++) bound[first[i]] = 1;
    for (int s = 0; s < S; s++) { now[s] = NO; back[s] = -1; }
    now[0] = 0;
    /* words can be left out before anything was said, too */
    for (int i = 0; i < W; i++) { float c = now[first[i]] - R->skip - R->skip_letter * w[i].len; if (c > now[first[i + 1]]) { now[first[i + 1]] = c; back[first[i + 1]] = first[i]; } }
    for (int t = 0; t < T; t++) {
        const float *l = lp + (size_t)t * V; int *b = back + (size_t)(t + 1) * S;
        float top = l[0], fill = NO; for (int k = 0; k < V; k++) { if (l[k] > top) top = l[k]; if (k < v->n && v->t[k].fill && l[k] > fill) fill = l[k]; }
        fill -= top;
        /* the best way to have got to each node by now (in between two letters there needn't be a blank) */
        for (int n = 0; n < nodes; n++) { in[n] = now[n]; inb[n] = n; }
        for (int e = 0; e < E; e++) { int n = ed[e].to; if (now[nodes + e] > in[n]) { in[n] = now[nodes + e]; inb[n] = nodes + e; } }
        for (int n = 0; n < nodes; n++) {
            float c = fill, o = bound[n] ? R->other : R->inside; if (c < o) c = o;
            nx[n] = in[n] + c; b[n] = inb[n];
        }
        for (int e = 0; e < E; e++) {
            float c = l[ed[e].id] - top, a = now[nodes + e]; int f = nodes + e;
            if (in[ed[e].from] > a) { a = in[ed[e].from]; f = inb[ed[e].from]; }
            nx[nodes + e] = a + c; b[nodes + e] = f;
        }
        /* (a word that's left out takes no time: marked by a way back within the same moment) */
        for (int i = 0; i < W; i++) {
            float c = nx[first[i]] - R->skip - R->skip_letter * w[i].len;
            if (c > nx[first[i + 1]]) { nx[first[i + 1]] = c; b[first[i + 1]] = -2 - first[i]; }
        }
        float *x = now; now = nx; nx = x;
    }
    {
        /* back again from the end. (Where it ended within the last word counts as well) */
        int s = nodes - 1; float best = now[s];
        for (int e = 0; e < E; e++) if (ed[e].to == nodes - 1 && now[nodes + e] > best) { best = now[nodes + e]; s = nodes + e; }
        int t = T, cur = -1; float pmax = 0; int when = 0;
        while (t >= 0) {
            int e = s - nodes;
            if (e != cur) {
                if (cur >= 0) { conf[ed[cur].word] += pmax * ed[cur].len; if (at) at[ed[cur].word] = (float)when; }
                cur = e >= 0 ? e : -1; pmax = 0;
            }
            if (t == 0) break;
            if (cost) {
                const float *l = lp + (size_t)(t - 1) * V; float top = l[0], fill = NO; int wd = -1;
                for (int k = 0; k < V; k++) { if (l[k] > top) top = l[k]; if (k < v->n && v->t[k].fill && l[k] > fill) fill = l[k]; }
                if (e >= 0) cost[ed[e].word] += l[ed[e].id] - top;
                else if (!bound[s]) { for (int i = 0; i < W; i++) if (s > first[i] && s < first[i + 1]) wd = i; float c = fill - top; if (c < R->inside) c = R->inside; if (wd >= 0) cost[wd] += c; }
            }
            if (e >= 0) { float p = expf(lp[(size_t)(t - 1) * V + ed[e].id]); if (p > pmax) { pmax = p; when = t - 1; } }
            int q = back[(size_t)t * S + s];
            if (q <= -2) { s = -2 - q; continue; }
            s = q; t--;
        }
        for (int i = 0; i < W; i++) conf[i] /= w[i].len;
    }
done:
    free(first); free(ed); free(now); free(nx); free(in); free(inb); free(back); free(bound);
    return ok;
}
