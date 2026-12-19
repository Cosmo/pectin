/* The order of kernel calls around queued GPU jobs, against a fake kernel. */
#include <IOKit/IOKitLib.h>
static kern_return_t fake_method(mach_port_t, uint32_t, const uint64_t *, uint32_t, const void *, size_t,
                                 uint64_t *, uint32_t *, void *, size_t *);
static kern_return_t fake_scalar(mach_port_t, uint32_t, const uint64_t *, uint32_t, uint64_t *, uint32_t *);
#define IOConnectCallMethod fake_method
#define IOConnectCallScalarMethod fake_scalar
#include "mfv3d_iokit.c"
#include <stdio.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); } } while (0)

static char calls[256];            /* R render, T queued copy, t direct copy, S sync, W wait */
static uint64_t submitted, waited; /* the last job, and the last one waited for */
static kern_return_t wait_result;

static void call(char c) { const size_t n = strlen(calls); calls[n] = c; calls[n + 1] = 0; }

static kern_return_t
fake_method(mach_port_t conn, uint32_t method, const uint64_t *in, uint32_t nin, const void *data, size_t bytes,
            uint64_t *out, uint32_t *nout, void *odata, size_t *obytes)
{
   call(method == PECTIN_SUBMIT_CL2 ? 'R' : method == PECTIN_SUBMIT_TFU2 ? 'T' : method == PECTIN_SUBMIT_TFU ? 't' : '?');
   if (method == PECTIN_SUBMIT_TFU2) {
      const PectinQueuedTfu *r = data;
      CHECK(bytes == sizeof(*r) && r->bo_count == 2 && r->bo_handles[0] == 8 && r->bo_handles[1] == 7);
      CHECK(r->tfu.iia == 0x1000 && r->tfu.ioa == 0x2000 && !r->flags);
   }
   out[0] = method == PECTIN_SUBMIT_TFU ? 5 : ++submitted;
   return KERN_SUCCESS;
}

static kern_return_t
fake_scalar(mach_port_t conn, uint32_t method, const uint64_t *in, uint32_t nin, uint64_t *out, uint32_t *nout)
{
   call(method == PECTIN_WAIT_SEQNO ? 'W' : method == PECTIN_SYNC_BUFFER ? 'S' : '?');
   if (method != PECTIN_WAIT_SEQNO)
      return KERN_SUCCESS;
   waited = in[0];
   return wait_result;
}

static struct mf_iokit io = { .conn = 1, .has_v2 = true, .queued_compute = true, .wait_timeout_us = 1000 };

/* a render job that uses one buffer, synced by the CPU first unless it is GPU-clean */
static uint64_t render(uint32_t handle, bool clean)
{
   struct mf_submit_cl cl = { .bo_handles = { handle }, .bo_handle_count = 1, .bo_nosync_mask = clean,
                              .prefer_userspace_sync = true };
   bool post;
   calls[0] = 0;
   const uint64_t seq = mf_iokit_submit_cl_async(&io, &cl, &post);
   return seq;
}

int main(void)
{
   const struct mf_submit_tfu copy = { .iia = 0x1000, .ioa = 0x2000, .bo_handles = { 8, 7 },
                                       .bo_pre_nosync_mask = 3, .bo_post_nosync_mask = 3 };
   /* GPU work that follows GPU work */
   uint64_t seq = render(7, true);
   CHECK(seq == 1 && !strcmp(calls, "R"));
   mf_iokit_note_write(7, seq);
   calls[0] = 0;
   CHECK(mf_iokit_submit_tfu_async(&io, &copy) == 2 && !strcmp(calls, "T"));
   CHECK(render(8, true) == 3 && !strcmp(calls, "R"));

   /* the CPU syncs the copy: it waits for the job that writes it, once */
   CHECK(render(8, false) == 4 && !strcmp(calls, "WSR") && waited == 2);
   CHECK(render(8, false) == 5 && !strcmp(calls, "SR"));
   CHECK(render(7, false) == 6 && !strcmp(calls, "SR"));   /* an earlier job has ended as well */

   /* a direct copy does not go through the queue */
   mf_iokit_note_write(7, 6);
   calls[0] = 0;
   CHECK(mf_iokit_ops.submit_tfu(&io, &copy) && !strcmp(calls, "Wt") && waited == 6);

   /* a copy whose result the CPU syncs afterwards cannot be queued */
   struct mf_submit_tfu mapped = copy;
   mapped.bo_post_nosync_mask = 2;
   calls[0] = 0;
   CHECK(!mf_iokit_submit_tfu_async(&io, &mapped) && !calls[0]);

   /* a failed writer has ended, one that still runs has not */
   mf_iokit_note_write(9, 7);
   wait_result = kIOReturnIOError;
   CHECK(mf_iokit_wait_writer(&io, 9));
   wait_result = kIOReturnTimeout;
   CHECK(!mf_iokit_wait_writer(&io, 9));
   calls[0] = 0;
   CHECK(!render(9, false) && !strcmp(calls, "W"));
   wait_result = KERN_SUCCESS;
   CHECK(mf_iokit_wait_writer(&io, 9));

   /* more writers than the table holds: the dropped ones are still waited for */
   for (uint32_t i = 0; i < 100; i++)
      mf_iokit_note_write(100 + i, 100 + i);
   CHECK(mf_iokit_wait_writer(&io, 100) && waited == 135);
   CHECK(mf_iokit_wait_writer(&io, 199) && waited == 199);
   calls[0] = 0;
   CHECK(mf_iokit_wait_writer(&io, 150) && !calls[0] && !g_writes.count);
   puts("PASS queued jobs run in order and only the CPU waits for them");
   return 0;
}
