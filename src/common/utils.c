/*
 * utils.c
 * ---------------------------------------------------------------------------
 * Zaman, uyuma ve loglama yardımcılarının gerçekleştirimi.
 *
 * Loglama tasarımı:
 *   Tüm iş parçacıkları aynı log fonksiyonunu çağırır. Satırların birbirine
 *   karışmaması için tek bir "log kilidi" (g_log_mutex) kullanılır.
 *   ÖNEMLİ: Log kilidi, tampon kilitlerinden SONRA alınır ve log kilidi
 *   tutulurken hiçbir tampon kilidi istenmez. Böylece log kilidi hiçbir
 *   zaman bir kilitlenme döngüsünün parçası olamaz (kilit hiyerarşisi).
 * ---------------------------------------------------------------------------
 */
#include "utils.h"

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdlib.h>

/* Programın başladığı an (monoton saat) */
static struct timespec g_start;

/* Log çıktısı ayarları */
static FILE           *g_log_file      = NULL;
static log_level_t     g_console_level = LOG_TRACE;
static pthread_mutex_t g_log_mutex     = PTHREAD_MUTEX_INITIALIZER;

void time_init(void)
{
    clock_gettime(CLOCK_MONOTONIC, &g_start);
}

double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    /* saniye ve nanosaniye farklarını milisaniyeye çevir */
    return (double)(t.tv_sec - g_start.tv_sec) * 1000.0 +
           (double)(t.tv_nsec - g_start.tv_nsec) / 1e6;
}

void sleep_ms(int ms)
{
    if (ms <= 0)
        return;
    struct timespec req = { ms / 1000, (long)(ms % 1000) * 1000000L };
    /* Bir sinyal uykuyu bölerse kalan süre kadar uyumaya devam et */
    while (nanosleep(&req, &req) == -1 && errno == EINTR) {
    }
}

/* Verilen saate göre "şimdi + ms" mutlak zamanını hesaplayan ortak fonksiyon */
static void abs_time(clockid_t clk, struct timespec *ts, int ms)
{
    clock_gettime(clk, ts);
    ts->tv_sec  += ms / 1000;
    ts->tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) {   /* nanosaniye taşmasını düzelt */
        ts->tv_sec  += 1;
        ts->tv_nsec -= 1000000000L;
    }
}

void abs_time_realtime(struct timespec *ts, int ms)  { abs_time(CLOCK_REALTIME, ts, ms); }
void abs_time_monotonic(struct timespec *ts, int ms) { abs_time(CLOCK_MONOTONIC, ts, ms); }

void log_init(FILE *file, log_level_t console_level)
{
    g_log_file      = file;
    g_console_level = console_level;
    /* Konsol çıktısını satır tamponlu yap (anlık görünsün) */
    setvbuf(stdout, NULL, _IOLBF, 0);
}

void log_close(void)
{
    pthread_mutex_lock(&g_log_mutex);
    if (g_log_file) {
        fflush(g_log_file);
        fclose(g_log_file);
        g_log_file = NULL;
    }
    pthread_mutex_unlock(&g_log_mutex);
}

void log_msg(log_level_t level, const char *fmt, ...)
{
    int to_console = (level >= g_console_level);
    if (!to_console && !g_log_file)
        return;                 /* yazılacak yer yok, zaman kaybetme */

    pthread_mutex_lock(&g_log_mutex);   /* --- kritik bölge: log --- */
    /* Zaman damgası kilit ALINDIKTAN sonra okunur: böylece logdaki
     * satırlar zaman sırasına göre (monoton artan) dizilir. */
    double t = now_ms();
    va_list ap;
    if (to_console) {
        printf("[%10.3f ms] ", t);
        va_start(ap, fmt);
        vprintf(fmt, ap);
        va_end(ap);
        putchar('\n');
    }
    if (g_log_file) {
        fprintf(g_log_file, "[%10.3f ms] ", t);
        va_start(ap, fmt);
        vfprintf(g_log_file, fmt, ap);
        va_end(ap);
        fputc('\n', g_log_file);
    }
    pthread_mutex_unlock(&g_log_mutex); /* --- kritik bölge sonu --- */
}

void log_raw(const char *fmt, ...)
{
    pthread_mutex_lock(&g_log_mutex);
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    if (g_log_file) {
        va_start(ap, fmt);
        vfprintf(g_log_file, fmt, ap);
        va_end(ap);
    }
    pthread_mutex_unlock(&g_log_mutex);
}

void die(const char *fmt, ...)
{
    va_list ap;
    fprintf(stderr, "HATA: ");
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(EXIT_FAILURE);
}
