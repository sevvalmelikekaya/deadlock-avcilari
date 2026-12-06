/*
 * buffer.c
 * ---------------------------------------------------------------------------
 * Sınırlı tampon ve izlenen kilit (tracked lock) gerçekleştirimi.
 *
 * Senkronizasyon doğruluğu için kurallar:
 *   1) slots/head/tail/total_* alanlarına YALNIZCA tamponun mutex'i
 *      tutulurken erişilir (kritik bölge koruması).
 *   2) Dolu/boş beklemesi "while" döngüsü içinde yapılır; böylece sahte
 *      uyanmalar (spurious wakeup) ve başka bir iş parçacığının araya girip
 *      yeri doldurması durumunda koşul tekrar kontrol edilir.
 *   3) Her ekleme not_empty'yi, her çıkarma not_full'u sinyaller.
 *   4) Beklemeler 20 ms'lik zaman aşımlı yapılır. Zaman aşımı bir senkronizasyon
 *      aracı DEĞİLDİR; yalnızca iş parçacığının periyodik olarak "iptal
 *      edildim mi / program bitiyor mu?" kontrolü yapabilmesi içindir.
 * ---------------------------------------------------------------------------
 */
#include "buffer.h"
#include "utils.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define POLL_MS 20   /* bekleme sırasında iptal kontrol aralığı */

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

/* Sahibin adını döndürür (log mesajları için) */
static const char *owner_name(const buffer_t *b, const thread_ctx_t *t)
{
    int o = atomic_load(&b->owner);
    if (o < 0) return "yok";
    return t->sys->threads[o].name;
}

int should_abort(thread_ctx_t *t)
{
    return atomic_load(&t->sys->stop) || atomic_load(&t->abort_req);
}

void set_state(thread_ctx_t *t, tstate_t s, int wait_buf)
{
    /* Önce beklenen tampon, sonra durum yazılır: dedektör bir bekleme
     * durumu gördüğünde wait_buf'ın güncel olması gerekir. */
    atomic_store(&t->wait_buf, wait_buf);
    atomic_store(&t->state, (int)s);
}

int buf_init(buffer_t *b, int idx, const char *name, int capacity)
{
    memset(b, 0, sizeof(*b));
    snprintf(b->name, NAME_LEN, "%s", name);
    b->idx      = idx;
    b->capacity = capacity;
    b->slots    = calloc((size_t)capacity, sizeof(item_t));
    if (!b->slots) return -1;
    atomic_init(&b->count, 0);
    atomic_init(&b->owner, -1);
    atomic_init(&b->contention, 0);

    if (pthread_mutex_init(&b->mutex, NULL) != 0) return -1;

    /* Koşul değişkenleri monoton saati kullansın: sistem saati
     * değişse bile zaman aşımları doğru çalışır. */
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

void buf_destroy(buffer_t *b)
{
    pthread_mutex_destroy(&b->mutex);
    pthread_cond_destroy(&b->not_full);
    pthread_cond_destroy(&b->not_empty);
    free(b->slots);
    b->slots = NULL;
}

/* Kilit alındıktan sonra sahiplik bilgisini işler */
static void mark_acquired(buffer_t *b, thread_ctx_t *t)
{
    atomic_store(&b->owner, t->idx);
    atomic_fetch_or(&t->held_mask, 1u << b->idx);
}

/* Kilit bırakılmadan önce sahiplik bilgisini temizler */
static void mark_released(buffer_t *b, thread_ctx_t *t)
{
    atomic_fetch_and(&t->held_mask, ~(1u << b->idx));
    atomic_store(&b->owner, -1);
}

int buf_lock(buffer_t *b, thread_ctx_t *t)
{
    /* Önce beklemeden almayı dene. Başarılıysa çekişme yok demektir. */
    if (pthread_mutex_trylock(&b->mutex) != 0) {
        /* --- Kaynak çekişmesi: kilit başkasında --- */
        atomic_fetch_add(&b->contention, 1);
        t->st.lock_contended++;
        log_msg(LOG_TRACE, "%-4s %s kilidini bekliyor (sahibi: %s)",
                t->name, b->name, owner_name(b, t));

        set_state(t, TS_WAIT_LOCK, b->idx);
        double w0 = now_ms();
        for (;;) {
            struct timespec ts;
            abs_time_realtime(&ts, POLL_MS);
            int rc = pthread_mutex_timedlock(&b->mutex, &ts);
            if (rc == 0) break;                         /* kilit alındı */
            if (rc != ETIMEDOUT) die("pthread_mutex_timedlock: %s", strerror(rc));
            if (should_abort(t)) {                      /* kurban/çıkış */
                t->st.lock_wait_ms += now_ms() - w0;
                set_state(t, TS_RUNNING, -1);
                return -1;
            }
        }
        t->st.lock_wait_ms += now_ms() - w0;
    }

    mark_acquired(b, t);
    set_state(t, TS_RUNNING, -1);
    t->st.lock_acq++;
    atomic_fetch_add(&t->progress, 1);
    log_msg(LOG_TRACE, "%-4s %s kilidini aldı", t->name, b->name);
    return 0;
}

void buf_unlock(buffer_t *b, thread_ctx_t *t)
{
    /* Log, kilit bırakılmadan ÖNCE yazılır; böylece log sırası gerçek
     * olay sırasıyla aynı olur (bir sonraki "aldı" satırı sonra gelir). */
    log_msg(LOG_TRACE, "%-4s %s kilidini bıraktı", t->name, b->name);
    mark_released(b, t);
    pthread_mutex_unlock(&b->mutex);
}

/*
 * Ortak koşul bekleme fonksiyonu.
 *   full_wait = 1 : tampon doluyken bekle (not_full koşulu)
 *   full_wait = 0 : tampon boşken bekle  (not_empty koşulu)
 * pthread_cond_timedwait, beklerken mutex'i otomatik bırakır ve
 * uyanınca tekrar alır. Bu süre boyunca kilidin sahibi "yok" görünür.
 */
static int cond_wait_loop(buffer_t *b, thread_ctx_t *t, int full_wait)
{
    pthread_cond_t *cv = full_wait ? &b->not_full : &b->not_empty;

#define COND_HOLDS() (full_wait ? atomic_load(&b->count) == b->capacity \
                                : atomic_load(&b->count) == 0)

    if (!COND_HOLDS()) return 0;             /* beklemeye gerek yok */

    log_msg(LOG_TRACE, "%-4s %s %s (%d/%d), bekliyor", t->name, b->name,
            full_wait ? "dolu" : "boş", atomic_load(&b->count), b->capacity);

    set_state(t, full_wait ? TS_WAIT_NOT_FULL : TS_WAIT_NOT_EMPTY, b->idx);
    double w0 = now_ms();
    int    rc_out = 0;

    while (COND_HOLDS()) {
        if (should_abort(t)) { rc_out = -1; break; }
        struct timespec ts;
        abs_time_monotonic(&ts, POLL_MS);
        mark_released(b, t);                 /* bekleme süresince kilit serbest */
        pthread_cond_timedwait(cv, &b->mutex, &ts);
        mark_acquired(b, t);                 /* uyanınca kilit tekrar bizde    */
    }
#undef COND_HOLDS

    double waited = now_ms() - w0;
    t->st.cond_wait_ms += waited;
    t->st.cond_waits++;
    set_state(t, TS_RUNNING, -1);
    if (rc_out == 0)
        log_msg(LOG_TRACE, "%-4s %s %s, devam ediyor (%.2f ms bekledi)", t->name,
                b->name, full_wait ? "yer açıldı" : "veri geldi", waited);
    return rc_out;
}

int buf_wait_not_full(buffer_t *b, thread_ctx_t *t)  { return cond_wait_loop(b, t, 1); }
int buf_wait_not_empty(buffer_t *b, thread_ctx_t *t) { return cond_wait_loop(b, t, 0); }

void buf_put(buffer_t *b, thread_ctx_t *t, item_t it)
{
    /* Ön koşul: kilit bizde ve tampon dolu değil */
    b->slots[b->tail] = it;
    b->tail = (b->tail + 1) % b->capacity;
    int c = atomic_fetch_add(&b->count, 1) + 1;
    if (c > b->max_count) b->max_count = c;
    b->total_in++;
    atomic_fetch_add(&t->progress, 1);
    pthread_cond_signal(&b->not_empty);      /* bekleyen bir tüketiciyi uyandır */
}

item_t buf_get(buffer_t *b, thread_ctx_t *t)
{
    /* Ön koşul: kilit bizde ve tampon boş değil */
    item_t it = b->slots[b->head];
    b->head = (b->head + 1) % b->capacity;
    atomic_fetch_sub(&b->count, 1);
    b->total_out++;
    atomic_fetch_add(&t->progress, 1);
    pthread_cond_signal(&b->not_full);       /* bekleyen bir üreticiyi uyandır */
    return it;
}

int buf_is_full(const buffer_t *b)  { return atomic_load(&b->count) == b->capacity; }
int buf_is_empty(const buffer_t *b) { return atomic_load(&b->count) == 0; }

void buf_wake_all(buffer_t *b)
{
    pthread_mutex_lock(&b->mutex);
    pthread_cond_broadcast(&b->not_full);
    pthread_cond_broadcast(&b->not_empty);
    pthread_mutex_unlock(&b->mutex);
}
