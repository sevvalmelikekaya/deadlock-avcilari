/*
 * worker.c
 * ---------------------------------------------------------------------------
 * Üretici ve tüketici iş parçacıklarının ortak yardımcı fonksiyonları.
 * ---------------------------------------------------------------------------
 */
#include "worker.h"
#include "buffer.h"
#include "utils.h"

#include <stdlib.h>
#include <time.h>

void worker_begin(thread_ctx_t *t)
{
    set_state(t, TS_RUNNING, -1);
    log_msg(LOG_TRACE, "%-4s başladı", t->name);
}

void worker_end(thread_ctx_t *t)
{
    /* Bu iş parçacığının kullandığı CPU zamanı (performans analizi için) */
    struct timespec cpu;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &cpu);
    t->st.cpu_ms = (double)cpu.tv_sec * 1000.0 + (double)cpu.tv_nsec / 1e6;

    set_state(t, TS_DONE, -1);
    log_msg(LOG_TRACE, "%-4s sonlandı", t->name);
}

int worker_handle_abort(thread_ctx_t *t, const char *what)
{
    if (atomic_load(&t->sys->stop))
        return 0;                                 /* süre doldu: çık */

    /* Dedektör bu iş parçacığını kurban seçmiş. Tuttuğu kilitler
     * bırakıldı; istek bayrağını temizle ve kısa bir rastgele süre
     * geri çekil (back-off). Rastgele süre, aynı iş parçacıklarının
     * hemen tekrar aynı sırayla çarpışma olasılığını azaltır. */
    atomic_store(&t->abort_req, 0);
    t->st.aborted++;
    log_msg(LOG_ALERT, "KURTARMA: %s kurban olarak işlemini geri aldı (%s), "
            "tuttuğu kilitleri bıraktı", t->name, what);

    int backoff = 1 + (int)(rand_r(&t->rng) % (unsigned)(t->period_ms + 1));
    worker_sleep(t, backoff);
    return 1;
}

void worker_sleep(thread_ctx_t *t, int ms)
{
    set_state(t, TS_SLEEPING, -1);
    sleep_ms(ms);
    set_state(t, TS_RUNNING, -1);
}

item_t worker_new_item(thread_ctx_t *t, int value)
{
    item_t it;
    it.id        = atomic_fetch_add(&t->sys->next_item_id, 1) + 1;
    it.value     = value;
    it.creator   = t->idx;
    it.t_created = now_ms();
    return it;
}
