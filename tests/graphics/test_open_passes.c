/* An application that encodes on several threads can have more passes open than its idle pools. */
#include "mfcs.c"
#include "mfv3d_offline.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s (%s)\n", __FILE__, __LINE__, #x, err); exit(1); } } while (0)
static struct mf_offline gpu;
static char err[256];

static unsigned pools(void)
{
   unsigned n = 0;
   for (unsigned i = 0; i < RP_MAX_POOLS; i++)
      n += g_rp_pools[i] != NULL;
   return n;
}

int main(void)
{
   mf_offline_init(&gpu);
   CHECK(mf_device_init(&g_dev, &mf_offline_ops, &gpu));
   g_ok = true;
   CHECK(!rp_window_server());
   struct mf_bo *bo = mf_bo_create(&g_dev, 64 * 1024, "color");
   CHECK(bo);
   struct mfrp_pass_desc pd = { .width = 16, .height = 16, .samples = 1 };
   pd.color[0] = (struct mfrp_attachment){
      .pixel_format = 80, .handle = bo->handle, .va = bo->offset, .width = 16, .height = 16,
      .pitch = 64, .load = 2, .store = 1
   };
   struct mfrp_pass *open[RP_MAX_POOLS];

   /* One pass after another keeps to one pool. */
   for (unsigned i = 0; i < 8; i++) {
      open[0] = mfrp_pass_begin(&pd, err, sizeof(err));
      CHECK(open[0]);
      CHECK(mfrp_pass_end(open[0], NULL, err, sizeof(err)));
   }
   CHECK(pools() == 1);

   /* All of them open at once, and one more is refused. */
   for (unsigned i = 0; i < RP_MAX_POOLS; i++) {
      open[i] = mfrp_pass_begin(&pd, err, sizeof(err));
      CHECK(open[i]);
   }
   CHECK(!mfrp_pass_begin(&pd, err, sizeof(err)) && strstr(err, "too many render passes"));
   for (unsigned i = 0; i < RP_MAX_POOLS; i++)
      CHECK(mfrp_pass_end(open[i], NULL, err, sizeof(err)));
   open[0] = mfrp_pass_begin(&pd, err, sizeof(err));
   CHECK(open[0]);
   CHECK(mfrp_pass_end(open[0], NULL, err, sizeof(err)));
   CHECK(pools() == RP_MAX_POOLS && rp_in_flight_limit() == RP_APP_POOLS - 1);
   mf_bo_destroy(&g_dev, bo);
   mf_device_finish(&g_dev);
   puts("PASS many passes open at once");
   return 0;
}
