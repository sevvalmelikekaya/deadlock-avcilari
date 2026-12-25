/*
 * producer.c - Uretici is parcacigi.
 * Periyodik olarak rastgele tamsayi uretir ve cikis tamponuna ekler.
 *
 * Her turda yapilanlar:
 *   1) period_ms kadar uyu (uretim araligi, ornegin P1:2 ise 2 ms)
 *   2) 0-999 arasi rastgele bir sayi uret
 *   3) cikis tamponunun kilidini al (karsilikli dislama)
 *   4) tampon doluysa yer acilana kadar bekle (not_full kosulu)
 *   5) ogeyi tampona ekle ve kilidi birak
 */
#include "worker.h"
#include "buffer.h"
#include "utils.h"

#include <stdlib.h>

/* pthread_create ile baslatilan uretici fonksiyonu.
 * arg: bu uretici icin hazirlanmis thread_ctx_t yapisi */
void *producer_main(void *arg)
{
    thread_ctx_t *t   = (thread_ctx_t *)arg;
    system_t     *sys = t->sys;
    buffer_t     *out = &sys->buffers[t->out_buf];   /* uretilen ogenin konacagi tampon */

    worker_begin(t);

    /* Ana thread "dur" diyene kadar (sure dolana kadar) uretmeye devam et */
    while (!atomic_load(&sys->stop)) {
        /* 1) Uretim araligi kadar bekle (sleep) */
        worker_sleep(t, t->period_ms);
        if (atomic_load(&sys->stop))
            break;

        /* 2) Uretilecek veriyi hazirla. rand_r thread-safe oldugu icin
         *    her thread kendi rng durumuyla rastgele sayi uretir. */
        int value = (int)(rand_r(&t->rng) % 1000);

        /* 3) Kritik bolgeye gir: tamponu baska thread ayni anda degistiremez.
         *    -1 donerse ya sure doldu ya da dedektor bizi kurban secti. */
        if (buf_lock(out, t) < 0) {
            if (worker_handle_abort(t, "kilit beklerken")) continue;
            break;
        }

        /* 4) Tampon doluysa yer acilmasini bekle. Bekleme sirasinda kilit
         *    gecici olarak birakilir, tuketiciler tampondan alabilir. */
        if (buf_wait_not_full(out, t) < 0) {
            buf_unlock(out, t);   /* iptal: once kilidi birak, sonra karar ver */
            if (worker_handle_abort(t, "tampon dolu beklerken")) continue;
            break;
        }

        /* 5) Ogeyi olustur ve tampona ekle. Ogenin zaman damgasi tampona
         *    girdigi andir; tuketici aldiginda aradaki fark "tamponda bekleme
         *    suresi" olarak olculur. */
        item_t it = worker_new_item(t, value);
        buf_put(out, t, it);
        t->st.produced++;
        log_msg(LOG_INFO, "%-4s ÜRETTİ   #%lu (değer=%d) -> %s [%d/%d]",
                t->name, it.id, it.value, out->name,
                atomic_load(&out->count), out->capacity);

        /* Kritik bolgeden cik */
        buf_unlock(out, t);
    }

    worker_end(t);
    return NULL;
}
