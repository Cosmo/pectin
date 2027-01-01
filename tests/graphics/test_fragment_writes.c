/* Fragment functions that write to buffers and textures: which memory they reach, what happens to the early depth
 * test, and when a texture is copied again after a write. */
#include "mfcs.c"
#include "mfv3d_offline.h"

#include "broadcom/compiler/v3d_compiler.h"

static struct mf_offline gpu;
static uint8_t bc[1 << 16];
static size_t bc_size;
static struct mf_bo *memory;
static char err[512];
static unsigned failures;
#define CHECK(c, ...)                                                       \
   do {                                                                     \
      if (!(c)) {                                                           \
         failures++;                                                        \
         printf("FAIL line %d: ", __LINE__);                                \
         printf(__VA_ARGS__);                                               \
         puts("");                                                          \
      }                                                                     \
   } while (0)

enum { BUFFER = 2, TEXTURE = 3 };   /* the slots in fragment_writes.ll */

static struct mfrp_pipeline *
create(const char *fragment, bool deferred)
{
   const struct mfrp_pipeline_desc d = {
      .vs_bitcode = bc, .vs_size = bc_size, .vs_name = "position",
      .fs_bitcode = bc, .fs_size = bc_size, .fs_name = fragment,
      .color[0] = { .pixel_format = 70, .write_mask = 15 },
      .rasterization_enabled = 1, .sample_count = 1, .defer_translation = deferred,
   };
   err[0] = 0;
   return mfrp_pipeline_create(&d, err, sizeof(err));
}

static struct mfrp_pipeline *
pipeline(const char *fragment)
{
   return create(fragment, false);
}

static struct mfrp_pass *
begin(void)
{
   const struct mfrp_pass_desc pd = {
      .width = 64, .height = 64, .samples = 1,
      .color[0] = { .pixel_format = 70, .handle = memory->handle, .va = memory->offset, .width = 64, .height = 64,
                    .pitch = 256, .load = 2, .store = 1 },
   };
   struct mfrp_pass *ps = mfrp_pass_begin(&pd, err, sizeof(err));
   CHECK(ps, "begin: %s", err);
   return ps;
}

/* the texture's memory is a BO of its own, not the color attachment's */
static int
draw(struct mfrp_pass *ps, struct mfrp_pipeline *p, const struct mf_bo *texels, uint32_t format)
{
   struct mfrp_draw_state st = { .pipeline = p, .viewport = { 0, 0, 64, 64, 0, 1 }, .depth_compare = 7 };
   if (texels)
      st.fs.textures[TEXTURE] = (struct mfcs_texture){
         .handle = texels->handle, .va = texels->offset, .width = 64, .height = 64, .pitch = 256,
         .pixel_format = format, .gen = 5, .gpu_clean = 1,
      };
   st.fs.buffers[BUFFER] = (struct mfcs_buffer){ .handle = memory->handle, .va = memory->offset, .size = 1 << 16 };
   const struct mfrp_draw d = { .primitive = 3, .vertex_count = 3, .instance_count = 1 };
   return ps && p && mfrp_draw(ps, &st, &d, err, sizeof(err));
}

/* The slot of the first memory that the compiled shader may write to, or -1. */
static int
written_slot(const struct v3d_prog_data *p)
{
   for (uint32_t i = 0; i < p->uniforms.count; i++)
      if (p->uniforms.contents[i] == QUNIFORM_SSBO_OFFSET)
         return (int)p->uniforms.data[i];
   return -1;
}

/* WindowServer asks about a shader that no thread has translated yet. Skipping the draw would leave a hole in its
 * picture. */
static void
untranslated(void)
{
   static const struct {
      const char *name;
      int writes;
   } cases[] = { { "reads", 0 }, { "samples", 0 }, { "stores", 1 }, { "paints", 1 } };
   const unsigned threads = g_rpq_threads;
   g_rpq_threads = 16;   /* as if all were busy: nothing is translated in the background */
   for (unsigned i = 0; i < ARRAY_SIZE(cases); i++) {
      const char *name = cases[i].name;
      struct mfrp_pipeline *p = create(name, true);
      CHECK(p, "%s: %s", name, err);
      if (!p)
         continue;
      CHECK(p->xlate != RP_X_DONE, "%s: already translated", name);
      const int writes = mfrp_pipeline_fragment_writes(p);
      CHECK(writes == cases[i].writes, "%s: untranslated, writes %d", name, writes);
   }
   mfrp_cancel_background();
   g_rpq_threads = threads;
}

static void
shaders(void)
{
   static const struct {
      const char *name;
      bool writes, early;
      int slot;
      uint32_t textures;
   } cases[] = {
      { "reads", false, true, -1, 0 },
      { "samples", false, true, -1, 0 },
      { "ordered_reads", false, true, -1, 0 },
      { "stores", true, false, RP_UBO_FS_BUF + BUFFER, 0 },
      { "counts", true, false, RP_UBO_FS_BUF + BUFFER, 0 },
      { "counts_early", true, true, RP_UBO_FS_BUF + BUFFER, 0 },
      { "through", true, false, RP_UBO_FS_BUF + BUFFER, 0 },   /* the pointer's own buffer */
      { "paints", true, false, RP_UBO_FS_TEX + TEXTURE, 1u << TEXTURE },
   };
   for (unsigned i = 0; i < ARRAY_SIZE(cases); i++) {
      const char *name = cases[i].name;
      struct mfrp_pipeline *p = pipeline(name);
      CHECK(p, "%s: %s", name, err);
      struct mfrp_pass *ps = p ? begin() : NULL;
      if (!ps)
         continue;
      CHECK(draw(ps, p, memory, 70), "%s: %s", name, err);
      CHECK(mfrp_pass_writes_memory(ps) == cases[i].writes, "%s: writes %d", name, mfrp_pass_writes_memory(ps));
      CHECK(mfrp_pipeline_written_textures(p) == cases[i].textures, "%s: textures %x", name,
            mfrp_pipeline_written_textures(p));
      CHECK(p->variants && p->variants->ok, "%s: not compiled", name);
      if (p->variants && p->variants->ok) {
         const struct v3d_prog_data *fs = p->variants->rp.fs.prog_data;
         CHECK(((const struct v3d_fs_prog_data *)fs)->disable_ez == !cases[i].early, "%s: early depth test", name);
         CHECK(written_slot(fs) == cases[i].slot, "%s: writes to slot %d instead of %d", name, written_slot(fs),
               cases[i].slot);
      }
      CHECK(mfrp_pass_end(ps, NULL, err, sizeof(err)), "%s: %s", name, err);
   }
   /* The hardware cannot order the writes of overlapping pixels, and the device says so (rasterOrderGroupsSupported). */
   CHECK(!pipeline("ordered_stores") && strstr(err, "raster order groups"), "ordered_stores: %s", err);
}

static void
textures(void)
{
   struct mfrp_pipeline *samples = pipeline("samples"), *paints = pipeline("paints"), *stores = pipeline("stores");
   for (unsigned write = 0; write < 2; write++) {
      const struct mf_bo *texels = mf_bo_create(&g_dev, 1 << 16, "texels");
      struct mfrp_pass *ps = begin();
      const uint32_t before = gpu.tfu_count;
      CHECK(draw(ps, samples, texels, 70), "sample: %s", err);
      /* both passes write to memory, but only one of them to the texture */
      CHECK(draw(ps, write ? paints : stores, texels, 70), "write: %s", err);
      CHECK(ps && mfrp_pass_barrier(ps, err, sizeof(err)), "barrier: %s", err);
      CHECK(draw(ps, samples, texels, 70), "sample again: %s", err);
      CHECK(ps && mfrp_pass_end(ps, NULL, err, sizeof(err)), "end: %s", err);
      CHECK(gpu.tfu_count - before == 1 + write, "%s write: %u copies of the texture", write ? "after a" : "without a",
            gpu.tfu_count - before);
   }
   /* nothing bound: the write goes nowhere */
   struct mfrp_pass *ps = begin();
   CHECK(draw(ps, paints, NULL, 0), "no texture: %s", err);
   CHECK(ps && mfrp_pass_end(ps, NULL, err, sizeof(err)), "no texture: %s", err);
   /* BC1 blocks */
   ps = begin();
   CHECK(!draw(ps, paints, memory, 130), "a compressed texture was written");
   mfrp_pass_abort(ps);
}

int
main(void)
{
   mf_offline_init(&gpu);
   FILE *f = fopen("fragment_writes.bc", "rb");
   if (!f || !mfcs_init_backend(&mf_offline_ops, &gpu))
      return 1;
   bc_size = fread(bc, 1, sizeof(bc), f);
   fclose(f);
   memory = mf_bo_create(&g_dev, 4 << 20, "memory");
   untranslated();
   shaders();
   textures();
   if (!failures)
      puts("PASS fragment functions that write to buffers and textures");
   return failures != 0;
}
