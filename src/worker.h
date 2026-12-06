/*
 * worker.h
 * ---------------------------------------------------------------------------
 * Üretici ve tüketici iş parçacıklarının giriş fonksiyonları ile ikisinin
 * ortak kullandığı yardımcılar.
 * ---------------------------------------------------------------------------
 */
#ifndef WORKER_H
#define WORKER_H

#include "system.h"

/* pthread_create ile başlatılan giriş noktaları (arg: thread_ctx_t*) */
void *producer_main(void *arg);   /* producer.c */
void *consumer_main(void *arg);   /* consumer.c */

/* --- ortak yardımcılar (worker.c) --- */

/* İş parçacığı başlarken çağrılır: durum ve log */
void worker_begin(thread_ctx_t *t);

/* İş parçacığı biterken çağrılır: CPU zamanı ölçümü, durum = DONE */
void worker_end(thread_ctx_t *t);

/* Bir işlem iptal edildiğinde (beklemeden -1 döndüğünde) çağrılır.
 * Çağırmadan ÖNCE tutulan tüm kilitler bırakılmış olmalıdır.
 * Dönüş: 1 -> döngüye devam et (kurban seçilmişti, geri alındı)
 *        0 -> program bitiyor, döngüden çık */
int  worker_handle_abort(thread_ctx_t *t, const char *what);

/* Uyuma (üretim aralığı / hesaplama simülasyonu). Durumu SLEEPING yapar. */
void worker_sleep(thread_ctx_t *t, int ms);

/* Yeni benzersiz öğe oluşturur */
item_t worker_new_item(thread_ctx_t *t, int value);

#endif /* WORKER_H */
