/* fhwords: tells server Lua which words of a line of a song somebody really sang (Garry's Mod, Windows, 64-bit).
 * It gets sound from Lua and gives back how sure it is of each word. Everything happens on this computer, on a thread of its own with
 * little priority: nothing is written to disk, nothing is sent anywhere. It needs a folder "fhwords" next to it with
 *   onnxruntime.dll          Microsoft's ONNX Runtime 1.28
 *   en.onnx, en.txt          NVIDIA parakeet-tdt_ctc-110m (CC BY 4.0), as exported by sherpa-onnx
 *   ru.onnx, ru.txt          GigaAM v3 CTC (MIT), as exported by sherpa-onnx
 *   require("fhwords")
 *   fhwords.Load("en")                         gets a language ready (it takes a second or two, the game doesn't wait)
 *   fhwords.Judge(ticket, "en", pcm, "words")  pcm = 16-bit samples, 24000 a second
 *   fhwords.Poll() -> nil, or ticket, {how sure of each word, 0..1}, {what it cost to believe that}, {letters}, "what it heard", milliseconds
 *   fhwords.State("en") -> "" / "loading" / "ready" / what went wrong, how many are waiting
 *   fhwords.Unload()                           gives the memory back
 */
#include "core.h"
#include "onnxruntime_c_api.h"
#ifdef _WIN32
#include <windows.h>
#include <stdio.h>
#include <wchar.h>
typedef CRITICAL_SECTION Lock; typedef CONDITION_VARIABLE Cond;
#define lock_init(l) InitializeCriticalSection(l)
#define lock(l) EnterCriticalSection(l)
#define unlock(l) LeaveCriticalSection(l)
#define cond_init(c) InitializeConditionVariable(c)
#define cond_wait(c, l) SleepConditionVariableCS(c, l, INFINITE)
#define cond_wake(c) WakeConditionVariable(c)
#define EXPORT __declspec(dllexport)
static double millis(void) { LARGE_INTEGER a, f; QueryPerformanceCounter(&a); QueryPerformanceFrequency(&f); return 1000.0 * a.QuadPart / f.QuadPart; }
#else
#include <pthread.h>
#include <dlfcn.h>
#include <time.h>
#include <stdio.h>
typedef pthread_mutex_t Lock; typedef pthread_cond_t Cond;
#define lock_init(l) pthread_mutex_init(l, 0)
#define lock(l) pthread_mutex_lock(l)
#define unlock(l) pthread_mutex_unlock(l)
#define cond_init(c) pthread_cond_init(c, 0)
#define cond_wait(c, l) pthread_cond_wait(c, l)
#define cond_wake(c) pthread_cond_signal(c)
#define EXPORT __attribute__((visibility("default")))
static double millis(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000.0 + t.tv_nsec / 1e6; }
#endif

/* ---- Lua ---- */
typedef struct lua_State lua_State;
typedef int (*lua_CFunction)(lua_State *);
#define GLOBALS (-10002)
#define API(X) \
 X(void, lua_pushcclosure, (lua_State *, lua_CFunction, int)) X(void, lua_setfield, (lua_State *, int, const char *)) \
 X(void, lua_createtable, (lua_State *, int, int)) X(void, lua_pushlstring, (lua_State *, const char *, size_t)) \
 X(void, lua_pushstring, (lua_State *, const char *)) X(void, lua_pushnumber, (lua_State *, double)) X(void, lua_rawseti, (lua_State *, int, int)) \
 X(double, lua_tonumber, (lua_State *, int)) X(const char *, lua_tolstring, (lua_State *, int, size_t *)) X(void, lua_pushnil, (lua_State *)) \
 X(int, lua_type, (lua_State *, int))
#define X(r, n, a) static r (*p_##n) a;
API(X)
#undef X

/* ---- what there is to do ---- */
enum { MOST_WORDS = 120, MOST_TEXT = 4000, MOST_SOUND = 24000 * 24, MOST_JOBS = 64 };
typedef struct Job { struct Job *next; int ticket, lang, n; unsigned life; int16_t *pcm; char text[MOST_TEXT]; } Job;
typedef struct Res { struct Res *next; int ticket, words, ms; float conf[MOST_WORDS], cost[MOST_WORDS]; int len[MOST_WORDS]; char heard[600]; } Res;
#ifndef _WIN32
static const char *const NAME[2] = {"en", "ru"};
#endif
static struct Lang { int state; char why[200]; OrtSession *s; char *in[2], *out; Ear ear; Vocab v; char *txt; } lang[2];   /* state: 0 not there, 1 loading, 2 ready, -1 broken */
static Lock mx; static Cond cv; static int started, waiting, drop; static unsigned life;
static Job *jobs, *lastJob; static Res *results, *lastRes;
static const OrtApi *ort; static OrtEnv *env; static OrtMemoryInfo *mem; static int threads = 3;

static void why(struct Lang *l, const char *s) { size_t n = strlen(s); if (n > sizeof l->why - 1) n = sizeof l->why - 1; lock(&mx); memcpy(l->why, s, n); l->why[n] = 0; l->state = -1; unlock(&mx); }
static int bad(struct Lang *l, OrtStatus *st) { if (!st) return 0; if (l) why(l, ort->GetErrorMessage(st)); ort->ReleaseStatus(st); return 1; }
#ifdef _WIN32
static wchar_t dir[600];
typedef struct { OrtThreadWorkerFn fn; void *arg; } Go;
static DWORD WINAPI go(LPVOID p) { Go g = *(Go *)p; free(p); g.fn(g.arg); return 0; }
static OrtCustomThreadHandle make(void *o, OrtThreadWorkerFn fn, void *arg) {
    (void)o; Go *g = malloc(sizeof *g); if (!g) return NULL; g->fn = fn; g->arg = arg;
    HANDLE h = CreateThread(NULL, 4 << 20, go, g, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL); if (!h) { free(g); return NULL; }
    SetThreadPriority(h, THREAD_PRIORITY_LOWEST); return (OrtCustomThreadHandle)h;
}
static void join(OrtCustomThreadHandle h) { WaitForSingleObject((HANDLE)h, INFINITE); CloseHandle((HANDLE)h); }
static char *slurp(const wchar_t *name) {
    wchar_t p[700]; _snwprintf(p, 700, L"%ls%ls", dir, name); p[699] = 0;
    HANDLE f = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL); if (f == INVALID_HANDLE_VALUE) return NULL;
    DWORD n = GetFileSize(f, NULL), got = 0; char *b = n < 4000000 ? malloc((size_t)n + 1) : NULL;
    if (b && (!ReadFile(f, b, n, &got, NULL) || got != n)) { free(b); b = NULL; } if (b) b[n] = 0; CloseHandle(f); return b;
}
#else
static char dir[600] = "./fhwords/";
static char *slurp(const char *name) {
    char p[700]; snprintf(p, sizeof p, "%s%s", dir, name); FILE *f = fopen(p, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f); char *b = malloc(n + 1); if (b) { b[fread(b, 1, n, f)] = 0; } fclose(f); return b;
}
#endif

/* ---- the recognizer. Only ever touched by the thread below ---- */
static int runtime(struct Lang *l) {
    if (ort) return 1;
#ifdef _WIN32
    wchar_t p[700]; _snwprintf(p, 700, L"%lsonnxruntime.dll", dir); p[699] = 0;
    HMODULE h = LoadLibraryExW(p, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!h) { why(l, GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES ? "onnxruntime.dll is missing" : "onnxruntime.dll doesn't start"); return 0; }
    const OrtApiBase *(ORT_API_CALL *base)(void) = (void *)GetProcAddress(h, "OrtGetApiBase");
#else
    void *h = dlopen("libonnxruntime.so", RTLD_NOW); if (!h) { why(l, dlerror()); return 0; }
    const OrtApiBase *(*base)(void) = (const OrtApiBase *(*)(void))dlsym(h, "OrtGetApiBase");
#endif
    const OrtApi *a = base ? base()->GetApi(20) : NULL;
    if (!a) { why(l, "onnxruntime.dll is the wrong version"); return 0; }
    ort = a;
    if (bad(l, ort->CreateEnv(ORT_LOGGING_LEVEL_FATAL, "fhwords", &env)) || bad(l, ort->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem))) { ort = NULL; return 0; }
    bad(NULL, ort->DisableTelemetryEvents(env));
    return 1;
}
static void forget(struct Lang *l) {
    if (l->s) ort->ReleaseSession(l->s);
    if (ort) { OrtAllocator *al; if (!bad(NULL, ort->GetAllocatorWithDefaultOptions(&al))) for (int i = 0; i < 3; i++) { char **q = i < 2 ? &l->in[i] : &l->out; if (*q) bad(NULL, ort->AllocatorFree(al, *q)); *q = NULL; } }
    l->s = NULL; ear_free(&l->ear); free(l->v.t); l->v.t = NULL; free(l->txt); l->txt = NULL;
}
static int ready(int g) {
    struct Lang *l = &lang[g];
    lock(&mx); int s = l->state; if (!s) l->state = 1; unlock(&mx);
    if (s == 2 || s < 0) return s == 2;
    if (!runtime(l)) return 0;
    OrtSessionOptions *so = NULL; OrtAllocator *al = NULL;
    if (bad(l, ort->CreateSessionOptions(&so))) return 0;
    int no = bad(l, ort->SetIntraOpNumThreads(so, threads)) || bad(l, ort->SetInterOpNumThreads(so, 1)) || bad(l, ort->SetSessionGraphOptimizationLevel(so, ORT_ENABLE_ALL))
        || bad(l, ort->AddSessionConfigEntry(so, "session.intra_op.allow_spinning", "0")) || bad(l, ort->DisableMemPattern(so)) || bad(l, ort->DisableCpuMemArena(so));
#ifdef _WIN32
    no = no || bad(l, ort->SessionOptionsSetCustomCreateThreadFn(so, make)) || bad(l, ort->SessionOptionsSetCustomJoinThreadFn(so, join));
    wchar_t p[700]; _snwprintf(p, 700, L"%ls%ls.onnx", dir, g ? L"ru" : L"en"); p[699] = 0;
    l->txt = slurp(g ? L"ru.txt" : L"en.txt");
#else
    char p[700]; snprintf(p, sizeof p, "%s%s.onnx", dir, NAME[g]); l->txt = slurp(g ? "ru.txt" : "en.txt");
#endif
    no = no || bad(l, ort->CreateSession(env, p, so, &l->s));
    ort->ReleaseSessionOptions(so);
    if (!no && !l->txt) { why(l, "the list of letters (.txt) is missing"); no = 1; }
    no = no || bad(l, ort->GetAllocatorWithDefaultOptions(&al)) || bad(l, ort->SessionGetInputName(l->s, 0, al, &l->in[0])) || bad(l, ort->SessionGetInputName(l->s, 1, al, &l->in[1])) || bad(l, ort->SessionGetOutputName(l->s, 0, al, &l->out));
    if (!no && (!vocab_read(&l->v, l->txt, 8192) || !ear_init(&l->ear, g ? GIGA : NEMO))) { why(l, "the list of letters (.txt) makes no sense"); no = 1; }
    if (no) { char keep[200]; memcpy(keep, l->why, 200); if (ort) forget(l); why(l, keep[0] ? keep : "it doesn't start"); return 0; }
    lock(&mx); l->state = 2; unlock(&mx);
    return 1;
}
static void heard(const Vocab *v, const float *lp, int T, int V, char *out, int most) {
    int p = -1, n = 0;
    for (int t = 0; t < T; t++) {
        const float *l = lp + (size_t)t * V; int k = 0; for (int i = 1; i < V; i++) if (l[i] > l[k]) k = i;
        if (k != p && k != v->blank && k < v->n && v->t[k].raw) {
            const char *s = v->t[k].raw; int m = v->t[k].rawlen;
            if (m >= 3 && !memcmp(s, "\xE2\x96\x81", 3)) { if (n && n < most - 1) out[n++] = ' '; s += 3; m -= 3; }
            if (n + m < most) { memcpy(out + n, s, m); n += m; }
        }
        p = k;
    }
    out[n] = 0;
}
static void work(const Job *j, Res *r) {
    struct Lang *l = &lang[j->lang];
    double t0 = millis();
    float *x = malloc(((size_t)j->n + 16) * sizeof(float)), *f = NULL; Word *w = malloc(MOST_WORDS * sizeof *w);
    OrtValue *in[2] = {0}, *out = NULL; OrtTensorTypeAndShapeInfo *info = NULL;
    r->words = 0;
    if (!x || !w) goto done;
    int W = words_read(j->text, w, MOST_WORDS), n = slower(j->pcm, j->n, x), T = ear_run(&l->ear, x, n, &f);
    /* (words nobody can have sung because there wasn't any sound: not even an answer from the recognizer is needed) */
    for (int i = 0; i < W; i++) { r->conf[i] = r->cost[i] = 0; r->len[i] = w[i].len; }
    if (T >= 24) {
        int64_t shape[3] = {1, l->ear.mel, T}, one = 1, len = T;
        const char *ins[2] = {l->in[0], l->in[1]}, *outs[1] = {l->out};
        if (bad(NULL, ort->CreateTensorWithDataAsOrtValue(mem, f, (size_t)T * l->ear.mel * 4, shape, 3, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in[0]))
            || bad(NULL, ort->CreateTensorWithDataAsOrtValue(mem, &len, 8, &one, 1, ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64, &in[1]))
            || bad(NULL, ort->Run(l->s, NULL, ins, (const OrtValue *const *)in, 2, outs, 1, &out))) goto done;
        float *lp = NULL; size_t dims = 0; int64_t d[3] = {0};
        if (bad(NULL, ort->GetTensorTypeAndShape(out, &info)) || bad(NULL, ort->GetDimensionsCount(info, &dims)) || dims != 3 || bad(NULL, ort->GetDimensions(info, d, 3)) || bad(NULL, ort->GetTensorMutableData(out, (void **)&lp))) goto done;
        if (d[0] != 1 || d[1] < 1 || d[1] > 4000 || d[2] < l->v.n || d[2] > 20000) goto done;
        if (!judge(lp, (int)d[1], (int)d[2], &l->v, w, W, &RULES, r->conf, NULL, r->cost)) goto done;
        heard(&l->v, lp, (int)d[1], (int)d[2], r->heard, sizeof r->heard);
    }
    r->words = W;
done:
    if (info) ort->ReleaseTensorTypeAndShapeInfo(info);
    if (out) ort->ReleaseValue(out);
    for (int i = 0; i < 2; i++) if (in[i]) ort->ReleaseValue(in[i]);
    free(x); free(f); free(w);
    r->ms = (int)(millis() - t0);
}
#ifdef _WIN32
static DWORD WINAPI worker(LPVOID u) {
#else
static void *worker(void *u) {
#endif
    (void)u;
    for (;;) {
        lock(&mx);
        while (!jobs && !drop) cond_wait(&cv, &mx);
        if (drop) {
            drop = 0; unlock(&mx);
            for (int g = 0; g < 2; g++) { lock(&mx); int s = lang[g].state; if (s == 2) lang[g].state = 0; unlock(&mx); if (s == 2) forget(&lang[g]); }
            continue;
        }
        Job *j = jobs; jobs = j->next; if (!jobs) lastJob = NULL; unlock(&mx);
        int ok = ready(j->lang); Res *r = j->pcm ? calloc(1, sizeof *r) : NULL;
        if (r) { r->ticket = j->ticket; if (ok) work(j, r); }
        lock(&mx);
        waiting--;
        /* (somebody has started all over in the meantime: nobody's waiting for this any more) */
        if (r && j->life != life) { free(r); r = NULL; }
        if (r) { if (lastRes) lastRes->next = r; else results = r; lastRes = r; }
        unlock(&mx);
        free(j->pcm); free(j);
    }
    return 0;
}
static int start(void) {
    if (started) return 1;
#ifdef _WIN32
    HANDLE h = CreateThread(NULL, 8 << 20, worker, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL); if (!h) return 0;
    SetThreadPriority(h, THREAD_PRIORITY_LOWEST); CloseHandle(h);
#else
    pthread_t h; if (pthread_create(&h, 0, worker, 0)) return 0; pthread_detach(h);
#endif
    return started = 1;
}
static int which(lua_State *L, int i) { const char *s = p_lua_type(L, i) == 4 ? p_lua_tolstring(L, i, NULL) : NULL; return s && !strcmp(s, "ru") ? 1 : s && !strcmp(s, "en") ? 0 : -1; }
static int add(int g, int ticket, const char *pcm, size_t bytes, const char *text, size_t tl) {
    Job *j = calloc(1, sizeof *j); if (!j || !start()) { free(j); return 0; }
    j->lang = g; j->ticket = ticket; j->n = (int)(bytes / 2 > MOST_SOUND ? MOST_SOUND : bytes / 2);
    if (pcm) { j->pcm = malloc((size_t)j->n * 2 + 2); if (!j->pcm) { free(j); return 0; } memcpy(j->pcm, pcm, (size_t)j->n * 2); }
    if (tl > MOST_TEXT - 1) tl = MOST_TEXT - 1;
    if (text) memcpy(j->text, text, tl);
    lock(&mx);
    if (waiting >= MOST_JOBS) { unlock(&mx); free(j->pcm); free(j); return 0; }
    j->life = life; if (lastJob) lastJob->next = j; else jobs = j; lastJob = j; waiting++;
    cond_wake(&cv); unlock(&mx);
    return 1;
}
static int l_load(lua_State *L) {
    int g = which(L, 1), ok = 0;
    if (g >= 0) { lock(&mx); int s = lang[g].state, d = drop; if (!s) lang[g].state = 1; unlock(&mx); ok = s < 0 ? 0 : s && !d ? 1 : add(g, 0, NULL, 0, NULL, 0); }
    if (ok) p_lua_pushnumber(L, 1); else p_lua_pushnil(L);
    return 1;
}
static int l_judge(lua_State *L) {
    int g = which(L, 2); size_t n = 0, m = 0; const char *pcm = p_lua_type(L, 3) == 4 ? p_lua_tolstring(L, 3, &n) : NULL, *txt = p_lua_type(L, 4) == 4 ? p_lua_tolstring(L, 4, &m) : NULL;
    int s = -1; if (g >= 0) { lock(&mx); s = lang[g].state; unlock(&mx); }
    if (s < 0 || !pcm || !txt || !add(g, (int)p_lua_tonumber(L, 1), pcm, n, txt, m)) p_lua_pushnil(L); else p_lua_pushnumber(L, 1);
    return 1;
}
static int l_poll(lua_State *L) {
    lock(&mx); Res *r = results; if (r) { results = r->next; if (!results) lastRes = NULL; } unlock(&mx);
    if (!r) { p_lua_pushnil(L); return 1; }
    p_lua_pushnumber(L, r->ticket);
    p_lua_createtable(L, r->words, 0); for (int i = 0; i < r->words; i++) { p_lua_pushnumber(L, r->conf[i]); p_lua_rawseti(L, -2, i + 1); }
    p_lua_createtable(L, r->words, 0); for (int i = 0; i < r->words; i++) { p_lua_pushnumber(L, r->cost[i]); p_lua_rawseti(L, -2, i + 1); }
    p_lua_createtable(L, r->words, 0); for (int i = 0; i < r->words; i++) { p_lua_pushnumber(L, r->len[i]); p_lua_rawseti(L, -2, i + 1); }
    p_lua_pushstring(L, r->heard); p_lua_pushnumber(L, r->ms);
    free(r); return 6;
}
static int l_state(lua_State *L) {
    int g = which(L, 1); char s[200] = "there is no such language"; int n;
    lock(&mx); n = waiting; if (g >= 0) { if (lang[g].state < 0) memcpy(s, lang[g].why, 200); else strcpy(s, lang[g].state == 2 ? "ready" : lang[g].state ? "loading" : ""); } unlock(&mx);
    p_lua_pushstring(L, s); p_lua_pushnumber(L, n); return 2;
}
/* nothing that's still waiting matters any more */
static void clear(void) {
    lock(&mx);
    life++;
    while (jobs) { Job *j = jobs; jobs = j->next; waiting--; if (!j->pcm && lang[j->lang].state == 1) lang[j->lang].state = 0; free(j->pcm); free(j); } lastJob = NULL;
    while (results) { Res *r = results; results = r->next; free(r); } lastRes = NULL;
    if (started) { drop = 1; cond_wake(&cv); }
    unlock(&mx);
}
static int l_unload(lua_State *L) { (void)L; clear(); return 0; }

EXPORT int gmod13_open(lua_State *L) {
    static int once;
#ifdef _WIN32
    HMODULE h = GetModuleHandleA("lua_shared.dll"), me = NULL;
    if (!h) return 0;
#define X(r, n, a) if (!(p_##n = (r (*) a)(void *)GetProcAddress(h, #n))) return 0;
    API(X)
#undef X
    /* (the thread lives in this file, so the file has to stay, even if the game lets go of it) */
    if (!once && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)(void *)gmod13_open, &me)) {
        DWORD n = GetModuleFileNameW(me, dir, 580); while (n && dir[n - 1] != L'\\' && dir[n - 1] != L'/') n--;
        wcscpy(dir + n, L"fhwords\\"); lock_init(&mx); cond_init(&cv); once = 1;
    }
#else
#define X(r, n, a) if (!(p_##n = (r (*) a)dlsym(RTLD_DEFAULT, #n))) return 0;
    API(X)
#undef X
    if (!once) { lock_init(&mx); cond_init(&cv); once = 1; }
#endif
    if (!once) return 0;
    p_lua_createtable(L, 0, 6);
    p_lua_pushcclosure(L, l_load, 0); p_lua_setfield(L, -2, "Load");
    p_lua_pushcclosure(L, l_judge, 0); p_lua_setfield(L, -2, "Judge");
    p_lua_pushcclosure(L, l_poll, 0); p_lua_setfield(L, -2, "Poll");
    p_lua_pushcclosure(L, l_state, 0); p_lua_setfield(L, -2, "State");
    p_lua_pushcclosure(L, l_unload, 0); p_lua_setfield(L, -2, "Unload");
    p_lua_pushnumber(L, 1); p_lua_setfield(L, -2, "Version");
    p_lua_setfield(L, GLOBALS, "fhwords");
    return 0;
}
EXPORT int gmod13_close(lua_State *L) { (void)L; clear(); return 0; }
#ifdef _WIN32
BOOL WINAPI DllMain(HINSTANCE h, DWORD r, LPVOID x) { (void)x; if (r == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(h); return TRUE; }
#endif
