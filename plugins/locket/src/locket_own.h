#pragma once
#include "rt64_imports.h"

#define LOCKET_OPS(X) \
    X(rt_copy_payload) X(rt_untranslated) X(rt_yyvars) X(rt_ds_grid_cell) X(op_type_error) \
    X(rv_assign) X(rv_index_read) X(rv_add) X(rv_sub) X(rv_mul) X(rv_div) \
    X(rv_add_rd) X(rv_add_ri) X(rv_add_dr) X(rv_sub_rd) X(rv_sub_ri) X(rv_sub_dr) X(rv_sub_ir) \
    X(rv_mul_rd) X(rv_mul_ri) X(rv_mul_dr) X(rv_mul_ir) X(rv_div_rd) X(rv_div_dr)

#define LOCKET_RT64(X) \
    X(rt64_rsp) X(rt64_calls) X(rt64_untranslated) X(rt64_init_thread_header) X(rt64_init_thread_footer) \
    X(rt64_atexit) X(rt64_try_save) X(rt64_try_release) X(rt64_try_rethrow)

#define LOCKET_RT64_DEBUG(X) X(rt64_trace)
