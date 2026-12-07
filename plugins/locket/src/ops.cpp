#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "platform.h"
#include "locket_own.h"
#include "ops.h"

static_assert(sizeof(RValue) == 16, "RValue");

static void (*FREE_RValue__Pre)(RValue *);
static char *(*YYGML_AddString)(const char *, const char *);
static void (*CreateString)(RValue *, const char *);
static void (*YYFree)(const void *);
static void (*YYError)(const char *, ...);
static struct GridList {
    int32_t count;
    int32_t pad;
    char **grids;
} *thegrids;

static void copy_payload(RValue *dst, const RValue *src)
{
    switch (src->kind & MASK_KIND_RVALUE) {
    case VALUE_STRING: {
        Ref *s = src->rvalue.str;
        dst->rvalue.str = s;
        if (s)
            s->m_refCount++;
        break;
    }
    case VALUE_ARRAY: {
        char *p = (char *)src->rvalue.ptr;
        dst->rvalue.ptr = p;
        if (p) {
            (*(int32_t *)p)++;
            RValue **owner = (RValue **)(p + 16);
            if (!*owner)
                *owner = dst;
        }
        break;
    }
    default:
        dst->rvalue.v64 = src->rvalue.v64;
        break;
    }
}

static void copy(RValue *dst, const RValue *src)
{
    dst->kind = src->kind;
    dst->flags = src->flags;
    copy_payload(dst, src);
}

static void release(RValue *v)
{
    if (((v->kind + 0xffffff) & 0xfffffc) == 0)
        FREE_RValue__Pre(v);
}

static RValue *finish(RValue *out, RValue *t)
{
    copy(out, t);
    release(t);
    return out;
}

static const char *describe(const RValue *v, char *buf, size_t n)
{
    switch (v->kind & MASK_KIND_RVALUE) {
    case VALUE_REAL:
        snprintf(buf, n, "%g", v->rvalue.val);
        break;
    case VALUE_STRING:
        snprintf(buf, n, "%s", v->rvalue.str && v->rvalue.str->m_thing ? (const char *)v->rvalue.str->m_thing : "");
        break;
    default:
        snprintf(buf, n, "{kind %u}", v->kind & MASK_KIND_RVALUE);
        break;
    }
    return buf;
}

static RValue real(double d)
{
    RValue r;
    r.rvalue.val = d;
    r.flags = 0;
    r.kind = VALUE_REAL;
    return r;
}

static void *(*MemoryManager_Alloc)(size_t, const char *, int, bool);
static void (*MemoryManager_Free)(const void *);
static int32_t instance_vars;

static void (*CInstance_Assign)(char *, char *, bool);
static void (*rehook_lift)(void *, int);
static void *assign_hook;

static void assign_vars(char *self, char *src, bool b)
{
    rehook_lift(assign_hook, 1);
    CInstance_Assign(self, src, b);
    rehook_lift(assign_hook, 0);
    RValue *from = *(RValue **)(src + 8);
    if (!from || self == src)
        return;
    int32_t n = *(int32_t *)(src + 96);
    if (RValue *old = *(RValue **)(self + 8)) {
        int32_t m = *(int32_t *)(self + 96);
        for (int32_t k = 0; k < m; k++)
            release(&old[k]);
        MemoryManager_Free(old);
    }
    RValue *v = (RValue *)MemoryManager_Alloc(sizeof(RValue) * (size_t)(n ? n : 1), "", __LINE__, true);
    memset(v, 0, sizeof(RValue) * (size_t)(n ? n : 1));
    for (int32_t k = 0; k < n; k++) {
        v[k].flags = from[k].flags;
        v[k].kind = from[k].kind;
        copy_payload(&v[k], &from[k]);
        if ((from[k].kind & MASK_KIND_RVALUE) == VALUE_ARRAY && from[k].rvalue.ptr) {
            RValue **owner = (RValue **)((char *)from[k].rvalue.ptr + 16);
            if (*owner == &from[k])
                *owner = &v[k];
        }
    }
    *(RValue **)(self + 8) = v;
    *(int32_t *)(self + 96) = n;
}

static routine_t F_DrawSurface, F_SurfaceCopy, F_Shader_Current;
static int (*YYGML_surface_get_target)();
static void (*YYGML_shader_set)(int);
static void (*YYGML_shader_reset)();
static int (*GR_Surface_Create)(int, int, int);
static bool (*GR_Surface_Exists)(int);
static int (*GR_Surface_Get_Width)(int);
static int (*GR_Surface_Get_Height)(int);
static void (*GR_Surface_Free)(int, bool);
static void *draw_surface_hook;
static int spare_surface = -1;

static void draw_surface(RValue *ret, void *self, void *other, int argc, RValue *args)
{
    RValue own[3];
    int target = YYGML_surface_get_target();
    if (argc == 3 && (args[0].kind & MASK_KIND_RVALUE) == VALUE_REAL && target >= 0 &&
        (int)args[0].rvalue.val == target) {
        int w = GR_Surface_Get_Width(target), h = GR_Surface_Get_Height(target);
        if (!GR_Surface_Exists(spare_surface) || GR_Surface_Get_Width(spare_surface) != w || GR_Surface_Get_Height(spare_surface) != h) {
            if (GR_Surface_Exists(spare_surface))
                GR_Surface_Free(spare_surface, false);
            spare_surface = GR_Surface_Create(w, h, -1);
        }
        RValue shader, ignored, blit[4] = {};
        F_Shader_Current(&shader, self, other, 0, nullptr);
        YYGML_shader_reset();
        blit[0].rvalue.val = spare_surface;
        blit[3].rvalue.val = target;
        F_SurfaceCopy(&ignored, self, other, 4, blit);
        if (shader.rvalue.val >= 0)
            YYGML_shader_set((int)shader.rvalue.val);
        memcpy(own, args, sizeof own);
        own[0].rvalue.val = spare_surface;
        args = own;
    }
    rehook_lift(draw_surface_hook, 1);
    F_DrawSurface(ret, self, other, argc, args);
    rehook_lift(draw_surface_hook, 0);
}

extern "C" {

void op_type_error(const char *op, const RValue *a, const RValue *b)
{
    char x[128], y[128];
    YYError("invalid type for %s lhs=%s, rhs=%s", op, describe(a, x, sizeof x), describe(b, y, sizeof y));
}

void rt_copy_payload(RValue *dst, const RValue *src)
{
    copy_payload(dst, src);
}

void rt_untranslated(int index)
{
    static uint8_t seen[1 << 16];
    if (index >= 0 && index < (int)sizeof seen * 8 && !(seen[index >> 3] & (1 << (index & 7)))) {
        seen[index >> 3] |= (uint8_t)(1 << (index & 7));
        warning("[locket] function %d is not translated\n", index);
    }
}

RValue *rt_alloc_yyvars(char *obj)
{
    RValue **flat = (RValue **)(obj + 8);
    if (*flat)
        return *flat;
    int32_t *nvars = (int32_t *)(obj + 96);
    int32_t n = *nvars > instance_vars ? *nvars : instance_vars;
    RValue *v = (RValue *)MemoryManager_Alloc(sizeof(RValue) * (size_t)(n ? n : 1), "", __LINE__, true);
    memset(v, 0, sizeof(RValue) * (size_t)(n ? n : 1));
    if (char *map = *(char **)(obj + 88)) {
        int32_t mask = *(int32_t *)(map + 8);
        char *el = *(char **)(map + 16);
        for (int32_t k = 0; el && k <= mask; k++) {
            char *e = el + 16 * (size_t)k;
            RValue *val = *(RValue **)e;
            int32_t key = *(int32_t *)(e + 8);
            if (*(uint32_t *)(e + 12) && val && key >= 0 && key < n) {
                v[key] = *val;
                val->rvalue.v64 = 0;
                val->flags = 0;
                val->kind = VALUE_UNSET;
            }
        }
    }
    *nvars = n;
    *flat = v;
    return v;
}

RValue *rt_ds_grid_cell(int id, int x, int y)
{
    static RValue dummy;
    if (!thegrids || id < 0 || id >= thegrids->count || !thegrids->grids[id]) {
        YYError("ds_grid %d does not exist", id);
        return &dummy;
    }
    char *g = thegrids->grids[id];
    int w = *(int32_t *)(g + 8), h = *(int32_t *)(g + 12);
    if (x < 0 || y < 0 || x >= w || y >= h) {
        YYError("ds_grid %d: cell (%d,%d) outside %dx%d", id, x, y, w, h);
        return &dummy;
    }
    return *(RValue **)g + ((size_t)y * w + x);
}

RValue *rv_assign(RValue *self, const RValue *src)
{
    if (src != self) {
        release(self);
        copy(self, src);
    }
    return self;
}

RValue *rv_index_read(RValue *self, int index)
{
    if ((self->kind & MASK_KIND_RVALUE) != VALUE_ARRAY || !self->rvalue.ptr) {
        YYError("trying to index variable that is not an array");
        return self;
    }
    int q = index / 32000, r = index % 32000;
    char *arr = (char *)self->rvalue.ptr;
    RValue **owner = (RValue **)(arr + 16);
    if (!*owner)
        *owner = self;
    int rows = *(int32_t *)(arr + 28);
    if (q < 0 || q >= rows) {
        YYError("first index out of bounds request %d maximum size is %d", q, rows);
        return nullptr;
    }
    char *row = *(char **)(arr + 8) + 16 * (size_t)q;
    int len = *(int32_t *)row;
    if (r < 0 || r >= len) {
        YYError("second index out of bounds request %d,%d maximum size is %d", q, r, rows);
        return nullptr;
    }
    return *(RValue **)(row + 8) + r;
}

RValue *rv_add(RValue *out, const RValue *a, const RValue *b)
{
    RValue t;
    copy(&t, a);
    if (a->kind == VALUE_STRING) {
        const char *s1 = t.rvalue.str ? (const char *)t.rvalue.str->m_thing : nullptr;
        const char *s2 = b->rvalue.str ? (const char *)b->rvalue.str->m_thing : nullptr;
        char *s = YYGML_AddString(s1, s2);
        CreateString(&t, s);
        YYFree(s);
    } else if (a->kind == VALUE_REAL) {
        t.rvalue.val = b->rvalue.val + t.rvalue.val;
    }
    return finish(out, &t);
}

RValue *rv_sub(RValue *out, const RValue *a, const RValue *b)
{
    RValue t;
    copy(&t, a);
    if ((b->kind | t.kind) == 0)
        t.rvalue.val = t.rvalue.val - b->rvalue.val;
    return finish(out, &t);
}

RValue *rv_mul(RValue *out, const RValue *a, const RValue *b)
{
    RValue t;
    copy(&t, a);
    if ((a->kind & MASK_KIND_RVALUE) == VALUE_REAL)
        t.rvalue.val = b->rvalue.val * t.rvalue.val;
    else
        op_type_error("*=", &t, b);
    return finish(out, &t);
}

RValue *rv_div(RValue *out, const RValue *a, const RValue *b)
{
    RValue t;
    copy(&t, a);
    if ((a->kind & MASK_KIND_RVALUE) == VALUE_REAL)
        t.rvalue.val = t.rvalue.val / b->rvalue.val;
    else
        op_type_error("/=", &t, b);
    return finish(out, &t);
}

static RValue *add_num(RValue *out, const RValue *a, double b)
{
    RValue t;
    copy(&t, a);
    if (a->kind == VALUE_STRING)
        YYError("unable to add a number to string");
    else if (a->kind == VALUE_REAL)
        t.rvalue.val = b + t.rvalue.val;
    return finish(out, &t);
}

RValue *rv_add_rd(RValue *out, const RValue *a, double b)
{
    return add_num(out, a, b);
}

RValue *rv_add_ri(RValue *out, const RValue *a, int b)
{
    return add_num(out, a, (double)b);
}

RValue *rv_add_dr(RValue *out, double a, const RValue *b)
{
    RValue t;
    copy(&t, b);
    out->kind = VALUE_REAL;
    out->rvalue.val = a + t.rvalue.val;
    release(&t);
    return out;
}

static RValue *sub_num(RValue *out, const RValue *a, double b)
{
    RValue t;
    copy(&t, a);
    if (t.kind == VALUE_REAL)
        t.rvalue.val = t.rvalue.val - b;
    return finish(out, &t);
}

RValue *rv_sub_rd(RValue *out, const RValue *a, double b)
{
    return sub_num(out, a, b);
}

RValue *rv_sub_ri(RValue *out, const RValue *a, int b)
{
    return sub_num(out, a, (double)b);
}

RValue *rv_sub_dr(RValue *out, double a, const RValue *b)
{
    RValue t;
    copy(&t, b);
    out->kind = VALUE_REAL;
    out->rvalue.val = t.kind == VALUE_REAL ? a - t.rvalue.val : a;
    release(&t);
    return out;
}

RValue *rv_sub_ir(RValue *out, int a, const RValue *b)
{
    return rv_sub_dr(out, (double)a, b);
}

static RValue *mul_num(RValue *out, const RValue *a, double b)
{
    RValue t;
    copy(&t, a);
    RValue rb = real(b);
    if ((a->kind & MASK_KIND_RVALUE) == VALUE_REAL)
        t.rvalue.val = b * t.rvalue.val;
    else
        op_type_error("*=", &t, &rb);
    return finish(out, &t);
}

RValue *rv_mul_rd(RValue *out, const RValue *a, double b)
{
    return mul_num(out, a, b);
}

RValue *rv_mul_ri(RValue *out, const RValue *a, int b)
{
    return mul_num(out, a, (double)b);
}

RValue *rv_mul_dr(RValue *out, double a, const RValue *b)
{
    RValue t;
    copy(&t, b);
    out->kind = VALUE_REAL;
    out->rvalue.val = a * t.rvalue.val;
    release(&t);
    return out;
}

RValue *rv_mul_ir(RValue *out, int a, const RValue *b)
{
    return rv_mul_dr(out, (double)a, b);
}

RValue *rv_div_rd(RValue *out, const RValue *a, double b)
{
    RValue t;
    copy(&t, a);
    RValue rb = real(b);
    if ((a->kind & MASK_KIND_RVALUE) == VALUE_REAL)
        t.rvalue.val = t.rvalue.val / b;
    else
        op_type_error("/=", &t, &rb);
    return finish(out, &t);
}

RValue *rv_div_dr(RValue *out, double a, const RValue *b)
{
    RValue t;
    copy(&t, b);
    out->kind = VALUE_REAL;
    out->rvalue.val = a / t.rvalue.val;
    release(&t);
    return out;
}

}

asm(R"(
    .text
    .balign 16
    .type rt_yyvars, %function
rt_yyvars:
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    sub sp, sp, #544
    stp x0, x1, [sp, #0]
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp x8, x9, [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x17, x18, [sp, #128]
    mrs x0, nzcv
    str x0, [sp, #144]
    stp q0, q1, [sp, #160]
    stp q2, q3, [sp, #192]
    stp q4, q5, [sp, #224]
    stp q6, q7, [sp, #256]
    stp q16, q17, [sp, #288]
    stp q18, q19, [sp, #320]
    stp q20, q21, [sp, #352]
    stp q22, q23, [sp, #384]
    stp q24, q25, [sp, #416]
    stp q26, q27, [sp, #448]
    stp q28, q29, [sp, #480]
    stp q30, q31, [sp, #512]
    mov x0, x16
    bl rt_alloc_yyvars
    mov x16, x0
    ldp q30, q31, [sp, #512]
    ldp q28, q29, [sp, #480]
    ldp q26, q27, [sp, #448]
    ldp q24, q25, [sp, #416]
    ldp q22, q23, [sp, #384]
    ldp q20, q21, [sp, #352]
    ldp q18, q19, [sp, #320]
    ldp q16, q17, [sp, #288]
    ldp q6, q7, [sp, #256]
    ldp q4, q5, [sp, #224]
    ldp q2, q3, [sp, #192]
    ldp q0, q1, [sp, #160]
    ldr x0, [sp, #144]
    msr nzcv, x0
    ldp x17, x18, [sp, #128]
    ldp x14, x15, [sp, #112]
    ldp x12, x13, [sp, #96]
    ldp x10, x11, [sp, #80]
    ldp x8, x9, [sp, #64]
    ldp x6, x7, [sp, #48]
    ldp x4, x5, [sp, #32]
    ldp x2, x3, [sp, #16]
    ldp x0, x1, [sp, #0]
    add sp, sp, #544
    ldp x29, x30, [sp], #16
    ret
    .size rt_yyvars, .-rt_yyvars
)");
extern "C" void rt_yyvars();

void ops_set_image(int nvars)
{
    instance_vars = nvars;
}

bool ops_init(const gml_plugin_api_t *api)
{
    const char *assign = "_ZN9CInstance6AssignEPS_b", *draw = "_Z13F_DrawSurfaceR6RValueP9CInstanceS2_iPS_";
    struct {
        const char *name;
        void **slot;
    } need[] = {
        {"_Z16FREE_RValue__PreP6RValue", (void **)&FREE_RValue__Pre},
        {"_Z15YYGML_AddStringPKcS0_", (void **)&YYGML_AddString},
        {"_Z14YYCreateStringP6RValuePKc", (void **)&CreateString},
        {"_Z6YYFreePKv", (void **)&YYFree},
        {"_Z7YYErrorPKcz", (void **)&YYError},
        {"_ZN24Function_Data_Structures8thegridsE", (void **)&thegrids},
        {"_ZN13MemoryManager5AllocEmPKcib", (void **)&MemoryManager_Alloc},
        {"_ZN13MemoryManager4FreeEPKv", (void **)&MemoryManager_Free},
        {assign, (void **)&CInstance_Assign},
        {draw, (void **)&F_DrawSurface},
        {"_Z13F_SurfaceCopyR6RValueP9CInstanceS2_iPS_", (void **)&F_SurfaceCopy},
        {"_Z16F_Shader_CurrentR6RValueP9CInstanceS2_iPS_", (void **)&F_Shader_Current},
        {"_Z24YYGML_surface_get_targetv", (void **)&YYGML_surface_get_target},
        {"_Z16YYGML_shader_seti", (void **)&YYGML_shader_set},
        {"_Z18YYGML_shader_resetv", (void **)&YYGML_shader_reset},
        {"_Z17GR_Surface_Createiii", (void **)&GR_Surface_Create},
        {"_Z17GR_Surface_Existsi", (void **)&GR_Surface_Exists},
        {"_Z20GR_Surface_Get_Widthi", (void **)&GR_Surface_Get_Width},
        {"_Z21GR_Surface_Get_Heighti", (void **)&GR_Surface_Get_Height},
        {"_Z15GR_Surface_Freeib", (void **)&GR_Surface_Free},
    };
    for (auto &n : need) {
        *n.slot = api->resolve_symbol(n.name);
        if (!*n.slot) {
            warning("[locket] the runner has no %s\n", n.name);
            return false;
        }
    }
    rehook_lift = api->rehook_lift;
    assign_hook = api->rehook(assign, (void *)assign_vars);
    draw_surface_hook = api->rehook(draw, (void *)draw_surface);
    return true;
}

void *ops_own(uint32_t position)
{
#define OWN(n) (void *)&n,
    static void *const table[] = {LOCKET_OPS(OWN)};
#undef OWN
    return position < sizeof table / sizeof *table ? table[position] : nullptr;
}

void *ops_lookup(const char *name)
{
    static const struct {
        const char *name;
        void *fn;
    } table[] = {
        {"fmod", (void *)(double (*)(double, double))fmod},
        {"memcpy", (void *)memcpy},
        {"strcmp", (void *)strcmp},
        {"strcpy", (void *)strcpy},
        {"strlen", (void *)strlen},
    };
    for (auto &t : table)
        if (!strcmp(t.name, name))
            return t.fn;
    return nullptr;
}
