/* Texture calls that return the texel alone, as in libraries built for older Metal versions. The
 * functions of texel.ll store what sample(), gather() and read() return, and the four channels must
 * reach the buffer. */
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

int
main(void)
{
   static const char *const functions[] = { "texel_sample", "texel_gather", "texel_read" };
   static char bc[65536];
   const char *name = "texel.bc";
   FILE *f = fopen(name, "rb");
   CHECK(f);
   const size_t size = fread(bc, 1, sizeof(bc), f);
   fclose(f);
   CHECK(size && size < sizeof(bc));
   glsl_type_singleton_init_or_ref();

   for (unsigned i = 0; i < ARRAY_SIZE(functions); i++) {
      name = functions[i];
      char err[256] = "";
      struct mf_air_varyings v = { 0 };
      struct mf_air_info info;
      nir_shader *s = mf_air_to_nir(NULL, bc, size, name, NULL, &v, &info, err, sizeof(err));
      if (!s)
         fprintf(stderr, "%s\n", err);
      CHECK(s);
      nir_def *texel = NULL;
      unsigned stored = 0;
      nir_foreach_function_impl(impl, s)
         nir_foreach_block(block, impl)
            nir_foreach_instr(instr, block) {
               if (instr->type == nir_instr_type_tex) {
                  CHECK(!texel);
                  texel = &nir_instr_as_tex(instr)->def;
               }
               if (instr->type != nir_instr_type_intrinsic ||
                   nir_instr_as_intrinsic(instr)->intrinsic != nir_intrinsic_store_ssbo)
                  continue;
               nir_def *value = nir_instr_as_intrinsic(instr)->src[0].ssa;
               for (unsigned c = 0; c < value->num_components; c++, stored++) {
                  const nir_scalar channel = nir_scalar_resolved(value, c);
                  CHECK(channel.def == texel && channel.comp == stored);
               }
            }
      CHECK(texel && stored == 4);
      ralloc_free(s);
   }
   glsl_type_singleton_decref();
   puts("PASS texture calls that return the texel alone");
   return 0;
}
