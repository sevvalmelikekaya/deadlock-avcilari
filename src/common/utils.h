/*
 * utils.h
 * ---------------------------------------------------------------------------
 * Projenin her yerinde kullanılan yardımcı fonksiyonlar:
 *   - Zaman ölçümü (milisaniye çözünürlüklü, monoton saat)
 *   - Milisaniye cinsinden uyuma (sleep)
 *   - İş parçacığı güvenli (thread-safe) loglama
 *   - Hata durumunda programı sonlandıran yardımcılar
 * ---------------------------------------------------------------------------
 */
#ifndef UTILS_H
#define UTILS_H

#include <stdio.h>
#include <time.h>

/* Log seviyeleri: küçükten büyüğe önem sırası.
 * Log dosyasına HER seviye yazılır; konsola ise yalnızca
 * belirlenen eşik seviyesi ve üstü yazılır. */
typedef enum {
    LOG_TRACE  = 0,   /* Kilit alma/bırakma, bekleme gibi ayrıntılı olaylar  */
    LOG_INFO   = 1,   /* Üretim / tüketim olayları                            */
    LOG_NOTICE = 2,   /* Periyodik durum satırları, başlangıç/bitiş bilgisi    */
    LOG_ALERT  = 3    /* Kilitlenme (deadlock) ve kurtarma olayları           */
} log_level_t;

/* Programın başlangıç anını kaydeder. Tüm zaman damgaları buna göredir. */
void   time_init(void);

/* Program başlangıcından bu yana geçen süre (ms, ondalıklı). */
double now_ms(void);

/* Verilen milisaniye kadar çağıran iş parçacığını uyutur.
 * POSIX sleep() saniye çözünürlüklü olduğu için nanosleep() kullanılır. */
void   sleep_ms(int ms);

/* CLOCK_REALTIME tabanlı mutlak zaman: şimdi + ms
 * (pthread_mutex_timedlock bu saati kullanır). */
void   abs_time_realtime(struct timespec *ts, int ms);

/* CLOCK_MONOTONIC tabanlı mutlak zaman: şimdi + ms
 * (koşul değişkenleri monoton saate ayarlanır). */
void   abs_time_monotonic(struct timespec *ts, int ms);

/* Loglama sistemini başlatır.
 *   file          : tüm olayların yazılacağı dosya (NULL olabilir)
 *   console_level : konsola yazılacak en düşük seviye */
void   log_init(FILE *file, log_level_t console_level);

/* Log sistemini kapatır (dosyayı boşaltır). */
void   log_close(void);

/* printf biçiminde log yazar. Satırın başına zaman damgası eklenir.
 * Birden fazla iş parçacığı aynı anda çağırabilir; satırlar karışmaz. */
void   log_msg(log_level_t level, const char *fmt, ...)
        __attribute__((format(printf, 2, 3)));

/* Zaman damgası OLMADAN ham metin yazar (özet tabloları için).
 * Hem konsola hem dosyaya gider. */
void   log_raw(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Ölümcül hata: mesajı yazar ve programı sonlandırır. */
void   die(const char *fmt, ...) __attribute__((format(printf, 1, 2), noreturn));

#endif /* UTILS_H */
