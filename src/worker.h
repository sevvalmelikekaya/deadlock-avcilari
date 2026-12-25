/*
 * worker.h - Uretici ve tuketici thread fonksiyonlari ile ortak yardimcilar
 *
 * producer.c ve consumer.c'deki thread fonksiyonlarinin bildirimleri ve
 * ikisinin de kullandigi kucuk yardimci fonksiyonlar (worker.c) burada.
 */
#ifndef WORKER_H
#define WORKER_H

#include "system.h"

/* pthread_create ile baslatilan giris noktalari (arg: thread_ctx_t*) */
void  *producer_main(void *arg);   /* producer.c */
void  *consumer_main(void *arg);   /* consumer.c */

/* Thread baslarken / biterken cagrilir (durum guncelleme, CPU olcumu) */
void   worker_begin(thread_ctx_t *t);
void   worker_end(thread_ctx_t *t);

/* Bir bekleme -1 ile dondugunde cagrilir. Cagirmadan once tutulan tum
 * kilitler birakilmis olmalidir.
 * Kurban secildiyse 1 doner (devam et), program bitiyorsa 0 doner (cik) */
int    worker_handle_abort(thread_ctx_t *t, const char *what);

/* ms kadar uyur (uretim araligi / hesaplama simulasyonu) */
void   worker_sleep(thread_ctx_t *t, int ms);

/* Benzersiz numarali yeni bir oge olusturur */
item_t worker_new_item(thread_ctx_t *t, int value);

#endif
