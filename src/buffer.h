/*
 * buffer.h - Sinirli tampon ve kilit takip arayuzu.
 *
 * Her tamponun bir mutex'i ve iki kosul degiskeni (not_full, not_empty)
 * vardir. Kullanim sirasi:
 *
 *     buf_lock(b, t)            -> kritik bolgeye gir
 *     buf_wait_not_empty(b, t)  -> bossa veri gelene kadar bekle
 *     it = buf_get(b, t)        -> ogeyi al
 *     buf_unlock(b, t)          -> kritik bolgeden cik
 *
 * buf_lock/buf_unlock normal pthread mutex uzerine kuruludur, ama ek olarak
 * kilidin kimde oldugunu ve kimin neyi bekledigini kaydeder. Kilitlenme
 * dedektoru bekleme grafigini bu bilgilerle kurar.
 *
 * Kilit ve bekleme fonksiyonlari normalde 0, islem iptal edildiyse
 * (kurban secildi veya sure doldu) -1 doner. -1 donunce cagiran taraf
 * elindeki kilitleri birakmalidir.
 */
#ifndef BUFFER_H
#define BUFFER_H

#include "system.h"

/* Tamponu olusturur / siler */
int    buf_init(buffer_t *b, int idx, const char *name, int capacity);
void   buf_destroy(buffer_t *b);

/* Kilit alma ve birakma */
int    buf_lock(buffer_t *b, thread_ctx_t *t);
void   buf_unlock(buffer_t *b, thread_ctx_t *t);

/* Dolu / bos bekleme (kilit tutulurken cagrilir) */
int    buf_wait_not_full(buffer_t *b, thread_ctx_t *t);
int    buf_wait_not_empty(buffer_t *b, thread_ctx_t *t);

/* Ekleme / cikarma (kilit tutulurken ve uygun durumda cagrilir) */
void   buf_put(buffer_t *b, thread_ctx_t *t, item_t it);
item_t buf_get(buffer_t *b, thread_ctx_t *t);

/* Tampon dolu mu / bos mu */
int    buf_is_full(const buffer_t *b);
int    buf_is_empty(const buffer_t *b);

/* Program biterken bekleyen tum threadleri uyandirir */
void   buf_wake_all(buffer_t *b);

/* Thread islemini birakmali mi? (sure doldu veya kurban secildi) */
int    should_abort(thread_ctx_t *t);

/* Thread'in durumunu gunceller (dedektorun gordugu bilgi) */
void   set_state(thread_ctx_t *t, tstate_t s, int wait_buf);

#endif
