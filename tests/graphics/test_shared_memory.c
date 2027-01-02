// A kernel with shared memory keeps four threads, whatever the driver adds to clear that memory. If its loops don't fit
// with four threads in the usual order, they still stay unrolled.
#include "compiler/glsl_types.h"
#include "compiler/nir/nir_builder.h"
#include "broadcom/common/v3d_csd.h"
#include "broadcom/compiler/v3d_compiler.h"
#include "nir_options.h"
#include "mfv3d.h"
#include "mfv3d_offline.h"

// How many groups the GPU may run at once
static unsigned at_once(struct mf_device *d, struct mf_compute_pipeline *pipeline, bool uneven)
{
    struct mf_offline *gpu = d->backend;
    struct mf_bo *in = mf_bo_create(d, 1 << 16, "in"), *out = mf_bo_create(d, 1 << 16, "out");
    struct mf_compute_dispatch job = {.pipeline = pipeline, .wg_x = 64, .wg_y = 1, .wg_z = 1,
                                      .ssbo_bo = {in, out}, .ssbo_size = {1 << 16, 1 << 16}};
    pipeline->uneven = uneven;
    const unsigned before = gpu->csd_count;
    const bool ran = mf_compute_run(d, &job) && gpu->csd_count == before + 1;
    const unsigned groups = ran ? (gpu->csd[before].cfg[3] >> V3D_CSD_CFG3_MAX_SG_ID_SHIFT & 0x3f) + 1 : 0;
    mf_bo_destroy(d, in);
    mf_bo_destroy(d, out);
    return groups;
}

static bool check(struct mf_device *d, unsigned x, unsigned y, unsigned bytes)
{
    nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_COMPUTE, &pectin_v3d71_options, "shared_memory");
    b.shader->info.workgroup_size[0] = x;
    b.shader->info.workgroup_size[1] = y;
    b.shader->info.workgroup_size[2] = 1;
    b.shader->info.shared_size = bytes;
    b.shader->info.shared_memory_explicit_layout = true;
    nir_def *at = nir_ishl_imm(&b, nir_load_local_invocation_index(&b), 2);
    nir_store_shared(&b, nir_load_ssbo(&b, 1, 32, nir_imm_int(&b, 0), at, .align_mul = 4), at, .write_mask = 1, .align_mul = 4);
    nir_barrier(&b, SCOPE_WORKGROUP, SCOPE_WORKGROUP, NIR_MEMORY_ACQ_REL, nir_var_mem_shared);
    nir_def *other = nir_ixor(&b, at, nir_imm_int(&b, 4));
    nir_store_ssbo(&b, nir_load_shared(&b, 1, 32, other, .align_mul = 4), nir_imm_int(&b, 1), at,
                   .write_mask = 1, .align_mul = 4);
    struct mf_compute_pipeline pipeline;
    if (!mf_compute_compile(d, b.shader, 0, &pipeline, stderr)) return false;
    const unsigned threads = pipeline.cs.prog_data->threads, size = pipeline.shared_size;
    // As many as fit, unless their threads finish at different times
    const unsigned fit = d->devinfo->qpu_count * threads * 16 / (x * y), even = at_once(d, &pipeline, false), uneven = at_once(d, &pipeline, true);
    mf_compute_destroy(d, &pipeline);
    if (threads == 4 && size >= bytes && size % 16 == 0 && even == (fit < 64 ? fit : 64) && uneven == 64) return true;
    fprintf(stderr, "%ux%u with %u bytes: %u threads, %u bytes, %u and %u groups at once\n", x, y, bytes, threads, size, even, uneven);
    return false;
}

// A matrix product over blocks in shared memory: each of 32 turns adds to 16 sums, in a loop of its own.
static bool product(struct mf_device *d)
{
    enum { ROWS = 16, KEPT = 8 };
    nir_def *kept[KEPT];
    nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_COMPUTE, &pectin_v3d71_options, "product");
    b.shader->info.workgroup_size[0] = 32;
    b.shader->info.workgroup_size[1] = 4;
    b.shader->info.workgroup_size[2] = 1;
    b.shader->info.shared_size = 8192;
    b.shader->info.shared_memory_explicit_layout = true;
    nir_def *me = nir_load_local_invocation_index(&b), *at = nir_ishl_imm(&b, me, 2);
    nir_def *x = nir_iand_imm(&b, me, 31), *y = nir_ushr_imm(&b, me, 5);
    nir_variable *sum = nir_local_variable_create(b.impl, glsl_array_type(glsl_float_type(), ROWS, 0), "sum");
    nir_variable *k = nir_local_variable_create(b.impl, glsl_uint_type(), "k"), *r = nir_local_variable_create(b.impl, glsl_uint_type(), "r");
    for (unsigned i = 0; i < ROWS; i++) nir_store_array_var_imm(&b, sum, i, nir_imm_float(&b, 0), 1);
    nir_store_shared(&b, nir_load_ssbo(&b, 1, 32, nir_imm_int(&b, 0), at, .align_mul = 4), at, .write_mask = 1, .align_mul = 4);
    nir_store_shared(&b, nir_load_ssbo(&b, 1, 32, nir_imm_int(&b, 1), at, .align_mul = 4), nir_iadd_imm(&b, at, 4096),
                     .write_mask = 1, .align_mul = 4);
    nir_barrier(&b, SCOPE_WORKGROUP, SCOPE_WORKGROUP, NIR_MEMORY_ACQ_REL, nir_var_mem_shared);
    for (unsigned i = 0; i < KEPT; i++)
        kept[i] = nir_load_ssbo(&b, 1, 32, nir_imm_int(&b, 3), nir_iadd_imm(&b, at, 512 * i), .align_mul = 4);
    nir_store_var(&b, k, nir_imm_int(&b, 0), 1);
    nir_push_loop(&b);
    {
        nir_def *turn = nir_load_var(&b, k);
        nir_break_if(&b, nir_uge_imm(&b, turn, 32));
        nir_def *column = nir_iadd_imm(&b, nir_ishl_imm(&b, nir_iadd(&b, nir_ishl_imm(&b, turn, 5), x), 2), 4096);
        nir_def *factor = nir_load_shared(&b, 1, 32, column, .align_mul = 4);
        nir_store_var(&b, r, nir_imm_int(&b, 0), 1);
        nir_push_loop(&b);
        {
            nir_def *row = nir_load_var(&b, r);
            nir_break_if(&b, nir_uge_imm(&b, row, ROWS));
            nir_def *cell = nir_iadd(&b, nir_ishl_imm(&b, nir_iadd(&b, nir_imul_imm(&b, y, ROWS), row), 5), turn);
            nir_def *value = nir_load_shared(&b, 1, 32, nir_ishl_imm(&b, cell, 2), .align_mul = 4);
            nir_store_array_var(&b, sum, row, nir_fadd(&b, nir_load_array_var(&b, sum, row), nir_fmul(&b, value, factor)), 1);
            nir_store_var(&b, r, nir_iadd_imm(&b, row, 1), 1);
        }
        nir_pop_loop(&b, NULL);
        nir_store_var(&b, k, nir_iadd_imm(&b, turn, 1), 1);
    }
    nir_pop_loop(&b, NULL);
    for (unsigned i = 0; i < ROWS; i++)
        nir_store_ssbo(&b, nir_load_array_var_imm(&b, sum, i), nir_imm_int(&b, 2),
                       nir_iadd_imm(&b, at, 512 * i), .write_mask = 1, .align_mul = 4);
    for (unsigned i = 0; i < KEPT; i++)
        nir_store_ssbo(&b, kept[i], nir_imm_int(&b, 2), nir_iadd_imm(&b, at, 512 * (ROWS + i)), .write_mask = 1, .align_mul = 4);
    struct mf_compute_pipeline pipeline;
    char text[4096] = "";
    FILE *log = fmemopen(text, sizeof text, "w");
    const bool compiled = mf_compute_compile(d, b.shader, 0, &pipeline, log);
    fclose(log);
    if (!compiled) return false;
    mf_compute_destroy(d, &pipeline);
    unsigned size, threads, loops;
    const char *line = strstr(text, "shader: ");
    // Only the 32 turns are left as a loop.
    if (line && sscanf(line, "shader: %u inst, %u threads, %u loops", &size, &threads, &loops) == 3 && loops == 1) return true;
    fprintf(stderr, "the matrix product keeps its inner loop: %s\n", text);
    return false;
}

int main(void)
{
    struct mf_offline gpu;
    struct mf_device d;
    glsl_type_singleton_init_or_ref();
    mf_offline_init(&gpu);
    if (!mf_device_init(&d, &mf_offline_ops, &gpu)) return 1;
    // The clearing is a loop, one store behind a condition, and one that every thread makes.
    bool ok = check(&d, 32, 4, 8192) && check(&d, 1, 256, 1664) && check(&d, 1, 256, 1028) && check(&d, 16, 1, 128);
    ok = product(&d) && ok;
    mf_device_finish(&d);
    glsl_type_singleton_decref();
    if (!ok) return 1;
    puts("PASS kernels with shared memory keep four threads and their unrolled loops");
    return 0;
}
