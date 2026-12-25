/*
 * deadlock.h - Kilitlenme (deadlock) tespit ve kurtarma modulu
 *
 * Dedektor ayri bir thread olarak calisir. Her DETECT_PERIOD_MS'de bir
 * tum threadlerin durumuna bakar, hic ilerleyemeyecek threadleri bulur,
 * bekleme grafiginde dongusel beklemeyi arar ve kullaniciya raporlar.
 * Kurtarma aciksa bir kurban secip kilitlenmeyi cozer.
 * Ayrintili aciklama deadlock.c dosyasinin basinda.
 */
#ifndef DEADLOCK_H
#define DEADLOCK_H

#include "system.h"

/* Dedektorun tarama araligi (ms) */
#define DETECT_PERIOD_MS 100

/* Dedektor thread'inin giris noktasi (arg: system_t*) */
void *detector_main(void *arg);

#endif
