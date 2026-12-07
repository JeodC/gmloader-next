#ifdef DEBUG
#include <algorithm>
#include <map>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <string.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
#include <vector>
#include "platform.h"
#include "debug.h"

extern "C" uint64_t rt64_rsp;
TraceRing rt64_trace;

static void (*rehook_lift)(void *, int);
static uintptr_t text_lo, text_hi, runner_anchor;

static bool in_text(uintptr_t a)
{
    return a >= text_lo && a < text_hi;
}

static std::string show(const RValue *v)
{
    char b[64];
    switch (v->kind & MASK_KIND_RVALUE) {
    case VALUE_REAL:
        snprintf(b, sizeof b, "%g", v->rvalue.val);
        return b;
    case VALUE_STRING:
        return v->rvalue.str && v->rvalue.str->m_thing
                   ? std::string("\"") + (const char *)v->rvalue.str->m_thing + "\""
                   : "\"\"";
    case VALUE_UNDEFINED:
        return "undefined";
    case VALUE_INT32:
        snprintf(b, sizeof b, "%d", v->rvalue.v32);
        return b;
    case VALUE_INT64:
        snprintf(b, sizeof b, "%lld", v->rvalue.v64);
        return b;
    case VALUE_BOOL:
        return v->rvalue.val != 0 ? "true" : "false";
    default:
        snprintf(b, sizeof b, "(kind %u)", v->kind & MASK_KIND_RVALUE);
        return b;
    }
}

static void *frame_hook;
static void (*runner_frame)();
static double fps_every;

static const size_t PROF_DEPTH = 32, PROF_MAX = 1 << 16;
static const char *prof_path;
static volatile sig_atomic_t prof_toggle;
static bool prof_on;
static timer_t prof_timer;
static uintptr_t *prof, prof_lo, prof_hi;
static size_t prof_n;
static uintptr_t prof_x64_top;

static bool is_call(uint32_t insn)
{
    return (insn & 0xfc000000) == 0x94000000 || (insn & 0xfffffc1f) == 0xd63f0000;
}

static size_t x64_run(uintptr_t &sp, uintptr_t *s, size_t room)
{
    size_t n = 0;
    if (sp > prof_x64_top || prof_x64_top - sp > (8u << 20))
        return 0;
    for (sp &= ~(uintptr_t)7; sp < prof_x64_top && n < room; sp += 8) {
        uintptr_t v = *(uintptr_t *)sp;
        if (v < text_lo + 8 || !in_text(v) || v & 3)
            continue;
        const uint32_t *at = (const uint32_t *)v;
        if (!is_call(at[-1]))
            continue;
        s[n++] = v;
        if (is_call(at[-2]) && (at[0] & 0xfc000000) == 0x14000000) {
            sp += 8;
            break;
        }
    }
    return n;
}

static void on_prof(int, siginfo_t *, void *ctx)
{
    if (prof_n == PROF_MAX)
        return;
    const auto &m = ((ucontext_t *)ctx)->uc_mcontext;
    uintptr_t *s = prof + PROF_DEPTH * prof_n++, fp = m.regs[29], sp = rt64_rsp;
    size_t d = 0;
    bool game = in_text(m.pc);
    s[d++] = m.pc;
    s[d++] = m.regs[30];
    if (prof_x64_top && game) {
        sp = m.regs[28];
        d += x64_run(sp, s + d, PROF_DEPTH - d);
        game = false;
    }
    while (d < PROF_DEPTH && fp >= prof_lo && fp + 16 <= prof_hi && !(fp & 7)) {
        uintptr_t ret = ((uintptr_t *)fp)[1];
        if (prof_x64_top && game && !in_text(ret))
            d += x64_run(sp, s + d, PROF_DEPTH - d);
        if (d < PROF_DEPTH)
            s[d++] = ret;
        game = in_text(ret);
        fp = ((uintptr_t *)fp)[0] > fp ? ((uintptr_t *)fp)[0] : 0;
    }
    while (d < PROF_DEPTH)
        s[d++] = 0;
}

static void prof_start()
{
    if (!prof && !(prof = (uintptr_t *)malloc(sizeof *prof * PROF_DEPTH * PROF_MAX))) {
        warning("[locket] out of memory for the profile\n");
        return;
    }
    pthread_attr_t a;
    void *lo;
    size_t size;
    pthread_getattr_np(pthread_self(), &a);
    pthread_attr_getstack(&a, &lo, &size);
    pthread_attr_destroy(&a);
    prof_lo = (uintptr_t)lo;
    prof_hi = prof_lo + size;
    prof_n = 0;
    sigevent ev;
    memset(&ev, 0, sizeof ev);
    ev.sigev_notify = SIGEV_THREAD_ID;
    ev.sigev_signo = SIGPROF;
    ev._sigev_un._tid = (pid_t)syscall(SYS_gettid);
    itimerspec every{{0, 1000000}, {0, 1000000}};
    clockid_t clock = getenv("LIBLOCKET_PROFILE_WALL") ? CLOCK_MONOTONIC : CLOCK_THREAD_CPUTIME_ID;
    if (timer_create(clock, &ev, &prof_timer) || timer_settime(prof_timer, 0, &every, nullptr)) {
        warning("[locket] cannot start the profile\n");
        return;
    }
    prof_on = true;
    warning("[locket] profiling\n");
}

static void prof_stop()
{
    timer_delete(prof_timer);
    prof_on = false;
    FILE *f = fopen(prof_path, "wb");
    if (!f) {
        warning("[locket] cannot write %s\n", prof_path);
        return;
    }
    fprintf(f, "text %lx %lx\nrunner %lx\n", (unsigned long)text_lo, (unsigned long)text_hi,
            (unsigned long)runner_anchor);
    if (FILE *m = fopen("/proc/self/maps", "r")) {
        char line[512];
        while (fgets(line, sizeof line, m))
            fprintf(f, "map %s", line);
        fclose(m);
    }
    fprintf(f, "samples %zu %zu\n", prof_n, PROF_DEPTH);
    fwrite(prof, sizeof *prof * PROF_DEPTH, prof_n, f);
    fclose(f);
    warning("[locket] %zu samples in %s\n", prof_n, prof_path);
}

static double now_ms()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

static long status_kb(const char *field)
{
    char line[128];
    long kb = -1;
    FILE *f = fopen("/proc/self/status", "r");
    if (!f)
        return kb;
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, field, strlen(field)))
            kb = atol(line + strlen(field) + 1);
    fclose(f);
    return kb;
}

static void counted_frame()
{
    rehook_lift(frame_hook, 1);
    runner_frame();
    rehook_lift(frame_hook, 0);
    if (prof_toggle) {
        prof_toggle = 0;
        prof_on ? prof_stop() : prof_start();
    }
    if (fps_every <= 0)
        return;
    static double start = now_ms(), last = start, longest;
    static unsigned frames;
    double t = now_ms();
    if (t - last > longest)
        longest = t - last;
    last = t;
    frames++;
    if (t - start >= fps_every * 1e3) {
        warning("[locket] %.1f fps, longest frame %.0f ms, %ld MB in use (peak %ld MB)\n", frames * 1e3 / (t - start),
                longest, status_kb("VmRSS") / 1024, status_kb("VmHWM") / 1024);
        start = t;
        frames = 0;
        longest = 0;
    }
}

static void watch_frames(const gml_plugin_api_t *api)
{
    const char *every = getenv("LIBLOCKET_FPS");
    fps_every = every ? atof(every) : 0;
    prof_path = getenv("LIBLOCKET_PROFILE");
    if (fps_every <= 0 && !prof_path)
        return;
    if (prof_path) {
        prof_x64_top = rt64_rsp;
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_sigaction = on_prof;
        sa.sa_flags = SA_SIGINFO | SA_RESTART;
        sigaction(SIGPROF, &sa, nullptr);
        sa.sa_sigaction = nullptr;
        sa.sa_handler = [](int) { prof_toggle = 1; };
        sa.sa_flags = SA_RESTART;
        sigaction(SIGUSR2, &sa, nullptr);
    }
    runner_frame = (decltype(runner_frame))api->resolve_symbol("_Z9Draw_Roomv");
    if (runner_frame)
        frame_hook = api->rehook("_Z9Draw_Roomv", (void *)counted_frame);
}

static bool tracing;

static void show_arg(uint64_t a)
{
    RValue rv;
    iovec local{&rv, sizeof rv}, remote{(void *)a, sizeof rv};
    if (a > 0x10000 && !(a & 7) && process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == sizeof rv &&
        (rv.kind & MASK_KIND_RVALUE) <= VALUE_REF)
        fprintf(stderr, " %llx(kind %u, %llx)", (unsigned long long)a, rv.kind & MASK_KIND_RVALUE,
                (unsigned long long)rv.rvalue.v64);
    else
        fprintf(stderr, " %llx", (unsigned long long)a);
}

static void dump_kind(const char *msg, bool whole = false)
{
    static std::vector<std::string> kinds;
    std::string kind(msg, strcspn(msg, "0123456789"));
    if (kinds.size() >= 16 || std::find(kinds.begin(), kinds.end(), kind) != kinds.end())
        return;
    char path[64];
    snprintf(path, sizeof path, "/tmp/locket_trace_%zu.bin", kinds.size());
    kinds.push_back(kind);
    warning("[locket] %s: \"%s\"\n", path, msg);
    FILE *f = fopen(path, "wb");
    if (!f)
        return;
    const uint32_t n = whole ? 1 << 21 : 1 << 16, mask = (1 << 21) - 1;
    fwrite(&text_lo, 8, 1, f);
    fwrite(&n, 4, 1, f);
    fwrite(&n, 4, 1, f);
    for (uint32_t k = 0; k < n; k++)
        fwrite(&rt64_trace.e[(rt64_trace.n - n + k) & mask], sizeof rt64_trace.e[0], 1, f);
    fclose(f);
}

void debug_error(const char *msg)
{
    if (!tracing)
        return;
    static int shown;
    dump_kind(msg);
    if (shown++ < 4) {
        warning("[locket] \"%s\" after these calls, oldest first:\n", msg);
        for (uint32_t k = 0; k < 24; k++) {
            const auto &e = rt64_trace.e[(rt64_trace.n - 24 + k) & ((1 << 21) - 1)];
            fprintf(stderr, "  %4llx from text+%llx", (unsigned long long)e.id, (unsigned long long)(e.ret - text_lo));
            show_arg(e.a0);
            show_arg(e.a1);
            show_arg(e.a2);
            fputc('\n', stderr);
        }
    }
}

static FunctionEntry **runner_functions;
static RValue *(*runner_call_legacy)(void *, void *, RValue *, int, int, RValue **);
static void *call_legacy_hook;
static std::vector<std::string> log_prefixes;
static std::map<std::string, std::string> logged_last;
static FILE *capture;

static void captured(const char *format, ...)
{
    timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    fprintf(capture, "%lld.%03ld ", (long long)ts.tv_sec, ts.tv_nsec / 1000000);
    va_list ap;
    va_start(ap, format);
    vfprintf(capture, format, ap);
    va_end(ap);
    fputc('\n', capture);
    static unsigned lines;
    if (++lines % 256 == 0)
        fflush(capture);
}

static unsigned long long last_caller()
{
    return rt64_trace.e[(rt64_trace.n - 1) & ((1 << 21) - 1)].ret - text_lo;
}

static RValue *logged_call(void *self, void *other, RValue *ret, int argc, int id, RValue **args)
{
    rehook_lift(call_legacy_hook, 1);
    runner_call_legacy(self, other, ret, argc, id, args);
    rehook_lift(call_legacy_hook, 0);
    const char *name = (*runner_functions)[id].f_name;
    bool wanted = false;
    for (const std::string &p : log_prefixes)
        wanted |= !strncmp(name, p.c_str(), p.size());
    if (!wanted)
        return ret;
    std::string key = name;
    for (int k = 0; k < argc; k++)
        key += (k ? ", " : "(") + show(args[k]);
    key += argc ? ")" : "()";
    std::string res = show(ret);
    if (capture)
        captured("%s = %s (text+%llx)", key.c_str(), res.c_str(), last_caller());
    std::string &last = logged_last[key];
    if (last != res) {
        last = res;
        std::string line = key + " = " + res;
        warning("[locket] %s (text+%llx)\n", line.c_str(), last_caller());
        const char *dump = getenv("LIBLOCKET_DUMP");
        if (dump && *dump && line.find(dump) != std::string::npos)
            dump_kind(line.c_str(), true);
    }
    return ret;
}

static void log_builtins(const gml_plugin_api_t *api)
{
    const char *list = getenv("LIBLOCKET_LOG");
    if (!list || !*list)
        return;
    for (; *list; list += strcspn(list, ",") + (list[strcspn(list, ",")] != 0))
        log_prefixes.emplace_back(list, strcspn(list, ","));
    const char *sym = "_Z24YYGML_CallLegacyFunctionP9CInstanceS0_R8YYRValueiiPPS1_";
    runner_functions = (FunctionEntry **)api->resolve_symbol("the_functions");
    runner_call_legacy = (decltype(runner_call_legacy))api->resolve_symbol(sym);
    if (runner_functions && runner_call_legacy)
        call_legacy_hook = api->rehook(sym, (void *)logged_call);
}

#define CAPTURED(name, params, args, format, ...) \
    static void *name##_hook; \
    static uint64_t (*runner_##name) params; \
    static uint64_t name params \
    { \
        rehook_lift(name##_hook, 1); \
        uint64_t r = runner_##name args; \
        rehook_lift(name##_hook, 0); \
        captured(#name format " (text+%llx)", __VA_ARGS__, last_caller()); \
        return r; \
    }
CAPTURED(surface_set_target_ext, (int i, int s, int d), (i, s, d), "(%d, %d, %d) = %d", i, s, d, (int)(r & 1))
CAPTURED(surface_reset_target, (), (), "()%s", "")
CAPTURED(shader_set, (int s), (s), "(%d)", s)
CAPTURED(shader_reset, (), (), "()%s", "")
CAPTURED(draw_clear, (unsigned c), (c), "(%x)", c)
CAPTURED(draw_clear_alpha, (unsigned c, float a), (c, a), "(%x, %g)", c, a)
CAPTURED(draw_sprite_ext,
         (void *self, int spr, float img, float x, float y, float xs, float ys, float rot, int col, float alpha),
         (self, spr, img, x, y, xs, ys, rot, col, alpha), "(%d, %g, %g, %g, %g, %g, %g, %x, %g)", spr, img, x, y, xs,
         ys, rot, col, alpha)
CAPTURED(draw_room, (), (), "()%s", "")
#undef CAPTURED

static void capture_direct(const gml_plugin_api_t *api)
{
    const char *path = getenv("LIBLOCKET_CAPTURE");
    if (!path || !*path || !(capture = fopen(path, "w")))
        return;
#define HOOK(sym, name) \
    runner_##name = (decltype(runner_##name))api->resolve_symbol(sym); \
    name##_hook = api->rehook(sym, (void *)name);
    HOOK("_Z28YYGML_surface_set_target_extiii", surface_set_target_ext)
    HOOK("_Z26YYGML_surface_reset_targetv", surface_reset_target)
    HOOK("_Z16YYGML_shader_seti", shader_set)
    HOOK("_Z18YYGML_shader_resetv", shader_reset)
    HOOK("_Z13GR_Draw_Clearj", draw_clear)
    HOOK("_Z19GR_Draw_Clear_Alphajf", draw_clear_alpha)
    HOOK("_Z21YYGML_draw_sprite_extP9CInstanceiffffffif", draw_sprite_ext)
    HOOK("_Z9Draw_Roomv", draw_room)
#undef HOOK
}

struct Seen {
    char *self;
    RValue *last;
    int32_t n;
};

struct Watched {
    void (*fn)(char *, char *);
    const char *name;
    Seen seen[8];
    unsigned calls, next;
};

static Watched watches[8];
static const char *const *const *var_names;
static struct {
    int watched;
    int32_t slot;
    unsigned at;
    double value;
} pokes[16];
static int n_pokes;

static void changes(Watched &w, char *self)
{
    RValue *v = *(RValue **)(self + 8);
    int32_t n = v ? *(int32_t *)(self + 96) : 0;
    Seen *s = nullptr;
    for (Seen &e : w.seen)
        if (e.self == self && e.n == n)
            s = &e;
    if (!s) {
        s = &w.seen[w.next++ % 8];
        warning("[locket] %s: instance %p, %d variables\n", w.name, (void *)self, n);
        for (int32_t k = 0; k < n; k++)
            if (v[k].rvalue.v64 || (v[k].kind & MASK_KIND_RVALUE) != VALUE_REAL)
                warning("[locket]   %s = %s\n", *var_names[k], show(&v[k]).c_str());
        free(s->last);
        s->last = (RValue *)malloc(sizeof(RValue) * (size_t)(n ? n : 1));
        memcpy(s->last, v, sizeof(RValue) * (size_t)n);
        s->self = self;
        s->n = n;
        return;
    }
    for (int32_t k = 0; k < n; k++) {
        if (!memcmp(&v[k], &s->last[k], sizeof(RValue)))
            continue;
        char was[64];
        if ((s->last[k].kind & MASK_KIND_RVALUE) == VALUE_REAL)
            snprintf(was, sizeof was, "%g", s->last[k].rvalue.val);
        else
            snprintf(was, sizeof was, "(kind %u)", s->last[k].kind & MASK_KIND_RVALUE);
        warning("[locket] %s #%u %p: %s %s -> %s\n", w.name, w.calls, (void *)self, *var_names[k], was,
                show(&v[k]).c_str());
        s->last[k] = v[k];
    }
    if (w.calls % 600 == 0)
        warning("[locket] %s: %u calls\n", w.name, w.calls);
}

template <int K>
static void watched(char *self, char *other)
{
    Watched &w = watches[K];
    w.calls++;
    RValue *v = *(RValue **)(self + 8);
    for (int k = 0; v && k < n_pokes; k++)
        if (pokes[k].watched == K && w.calls == pokes[k].at && pokes[k].slot < *(int32_t *)(self + 96)) {
            v[pokes[k].slot] = RValue{};
            v[pokes[k].slot].rvalue.val = pokes[k].value;
            warning("[locket] %s #%u: %s set to %g\n", w.name, w.calls, *var_names[pokes[k].slot],
                    pokes[k].value);
        }
    w.fn(self, other);
    changes(w, self);
}

static void watch_events(const LLVMVars *llvm)
{
    const char *list = getenv("LIBLOCKET_EVENTS");
    if (!list || !*list)
        return;
    static void (*const wrap[])(char *, char *) = {watched<0>, watched<1>, watched<2>, watched<3>,
                                                   watched<4>, watched<5>, watched<6>, watched<7>};
    struct Func {
        const char *name;
        void (*fn)(char *, char *);
    };
    Func *funcs = (Func *)llvm->pGMLFuncs;
    var_names = (const char *const *const *)llvm->ppVars;
    const char *poke = getenv("LIBLOCKET_POKE");
    int used = 0;
    for (int32_t i = 0; i < llvm->nYYCode && used < 8; i++) {
        const char *name = funcs[i].name;
        size_t len = strlen(name);
        const char *p = strstr(list, name);
        if (!p || (p > list && p[-1] != ',') || (p[len] && p[len] != ','))
            continue;
        Watched &w = watches[used];
        w.fn = funcs[i].fn;
        w.name = name;
        funcs[i].fn = wrap[used];
        for (const char *q = poke; q && *q; q = strchr(q, ';') ? strchr(q, ';') + 1 : nullptr) {
            if (strncmp(q, name, len) || q[len] != ':')
                continue;
            const char *end = strchr(q, ';');
            for (const char *var = q + len + 1; var && (!end || var < end) && n_pokes < 16;
                 var = strchr(var, ',') ? strchr(var, ',') + 1 : nullptr) {
                const char *eq = strchr(var, '='), *at = strchr(var, '@');
                for (int32_t k = 0; eq && at && k < llvm->nInstanceVariables; k++)
                    if (strlen(*var_names[k]) == (size_t)(eq - var) && !strncmp(*var_names[k], var, eq - var))
                        pokes[n_pokes++] = {used, k, (unsigned)atoi(at + 1), atof(eq + 1)};
            }
        }
        warning("[locket] watching %s\n", name);
        used++;
    }
}

void debug_init(const gml_plugin_api_t *api, const LLVMVars *llvm, uintptr_t text, uintptr_t text_end,
                uintptr_t runner, bool x64)
{
    rehook_lift = api->rehook_lift;
    text_lo = text;
    text_hi = text_end;
    runner_anchor = runner;
    if (x64 && getenv("LIBLOCKET_TRACE")) {
        tracing = true;
        log_builtins(api);
        capture_direct(api);
    }
    if (!x64)
        watch_events(llvm);
    watch_frames(api);
}

void debug_crash(const void *context)
{
    const auto &m = ((const ucontext_t *)context)->uc_mcontext;
    for (int r = 0; r < 31; r++)
        fprintf(stderr, "  x%-2d %016lx%s", r, (unsigned long)m.regs[r], r % 4 == 3 ? "\n" : "");
    fprintf(stderr, "\n  sp  %016lx\n", (unsigned long)m.sp);
}
#endif
