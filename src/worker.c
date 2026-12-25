/*
 * worker.c - Uretici ve tuketicilerin ortak fonksiyonlari
 *
 * Thread baslangic/bitis islemleri, kurban secilince yapilacak geri alma,
 * uyuma ve yeni oge olusturma burada toplandi; boylece ayni kod
 * producer.c ve consumer.c'de tekrar yazilmadi.
 */
#include "worker.h"
#include "buffer.h"
#include "utils.h"

#include <stdlib.h>
#include <time.h>

/* Thread basladiginda durumunu "calisiyor" yapar ve loglar */
void worker_begin(thread_ctx_t *t)
{
    set_state(t, TS_RUNNING, -1);
    log_msg(LOG_TRACE, "%-4s başladı", t->name);
}

/* Thread biterken cagrilir */
void worker_end(thread_ctx_t *t)
{
    /* Bu thread'in kullandigi CPU zamani (performans analizi icin).
     * CLOCK_THREAD_CPUTIME_ID sadece bu thread'in harcadigi sureyi verir. */
    struct timespec cpu;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &cpu);
    t->st.cpu_ms = (double)cpu.tv_sec * 1000.0 + (double)cpu.tv_nsec / 1e6;

    /* DONE durumundaki thread'i dedektor artik dikkate almaz */
    set_state(t, TS_DONE, -1);
    log_msg(LOG_TRACE, "%-4s sonlandı", t->name);
}

/* Bir kilit veya kosul beklemesi -1 ile dondugunde cagrilir.
 * -1'in iki sebebi olabilir: sure doldu (stop) ya da dedektor bu thread'i
 * kilitlenmeyi cozmek icin kurban secti (abort_req). */
int worker_handle_abort(thread_ctx_t *t, const char *what)
{
    /* Sure dolduysa dongu bitsin */
    if (atomic_load(&t->sys->stop))
        return 0;

    /* Kurban secildi: kilitler birakildi, kisa rastgele bir sure bekleyip yeniden dene */
    atomic_store(&t->abort_req, 0);   /* istegi yerine getirdik, bayragi temizle */
    t->st.aborted++;
    log_msg(LOG_ALERT, "KURTARMA: %s kurban olarak işlemini geri aldı (%s), "
            "tuttuğu kilitleri bıraktı", t->name, what);

    /* Rastgele geri cekilme (back-off): ayni threadler hemen ayni sirayla
     * tekrar carpisip yine kilitlenmesin diye bekleme suresi rastgele. */
    int backoff = 1 + (int)(rand_r(&t->rng) % (unsigned)(t->period_ms + 1));
    worker_sleep(t, backoff);
    return 1;
}

/* Uretim araligi veya tuketicinin hesaplama suresi kadar uyur.
 * Durum SLEEPING yapilir; dedektor uyuyan thread'i "ilerleyebilir" sayar. */
void worker_sleep(thread_ctx_t *t, int ms)
{
    set_state(t, TS_SLEEPING, -1);
    sleep_ms(ms);
    set_state(t, TS_RUNNING, -1);
}

/* Yeni oge olusturur. Oge numarasi tum sistemde benzersiz olsun diye
 * atomik sayac (atomic_fetch_add) kullanilir; kilit gerekmez. */
item_t worker_new_item(thread_ctx_t *t, int value)
{
    item_t it;
    it.id        = atomic_fetch_add(&t->sys->next_item_id, 1) + 1;
    it.value     = value;
    it.creator   = t->idx;
    it.t_created = now_ms();
    return it;
}
