#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "platform.h"
#include "gml_plugin_api.h"
#include "locket_image.h"
#include "builtins.h"
#include "debug.h"
#include "ops.h"
#include "report.h"
#include "rt64.h"

struct Image {
    unsigned char *base;
    locket_header h;
};

static bool load(const gml_plugin_api_t *api, Image &img)
{
    const char *path = nullptr;
    for (size_t k = 0; const char *name = api->apk_file_name(k); k++) {
        size_t n = strlen(name);
        if (n > 7 && !strcmp(name + n - 7, ".locket")) {
            path = name;
            break;
        }
    }
    if (!path) {
        warning("[locket] the APK has no .locket image\n");
        return false;
    }
    size_t len = 0;
    auto file = (unsigned char *)api->load_apk_file(path, &len);
    if (!file) {
        warning("[locket] the APK has no %s\n", path);
        return false;
    }
    locket_header h;
    if (len >= sizeof h)
        memcpy(&h, file, sizeof h);
    if (len < sizeof h || memcmp(h.magic, LOCKET_MAGIC, 8) != 0 || h.arch != 0xB7 || h.size != len ||
        h.text_off % LOCKET_ALIGN || h.data_off % LOCKET_ALIGN || h.text_off + h.text_size > h.data_off ||
        h.data_off + h.data_size > len || h.llvm_off + h.llvm_size > h.data_off + h.data_size ||
        h.relocs_off + 4ull * h.n_relocs > len || h.imports_off + sizeof(locket_import) * (size_t)h.n_imports > len ||
        h.names_off + sizeof(locket_name) * (size_t)h.n_names > len ||
        (h.n_init && (h.init_off < h.data_off || h.init_off + 8ull * h.n_init > h.data_off + h.data_size))) {
        warning("[locket] %s does not fit this liblocket\n", path);
        free(file);
        return false;
    }

    size_t span = len + LOCKET_ALIGN;
    unsigned char *raw = (unsigned char *)mmap(nullptr, span, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (raw == MAP_FAILED) {
        warning("[locket] out of memory for the image\n");
        free(file);
        return false;
    }
    unsigned char *base = (unsigned char *)(((uintptr_t)raw + LOCKET_ALIGN - 1) & ~(uintptr_t)(LOCKET_ALIGN - 1));
    memcpy(base, file, len);
    free(file);

    for (uint32_t i = 0; i < h.n_relocs; i++) {
        uint32_t at;
        memcpy(&at, base + h.relocs_off + 4 * i, 4);
        if (at < h.data_off || at + 8 > h.data_off + h.data_size) {
            warning("[locket] bad relocation in the image\n");
            return false;
        }
        uint64_t v;
        memcpy(&v, base + at, 8);
        v += (uint64_t)(uintptr_t)base;
        memcpy(base + at, &v, 8);
    }
    img.base = base;
    img.h = h;
    return true;
}

static bool install(const gml_plugin_api_t *api, const Image &img)
{
    unsigned char *base = img.base;
    const locket_header &h = img.h;
    const LLVMVars *llvm = (const LLVMVars *)(base + h.llvm_off);
    bool x64 = h.flags & LOCKET_X64;
    auto vars_ptr = (LLVMVars **)api->resolve_symbol("g_pLLVMVars");
    auto fyyc = (char *)api->resolve_symbol("g_fYYC");
    auto alloc = (void *(*)(size_t, const char *, int, bool))api->resolve_symbol("_ZN13MemoryManager5AllocEmPKcib");
    if (!vars_ptr || !fyyc || !alloc) {
        warning("[locket] this runner has no YYC interface\n");
        return false;
    }
    for (uint32_t i = 0; i < h.n_imports; i++) {
        locket_import im;
        memcpy(&im, base + h.imports_off + sizeof im * i, sizeof im);
        void *p;
        if (im.name & LOCKET_OWN) {
            uint32_t k = im.name & ~LOCKET_OWN;
            if (!(p = x64 ? rt64_own(k) : ops_own(k))) {
                warning("[locket] the image needs liblocket function %u, which only a debug build has\n", k);
                return false;
            }
        } else {
            const char *name = (const char *)base + im.name;
            p = x64 ? rt64_lookup(name) : ops_lookup(name);
            if (!p)
                p = api->resolve_symbol(name);
            if (!p && x64)
                p = dlsym(RTLD_DEFAULT, name);
            if (!p) {
                warning("[locket] the runner has no %s\n", name);
                return false;
            }
            report_target(p, name);
        }
        memcpy(base + im.slot, &p, 8);
    }

    __builtin___clear_cache((char *)base + h.text_off, (char *)base + h.text_off + h.text_size);
    if (h.text_size && mprotect(base + h.text_off, (h.text_size + 0xFFF) & ~0xFFFu, PROT_READ | PROT_EXEC) != 0) {
        warning("[locket] cannot make the code executable\n");
        return false;
    }
    uintptr_t text = (uintptr_t)base + h.text_off;
    report_init(text, text + h.text_size, base, (const locket_name *)(base + h.names_off), h.n_names,
                (uintptr_t)vars_ptr);
    if (!x64)
        ops_set_image(llvm->nInstanceVariables);
#ifdef DEBUG
    debug_init(api, llvm, text, text + h.text_size, (uintptr_t)vars_ptr, x64);
#endif

    for (uint32_t k = 0; k < h.n_init; k++) {
        void (*init)();
        memcpy(&init, base + h.init_off + 8 * k, 8);
        init();
    }

    void *vars = alloc(h.llvm_size, "", __LINE__, true);
    memcpy(vars, llvm, h.llvm_size);
    *vars_ptr = (LLVMVars *)vars;
    *fyyc = 1;
    if (auto n_code = (int32_t *)api->resolve_symbol("g_nYYCode"))
        *n_code = llvm->nYYCode;
    return true;
}

extern "C" __attribute__((visibility("default")))
int gml_plugin_register(const gml_plugin_api_t *api, const char *)
{
    Image img;
    if (!load(api, img))
        exit(1);
    warning("[locket] build %08x\n", img.h.id);
    bool ready = img.h.flags & LOCKET_X64 ? rt64_init(api) : ops_init(api);
    if (!ready || !install(api, img))
        exit(1);
    builtins_init(api);
    return 0;
}
