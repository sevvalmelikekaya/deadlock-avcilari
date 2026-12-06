/*
 * buffer.h
 * ---------------------------------------------------------------------------
 * Paylaşılan sınırlı tampon (bounded buffer) ve senkronizasyon arayüzü.
 *
 * Her tamponun:
 *   - bir mutex'i (karşılıklı dışlama),
 *   - iki koşul değişkeni (not_full / not_empty)
 * vardır. Kullanım kalıbı:
 *
 *      buf_lock(b, t)              -> kritik bölgeye gir
 *      buf_wait_not_empty(b, t)    -> boşsa bekle (kilidi geçici bırakır)
 *      it = buf_get(b, t)          -> öğeyi çıkar
 *      buf_unlock(b, t)            -> kritik bölgeden çık
 *
 * "İzlenen kilit" (tracked lock):
 *   buf_lock / buf_unlock sıradan pthread_mutex üzerine kuruludur ama ek
 *   olarak kilidin SAHİBİNİ ve bekleyen iş parçacığının NEYİ BEKLEDİĞİNİ
 *   atomik alanlara yazar. Kilitlenme dedektörü bu bilgiyle Bekleme Grafiği
 *   (wait-for graph) kurar. Ayrıca beklemeler zaman aşımlı yapılır; böylece
 *   dedektör bir iş parçacığını "kurban" seçerse o iş parçacığı beklemeden
 *   çıkıp işlemini geri alabilir.
 *
 * Dönüş değerleri: 0 = başarılı, -1 = işlem iptal edildi (kurban seçildi
 * veya program sonlanıyor). -1 dönünce çağıran, tuttuğu kilitleri bırakmalı.
 * ---------------------------------------------------------------------------
 */
#ifndef BUFFER_H
#define BUFFER_H

#include "system.h"

/* Tamponu ilklendirir / yok eder */
int    buf_init(buffer_t *b, int idx, const char *name, int capacity);
void   buf_destroy(buffer_t *b);

/* Kilit işlemleri */
int    buf_lock(buffer_t *b, thread_ctx_t *t);
void   buf_unlock(buffer_t *b, thread_ctx_t *t);

/* Koşul beklemeleri (kilit tutulurken çağrılır) */
int    buf_wait_not_full(buffer_t *b, thread_ctx_t *t);
int    buf_wait_not_empty(buffer_t *b, thread_ctx_t *t);

/* Ekleme / çıkarma (kilit tutulurken ve uygun durumda çağrılır) */
void   buf_put(buffer_t *b, thread_ctx_t *t, item_t it);
item_t buf_get(buffer_t *b, thread_ctx_t *t);

/* Dolu / boş kontrolleri */
int    buf_is_full(const buffer_t *b);
int    buf_is_empty(const buffer_t *b);

/* Program sonlanırken bekleyen herkesi uyandırır */
void   buf_wake_all(buffer_t *b);

/* İş parçacığının iptal edilmesi gerekiyor mu? (dur veya kurban) */
int    should_abort(thread_ctx_t *t);

/* İş parçacığının durumunu günceller (dedektörün gördüğü) */
void   set_state(thread_ctx_t *t, tstate_t s, int wait_buf);

#endif /* BUFFER_H */
