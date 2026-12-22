/* A fragment function that chooses by a configuration is compiled for the configuration of each draw. */
#include "mfcs.c"
#include <mach/mach.h>
#include "mfv3d_offline.h"

static struct mf_offline gpu;

/* Entries are written in order, so once this one can be read all earlier ones can. */
static bool
written(void)
{
   static const uint8_t last[32] = { 1 };
   mf_air_cache_write(&g_dev, last, last, sizeof(last));
   for (unsigned i = 0; i < 1000; i++) {
      size_t n = 0;
      void *data = mf_air_cache_read(&g_dev, last, &n);
      free(data);
      if (data)
         return true;
      usleep(10000);
   }
   return false;
}

static int
priority(void)
{
   thread_extended_info_data_t info;
   mach_msg_type_number_t n = THREAD_EXTENDED_INFO_COUNT;
   const thread_t self = pthread_mach_thread_np(pthread_self());
   return thread_info(self, THREAD_EXTENDED_INFO, (thread_info_t)&info, &n) ? -1 : info.pth_curpri;
}

/* A compile thread that is at work on p until its priority rises. */
struct slow {
   struct mfrp_pipeline *p;
   int before, raised, after;
   bool done;
};

static void *
slow_translation(void *arg)
{
   struct slow *s = arg;
   s->before = priority();
   pthread_mutex_lock(&s->p->lock);
   rp_translating_locked(s->p);
   pthread_cond_broadcast(&s->p->cond);
   pthread_mutex_unlock(&s->p->lock);
   const uint64_t end = rp_now_us() + 5000000;
   do
      s->raised = priority();
   while (s->raised <= s->before && rp_now_us() < end);
   pthread_mutex_lock(&s->p->lock);
   s->p->xlate = RP_X_DONE;
   pthread_cond_broadcast(&s->p->cond);
   pthread_mutex_unlock(&s->p->lock);
   usleep(200000);
   s->after = priority();
   __atomic_store_n(&s->done, true, __ATOMIC_RELEASE);
   return NULL;
}

/* What is left of the function: loads from buffers 0 and 1, and the red it writes if that is constant. */
struct rest {
   unsigned config, values;
   float red;
};

static struct rest
apply(struct mfrp_pipeline *p, const struct rp_key *key)
{
   struct rest r = { .red = -1 };
   nir_shader *s = rp_fragment_shader(p, key);
   nir_validate_shader(s, "configuration");
   nir_foreach_function_impl(impl, s) {
      nir_foreach_block(block, impl) {
         nir_foreach_instr(instr, block) {
            if (instr->type != nir_instr_type_intrinsic)
               continue;
            nir_intrinsic_instr *in = nir_instr_as_intrinsic(instr);
            if (in->intrinsic == nir_intrinsic_load_ubo) {
               r.config += nir_src_as_uint(in->src[0]) == 0;
               r.values += nir_src_as_uint(in->src[0]) == 1;
            } else if (in->intrinsic == nir_intrinsic_store_deref || in->intrinsic == nir_intrinsic_store_output) {
               const nir_scalar x = nir_scalar_resolved(in->src[in->intrinsic == nir_intrinsic_store_deref].ssa, 0);
               if (nir_scalar_is_const(x))
                  r.red = nir_scalar_as_float(x);
            }
         }
      }
   }
   ralloc_free(s);
   return r;
}

int
main(void)
{
   char err[256] = "";
   static uint8_t bytes[16384];
   FILE *file = fopen("config.bc", "rb");
   const size_t n = file ? fread(bytes, 1, sizeof(bytes), file) : 0;
   if (file)
      fclose(file);
   mf_offline_init(&gpu);
   if (!n || n == sizeof(bytes) || !mfcs_init_backend(&mf_offline_ops, &gpu))
      return 1;
   struct mfrp_pipeline_desc d = {
      .vs_bitcode = bytes, .vs_size = n, .vs_name = "config_vertex",
      .fs_bitcode = bytes, .fs_size = n, .fs_name = "config_fragment",
      .color[0] = { .pixel_format = 115, .write_mask = 15 },
      .rasterization_enabled = 1, .sample_count = 1, .fs_config = 1,
   };
   struct mfrp_pipeline *p = mfrp_pipeline_create(&d, err, sizeof(err));
   if (!p) {
      fprintf(stderr, "configured pipeline failed: %s\n", err);
      return 1;
   }
   static const struct {
      uint8_t size, bytes[4];
      struct rest want;
   } cases[] = {
      { 4, { 0, 4, 4 }, { .red = 0.5f } },
      { 4, { 1, 4, 3 }, { .red = 0.25f } },
      { 4, { 2, 4, 3 }, { .values = 1, .red = -1 } },
      { 4, { 1, 9 }, { .red = 0.75f } },
      /* a configuration that ends before the kind, and none: read when the function runs */
      { 1, { 1 }, { .config = 1, .values = 1 } },
      { 0, { 0 }, { .config = 2, .values = 1 } },
   };
   /* first without a cache, then filling one, then from it */
   mfcs_write_cache_behind();
   for (unsigned round = 0; round < 3; round++) {
      if (round == 1 && !mfcs_set_shader_cache_dir("config-cache")) {
         fputs("no cache directory\n", stderr);
         return 1;
      }
      if (round == 2 && !written()) {
         fputs("the cache is not written\n", stderr);
         return 1;
      }
      for (unsigned i = 0; i < ARRAY_SIZE(cases); i++) {
         struct mfrp_draw_state st = { .pipeline = p, .fs_config_size = cases[i].size };
         memcpy(st.fs_config, cases[i].bytes, sizeof(cases[i].bytes));
         struct rp_key key = { 0 };
         rp_config_key(&st, &key);
         /* a stored configuration does not need the whole function */
         const struct blob whole = p->fs.packed;
         if (round == 2 && cases[i].size)
            blob_init(&p->fs.packed);
         const struct rest r = apply(p, &key), w = cases[i].want;
         p->fs.packed = whole;
         struct rp_variant *v = rp_get_variant(p, &key, err, sizeof(err));
         if (r.config != w.config || r.values != w.values || (!w.config && r.red != w.red) || !v ||
             rp_get_variant(p, &key, err, sizeof(err)) != v) {
            fprintf(stderr, "round %u, configuration %u: %u + %u loads, red %g: %s\n", round, i, r.config, r.values,
                    r.red, err);
            return 1;
         }
      }
   }
   unsigned variants = 0;
   for (const struct rp_variant *v = p->variants; v; v = v->next)
      variants++;
   if (variants != ARRAY_SIZE(cases)) {
      fprintf(stderr, "%u variants\n", variants);
      return 1;
   }
   mfrp_pipeline_destroy(p);
   puts("PASS one shader for each configuration, without the cases it does not use, also from disk");

   d.defer_translation = 1;
   p = mfrp_pipeline_create(&d, err, sizeof(err));
   if (!p || !rp_ensure_translated(p, err, sizeof(err)) || p->variants) {
      fprintf(stderr, "deferred configured pipeline failed: %s\n", err);
      return 1;
   }
   puts("PASS nothing is compiled before a draw gives its configuration");

   struct slow slow = { .p = p };
   pthread_t thread;
   if (!rp_thread_start(&thread, slow_translation, &slow, true))
      return 1;
   pthread_mutex_lock(&p->lock);
   while (p->xlate != RP_X_RUNNING)
      pthread_cond_wait(&p->cond, &p->lock);
   pthread_mutex_unlock(&p->lock);
   const bool translated = rp_ensure_translated(p, err, sizeof(err));
   while (!__atomic_load_n(&slow.done, __ATOMIC_ACQUIRE))
      usleep(1000);
   if (!translated || slow.raised <= slow.before || slow.after >= slow.raised) {
      fprintf(stderr, "priority %d, %d while a draw waited, %d afterwards\n", slow.before, slow.raised, slow.after);
      return 1;
   }
   mfrp_pipeline_destroy(p);
   puts("PASS a compile thread gets a waiting draw's priority, and only for that long");
   return 0;
}
