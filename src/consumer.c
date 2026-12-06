/*
 * consumer.c
 * ---------------------------------------------------------------------------
 * Tüketici iş parçacığı. İki çeşidi vardır:
 *
 *   a) Saf tüketici (ör. A>C1): tampondan alır, period_ms kadar hesaplama
 *      simüle eder (sleep).
 *
 *   b) Dönüştürücü tüketici (ör. B>C3>A): giriş tamponundan alır, işler ve
 *      sonucu çıkış tamponuna ekler. İki farklı kilit stratejisi vardır:
 *
 *      SAFE (varsayılan): Kilitler hiçbir zaman iç içe tutulmaz.
 *          kilit(giriş) -> al -> bırak(giriş) -> işle -> kilit(çıkış) -> ekle
 *          -> bırak(çıkış).
 *          Aynı anda tek kilit tutulduğu için "tut ve bekle" (hold & wait)
 *          koşulu oluşmaz; kilit kaynaklı kilitlenme imkansızdır.
 *
 *      NESTED (mode:nested): Aktarım atomik yapılır; giriş kilidi
 *          tutulurken çıkış kilidi istenir.
 *          kilit(giriş) -> [hold] -> kilit(çıkış) -> al+ekle -> bırak ikisini.
 *          A>Cx>B kilitleri A,B sırasıyla; B>Cy>A ise B,A sırasıyla alır.
 *          ZIT SIRA -> döngüsel bekleme -> kilitlenme (Deney 3 ve 5b).
 *
 *      ORDERED (mode:ordered): NESTED ile aynı atomik aktarım, ancak iki kilit
 *          her zaman tampon indeksi sırasıyla (A, sonra B) alınır (kaynak
 *          sıralaması) VE iki kilit tutulurken koşul değişkeninde beklenmez
 *          (giriş boş / çıkış doluysa iki kilit de bırakılıp yeniden denenir).
 *          Böylece döngüsel bekleme ve tut-ve-bekle koşulları ortadan kalkar.
 * ---------------------------------------------------------------------------
 */
#include "worker.h"
#include "buffer.h"
#include "utils.h"

/* Alınan öğeye ait gecikme istatistiğini işler ve tüketimi loglar */
static void record_consume(thread_ctx_t *t, buffer_t *in, const item_t *it)
{
    double lat = now_ms() - it->t_created;      /* tamponda bekleme süresi */
    t->st.consumed++;
    t->st.latency_sum_ms += lat;
    t->st.latency_n++;
    log_msg(LOG_INFO, "%-4s TÜKETTİ  #%lu (değer=%d) <- %s [%d/%d] (tamponda %.2f ms)",
            t->name, it->id, it->value, in->name,
            atomic_load(&in->count), in->capacity, lat);
}

/* Dönüştürücünün yaptığı basit "işleme": değeri dönüştür, yeni öğe yap */
static item_t transform(thread_ctx_t *t, const item_t *src)
{
    return worker_new_item(t, (src->value * 7 + 3) % 1000);
}

/* ------------------------------------------------------------------ */
/* SAFE mod: iç içe kilit yok                                          */
/* ------------------------------------------------------------------ */
static void consumer_loop_safe(thread_ctx_t *t)
{
    system_t *sys = t->sys;
    buffer_t *in  = &sys->buffers[t->in_buf];
    buffer_t *out = t->out_buf >= 0 ? &sys->buffers[t->out_buf] : NULL;

    while (!atomic_load(&sys->stop)) {
        /* --- 1) Giriş tamponundan al --- */
        if (buf_lock(in, t) < 0) {
            if (worker_handle_abort(t, "giriş kilidini beklerken")) continue;
            break;
        }
        if (buf_wait_not_empty(in, t) < 0) {
            buf_unlock(in, t);
            if (worker_handle_abort(t, "giriş boş beklerken")) continue;
            break;
        }
        item_t it = buf_get(in, t);
        record_consume(t, in, &it);
        buf_unlock(in, t);

        /* --- 2) Hesaplamayı simüle et --- */
        worker_sleep(t, t->period_ms);

        if (!out) continue;          /* saf tüketici: iş bitti */

        /* --- 3) Dönüştür ve çıkış tamponuna ekle --- */
        item_t nw = transform(t, &it);
        if (buf_lock(out, t) < 0) {
            if (!atomic_load(&sys->stop)) t->st.dropped++;   /* öğe kayboldu */
            if (worker_handle_abort(t, "çıkış kilidini beklerken")) continue;
            break;
        }
        if (buf_wait_not_full(out, t) < 0) {
            buf_unlock(out, t);
            if (!atomic_load(&sys->stop)) t->st.dropped++;   /* öğe kayboldu */
            if (worker_handle_abort(t, "çıkış dolu beklerken")) continue;
            break;
        }
        nw.t_created = now_ms();
        buf_put(out, t, nw);
        t->st.produced++;
        log_msg(LOG_INFO, "%-4s ÜRETTİ   #%lu (#%lu işlendi, değer=%d) -> %s [%d/%d]",
                t->name, nw.id, it.id, nw.value, out->name,
                atomic_load(&out->count), out->capacity);
        buf_unlock(out, t);
    }
}

/* ------------------------------------------------------------------ */
/* NESTED mod: giriş kilidi tutulurken çıkış kilidi istenir            */
/* ------------------------------------------------------------------ */
static void consumer_loop_nested(thread_ctx_t *t)
{
    system_t *sys = t->sys;
    buffer_t *in  = &sys->buffers[t->in_buf];
    buffer_t *out = &sys->buffers[t->out_buf];
    int       hold = sys->cfg.hold_ms;

    /* Kilit sırası:
     *   nested  : önce giriş, sonra çıkış  -> yöne göre değişir (ZIT SIRA)
     *   ordered : önce indeksi küçük olan  -> herkes için aynı (A önce B)
     * Sabit global sıra, döngüsel bekleme koşulunu ortadan kaldırır. */
    buffer_t *first = in, *second = out;
    if (sys->cfg.ordered && out->idx < in->idx) { first = out; second = in; }

    while (!atomic_load(&sys->stop)) {
        /* --- 1) İlk kilit --- */
        if (buf_lock(first, t) < 0) {
            if (worker_handle_abort(t, "1. kilidi beklerken")) continue;
            break;
        }
        /* nested modda ilk kilit girişin kilididir: önce veri var mı bak */
        if (!sys->cfg.ordered && buf_wait_not_empty(in, t) < 0) {
            buf_unlock(first, t);
            if (worker_handle_abort(t, "giriş boş beklerken")) continue;
            break;
        }

        /* İlk kilit elimizdeyken kısa bir süre bekle (hold). Bu, ikinci
         * kilidi isteme anını geciktirerek zıt sıralı iş parçacığıyla
         * çakışma olasılığını yapay olarak artırır. */
        if (hold > 0) worker_sleep(t, hold);

        /* --- 2) İkinci kilit (TUT VE BEKLE!) --- */
        if (buf_lock(second, t) < 0) {
            buf_unlock(first, t);              /* geri al: ilk kilidi bırak */
            if (worker_handle_abort(t, "2. kilidi beklerken")) continue;
            break;
        }
        /* ORDERED: iki kilit tutulurken koşul değişkeninde BEKLENMEZ.
         * pthread_cond_wait yalnızca beklenen tamponun kilidini bırakır;
         * diğer kilit elde kalır ve bu da bir "tut ve bekle" durumudur
         * (ör. B tutulurken A'da yer beklemek). Kilit sıralaması bu tür
         * döngüleri önleyemez. Bu yüzden koşul sağlanmıyorsa İKİ KİLİT DE
         * bırakılır, kısa süre sonra yeniden denenir (ya hep ya hiç). */
        if (sys->cfg.ordered && (buf_is_empty(in) || buf_is_full(out))) {
            log_msg(LOG_TRACE, "%-4s %s %s, kilitleri bırakıp yeniden deneyecek",
                    t->name, buf_is_empty(in) ? in->name : out->name,
                    buf_is_empty(in) ? "boş" : "dolu");
            buf_unlock(second, t);
            buf_unlock(first, t);
            double w0 = now_ms();
            worker_sleep(t, 1);
            t->st.cond_wait_ms += now_ms() - w0;   /* koşul beklemesi sayılır */
            t->st.cond_waits++;
            continue;
        }
        if (buf_wait_not_full(out, t) < 0) {
            buf_unlock(second, t);
            buf_unlock(first, t);
            if (worker_handle_abort(t, "çıkış dolu beklerken")) continue;
            break;
        }

        /* --- 3) Atomik aktarım: iki kilit de elimizde --- */
        item_t it = buf_get(in, t);
        record_consume(t, in, &it);
        item_t nw = transform(t, &it);
        buf_put(out, t, nw);
        t->st.produced++;
        log_msg(LOG_INFO, "%-4s ÜRETTİ   #%lu (#%lu işlendi, değer=%d) -> %s [%d/%d]",
                t->name, nw.id, it.id, nw.value, out->name,
                atomic_load(&out->count), out->capacity);

        /* Kilitler alınış sırasının tersiyle bırakılır */
        buf_unlock(second, t);
        buf_unlock(first, t);

        /* --- 4) Hesaplamayı simüle et --- */
        worker_sleep(t, t->period_ms);
    }
}

void *consumer_main(void *arg)
{
    thread_ctx_t *t = (thread_ctx_t *)arg;
    worker_begin(t);

    if (t->out_buf >= 0 && t->sys->cfg.nested)
        consumer_loop_nested(t);
    else
        consumer_loop_safe(t);

    worker_end(t);
    return NULL;
}
