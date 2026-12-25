/* A shader that was prepared before is taken from disk instead of being prepared again. */
#include "../../graphics/v3d/mfv3d_shader.c"
#include "mfv3d_offline.h"

static unsigned prepared;

static void
count_render(nir_shader *nir)
{
   prepared++;
   prepare_render(nir);
}

static void
count_kernel(nir_shader *nir)
{
   prepared++;
   prepare_kernel(nir);
}

/* color = uv * scale + uv, with work for the optimizer */
static nir_shader *
fragment(struct mf_device *dev, float scale)
{
   nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_FRAGMENT, mf_nir_options(dev), "scaled");
   nir_variable *uv = nir_variable_create(b.shader, nir_var_shader_in, glsl_vec4_type(), "uv");
   uv->data.location = VARYING_SLOT_VAR0;
   nir_variable *color = nir_variable_create(b.shader, nir_var_shader_out, glsl_vec4_type(), "color");
   color->data.location = FRAG_RESULT_DATA0;
   nir_def *in = nir_load_var(&b, uv);
   nir_def *sum = nir_fadd(&b, nir_fmul_imm(&b, in, scale), nir_fmul_imm(&b, in, 1.0));
   nir_store_var(&b, color, nir_fadd_imm(&b, sum, 0.0), 0xf);
   return b.shader;
}

/* The prepared shader as bytes; the shader is freed. */
static struct blob
run(struct mf_device *dev, float scale, void (*prepare)(nir_shader *))
{
   nir_shader *s = fragment(dev, scale);
   prepare_stored(dev, s, prepare);
   nir_validate_shader(s, "prepared");
   struct blob b;
   blob_init(&b);
   nir_serialize(&b, s, false);
   ralloc_free(s);
   return b;
}

static bool
same(const struct blob *a, const struct blob *b)
{
   return a->size == b->size && !memcmp(a->data, b->data, a->size);
}

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

int
main(void)
{
   static struct mf_offline gpu;
   static struct mf_device dev, again;
   mf_offline_init(&gpu);
   CHECK(mf_device_init(&dev, &mf_offline_ops, &gpu));

   struct blob direct = run(&dev, 2.0f, count_render), twice = run(&dev, 2.0f, count_render);
   CHECK(prepared == 2 && same(&direct, &twice));

   CHECK(mf_device_set_shader_cache_dir(&dev, "prepared-cache"));
   struct blob first = run(&dev, 2.0f, count_render);
   CHECK(prepared == 3);
   struct blob second = run(&dev, 2.0f, count_render);
   CHECK(prepared == 3 && same(&first, &second));
   struct blob other = run(&dev, 3.0f, count_render);
   CHECK(prepared == 4 && !same(&first, &other));

   /* another process */
   CHECK(mf_device_init(&again, &mf_offline_ops, &gpu));
   CHECK(mf_device_set_shader_cache_dir(&again, "prepared-cache"));
   struct blob later = run(&again, 2.0f, count_render);
   CHECK(prepared == 4 && same(&first, &later));

   /* a damaged file is prepared again */
   DIR *d = opendir("prepared-cache");
   CHECK(d);
   for (struct dirent *e; (e = readdir(d));) {
      if (!is_entry_name(e->d_name))
         continue;
      const int fd = openat(dirfd(d), e->d_name, O_WRONLY);
      CHECK(fd >= 0 && pwrite(fd, "damaged", 7, sizeof(struct mf_cache_header) + 8) == 7);
      close(fd);
   }
   closedir(d);
   struct blob repaired = run(&dev, 2.0f, count_render);
   CHECK(prepared == 5 && same(&first, &repaired));

   /* a kernel's preparation has results of its own */
   nir_builder b = nir_builder_init_simple_shader(MESA_SHADER_COMPUTE, mf_nir_options(&dev), "kernel");
   nir_shader *kernel = nir_shader_clone(NULL, b.shader);
   prepare_stored(&dev, b.shader, count_kernel);
   prepare_stored(&dev, kernel, count_kernel);
   CHECK(prepared == 6);
   ralloc_free(b.shader);
   ralloc_free(kernel);

   puts("PASS a shader is prepared once, also for the next process, and again if its file is damaged");
   return 0;
}
