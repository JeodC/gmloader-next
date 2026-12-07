#pragma once
#include <stdint.h>

#define LOCKET_MAGIC "LOCKET\0\1"
#define LOCKET_ALIGN 0x10000u
#define LOCKET_X64 1u
#define LOCKET_UNNAMED 0xffffffffu
#define LOCKET_OWN 0x80000000u

struct locket_header {
    char magic[8];
    uint32_t size, arch;
    uint32_t text_off, text_size;
    uint32_t data_off, data_size;
    uint32_t llvm_off, llvm_size;
    uint32_t relocs_off, n_relocs;
    uint32_t imports_off, n_imports;
    uint32_t flags;
    uint32_t init_off, n_init;
    uint32_t id;
    uint32_t names_off, n_names;
};

struct locket_name {
    uint32_t text, name;
};

struct locket_import {
    uint32_t name, slot;
};
