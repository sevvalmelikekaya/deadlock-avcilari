/*
 * buffer.c - Sinirli tampon ve izlenen kilit islemleri.
 * Tampon dizisi ve sayaçlar sadece ilgili mutex tutulurken degistirilir.
 * Beklemeler 20 ms zaman asimi ile yapilir ki thread sure dolunca veya
 * kurban secilince cikabilsin.
 *
 * Senkronizasyonun dogru olmasi icin uydugumuz kurallar:
 *   1) slots, head, tail ve total_* alanlarina SADECE tamponun mutex'i
 *      tutulurken erisilir (kritik bolge). Boylece iki thread ayni anda
 *      ayni yere yazip veriyi bozamaz (yaris durumu / race condition olmaz).
 *   2) Dolu/bos beklemesi if ile degil while dongusu icinde yapilir. Thread
 *      uyandiginda baska biri araya girip yeri doldurmus olabilir ya da
 *      thread sebepsiz uyanmis olabilir (spurious wakeup). while ile kosul
 *      her uyanista tekrar kontrol edilir.
 *   3) Her ekleme not_empty'yi, her cikarma not_full'u sinyaller.
 *   4) 20 ms zaman asimi bir senkronizasyon araci degildir; sadece thread'in
 *      arada "sure doldu mu / kurban secildim mi?" diye bakabilmesi icindir.
 */
#include "buffer.h"
#include "utils.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define POLL_MS 20   /* bekleme sirasinda iptal kontrol araligi (ms) */

/* Durum kodunu okunabilir metne cevirir (log ve raporlar icin) */
const char *state_name(int s)
{
    switch (s) {
    case TS_INIT:           return "başlamadı";
    case TS_RUNNING:        return "çalışıyor";
    case TS_SLEEPING:       return "uyuyor";
    case TS_WAIT_LOCK:      return "kilit bekliyor";
    case TS_WAIT_NOT_FULL:  return "yer bekliyor (dolu)";
    case TS_WAIT_NOT_EMPTY: return "veri bekliyor (boş)";
    case TS_DONE:           return "bitti";
    default:                return "?";
    }
}

/* Kilidi su an tutan thread'in adini dondurur ("kilidini bekliyor
 * (sahibi: C2)" log mesaji icin) */
static const char *owner_name(const buffer_t *b, const thread_ctx_t *t)
{
    int o = atomic_load(&b->owner);
    if (o < 0) return "yok";
    return t->sys->threads[o].name;
}

/* Thread elindeki isi birakmali mi? Iki sebep var:
 * sure doldu (stop) veya dedektor kurban secti (abort_req). */
int should_abort(thread_ctx_t *t)
{
    return atomic_load(&t->sys->stop) || atomic_load(&t->abort_req);
}

/* Thread'in durumunu atomik olarak gunceller; dedektor bunu okur */
void set_state(thread_ctx_t *t, tstate_t s, int wait_buf)
{
    /* Once beklenen tamponu yaz, sonra durumu guncelle */
    atomic_store(&t->wait_buf, wait_buf);
    atomic_store(&t->state, (int)s);
}

/* Tamponu olusturur: dairesel dizi, mutex ve iki kosul degiskeni */
int buf_init(buffer_t *b, int idx, const char *name, int capacity)
{
    memset(b, 0, sizeof(*b));
    snprintf(b->name, NAME_LEN, "%s", name);
    b->idx      = idx;
    b->capacity = capacity;
    b->slots    = calloc((size_t)capacity, sizeof(item_t));   /* kapasite kadar yer */
    if (!b->slots) return -1;

    atomic_init(&b->count, 0);
    atomic_init(&b->owner, -1);   /* baslangicta kilit kimsede degil */
    atomic_init(&b->contention, 0);

    if (pthread_mutex_init(&b->mutex, NULL) != 0)
        return -1;

    /* Kosul degiskenleri CLOCK_MONOTONIC kullansin */
    /* (bilgisayarin saati degisse bile zaman asimlari dogru calisir) */
    pthread_condattr_t ca;
    pthread_condattr_init(&ca);
    pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
    if (pthread_cond_init(&b->not_full, &ca) != 0 ||
        pthread_cond_init(&b->not_empty, &ca) != 0) {
        pthread_condattr_destroy(&ca);
        return -1;
    }
    pthread_condattr_destroy(&ca);
    return 0;
}

/* Program sonunda tamponun kaynaklarini serbest birakir */
void buf_destroy(buffer_t *b)
{
    pthread_mutex_destroy(&b->mutex);
    pthread_cond_destroy(&b->not_full);
    pthread_cond_destroy(&b->not_empty);
    free(b->slots);
    b->slots = NULL;
}

/* Kilit alindiktan sonra sahiplik bilgisini kaydeder:
 * tamponun sahibi bu thread, thread'in tuttugu kilitlere bu tampon eklenir. */
static void mark_acquired(buffer_t *b, thread_ctx_t *t)
{
    atomic_store(&b->owner, t->idx);
    atomic_fetch_or(&t->held_mask, 1u << b->idx);
}

/* Kilit birakilmadan once sahiplik bilgisini temizler */
static void mark_released(buffer_t *b, thread_ctx_t *t)
{
    atomic_fetch_and(&t->held_mask, ~(1u << b->idx));
    atomic_store(&b->owner, -1);
}

/* Tamponun kilidini alir (izlenen kilit).
 * 0: kilit alindi, -1: beklerken iptal edildi (kilit ALINMADI). */
int buf_lock(buffer_t *b, thread_ctx_t *t)
{
    /* Once trylock dene; alinamazsa cekisme sayisini artirip bekle */
    if (pthread_mutex_trylock(&b->mutex) != 0) {
        /* Kilit baskasinda: bu bir kaynak cekismesi (resource contention) */
        atomic_fetch_add(&b->contention, 1);
        t->st.lock_contended++;
        log_msg(LOG_TRACE, "%-4s %s kilidini bekliyor (sahibi: %s)",
                t->name, b->name, owner_name(b, t));

        /* Dedektor bu thread'in hangi kilidi bekledigini gorebilsin */
        set_state(t, TS_WAIT_LOCK, b->idx);
        double w0 = now_ms();   /* bekleme suresini olcmek icin */
        for (;;) {
            /* 20 ms'lik zaman asimiyla bekle, alinamazsa iptal var mi bak */
            struct timespec ts;
            abs_time_realtime(&ts, POLL_MS);
            int rc = pthread_mutex_timedlock(&b->mutex, &ts);
            if (rc == 0)
                break;                              /* kilit alindi */
            if (rc != ETIMEDOUT)
                die("pthread_mutex_timedlock: %s", strerror(rc));
            if (should_abort(t)) {                  /* kurban secildi / sure doldu */
                t->st.lock_wait_ms += now_ms() - w0;
                set_state(t, TS_RUNNING, -1);
                return -1;
            }
        }
        t->st.lock_wait_ms += now_ms() - w0;
    }

    /* Kilit artik bizde: sahipligi kaydet, ilerleme sayacini artir */
    mark_acquired(b, t);
    set_state(t, TS_RUNNING, -1);
    t->st.lock_acq++;
    atomic_fetch_add(&t->progress, 1);
    log_msg(LOG_TRACE, "%-4s %s kilidini aldı", t->name, b->name);
    return 0;
}

/* Tamponun kilidini birakir */
void buf_unlock(buffer_t *b, thread_ctx_t *t)
{
    /* Log kilit birakilmadan ONCE yazilir; boylece logdaki sira gercek
     * olay sirasiyla ayni olur (sonraki "aldi" satiri bundan sonra gelir). */
    log_msg(LOG_TRACE, "%-4s %s kilidini bıraktı", t->name, b->name);
    mark_released(b, t);
    pthread_mutex_unlock(&b->mutex);
}

/* full_wait=1 -> doluysa yer bekle, full_wait=0 -> bossa veri bekle */
/* Cagrilmadan once tamponun kilidi alinmis olmali. pthread_cond_timedwait
 * beklerken mutex'i otomatik birakir, uyaninca tekrar alir. Bu sirada diger
 * threadler tampona erisebilir ve kosulu degistirebilir. */
static int cond_wait_loop(buffer_t *b, thread_ctx_t *t, int full_wait)
{
    /* Hangi kosul degiskeninde beklenecek? */
    pthread_cond_t *cv = full_wait ? &b->not_full : &b->not_empty;

    /* Beklemeyi gerektiren durum: dolu (ureticiler icin) veya bos (tuketiciler icin) */
#define COND_HOLDS() (full_wait ? atomic_load(&b->count) == b->capacity \
                                : atomic_load(&b->count) == 0)

    if (!COND_HOLDS())
        return 0;   /* beklemeye gerek yok, hemen devam */

    log_msg(LOG_TRACE, "%-4s %s %s (%d/%d), bekliyor", t->name, b->name,
            full_wait ? "dolu" : "boş", atomic_load(&b->count), b->capacity);

    set_state(t, full_wait ? TS_WAIT_NOT_FULL : TS_WAIT_NOT_EMPTY, b->idx);
    double w0 = now_ms();
    int rc_out = 0;

    /* Uyaninca kosulu while icinde tekrar kontrol et */
    while (COND_HOLDS()) {
        if (should_abort(t)) {
            rc_out = -1;   /* iptal: kilit hala bizde, cagiran birakacak */
            break;
        }
        struct timespec ts;
        abs_time_monotonic(&ts, POLL_MS);
        mark_released(b, t); /* timedwait beklerken mutex'i birakir */
        pthread_cond_timedwait(cv, &b->mutex, &ts);
        mark_acquired(b, t); /* uyaninca mutex tekrar bizde */
    }
#undef COND_HOLDS

    /* Bekleme suresini istatistige ekle */
    double waited = now_ms() - w0;
    t->st.cond_wait_ms += waited;
    t->st.cond_waits++;
    set_state(t, TS_RUNNING, -1);
    if (rc_out == 0) {
        log_msg(LOG_TRACE, "%-4s %s %s, devam ediyor (%.2f ms bekledi)", t->name,
                b->name, full_wait ? "yer açıldı" : "veri geldi", waited);
    }
    return rc_out;
}

/* Tampon doluysa yer acilana kadar bekler (ureticiler kullanir) */
int buf_wait_not_full(buffer_t *b, thread_ctx_t *t)
{
    return cond_wait_loop(b, t, 1);
}

/* Tampon bossa veri gelene kadar bekler (tuketiciler kullanir) */
int buf_wait_not_empty(buffer_t *b, thread_ctx_t *t)
{
    return cond_wait_loop(b, t, 0);
}

/* Ogeyi tamponun sonuna ekler.
 * On kosul: kilit bizde ve tampon dolu degil. */
void buf_put(buffer_t *b, thread_ctx_t *t, item_t it)
{
    b->slots[b->tail] = it;
    b->tail = (b->tail + 1) % b->capacity;   /* dairesel: sona gelince basa don */
    int c = atomic_fetch_add(&b->count, 1) + 1;
    if (c > b->max_count)
        b->max_count = c;
    b->total_in++;
    atomic_fetch_add(&t->progress, 1);
    pthread_cond_signal(&b->not_empty);      /* veri bekleyen bir tuketiciyi uyandir */
}

/* Tamponun basindaki ogeyi cikarir.
 * On kosul: kilit bizde ve tampon bos degil. */
item_t buf_get(buffer_t *b, thread_ctx_t *t)
{
    item_t it = b->slots[b->head];
    b->head = (b->head + 1) % b->capacity;   /* dairesel: sona gelince basa don */
    atomic_fetch_sub(&b->count, 1);
    b->total_out++;
    atomic_fetch_add(&t->progress, 1);
    pthread_cond_signal(&b->not_full);       /* yer bekleyen bir ureticiyi uyandir */
    return it;
}

/* Doluluk kontrolleri (count atomik oldugu icin kilitsiz okunabilir) */
int buf_is_full(const buffer_t *b)  { return atomic_load(&b->count) == b->capacity; }
int buf_is_empty(const buffer_t *b) { return atomic_load(&b->count) == 0; }

/* Program biterken bu tamponda bekleyen herkesi uyandirir; uyananlar
 * "stop" bayragini gorup cikar. */
void buf_wake_all(buffer_t *b)
{
    pthread_mutex_lock(&b->mutex);
    pthread_cond_broadcast(&b->not_full);
    pthread_cond_broadcast(&b->not_empty);
    pthread_mutex_unlock(&b->mutex);
}
