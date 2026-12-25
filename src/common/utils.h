/*
 * utils.h - Zaman olcumu, uyuma ve log yazma fonksiyonlari
 *
 * Projenin her yerinde kullanilan ortak yardimcilar:
 *   - milisaniye cozunurlukte zaman olcumu (monoton saat)
 *   - milisaniye cinsinden uyuma
 *   - birden fazla thread'in ayni anda kullanabildigi log fonksiyonlari
 */
#ifndef UTILS_H
#define UTILS_H

#include <stdio.h>
#include <time.h>

/* Log seviyeleri: dosyaya hepsi yazilir, konsola secilen seviye ve ustu */
typedef enum {
    LOG_TRACE  = 0,  /* kilit alma/birakma, bekleme olaylari */
    LOG_INFO   = 1,  /* uretim ve tuketim */
    LOG_NOTICE = 2,  /* durum satirlari, baslangic/bitis */
    LOG_ALERT  = 3   /* kilitlenme ve kurtarma */
} log_level_t;

/* Programin baslangic anini kaydeder; tum zaman damgalari buna gore */
void   time_init(void);

/* Program basindan beri gecen sure (ms, ondalikli) */
double now_ms(void);

/* ms kadar uyur. sleep() saniye cinsinden calistigi icin milisaniyelik
 * sureler icin nanosleep() kullanilir. */
void   sleep_ms(int ms);

/* simdi + ms seklinde mutlak zaman hesaplar */
void   abs_time_realtime(struct timespec *ts, int ms);   /* pthread_mutex_timedlock icin */
void   abs_time_monotonic(struct timespec *ts, int ms);  /* kosul degiskenleri icin */

/* Log sistemini baslatir: file NULL degilse her sey dosyaya da yazilir */
void   log_init(FILE *file, log_level_t console_level);
void   log_close(void);

/* Basina zaman damgasi ekleyerek printf gibi log yazar (thread-safe) */
void   log_msg(log_level_t level, const char *fmt, ...);

/* Zaman damgasiz ham metin yazar (ozet tablolari icin) */
void   log_raw(const char *fmt, ...);

/* Hata mesajini yazip programi sonlandirir */
void   die(const char *fmt, ...);

#endif
