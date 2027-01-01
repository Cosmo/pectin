/* Texture reads through the translator: read.ll calls read() at a known coordinate, layer and
 * level, with and without the read sampler, and both must reach NIR unchanged. */
#include "air2nir.h"

#include <stdio.h>
#include <stdlib.h>

#include "compiler/glsl_types.h"
#include "compiler/nir/nir.h"

#define CHECK(cond)                                                \
   do {                                                            \
      if (!(cond)) {                                               \
         fprintf(stderr, "FAIL %s: %s\n", name, #cond);            \
         exit(1);                                                  \
      }                                                            \
   } while (0)

static bool
source_is(nir_tex_instr *t, nir_tex_src_type type, const uint32_t *want, unsigned n)
{
   const int i = nir_tex_instr_src_index(t, type);
   if (i < 0 || t->src[i].src.ssa->num_components != n)
      return false;
   for (unsigned c = 0; c < n; c++) {
      const nir_scalar s = nir_scalar_resolved(t->src[i].src.ssa, c);
      if (!nir_scalar_is_const(s) || nir_scalar_as_uint(s) != want[c])
         return false;
   }
   return true;
}

int
main(void)
{
   static const struct {
      const char *kind;
      unsigned ncoord;
      nir_tex_src_type level;
   } reads[] = {
      { "2d", 2, nir_tex_src_lod },       { "2d_i16", 2, nir_tex_src_lod }, { "2d_array", 3, nir_tex_src_lod },
      { "3d", 3, nir_tex_src_lod },       { "cube", 3, nir_tex_src_lod },   { "2d_ms", 2, nir_tex_src_ms_index },
      { "depth", 2, nir_tex_src_lod },
   };
   static const uint32_t coord[] = { 5, 9, 3 }, level[] = { 2 };
   static char bc[65536];
   const char *name = "read.bc";
   FILE *f = fopen(name, "rb");
   CHECK(f);
   const size_t size = fread(bc, 1, sizeof(bc), f);
   fclose(f);
   CHECK(size && size < sizeof(bc));
   glsl_type_singleton_init_or_ref();

   for (unsigned r = 0; r < 2 * ARRAY_SIZE(reads); r++) {
      char buf[64], err[256] = "";
      snprintf(buf, sizeof(buf), "read_%s_%s", reads[r / 2].kind, r & 1 ? "plain" : "sampler");
      name = buf;
      struct mf_air_varyings v = { 0 };
      struct mf_air_info info;
      nir_shader *s = mf_air_to_nir(NULL, bc, size, name, NULL, &v, &info, err, sizeof(err));
      if (!s)
         fprintf(stderr, "%s\n", err);
      CHECK(s);
      while (nir_opt_constant_folding(s))
         ;
      unsigned n = 0;
      nir_foreach_function_impl(impl, s)
         nir_foreach_block(block, impl)
            nir_foreach_instr(instr, block) {
               if (instr->type != nir_instr_type_tex)
                  continue;
               nir_tex_instr *t = nir_instr_as_tex(instr);
               CHECK(source_is(t, nir_tex_src_coord, coord, reads[r / 2].ncoord));
               CHECK(source_is(t, reads[r / 2].level, level, 1));
               n++;
            }
      CHECK(n == 1);
      ralloc_free(s);
   }
   name = "read_buffer";
   char err[256] = "";
   struct mf_air_varyings v = { 0 };
   struct mf_air_info info;
   nir_shader *s = mf_air_to_nir(NULL, bc, size, name, NULL, &v, &info, err, sizeof(err));
   if (!s)
      fprintf(stderr, "%s\n", err);
   CHECK(s && info.texture_dim[0] == MF_AIR_TEX_BUFFER);
   unsigned reads_seen = 0, sizes_seen = 0;
   nir_foreach_function_impl(impl, s)
      nir_foreach_block(block, impl)
         nir_foreach_instr(instr, block) {
            if (instr->type != nir_instr_type_tex)
               continue;
            nir_tex_instr *t = nir_instr_as_tex(instr);
            if (t->op == nir_texop_txs)
               sizes_seen++;
            else if (t->op == nir_texop_txf && source_is(t, nir_tex_src_coord, coord, 1))
               reads_seen++;
         }
   CHECK(reads_seen == 1 && sizes_seen == 1);
   ralloc_free(s);
   puts("PASS a texture buffer is read by texel and answers its width");
   glsl_type_singleton_decref();
   puts("PASS texture reads with and without a read sampler use the coordinate, layer and level given");
   return 0;
}
