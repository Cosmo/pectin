/* Compile the pair as a render pipeline. Translating each stage alone
 * misses the fragment inputs generated from vertex clip distances. */
#include "mfcs.c"
#include "mfv3d_offline.h"
#include "broadcom/compiler/v3d_compiler.h"

static struct mf_offline gpu;

/* How many occlusion counter packets with this address the job's binning list has. */
static unsigned counters(const struct mf_job *job, uint32_t address)
{
   uint8_t packet[5] = { 92, address, address >> 8, address >> 16, address >> 24 };
   unsigned n = 0;
   const uint8_t *list = job->bcl.base;
   for (uint32_t i = job->draws_at; i + 5 <= (uint32_t)((const uint8_t *)job->bcl.next - list); ++i)
      n += !memcmp(list + i, packet, 5);
   return n;
}

/* How many tile lists of the job turn the counter off right after their draws. */
static unsigned tile_counters_off(const struct mf_job *job)
{
   static const uint8_t end[7] = { 21, 0, 92 };   /* branch to the implicit list, then counter address 0 */
   unsigned n = 0;
   for (const uint8_t *at = job->indirect.base; at + sizeof(end) <= (const uint8_t *)job->indirect.next; ++at)
      n += !memcmp(at, end, sizeof(end));
   return n;
}

int main(void)
{
   char err[256] = "";
   int ok;
   FILE *file = fopen("clip.bc", "rb");
   if (!file) return 1;
   uint8_t bytes[16384];
   size_t n = fread(bytes, 1, sizeof(bytes), file);
   fclose(file);
   mf_offline_init(&gpu);
   if (!n || n == sizeof(bytes) || !mfcs_init_backend(&mf_offline_ops, &gpu)) return 1;
   struct mfrp_pipeline_desc d = {
      .vs_bitcode = bytes, .vs_size = n, .vs_name = "clip_vertex",
      .fs_bitcode = bytes, .fs_size = n, .fs_name = "clip_fragment",
      .color[0] = { .pixel_format = 81, .write_mask = 15 },
      .rasterization_enabled = 1, .sample_count = 1, .has_vertex_desc = 1,
      .layout[0] = { .stride = 20, .step_function = 1, .step_rate = 1 },
      .attr[0] = { .format = 31 }, .attr[1] = { .format = 13, .offset = 16 }
   };
   struct mfrp_pipeline *p = mfrp_pipeline_create(&d, err, sizeof(err));
   struct rp_key key = {0};
   struct rp_variant *v = p ? rp_get_variant(p, &key, err, sizeof(err)) : NULL;
   struct mf_fs_inputs inputs = { .valid = true, .n = 6 };
   for (unsigned i = 0; i < inputs.n; ++i)
      inputs.slots[i] = v3d_slot_from_slot_and_component(VARYING_SLOT_CLIP_DIST0 + i / 4, i % 4).slot_and_component;
   if (!v || p->nattrs != 2 || p->attr_type[1] != MF_ATTR_USHORT || p->attr_comps[1] != 2 ||
       !mf_pipeline_fs_inputs_equal(&v->rp, &inputs)) {
      fprintf(stderr, "clip pipeline failed: %s\n", err);
      return 1;
   }
   mfrp_pipeline_destroy(p);
   puts("PASS integer vertex fetch, bit extraction and six clip distances");
   struct mf_bo *rt = mf_bo_create(&g_dev, 64 * 64 * 4, "target");
   struct mfrp_pass_desc pd = {
      .width = 64, .height = 64,
      .color[0] = { .pixel_format = 81, .handle = rt->handle, .va = rt->offset, .width = 64, .height = 64,
                    .pitch = 256, .load = 2, .store = 1 },
   };
   uint64_t results[4] = { 9, 9, 9, 9 };
   uint8_t vertices[60] = {0};
   struct mfrp_draw_state st = {
      .viewport = { 0, 0, 64, 64, 0, 1 }, .depth_compare = 7,
      .vs.buffers[0] = { .bytes = vertices, .bytes_len = sizeof(vertices) },
   };
   const struct mfrp_draw draw = { .primitive = 3, .vertex_count = 3, .instance_count = 1 };
   d.fs_name = "clip_fragment";
   st.pipeline = p = mfrp_pipeline_create(&d, err, sizeof(err));
   struct mfrp_pass *ps = p ? mfrp_pass_begin(&pd, err, sizeof(err)) : NULL;
   if (!ps) {
      fprintf(stderr, "counting pass failed: %s\n", err);
      return 1;
   }
   mfrp_pass_set_visibility(ps, results, sizeof(results), false);
   ok = mfrp_pass_count_at(ps, 0, false, err, sizeof(err)) && mfrp_pass_count_at(ps, 16, false, err, sizeof(err)) &&
        !mfrp_pass_count_at(ps, 32, false, err, sizeof(err)) && !mfrp_pass_count_at(ps, 4, false, err, sizeof(err));
   for (unsigned i = 0; ok && i < 4; ++i) {
      st.visibility = i == 1 || i == 2 ? 17 : 0;
      ok = mfrp_draw(ps, &st, &draw, err, sizeof(err));
   }
   ok = ok && ps->vis_bo[0] && counters(&ps->job, ps->vis_bo[0]->offset + 8) == 2 && counters(&ps->job, 0) == 1;
   ((uint32_t *)ps->vis_bo[0]->map)[2] = 1234;   /* as the GPU would */
   ok = ok && mfrp_pass_end(ps, NULL, err, sizeof(err));
   if (!ok || results[0] != 0 || results[1] != 9 || results[2] != 1234 || results[3] != 9) {
      fprintf(stderr, "visibility results failed: %s\n", err);
      return 1;
   }
   /* Boolean results are 0 or 1, and results add up when asked, as on Apple's GPUs. */
   for (unsigned add = 0; add < 2; ++add) {
      static const uint64_t want[2][4] = { { 1, 300, 0, 0 }, { 3, 600, 0, 4 } };
      if (add)
         results[0] = 2, results[3] = 4;
      ps = mfrp_pass_begin(&pd, err, sizeof(err));
      if (!ps)
         return fprintf(stderr, "boolean pass failed: %s\n", err), 1;
      mfrp_pass_set_visibility(ps, results, sizeof(results), add);
      for (unsigned i = 0; ok && i < 4; ++i)
         ok = mfrp_pass_count_at(ps, i * 8, i != 1, err, sizeof(err));
      if (ok)
         ((uint32_t *)ps->vis_bo[0]->map)[0] = ((uint32_t *)ps->vis_bo[0]->map)[1] = 300;
      ok = ok && mfrp_pass_end(ps, NULL, err, sizeof(err));
      if (!ok || memcmp(results, want[add], sizeof(results))) {
         fprintf(stderr, "boolean or added visibility results failed: %s\n", err);
         return 1;
      }
   }
   /* Every tile turns its counter off, also when a later draw without one does not reach that tile. */
   for (unsigned counted = 0; counted < 2; ++counted) {
      struct mf_submit_cl sub;
      ps = mfrp_pass_begin(&pd, err, sizeof(err));
      if (ps)
         mfrp_pass_set_visibility(ps, results, sizeof(results), false);
      for (unsigned i = 0; ps && i < 2; ++i) {
         st.visibility = counted && !i;
         if (!mfrp_draw(ps, &st, &draw, err, sizeof(err)))
            return fprintf(stderr, "counting draw failed: %s\n", err), 1;
      }
      if (!ps || !mf_job_end(&ps->job, &sub) || tile_counters_off(&ps->job) != counted) {
         fprintf(stderr, "tiles of a pass %s counting: wrong counter state at their end\n", counted ? "with" : "without");
         return 1;
      }
      rp_pass_free_locked(ps);
   }
   mfrp_pipeline_destroy(p);
   puts("PASS visibility results: counted draws, 0 without draws, other bytes unchanged");
   for (unsigned step = 0; step < 2; ++step) {
      d.layout[0].step_function = d.layout[0].step_rate = step;
      st.pipeline = p = mfrp_pipeline_create(&d, err, sizeof(err));
      ps = p ? mfrp_pass_begin(&pd, err, sizeof(err)) : NULL;
      st.visibility = 0;
      if (!ps || !mfrp_draw(ps, &st, &draw, err, sizeof(err)) || mfrp_debug_last_vb_stride() != step * 20) {
         fprintf(stderr, "vertex step function %u failed: %s\n", step, err);
         return 1;
      }
      rp_pass_free_locked(ps);
      mfrp_pipeline_destroy(p);
   }
   puts("PASS a constant vertex attribute reads one element for all vertices");
   struct mfrp_pipeline_desc many = d;
   many.vs_name = "buffers_vertex";
   struct mf_bo *vb = mf_bo_create(&g_dev, 4096, "vertices"), *texels = mf_bo_create(&g_dev, 6000 * 16, "texels");
   memset(&st.vs, 0, sizeof(st.vs));
   for (unsigned i = 0; i < MFRP_MAX_ATTRS; ++i) {
      many.attr[i] = (struct mfrp_vertex_attr){ .format = 31, .buffer = i };
      many.layout[i] = (struct mfrp_vertex_layout){ .stride = 16, .step_function = 1, .step_rate = 1 };
      st.vs.buffers[i] = (struct mfcs_buffer){ .handle = vb->handle, .va = vb->offset, .offset = i * 64, .size = 4096 };
   }
   st.vs.textures[0] = (struct mfcs_texture){ .handle = texels->handle, .va = texels->offset, .width = 6000, .height = 1,
                                              .pitch = 6000 * 16, .pixel_format = 125, .kind = MFCS_TEX_BUFFER };
   st.pipeline = p = mfrp_pipeline_create(&many, err, sizeof(err));
   ps = p ? mfrp_pass_begin(&pd, err, sizeof(err)) : NULL;
   if (!ps || !mfrp_draw(ps, &st, &draw, err, sizeof(err))) {
      fprintf(stderr, "vertices from 16 buffers failed: %s\n", err);
      return 1;
   }
   /* the record of each attribute starts with its address */
   for (unsigned i = 0; i < MFRP_MAX_ATTRS; ++i) {
      const uint32_t want = vb->offset + i * 64;
      if (!memmem(ps->job.indirect.base, (const uint8_t *)ps->job.indirect.next - (const uint8_t *)ps->job.indirect.base,
                  &want, sizeof(want))) {
         fprintf(stderr, "attribute %u does not read its own buffer\n", i);
         return 1;
      }
   }
   rp_pass_free_locked(ps);
   mfrp_pipeline_destroy(p);
   puts("PASS vertices from 16 buffers and from a texture buffer of 6000 texels");
   d.fs_name = "cube_fragment";
   struct mf_bo *faces = mf_bo_create(&g_dev, 6 * 4096 * 5, "faces");
   st.fs.textures[0] = (struct mfcs_texture){ .handle = faces->handle, .va = faces->offset, .width = 32, .height = 32,
      .pitch = 128, .pixel_format = 70, .kind = MFCS_TEX_CUBE, .layers = 6, .levels = 2, .gen = 1,
      .level_offset = { 0, 6 * 4096 }, .level_pitch = { 128, 64 } };
   st.fs.samplers[0] = (struct mfcs_sampler){ .valid = 1, .min_linear = 1, .mag_linear = 1, .mip = 2, .lod_max = 1000,
                                              .normalized = 1 };
   st.vs.buffers[0] = (struct mfcs_buffer){ .bytes = vertices, .bytes_len = sizeof(vertices) };
   st.pipeline = p = mfrp_pipeline_create(&d, err, sizeof(err));
   ps = p ? mfrp_pass_begin(&pd, err, sizeof(err)) : NULL;
   if (!ps || !mfrp_draw(ps, &st, &draw, err, sizeof(err)) || ps->nshadow != 1) {
      fprintf(stderr, "sampling a cube map failed: %s\n", err);
      return 1;
   }
   const struct rp_shadow *cube = &ps->shadow[0];
   const unsigned copied = gpu.tfu_count;
   ok = cube->dst.layer_stride && !(cube->dst.layer_stride % 64) && rp_copy_shadows(ps, err, sizeof(err)) &&
        gpu.tfu_count == copied + 12;
   /* face by face, each with its two levels */
   for (unsigned i = 0; ok && i < 12; ++i) {
      const unsigned face = i / 2, level = i % 2;
      const struct mf_submit_tfu *copy = &gpu.tfu[copied + i];
      ok = copy->iia == faces->offset + (level ? 6 * 4096 + face * 1024 : face * 4096) &&
           copy->ioa == cube->dst.bo->offset + face * cube->dst.layer_stride + cube->mt.slice[level].offset;
   }
   if (!ok) {
      fprintf(stderr, "the copy of a cube map has a wrong layout: %s\n", err);
      return 1;
   }
   rp_pass_free_locked(ps);
   mfrp_pipeline_destroy(p);
   puts("PASS a cube map is sampled by the texture unit, from six tiled faces with their levels");
   d.fs_name = "choice_fragment";
   if (!(p = mfrp_pipeline_create(&d, err, sizeof(err)))) {
      fprintf(stderr, "a chain of comparisons failed: %s\n", err);
      return 1;
   }
   mfrp_pipeline_destroy(p);
   puts("PASS a chain of comparisons that LLVM turns into a switch");
   d.vs_name = "packed_vertex";
   d.fs_name = "depth_fragment";
   d.depth_format = 252;
   d.layout[0].stride = 4;
   d.attr[0].format = d.attr[1].format = 1;
   d.attr[1].offset = 2;
   p = mfrp_pipeline_create(&d, err, sizeof(err));
   v = p ? rp_get_variant(p, &key, err, sizeof(err)) : NULL;
   const struct v3d_fs_prog_data *fs = v ? (const void *)v->rp.fs.prog_data : NULL;
   if (!fs || !fs->writes_z || fs->writes_z_from_fep || !fs->disable_ez ||
       p->nattrs != 2 || p->attr_type[0] != MF_ATTR_UBYTE_SCALED || p->attr_type[1] != MF_ATTR_UBYTE ||
       p->attr_comps[0] != 2 || p->attr_comps[1] != 2) {
      fprintf(stderr, "packed attributes and fragment depth failed: %s\n", err);
      return 1;
   }
   mfrp_pipeline_destroy(p);
   puts("PASS UChar2 numeric and integer fetch, explicit fragment depth and late depth test");
   d.vs_name = "clip_vertex";
   d.fs_name = "facing_fragment";
   d.depth_format = 0;
   d.layout[0].stride = 20;
   d.attr[0].format = 31;
   d.attr[1].format = 13;
   d.attr[1].offset = 16;
   p = mfrp_pipeline_create(&d, err, sizeof(err));
   v = p ? rp_get_variant(p, &key, err, sizeof(err)) : NULL;
   if (!v) {
      fprintf(stderr, "facing fragment failed: %s\n", err);
      return 1;
   }
   mfrp_pipeline_destroy(p);
   puts("PASS a fragment function past the 64th of its stage, and a bool truncated to a bool");
   d.fs_name = "samples_fragment";
   d.vs_name = "packed_vertex";
   d.layout[0].stride = 4;
   d.attr[0].format = d.attr[1].format = 1;
   d.attr[1].offset = 2;
   uint32_t size[2] = {0};
   for (int i = 0; i < 2; ++i) {
      d.sample_count = i ? 4 : 1;
      p = mfrp_pipeline_create(&d, err, sizeof(err));
      v = p ? rp_get_variant(p, &key, err, sizeof(err)) : NULL;
      if (!v || v->rp.msaa != (i == 1)) {
         fprintf(stderr, "sample count %u failed: %s\n", d.sample_count, err);
         return 1;
      }
      size[i] = v->rp.fs.qpu_count;
      mfrp_pipeline_destroy(p);
   }
   d.sample_count = 1;
   if (size[1] >= size[0]) {
      fprintf(stderr, "get_num_samples is not a constant: %u and %u instructions\n", size[0], size[1]);
      return 1;
   }
   puts("PASS get_num_samples is the sample count of the pass");
   d.fs_bitcode = NULL;
   d.fs_size = 0;
   d.fs_name = NULL;
   d.vs_name = "packed_vertex";
   d.depth_format = 252;
   d.layout[0].stride = 4;
   d.attr[0].format = d.attr[1].format = 1;
   d.attr[1].offset = 2;
   d.color[0].blend = 1;
   p = mfrp_pipeline_create(&d, err, sizeof(err));
   v = p ? rp_get_variant(p, &key, err, sizeof(err)) : NULL;
   fs = v ? (const void *)v->rp.fs.prog_data : NULL;
   if (!fs || strcmp(p->name, "packed_vertex+-") || p->color[0].write_mask || p->color[0].blend ||
       p->fs.info.render_target_mask || !p->fs.read_only) {
      fprintf(stderr, "depth-only pipeline failed: %s\n", err);
      return 1;
   }
   mfrp_pipeline_destroy(p);
   puts("PASS a render pipeline without a fragment function writes no colour");
   return 0;
}
