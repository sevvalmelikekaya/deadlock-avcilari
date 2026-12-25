/*
 * consumer.c - Tuketici ve donusturucu is parcacigi.
 *
 * Iki cesit tuketici var:
 *   - Saf tuketici (ornek A>C1): tampondan oge alir, period_ms kadar
 *     hesaplama yapiyormus gibi bekler. Alinan oge sistemden cikar.
 *   - Donusturucu tuketici (ornek B>C3>A): giris tamponundan alir, degeri
 *     isler ve sonucu cikis tamponuna ekler.
 *
 * Donusturuculer (X>Cn>Y) icin uc kilit modu var:
 *   safe    : once giris tamponundan alip kilidi birakir, sonra cikisi kilitler
 *   nested  : giris kilidini tutarken cikis kilidini ister (zit sirada deadlock olusur)
 *   ordered : iki kilidi de hep ayni tampon sirasinda alir; kosul saglanmazsa
 *             iki kilidi de birakip tekrar dener
 *
 * Kilitlenmenin 4 kosulu (Coffman) ile iliskisi:
 *   safe    -> ayni anda tek kilit tutuldugu icin "tut ve bekle" yok, kilitlenme olmaz
 *   nested  -> A>B once A sonra B'yi, B>A once B sonra A'yi alir: "dongusel bekleme"
 *              olusabilir (Deney 3 ve 5b'de kilitlenmeyi bilerek boyle olusturduk)
 *   ordered -> herkes ayni sirada aldigi icin dongusel bekleme olusamaz
 */
#include "worker.h"
#include "buffer.h"
#include "utils.h"

/* Alinan oge icin istatistikleri gunceller ve tuketimi loglar.
 * lat: ogenin tampona girdigi andan alindigi ana kadar gecen sure. */
static void record_consume(thread_ctx_t *t, buffer_t *in, const item_t *it)
{
    double lat = now_ms() - it->t_created;
    t->st.consumed++;
    t->st.latency_sum_ms += lat;
    t->st.latency_n++;
    log_msg(LOG_INFO, "%-4s TÜKETTİ  #%lu (değer=%d) <- %s [%d/%d] (tamponda %.2f ms)",
            t->name, it->id, it->value, in->name,
            atomic_load(&in->count), in->capacity, lat);
}

/* Donusturucunun yaptigi basit "isleme": degeri degistirip yeni oge yapar */
static item_t transform(thread_ctx_t *t, const item_t *src)
{
    return worker_new_item(t, (src->value * 7 + 3) % 1000);
}

/* Safe mod ve saf tuketiciler icin ana dongu */
/* Bu modda ayni anda HICBIR ZAMAN iki kilit tutulmaz:
 *   kilit(giris) -> al -> birak(giris) -> isle -> kilit(cikis) -> ekle -> birak(cikis) */
static void consumer_loop_safe(thread_ctx_t *t)
{
    system_t *sys = t->sys;
    buffer_t *in  = &sys->buffers[t->in_buf];
    buffer_t *out = t->out_buf >= 0 ? &sys->buffers[t->out_buf] : NULL;   /* saf tuketicide NULL */

    while (!atomic_load(&sys->stop)) {
        /* --- 1) Giris tamponundan oge al --- */
        if (buf_lock(in, t) < 0) {
            if (worker_handle_abort(t, "giriş kilidini beklerken")) continue;
            break;
        }
        /* Tampon bossa veri gelene kadar bekle */
        if (buf_wait_not_empty(in, t) < 0) {
            buf_unlock(in, t);
            if (worker_handle_abort(t, "giriş boş beklerken")) continue;
            break;
        }
        item_t it = buf_get(in, t);
        record_consume(t, in, &it);
        buf_unlock(in, t);   /* giris kilidini HEMEN birak */

        /* --- 2) Hesaplama suresini simule et --- */
        worker_sleep(t, t->period_ms);

        /* Saf tuketiciysek is bitti, sonraki ogeye gec */
        if (!out)
            continue;

        /* --- 3) Donusturucu: islenmis ogeyi cikis tamponuna ekle --- */
        item_t nw = transform(t, &it);
        if (buf_lock(out, t) < 0) {
            /* Elimizdeki oge kayboldu (sadece kurtarma durumunda sayilir) */
            if (!atomic_load(&sys->stop)) t->st.dropped++;
            if (worker_handle_abort(t, "çıkış kilidini beklerken")) continue;
            break;
        }
        /* Cikis tamponu doluysa yer acilana kadar bekle */
        if (buf_wait_not_full(out, t) < 0) {
            buf_unlock(out, t);
            if (!atomic_load(&sys->stop)) t->st.dropped++;
            if (worker_handle_abort(t, "çıkış dolu beklerken")) continue;
            break;
        }
        nw.t_created = now_ms();   /* tamponda bekleme suresi buradan olculur */
        buf_put(out, t, nw);
        t->st.produced++;
        log_msg(LOG_INFO, "%-4s ÜRETTİ   #%lu (#%lu işlendi, değer=%d) -> %s [%d/%d]",
                t->name, nw.id, it.id, nw.value, out->name,
                atomic_load(&out->count), out->capacity);
        buf_unlock(out, t);
    }
}

/* Nested ve ordered modlari (iki kilidi birlikte alir) */
/* Aktarim atomik yapilir: iki kilit de alinmadan ogeye dokunulmaz.
 * Boylece kurban secilip geri alma yapildiginda hic veri kaybolmaz. */
static void consumer_loop_nested(thread_ctx_t *t)
{
    system_t *sys  = t->sys;
    buffer_t *in   = &sys->buffers[t->in_buf];
    buffer_t *out  = &sys->buffers[t->out_buf];
    int       hold = sys->cfg.hold_ms;

    /* Kilit alma sirasi:
     *   nested  : once giris, sonra cikis -> yone gore degisir (A>B: A,B  B>A: B,A)
     *   ordered : once indeksi kucuk olan -> herkes icin ayni (once A, sonra B) */
    buffer_t *first = in, *second = out;
    if (sys->cfg.ordered && out->idx < in->idx) {
        first  = out;
        second = in;
    }

    while (!atomic_load(&sys->stop)) {
        /* --- 1) Ilk kilidi al --- */
        if (buf_lock(first, t) < 0) {
            if (worker_handle_abort(t, "1. kilidi beklerken")) continue;
            break;
        }
        /* Nested modda ilk kilit giris tamponunun kilididir: veri var mi bak */
        if (!sys->cfg.ordered && buf_wait_not_empty(in, t) < 0) {
            buf_unlock(first, t);
            if (worker_handle_abort(t, "giriş boş beklerken")) continue;
            break;
        }

        /* Ilk kilit elimizdeyken biraz bekle (hold). Ikinci kilidi isteme anini
         * geciktirerek zit sirali thread ile carpisma ihtimalini artirir. */
        if (hold > 0)
            worker_sleep(t, hold);

        /* --- 2) Ikinci kilidi al: TUT VE BEKLE burada olusur --- */
        if (buf_lock(second, t) < 0) {
            buf_unlock(first, t);   /* geri al: ilk kilidi de birak */
            if (worker_handle_abort(t, "2. kilidi beklerken")) continue;
            break;
        }

        /* Ordered modda iki kilit eldeyken kosul degiskeninde beklemiyoruz;
         * yoksa diger kilit tutulurken yer/veri beklemek yine deadlock yapiyor. */
        if (sys->cfg.ordered && (buf_is_empty(in) || buf_is_full(out))) {
            log_msg(LOG_TRACE, "%-4s %s %s, kilitleri bırakıp yeniden deneyecek",
                    t->name, buf_is_empty(in) ? in->name : out->name,
                    buf_is_empty(in) ? "boş" : "dolu");
            buf_unlock(second, t);
            buf_unlock(first, t);
            /* 1 ms bekleyip tekrar dene; bu sure de bekleme suresine sayilir */
            double w0 = now_ms();
            worker_sleep(t, 1);
            t->st.cond_wait_ms += now_ms() - w0;
            t->st.cond_waits++;
            continue;
        }
        /* Nested modda: cikis doluysa bekle (giris kilidi hala elimizde!) */
        if (buf_wait_not_full(out, t) < 0) {
            buf_unlock(second, t);
            buf_unlock(first, t);
            if (worker_handle_abort(t, "çıkış dolu beklerken")) continue;
            break;
        }

        /* --- 3) Atomik aktarim: iki kilit de elimizde --- */
        item_t it = buf_get(in, t);
        record_consume(t, in, &it);
        item_t nw = transform(t, &it);
        buf_put(out, t, nw);
        t->st.produced++;
        log_msg(LOG_INFO, "%-4s ÜRETTİ   #%lu (#%lu işlendi, değer=%d) -> %s [%d/%d]",
                t->name, nw.id, it.id, nw.value, out->name,
                atomic_load(&out->count), out->capacity);

        /* Kilitler alinis sirasinin tersiyle birakilir */
        buf_unlock(second, t);
        buf_unlock(first, t);

        /* --- 4) Hesaplama suresini simule et --- */
        worker_sleep(t, t->period_ms);
    }
}

/* pthread_create ile baslatilan tuketici fonksiyonu.
 * Donusturucu ve nested/ordered mod secildiyse iki kilitli dongu,
 * diger durumlarda safe dongu calisir. */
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
