#include <algorithm>
#include <dlfcn.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <string_view>
#include <unordered_map>
#include <vector>
#include "platform.h"
#include "builtins.h"

static void (*rehook_lift)(void *, int);
static void (*CreateString)(RValue *, const char *);
static const char *(*GetString)(const RValue *, int);

static int64_t id_of(const RValue *v)
{
    int kind = v->kind & MASK_KIND_RVALUE;
    return kind == VALUE_REF ? v->rvalue.v32 : kind == VALUE_REAL ? (int64_t)v->rvalue.val : -1;
}

static void *resize_hook;
static routine_t runner_resize;
static int *app_surface;
static void *(*sdl_gl_window)();
static void (*sdl_window_size)(void *, int *, int *);

static void surface_resize(RValue *ret, void *self, void *other, int argc, RValue *args)
{
    RValue own[3];
    int sw = 0, sh = 0;
    if (argc == 3 && (args[1].kind & MASK_KIND_RVALUE) == VALUE_REAL &&
        (args[2].kind & MASK_KIND_RVALUE) == VALUE_REAL && args[1].rvalue.val >= 1 && args[2].rvalue.val >= 1 &&
        id_of(&args[0]) == *app_surface)
        if (void *win = sdl_gl_window())
            sdl_window_size(win, &sw, &sh);
    if (sw > 0 && sh > 0) {
        double w = args[1].rvalue.val, h = args[2].rvalue.val;
        if (int k = (int)(1 / std::min(sw / w, sh / h) + 1e-9); k > 1) {
            memcpy(own, args, sizeof own);
            own[1].rvalue.val = floor(w / k);
            own[2].rvalue.val = floor(h / k);
            args = own;
            warning("[locket] application_surface %gx%g is %gx%g for a %dx%d screen\n", w, h, own[1].rvalue.val,
                    own[2].rvalue.val, sw, sh);
        }
    }
    rehook_lift(resize_hook, 1);
    runner_resize(ret, self, other, argc, args);
    rehook_lift(resize_hook, 0);
}

static void *string_hook;
static routine_t runner_string;

static void string_of(RValue *ret, void *self, void *other, int argc, RValue *args)
{
    int64_t v = 0;
    bool whole = false;
    if (argc == 1) {
        double d = args[0].rvalue.val;
        int kind = args[0].kind & MASK_KIND_RVALUE;
        if (kind == VALUE_REAL && d > -1e15 && d < 1e15 && d == (double)(int64_t)d)
            v = (int64_t)d, whole = true;
        else if (kind == VALUE_INT32)
            v = args[0].rvalue.v32, whole = true;
        else if (kind == VALUE_INT64)
            v = args[0].rvalue.v64, whole = true;
    }
    if (whole) {
        char digits[24], *p = digits + sizeof digits;
        uint64_t u = v < 0 ? 0 - (uint64_t)v : (uint64_t)v;
        *--p = 0;
        do
            *--p = (char)('0' + u % 10);
        while (u /= 10);
        if (v < 0)
            *--p = '-';
        CreateString(ret, p);
        return;
    }
    rehook_lift(string_hook, 1);
    runner_string(ret, self, other, argc, args);
    rehook_lift(string_hook, 0);
}

static void *uniform_hook;
static routine_t runner_uniform;

static void shader_get_uniform(RValue *ret, void *self, void *other, int argc, RValue *args)
{
    static std::vector<std::unordered_map<std::string_view, double>> known;
    std::unordered_map<std::string_view, double> *names = nullptr;
    const char *name = nullptr;
    int64_t shader = argc == 2 && (args[1].kind & MASK_KIND_RVALUE) == VALUE_STRING ? id_of(&args[0]) : -1;
    if (shader >= 0 && shader < 4096) {
        if ((size_t)shader >= known.size())
            known.resize(shader + 1);
        names = &known[shader];
        name = GetString(args, 1);
        auto it = names->find(name);
        if (it != names->end()) {
            ret->rvalue.val = it->second;
            ret->kind = VALUE_REAL;
            return;
        }
    }
    rehook_lift(uniform_hook, 1);
    runner_uniform(ret, self, other, argc, args);
    rehook_lift(uniform_hook, 0);
    if (names && (ret->kind & MASK_KIND_RVALUE) == VALUE_REAL && ret->rvalue.val >= 0)
        names->emplace(strdup(name), ret->rvalue.val);
}

static void *debug_hook;
static void (*runner_debug)(const RValue *);
static char debug_last[256];
static unsigned debug_repeats;

static void show_debug_message(const RValue *v)
{
    const char *text = (v->kind & MASK_KIND_RVALUE) == VALUE_STRING && v->rvalue.str
                           ? (const char *)v->rvalue.str->m_thing
                           : nullptr;
    if (text && *debug_last && !strcmp(text, debug_last)) {
        debug_repeats++;
        return;
    }
    if (debug_repeats)
        warning("[locket] the game's last message %u more times\n", debug_repeats);
    debug_repeats = 0;
    snprintf(debug_last, sizeof debug_last, "%s", text && strlen(text) < sizeof debug_last ? text : "");
    rehook_lift(debug_hook, 1);
    runner_debug(v);
    rehook_lift(debug_hook, 0);
}

void builtins_init(const gml_plugin_api_t *api)
{
    rehook_lift = api->rehook_lift;
    CreateString = api->YYCreateString;
    GetString = (decltype(GetString))api->resolve_symbol("_Z11YYGetStringPK6RValuei");
    app_surface = (int *)api->resolve_symbol("g_ApplicationSurface");
    sdl_gl_window = (decltype(sdl_gl_window))dlsym(RTLD_DEFAULT, "SDL_GL_GetCurrentWindow");
    sdl_window_size = (decltype(sdl_window_size))dlsym(RTLD_DEFAULT, "SDL_GetWindowSize");
    struct {
        const char *name;
        void **runner, **hook, *with;
        bool usable;
    } hooks[] = {
        {"_Z15F_SurfaceResizeR6RValueP9CInstanceS2_iPS_", (void **)&runner_resize, &resize_hook,
         (void *)surface_resize, app_surface && sdl_gl_window && sdl_window_size},
        {"_Z8F_StringR6RValueP9CInstanceS2_iPS_", (void **)&runner_string, &string_hook, (void *)string_of,
         CreateString != nullptr},
        {"_Z20F_Shader_Get_UniformR6RValueP9CInstanceS2_iPS_", (void **)&runner_uniform, &uniform_hook,
         (void *)shader_get_uniform, GetString != nullptr},
        {"_Z24YYGML_show_debug_messageRK8YYRValue", (void **)&runner_debug, &debug_hook, (void *)show_debug_message,
         true},
    };
    for (auto &h : hooks)
        if (h.usable && (*h.runner = api->resolve_symbol(h.name)))
            *h.hook = api->rehook(h.name, h.with);
}
