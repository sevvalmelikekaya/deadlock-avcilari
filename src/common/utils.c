/*
 * utils.c - Zaman, sleep ve thread-safe log fonksiyonlari
 *
 * Loglama hakkinda: Tum threadler ayni log fonksiyonunu cagirdigi icin
 * satirlar birbirine karismasin diye tek bir log kilidi (g_log_mutex)
 * kullaniliyor. Log kilidi her zaman tampon kilitlerinden SONRA alinir ve
 * log kilidi tutulurken hicbir tampon kilidi istenmez. Bu kural sayesinde
 * log kilidi hicbir zaman bir kilitlenme dongusune dahil olamaz.
 */
#include "utils.h"

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdlib.h>

static struct timespec g_start;                                 /* programin basladigi an */
static FILE           *g_log_file      = NULL;                  /* tum olaylarin yazildigi dosya */
static log_level_t     g_console_level = LOG_TRACE;             /* konsola yazilacak en dusuk seviye */
static pthread_mutex_t g_log_mutex     = PTHREAD_MUTEX_INITIALIZER;  /* log satirlari karismasin diye */

/* Baslangic anini kaydet. Monoton saat kullaniliyor: bilgisayarin saati
 * degistirilse bile olcumler etkilenmez. */
void time_init(void)
{
    clock_gettime(CLOCK_MONOTONIC, &g_start);
}

/* Baslangictan bu yana gecen sureyi milisaniye olarak dondurur */
double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    /* saniye ve nanosaniye farklarini milisaniyeye cevir */
    return (double)(t.tv_sec - g_start.tv_sec) * 1000.0 +
           (double)(t.tv_nsec - g_start.tv_nsec) / 1e6;
}

/* sleep() saniye bazli calistigi icin milisaniye icin nanosleep kullaniyoruz */
void sleep_ms(int ms)
{
    if (ms <= 0)
        return;
    struct timespec req;
    req.tv_sec  = ms / 1000;                       /* tam saniye kismi */
    req.tv_nsec = (long)(ms % 1000) * 1000000L;    /* kalan ms -> nanosaniye */
    while (nanosleep(&req, &req) == -1 && errno == EINTR) {
        /* sinyal keserse kalan sure kadar devam et */
    }
}

/* Verilen saate gore "simdi + ms" mutlak zamanini hesaplar.
 * timedlock / timedwait fonksiyonlari bekleme suresini goreli degil,
 * mutlak zaman olarak ister. */
static void abs_time(clockid_t clk, struct timespec *ts, int ms)
{
    clock_gettime(clk, ts);
    ts->tv_sec  += ms / 1000;
    ts->tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) {   /* nanosaniye 1 saniyeyi gectiyse duzelt */
        ts->tv_sec  += 1;
        ts->tv_nsec -= 1000000000L;
    }
}

/* pthread_mutex_timedlock gercek saat (REALTIME) ile calisir */
void abs_time_realtime(struct timespec *ts, int ms)
{
    abs_time(CLOCK_REALTIME, ts, ms);
}

/* Kosul degiskenlerini monoton saate ayarladigimiz icin onlarda bu kullanilir */
void abs_time_monotonic(struct timespec *ts, int ms)
{
    abs_time(CLOCK_MONOTONIC, ts, ms);
}

/* Log sistemini hazirlar */
void log_init(FILE *file, log_level_t console_level)
{
    g_log_file      = file;
    g_console_level = console_level;
    setvbuf(stdout, NULL, _IOLBF, 0); /* konsol ciktisi satir satir gozuksun */
}

/* Program sonunda log dosyasini bosaltip kapatir */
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

/*
 * Log satirlari birbirine karismasin diye ortak bir mutex kullaniyoruz.
 * Bu kilit tutulurken baska hicbir kilit istenmedigi icin kilitlenmeye yol acmaz.
 */
void log_msg(log_level_t level, const char *fmt, ...)
{
    /* Konsola mi yazilacak? Hicbir yere yazilmayacaksa bosuna kilit alma */
    int to_console = (level >= g_console_level);
    if (!to_console && !g_log_file)
        return;

    pthread_mutex_lock(&g_log_mutex);   /* --- kritik bolge basi --- */
    /* Zaman damgasi kilit alindiktan sonra okunur; boylece logdaki
     * satirlar zaman sirasina gore dizilir. */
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
    pthread_mutex_unlock(&g_log_mutex); /* --- kritik bolge sonu --- */
}

/* Zaman damgasi olmadan yazar; ozet tablolar icin kullanilir.
 * Hem konsola hem log dosyasina gider. */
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

/* Ciddi bir hata olunca mesaji stderr'e yazip programi sonlandirir */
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
