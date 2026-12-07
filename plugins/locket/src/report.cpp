#include <cxxabi.h>
#include <dlfcn.h>
#include <initializer_list>
#include <map>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <string.h>
#include <ucontext.h>
#include "platform.h"
#include "debug.h"
#include "report.h"

CallRing rt64_calls;
static uintptr_t g_text, g_text_end, g_runner;
static const unsigned char *g_base;
static const locket_name *g_names;
static uint32_t g_n_names;
static std::map<uintptr_t, std::string> g_targets;

void report_target(const void *addr, const char *name)
{
    int status;
    char *d = abi::__cxa_demangle(name, nullptr, nullptr, &status);
    std::string s = status == 0 && d ? d : name;
    free(d);
    size_t args = s.find('(');
    if (args != std::string::npos && args > 0)
        s.resize(args);
    g_targets.emplace((uintptr_t)addr, s);
}

static void put_addr(uintptr_t a)
{
    Dl_info i;
    if (a >= g_text && a < g_text_end) {
        uint32_t o = (uint32_t)(a - g_text), lo = 0, hi = g_n_names;
        while (lo < hi) {
            uint32_t m = (lo + hi) / 2;
            if (g_names[m].text <= o)
                lo = m + 1;
            else
                hi = m;
        }
        if (lo && g_names[lo - 1].name != LOCKET_UNNAMED)
            fprintf(stderr, "%s+0x%x", (const char *)g_base + g_names[lo - 1].name, o - g_names[lo - 1].text);
        else
            fprintf(stderr, "t%x", o);
    } else if (dladdr((void *)a, &i) && i.dli_fname && i.dli_fbase) {
        const char *base = strrchr(i.dli_fname, '/');
        fprintf(stderr, "%s+%lx", base ? base + 1 : i.dli_fname, (unsigned long)(a - (uintptr_t)i.dli_fbase));
    } else if (g_runner) {
        bool below = a < g_runner;
        fprintf(stderr, "r%s%lx", below ? "-" : "", (unsigned long)(below ? g_runner - a : a - g_runner));
    } else {
        fprintf(stderr, "%lx", (unsigned long)a);
    }
}

void report_calls()
{
    const uint32_t mask = (1 << 12) - 1, n = rt64_calls.n;
    if (!rt64_calls.e[(n - 1) & mask].ret)
        return;
    warning("[locket] the last runner calls, oldest first:\n");
    for (uint32_t k = 0; k < 16; k++) {
        const auto &e = rt64_calls.e[(n - 16 + k) & mask];
        if (!e.ret)
            continue;
        fputs("[locket]   ", stderr);
        auto t = g_targets.find(e.target);
        if (t != g_targets.end())
            fputs(t->second.c_str(), stderr);
        else
            put_addr(e.target);
        fputs(" from ", stderr);
        put_addr(e.ret);
        fputc('\n', stderr);
    }
}

static void put_frame(const char *how, uintptr_t a)
{
    fprintf(stderr, "[locket]   %s ", how);
    put_addr(a);
    fputc('\n', stderr);
}

static void on_crash(int sig, siginfo_t *si, void *ctx)
{
    const auto &m = ((ucontext_t *)ctx)->uc_mcontext;
    const char *what = sig == SIGSEGV ? "segmentation fault" : sig == SIGBUS ? "bus error"
                     : sig == SIGILL  ? "illegal instruction" : sig == SIGFPE ? "arithmetic error"
                     : sig == SIGTRAP ? "trap" : "abort";
    warning("[locket] %s (signal %d), fault address 0x%lx\n", what, sig, (unsigned long)si->si_addr);
    put_frame("at", m.pc);
    uintptr_t last = m.regs[30], fp = m.regs[29];
    put_frame("from", last);
    for (int d = 0; d < 32 && fp && !(fp & 7); d++) {
        uintptr_t next = ((uintptr_t *)fp)[0], ret = ((uintptr_t *)fp)[1];
        if (ret != last)
            put_frame("from", ret);
        last = ret;
        if (next <= fp)
            break;
        fp = next;
    }
    report_calls();
#ifdef DEBUG
    debug_crash(ctx);
#endif
    signal(sig, SIG_DFL);
    raise(sig);
}

void report_init(uintptr_t text, uintptr_t text_end, const unsigned char *base, const locket_name *names,
                 uint32_t n_names, uintptr_t runner)
{
    g_text = text;
    g_text_end = text_end;
    g_base = base;
    g_names = names;
    g_n_names = n_names;
    g_runner = runner;
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_crash;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    static char alt[65536];
    stack_t ss{alt, 0, sizeof alt};
    sigaltstack(&ss, nullptr);
    for (int s : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP, SIGABRT})
        sigaction(s, &sa, nullptr);
}
