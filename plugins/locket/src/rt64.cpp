#include <algorithm>
#include <errno.h>
#include <malloc.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>
#include <wctype.h>
#include "platform.h"
#include "debug.h"
#include "locket_own.h"
#include "report.h"
#include "rt64.h"

typedef uint64_t u64;

extern "C" {

u64 rt64_rsp;

void rt64_untranslated(uint32_t rva)
{
    warning("[locket] x64 function 0x%x did not translate\n", rva);
    abort();
}

void rt64_init_thread_header(int32_t *guard)
{
    if (*guard == 0)
        *guard = -1;
}

void rt64_init_thread_footer(int32_t *guard)
{
    *guard = INT32_MIN;
}

int rt64_atexit(void (*)())
{
    return 0;
}

static thread_local u64 last_error;
static pthread_mutex_t cs_lock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
static thread_local u64 tls_slots[64];

[[noreturn]] static void fatal(const char *what, u64 v)
{
    warning("[locket] the game's runtime called %s (0x%llx)\n", what, (unsigned long long)v);
    abort();
}

u64 rt64_GetLastError()
{
    return last_error;
}

u64 rt64_SetLastError(u64 e)
{
    last_error = (uint32_t)e;
    return 0;
}

u64 rt64_HeapAlloc(u64, u64 flags, u64 size)
{
    return (u64)(flags & 8 ? calloc(1, size ? size : 1) : malloc(size ? size : 1));
}

u64 rt64_HeapFree(u64, u64, u64 p)
{
    free((void *)p);
    return 1;
}

u64 rt64_HeapReAlloc(u64, u64 flags, u64 p, u64 size)
{
    size_t old = p ? malloc_usable_size((void *)p) : 0;
    char *n = (char *)realloc((void *)p, size ? size : 1);
    if (n && (flags & 8) && size > old)
        memset(n + old, 0, size - old);
    return (u64)n;
}

u64 rt64_HeapSize(u64, u64, u64 p)
{
    return malloc_usable_size((void *)p);
}

u64 rt64_EnterCriticalSection(u64)
{
    pthread_mutex_lock(&cs_lock);
    return 0;
}

u64 rt64_LeaveCriticalSection(u64)
{
    pthread_mutex_unlock(&cs_lock);
    return 0;
}

u64 rt64_TlsGetValue(u64 i)
{
    return i < 64 ? tls_slots[i] : 0;
}

u64 rt64_TlsSetValue(u64 i, u64 v)
{
    if (i >= 64)
        return 0;
    tls_slots[i] = v;
    return 1;
}

u64 rt64_IsProcessorFeaturePresent(u64 f)
{
    return f == 10;
}

u64 rt64_IsDebuggerPresent()
{
    return 0;
}

u64 rt64_GetCurrentProcess()
{
    return (u64)-1;
}

u64 rt64_TerminateProcess(u64, u64 code)
{
    warning("[locket] the game's runtime ended the process (%u)\n", (unsigned)code);
    _exit((int)code);
}

u64 rt64_ExitProcess(u64 code)
{
    return rt64_TerminateProcess(0, code);
}

u64 rt64_GetModuleHandleW(u64)
{
    return 0;
}

u64 rt64_GetModuleHandleExW(u64, u64, u64 out)
{
    if (out)
        *(u64 *)out = 0;
    return 0;
}

u64 rt64_LoadLibraryExW(u64, u64, u64)
{
    return 0;
}

u64 rt64_GetProcAddress(u64, u64)
{
    return 0;
}

u64 rt64_FreeLibrary(u64)
{
    return 1;
}

u64 rt64_RaiseException(u64 code, u64, u64, u64)
{
    fatal("RaiseException", code);
}

u64 rt64_RtlCaptureContext(u64 ctx)
{
    memset((void *)ctx, 0, 0x4d0);
    return 0;
}

u64 rt64_RtlLookupFunctionEntry(u64, u64, u64)
{
    return 0;
}

u64 rt64_RtlVirtualUnwind(u64, u64, u64, u64, u64, u64, u64, u64)
{
    return 0;
}

u64 rt64_SetUnhandledExceptionFilter(u64)
{
    return 0;
}

u64 rt64_UnhandledExceptionFilter(u64 info)
{
    fatal("UnhandledExceptionFilter", info);
}

u64 rt64_IsValidCodePage(u64)
{
    return 1;
}

u64 rt64_GetCPInfo(u64 cp, u64 info)
{
    unsigned char *p = (unsigned char *)info;
    memset(p, 0, 18);
    *(uint32_t *)p = cp == 65001 ? 4 : 1;
    p[4] = '?';
    return 1;
}

u64 rt64_MultiByteToWideChar(u64 cp, u64, u64 src, u64 srclen, u64 dst, u64 dstlen)
{
    const unsigned char *s = (const unsigned char *)src;
    size_t n = (int32_t)srclen < 0 ? strlen((const char *)s) + 1 : (size_t)(int32_t)srclen;
    uint16_t *d = (uint16_t *)dst;
    size_t out = 0;
    for (size_t k = 0; k < n;) {
        uint32_t c = s[k++];
        if (cp == 65001 && c >= 0xc0) {
            int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : 1;
            c &= 0x3f >> more;
            for (; more && k < n; more--)
                c = c << 6 | (s[k++] & 0x3f);
        }
        uint16_t units[2] = {(uint16_t)c, 0};
        int nu = 1;
        if (c >= 0x10000) {
            c -= 0x10000;
            units[0] = (uint16_t)(0xd800 + (c >> 10));
            units[1] = (uint16_t)(0xdc00 + (c & 0x3ff));
            nu = 2;
        }
        for (int u = 0; u < nu; u++, out++)
            if ((int32_t)dstlen > 0) {
                if (out >= (size_t)(int32_t)dstlen)
                    return 0;
                d[out] = units[u];
            }
    }
    return out;
}

u64 rt64_GetStringTypeW(u64 type, u64 src, u64 len, u64 out)
{
    const uint16_t *s = (const uint16_t *)src;
    uint16_t *o = (uint16_t *)out;
    int32_t n = (int32_t)len;
    if (n < 0)
        for (n = 0; s[n]; n++) {}
    for (int32_t k = 0; k < n; k++) {
        wint_t c = s[k];
        uint16_t t = 0;
        if (type == 1) {
            t = (iswupper(c) ? 1 : 0) | (iswlower(c) ? 2 : 0) | (iswdigit(c) ? 4 : 0) | (iswspace(c) ? 8 : 0) |
                (iswpunct(c) ? 0x10 : 0) | (iswcntrl(c) ? 0x20 : 0) | (c == ' ' || c == '\t' ? 0x40 : 0) |
                (iswxdigit(c) ? 0x80 : 0) | (iswalpha(c) ? 0x100 : 0) | 0x200;
        }
        o[k] = t;
    }
    return 1;
}

}

static size_t strlen_chk(const char *s, size_t)
{
    return strlen(s);
}

static RValue *call_extension(void *, void *, RValue *ret, int, int id, RValue **)
{
    static std::vector<int> seen;
    if (std::find(seen.begin(), seen.end(), id) == seen.end()) {
        seen.push_back(id);
        warning("[locket] extension function %d is not available and returns 0\n", id);
    }
    *ret = RValue{};
    return ret;
}

static const int8_t xinput_to_gp[16] = {12, 13, 14, 15, 9, 8, 10, 11, 4, 5, 16, 16, 0, 1, 2, 3};
enum { BUTTON_CHECK, BUTTON_PRESSED, BUTTON_RELEASED, BUTTON_VALUE, AXIS_VALUE, GAMEPAD_BUILTINS };
static const char *const gamepad_names[GAMEPAD_BUILTINS] = {"gamepad_button_check", "gamepad_button_check_pressed",
                                                            "gamepad_button_check_released", "gamepad_button_value",
                                                            "gamepad_axis_value"};
static routine_t gamepad_builtin[GAMEPAD_BUILTINS];

template <int B>
static void xinput_builtin(RValue *ret, void *self, void *other, int argc, RValue *args)
{
    routine_t fn = gamepad_builtin[B];
    if (argc != 2 || (args[1].kind & MASK_KIND_RVALUE) != VALUE_REAL)
        return fn(ret, self, other, argc, args);
    RValue a[2] = {args[0], args[1]};
    if (B != AXIS_VALUE && a[1].rvalue.val >= 0 && a[1].rvalue.val < 16) {
        a[1].rvalue.val = xinput_to_gp[(int)a[1].rvalue.val];
    } else if (B == AXIS_VALUE && (a[1].rvalue.val == 4106 || a[1].rvalue.val == 4107)) {
        a[1].rvalue.val += 6 - 4106;
        fn = gamepad_builtin[BUTTON_VALUE];
    }
    fn(ret, self, other, argc, a);
    if (B == AXIS_VALUE && (a[1].rvalue.val == 1 || a[1].rvalue.val == 3))
        ret->rvalue.val = -ret->rvalue.val;
}

static bool (*code_function_find)(const char *, int *);
static FunctionEntry **runner_functions;

static void wrap_gamepad_builtins()
{
    static const routine_t xinput[GAMEPAD_BUILTINS] = {xinput_builtin<0>, xinput_builtin<1>, xinput_builtin<2>,
                                                       xinput_builtin<3>, xinput_builtin<4>};
    int k;
    for (int b = 0; b < GAMEPAD_BUILTINS; b++)
        if (code_function_find(gamepad_names[b], &k)) {
            gamepad_builtin[b] = (*runner_functions)[k].func_ptr;
            (*runner_functions)[k].func_ptr = xinput[b];
        }
}

static LLVMVars **llvm_vars;

static void number_function_refs()
{
    struct Var {
        const char *name;
        int32_t val;
    };
    struct GMLFunc {
        const char *name;
        void *fn;
        Var *var;
    };
    const LLVMVars *vars = *llvm_vars;
    int32_t n = vars->nYYCode;
    GMLFunc *table = (GMLFunc *)vars->pGMLFuncs;
    for (int32_t k = 0; k < n; k++) {
        int id;
        if (table[k].var && code_function_find(table[k].name, &id) && id > 0)
            table[k].var->val = id;
        report_target(table[k].fn, table[k].name);
    }
}

static void (*rehook_lift)(void *, int);
static void *script_prepare_hook;
static bool (*runner_script_prepare)();

static bool script_prepare()
{
    number_function_refs();
    wrap_gamepad_builtins();
    rehook_lift(script_prepare_hook, 1);
    bool ok = runner_script_prepare();
    rehook_lift(script_prepare_hook, 0);
    return ok;
}

struct TryRecord {
    uint64_t landing, sp, x[10];
    uint8_t q[10][16];
};
static_assert(sizeof(TryRecord) == 256, "rt64_try_save's offsets");
static TryRecord try_stack[1 << 14];
extern "C" TryRecord *rt64_try_top;
TryRecord *rt64_try_top = try_stack;
extern "C" void rt64_try_save();
extern "C" void rt64_try_release();
extern "C" [[noreturn]] void rt64_try_resume(TryRecord *r, void *exception);

asm(R"(
    .text
    .p2align 2
    .globl rt64_try_save
    .hidden rt64_try_save
rt64_try_save:
    adrp x17, rt64_try_top
    ldr  x17, [x17, :lo12:rt64_try_top]
    str  x16, [x17, #0]
    mov  x16, sp
    stp  x16, x19, [x17, #8]
    stp  x20, x21, [x17, #24]
    stp  x22, x23, [x17, #40]
    stp  x24, x25, [x17, #56]
    stp  x26, x28, [x17, #72]
    str  x29, [x17, #88]
    stp  q6, q7, [x17, #96]
    stp  q8, q9, [x17, #128]
    stp  q10, q11, [x17, #160]
    stp  q12, q13, [x17, #192]
    stp  q14, q15, [x17, #224]
    add  x17, x17, #256
    adrp x16, rt64_try_top
    str  x17, [x16, :lo12:rt64_try_top]
    ret

    .p2align 2
    .globl rt64_try_release
    .hidden rt64_try_release
rt64_try_release:
    adrp x16, rt64_try_top
    ldr  x17, [x16, :lo12:rt64_try_top]
    sub  x17, x17, #256
    str  x17, [x16, :lo12:rt64_try_top]
    ret

    .p2align 2
    .globl rt64_try_resume
    .hidden rt64_try_resume
rt64_try_resume:
    ldp  x16, x17, [x0, #0]
    mov  sp, x17
    ldp  x19, x20, [x0, #16]
    ldp  x21, x22, [x0, #32]
    ldp  x23, x24, [x0, #48]
    ldp  x25, x26, [x0, #64]
    ldp  x28, x29, [x0, #80]
    ldp  q6, q7, [x0, #96]
    ldp  q8, q9, [x0, #128]
    ldp  q10, q11, [x0, #160]
    ldp  q12, q13, [x0, #192]
    ldp  q14, q15, [x0, #224]
    mov  x0, x1
    br   x16
)");

static void try_throw(void *exception)
{
    if (rt64_try_top != try_stack)
        rt64_try_resume(--rt64_try_top, exception);
}

extern "C" void rt64_try_rethrow(void *exception)
{
    try_throw(exception);
    warning("[locket] a GML exception no try block catches\n");
    abort();
}

static void *error_hook;
static void (*Error_Show_Action)(const char *, bool, bool);
static void (*yygml_exception)(RValue *, void *, void *, const char *, const char *, const char *, int,
                               const char **, int);
static void **runner_global;

static void error_show_action(const char *msg, bool a, bool b)
{
#ifdef DEBUG
    debug_error(msg);
#endif
    if (!b && rt64_try_top != try_stack) {
        RValue *e = new RValue();
        yygml_exception(e, *runner_global, *runner_global, msg, msg, "", 0, nullptr, 0);
        try_throw(e);
    }
    rehook_lift(error_hook, 1);
    Error_Show_Action(msg, a, b);
    rehook_lift(error_hook, 0);
    static int shown;
    if (shown++ < 4)
        report_calls();
}

bool rt64_init(const gml_plugin_api_t *api)
{
    code_function_find = (decltype(code_function_find))api->resolve_symbol("_Z18Code_Function_FindPKcPi");
    runner_functions = (FunctionEntry **)api->resolve_symbol("the_functions");
    runner_script_prepare = (decltype(runner_script_prepare))api->resolve_symbol("_Z14Script_Preparev");
    llvm_vars = (LLVMVars **)api->resolve_symbol("g_pLLVMVars");
    Error_Show_Action = (decltype(Error_Show_Action))api->resolve_symbol("_Z17Error_Show_ActionPKcbb");
    yygml_exception = (decltype(yygml_exception))api->resolve_symbol(
        "_ZN14YYGMLExceptionC1EP9CInstanceS1_PKcS3_S3_iPS3_i");
    runner_global = (void **)api->resolve_symbol("g_pGlobal");
    rehook_lift = api->rehook_lift;
    if (!code_function_find || !runner_functions || !runner_script_prepare || !llvm_vars || !Error_Show_Action ||
        !yygml_exception || !runner_global ||
        !(script_prepare_hook = api->rehook("_Z14Script_Preparev", (void *)script_prepare)) ||
        !(error_hook = api->rehook("_Z17Error_Show_ActionPKcbb", (void *)error_show_action))) {
        warning("[locket] the runner lacks a function or variable x64 images need\n");
        return false;
    }
    const size_t size = 8u << 20, guard = 1u << 16;
    char *p = (char *)mmap(nullptr, size + guard, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) {
        warning("[locket] out of memory for the x64 stack\n");
        return false;
    }
    mprotect(p, guard, PROT_NONE);
    rt64_rsp = (u64)(p + size + guard) & ~(u64)15;
    return true;
}

void *rt64_own(uint32_t position)
{
#define OWN(n) (void *)&n,
#define STANDIN(n) (void *)rt64_##n,
    static void *const table[] = {
        LOCKET_RT64(OWN)
        RT64_IMPORTS(STANDIN)
#ifdef DEBUG
        LOCKET_RT64_DEBUG(OWN)
#endif
    };
#undef OWN
#undef STANDIN
    return position < sizeof table / sizeof *table ? table[position] : nullptr;
}

void *rt64_lookup(const char *name)
{
    static const struct {
        const char *name;
        void *fn;
    } table[] = {
        {"__errno", (void *)__errno_location},
        {"__strlen_chk", (void *)strlen_chk},
        {"_Z27YYGML_CallExtensionFunctionP9CInstanceS0_R8YYRValueiiPPS1_", (void *)call_extension},
    };
    for (auto &t : table)
        if (!strcmp(t.name, name))
            return t.fn;
    return nullptr;
}
