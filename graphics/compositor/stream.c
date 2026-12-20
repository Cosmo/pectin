#include "stream.h"

#include <dispatch/dispatch.h>
#include <os/lock.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
   RING = 4 << 20,            /* an update of the desktop records some hundred kilobytes */
   LARGEST = RING / 8,
   /* Waking a sleeping thread costs the recording thread about 10 us on the Pi 5. The gaps between
    * WindowServer's calls in one update are shorter than this. */
   IDLE_NS = 300 * 1000,
   WAIT_NS = 30 * 1000,
   AGAIN = 256,               /* pauses before an operation that is not done runs again, about 10 us */
};
_Static_assert(sizeof(struct mf_stream_op) == 16, "operation header");

static struct {
   uint8_t *ring;
   bool (*run)(const struct mf_stream_op *op);
   pthread_t thread;
   atomic_bool running;
   os_unfair_lock record;     /* from begin to end */
   uint64_t next;             /* under record: where the operation in progress starts */
   uint32_t size;
   _Alignas(128) _Atomic uint64_t head;      /* recorded */
   _Alignas(128) _Atomic uint64_t tail;      /* run */
   _Alignas(128) atomic_bool asleep;
   atomic_uint waiting;       /* threads in mf_stream_wait() */
   _Atomic uint64_t awaited;  /* the last position one of them has waited for */
   atomic_uint looking;       /* threads that want the state lock */
   os_unfair_lock state;
   dispatch_semaphore_t wake;
   pthread_mutex_t done_lock;
   pthread_cond_t done;
} g = { .record = OS_UNFAIR_LOCK_INIT, .state = OS_UNFAIR_LOCK_INIT, .done_lock = PTHREAD_MUTEX_INITIALIZER,
        .done = PTHREAD_COND_INITIALIZER };

static uint64_t
now_ns(void)
{
   return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

static inline void
pause_cpu(void)
{
   __asm__ volatile("isb");
}

static void
wake_thread(void)
{
   if (atomic_load(&g.asleep) && atomic_exchange(&g.asleep, false))
      dispatch_semaphore_signal(g.wake);
}

bool
mf_stream_here(void)
{
   return atomic_load_explicit(&g.running, memory_order_acquire) && pthread_equal(pthread_self(), g.thread);
}

/* Waits for something after position t. */
static void
idle(uint64_t t)
{
   const uint64_t start = now_ns();
   while (now_ns() - start < IDLE_NS) {
      for (int i = 0; i < 16; i++) {
         if (atomic_load_explicit(&g.head, memory_order_acquire) != t)
            return;
         pause_cpu();
      }
   }
   atomic_store(&g.asleep, true);
   /* Recorded in between: whoever clears the flag also signals. */
   if (atomic_load(&g.head) != t && atomic_exchange(&g.asleep, false))
      return;
   dispatch_semaphore_wait(g.wake, DISPATCH_TIME_FOREVER);
}

static void *
stream_main(void *arg)
{
   pthread_setname_np("pectin.graphics.stream");
   const struct sched_param *like = arg;
   if (like)
      pthread_setschedparam(pthread_self(), SCHED_RR, like);
   free(arg);
   uint64_t t = 0;
   for (;;) {
      const uint64_t head = atomic_load_explicit(&g.head, memory_order_acquire);
      if (t == head) {
         idle(t);
         continue;
      }
      const struct mf_stream_op *op = (const void *)(g.ring + t % RING);
      const uint32_t bytes = op->bytes;
      if (op->kind) {
         while (atomic_load_explicit(&g.looking, memory_order_relaxed))
            pause_cpu();
         os_unfair_lock_lock(&g.state);
         const bool done = g.run(op);
         os_unfair_lock_unlock(&g.state);
         if (!done) {
            for (int i = 0; i < AGAIN; i++)
               pause_cpu();
            continue;
         }
      }
      t += bytes;
      atomic_store(&g.tail, t);
      if (atomic_load(&g.waiting)) {
         pthread_mutex_lock(&g.done_lock);
         pthread_cond_broadcast(&g.done);
         pthread_mutex_unlock(&g.done_lock);
      }
   }
   return NULL;
}

static void
start_once(void *run)
{
   g.ring = aligned_alloc(16384, RING);
   g.wake = dispatch_semaphore_create(0);
   if (!g.ring || !g.wake)
      return;
   g.run = (bool (*)(const struct mf_stream_op *))run;
   pthread_attr_t attr;
   pthread_attr_init(&attr);
   pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
   pthread_attr_setstacksize(&attr, 8u << 20);   /* shaders compile on it */
   pthread_attr_set_qos_class_np(&attr, QOS_CLASS_USER_INTERACTIVE, 0);
   /* WindowServer's main thread runs at a fixed priority above all applications. Its drawing must not wait for them. */
   struct sched_param param, *like = NULL;
   int policy = 0;
   if (!pthread_getschedparam(pthread_self(), &policy, &param) && policy == SCHED_RR && (like = malloc(sizeof(*like))))
      *like = param;
   if (pthread_create(&g.thread, &attr, stream_main, like))
      free(like);
   else
      atomic_store(&g.running, true);
   pthread_attr_destroy(&attr);
}

bool
mf_stream_start(bool (*run)(const struct mf_stream_op *op))
{
   static dispatch_once_t once;
   dispatch_once_f(&once, (void *)run, start_once);
   return atomic_load_explicit(&g.running, memory_order_acquire);
}

const struct mf_stream_op *
mf_stream_next(const struct mf_stream_op *op)
{
   const uint64_t tail = atomic_load_explicit(&g.tail, memory_order_relaxed);
   uint64_t at = tail + ((uint32_t)((const uint8_t *)op - g.ring) - (uint32_t)(tail % RING) + RING) % RING + op->bytes;
   while (at < atomic_load_explicit(&g.head, memory_order_acquire)) {
      const struct mf_stream_op *next = (const void *)(g.ring + at % RING);
      if (next->kind)
         return next;
      at += next->bytes;
   }
   return NULL;
}

bool
mf_stream_awaited(void)
{
   return atomic_load(&g.awaited) > atomic_load_explicit(&g.tail, memory_order_relaxed);
}

/* Until the ring has room up to a position. */
static void
make_room(uint64_t end)
{
   while (end - atomic_load_explicit(&g.tail, memory_order_acquire) > RING) {
      wake_thread();
      pause_cpu();
   }
}

void *
mf_stream_begin(uint32_t kind, void *object, size_t bytes)
{
   if (bytes > LARGEST)
      return NULL;
   const uint32_t size = (uint32_t)(sizeof(struct mf_stream_op) + bytes + 15) & ~15u;
   os_unfair_lock_lock(&g.record);
   uint64_t at = atomic_load_explicit(&g.head, memory_order_relaxed);
   const uint32_t left = RING - (uint32_t)(at % RING);
   if (left < size) {
      make_room(at + left);
      struct mf_stream_op *skip = (void *)(g.ring + at % RING);
      *skip = (struct mf_stream_op){ .bytes = left };
      at += left;
      atomic_store(&g.head, at);
   }
   make_room(at + size);
   struct mf_stream_op *op = (void *)(g.ring + at % RING);
   *op = (struct mf_stream_op){ .bytes = size, .kind = kind, .object = object };
   g.next = at;
   g.size = size;
   return op->data;
}

void
mf_stream_end(bool wake)
{
   atomic_store(&g.head, g.next + g.size);
   os_unfair_lock_unlock(&g.record);
   if (wake)
      wake_thread();
}

uint64_t
mf_stream_position(void)
{
   return atomic_load(&g.head);
}

void
mf_stream_wait(uint64_t position)
{
   if (atomic_load_explicit(&g.tail, memory_order_acquire) >= position || mf_stream_here())
      return;
   for (uint64_t last = atomic_load(&g.awaited); last < position;)
      if (atomic_compare_exchange_weak(&g.awaited, &last, position))
         break;
   wake_thread();
   for (const uint64_t start = now_ns(); now_ns() - start < WAIT_NS; pause_cpu())
      if (atomic_load_explicit(&g.tail, memory_order_acquire) >= position)
         return;
   pthread_mutex_lock(&g.done_lock);
   atomic_fetch_add(&g.waiting, 1);
   while (atomic_load(&g.tail) < position)
      pthread_cond_wait(&g.done, &g.done_lock);
   atomic_fetch_sub(&g.waiting, 1);
   pthread_mutex_unlock(&g.done_lock);
}

void
mf_stream_drain(void)
{
   mf_stream_wait(mf_stream_position());
}

void
mf_stream_lock(void)
{
   if (mf_stream_here())
      return;
   atomic_fetch_add(&g.looking, 1);
   os_unfair_lock_lock(&g.state);
   atomic_fetch_sub(&g.looking, 1);
}

void
mf_stream_unlock(void)
{
   if (!mf_stream_here())
      os_unfair_lock_unlock(&g.state);
}
