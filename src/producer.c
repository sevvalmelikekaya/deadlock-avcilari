/*
 * producer.c
 * ---------------------------------------------------------------------------
 * Üretici iş parçacığı.
 *
 * Döngü (süre dolana kadar):
 *   1) period_ms kadar uyu            (üretim aralığı, sleep)
 *   2) rastgele bir tamsayı üret
 *   3) çıkış tamponunun kilidini al   (karşılıklı dışlama)
 *   4) tampon doluysa bekle           (not_full koşulu)
 *   5) öğeyi ekle, kilidi bırak
 * ---------------------------------------------------------------------------
 */
#include "worker.h"
#include "buffer.h"
#include "utils.h"

#include <stdlib.h>

void *producer_main(void *arg)
{
    thread_ctx_t *t   = (thread_ctx_t *)arg;
    system_t     *sys = t->sys;
    buffer_t     *out = &sys->buffers[t->out_buf];

    worker_begin(t);

    while (!atomic_load(&sys->stop)) {
        /* 1) Üretim aralığı kadar bekle */
        worker_sleep(t, t->period_ms);
        if (atomic_load(&sys->stop)) break;

        /* 2) Veriyi üret */
        int value = (int)(rand_r(&t->rng) % 1000);

        /* 3) Kritik bölgeye gir */
        if (buf_lock(out, t) < 0) {
            if (worker_handle_abort(t, "kilit beklerken")) continue;
            break;
        }

        /* 4) Tampon doluysa yer açılmasını bekle */
        if (buf_wait_not_full(out, t) < 0) {
            buf_unlock(out, t);
            if (worker_handle_abort(t, "tampon dolu beklerken")) continue;
            break;
        }

        /* 5) Ekle. Öğenin zaman damgası tampona girdiği andır; tüketici
         *    aldığında aradaki fark "tamponda bekleme süresi" olur. */
        item_t it = worker_new_item(t, value);
        buf_put(out, t, it);
        t->st.produced++;
        log_msg(LOG_INFO, "%-4s ÜRETTİ   #%lu (değer=%d) -> %s [%d/%d]",
                t->name, it.id, it.value, out->name,
                atomic_load(&out->count), out->capacity);

        buf_unlock(out, t);
    }

    worker_end(t);
    return NULL;
}
