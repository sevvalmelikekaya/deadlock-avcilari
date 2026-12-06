/*
 * main.c
 * ---------------------------------------------------------------------------
 * Çoklu İş Parçacıklı Üretici-Tüketici Sistemi ve Kilitlenme Dedektörü
 * Sakarya Üniversitesi - İşletim Sistemleri Dersi Projesi (2026-2027 Güz)
 *
 * Programın akışı:
 *   1) Komut satırı argümanlarını oku
 *   2) Yapılandırma dosyasını ayrıştır (config.c)
 *   3) Tamponları ve iş parçacığı bağlamlarını hazırla
 *   4) Üretici, tüketici ve dedektör iş parçacıklarını başlat
 *   5) t saniye bekle (veya Ctrl+C)
 *   6) Durma bayrağını kur, herkesi uyandır, iş parçacıklarını bekle (join)
 *   7) Performans özetini yaz (metrics.c)
 *
 * Kullanım:
 *   ./bin/uretici_tuketici -c config/ornek.cfg [seçenekler]
 * ---------------------------------------------------------------------------
 */
#include "buffer.h"
#include "config.h"
#include "deadlock.h"
#include "metrics.h"
#include "system.h"
#include "utils.h"
#include "worker.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Sistem yapısı büyük olduğu için yığında değil, statik bellekte tutulur */
static system_t g_sys;

/* Ctrl+C ile erken durdurma isteği */
static volatile sig_atomic_t g_interrupted = 0;
static void on_sigint(int sig) { (void)sig; g_interrupted = 1; }

static void usage(const char *prog)
{
    fprintf(stderr,
        "Kullanım: %s -c <yapılandırma> [seçenekler]\n"
        "  -c <dosya>   yapılandırma dosyası (zorunlu; ilk argüman olarak da verilebilir)\n"
        "  -o <dosya>   TÜM olayların yazılacağı log dosyası\n"
        "  -q           sessiz konsol: yalnızca durum, kilitlenme ve özet\n"
        "  -i           konsolda üretim/tüketim olayları göster, kilit olaylarını gizle\n"
        "  -g <önek>    kilitlenme anında Kaynak Tahsis Grafiğini <önek>_N.dot dosyasına yaz\n"
        "  -r <dosya>   sonuçları CSV dosyasına ekle\n"
        "  -s <ms>      periyodik durum raporu aralığı (varsayılan 5000, 0: kapalı)\n"
        "  -t <sn>      yapılandırmadaki t değerini geçersiz kıl\n"
        "  -h           bu yardım\n", prog);
}

/* Tampon ve iş parçacığı yapılarını yapılandırmaya göre kurar */
static void setup_system(system_t *s)
{
    config_t *c = &s->cfg;

    s->n_buffers = c->n_buffers;
    for (int b = 0; b < c->n_buffers; b++)
        if (buf_init(&s->buffers[b], b, c->buffers[b].name, c->buffers[b].capacity) != 0)
            die("%s tamponu oluşturulamadı", c->buffers[b].name);

    s->n_threads = c->n_threads;
    for (int i = 0; i < c->n_threads; i++) {
        thread_ctx_t        *t  = &s->threads[i];
        const thread_spec_t *sp = &c->threads[i];
        memset(t, 0, sizeof(*t));
        t->idx       = i;
        snprintf(t->name, NAME_LEN, "%s", sp->name);
        t->role      = sp->role;
        t->in_buf    = sp->in_buf;
        t->out_buf   = sp->out_buf;
        t->period_ms = sp->period_ms;
        t->rng       = c->seed + 7919u * (unsigned)(i + 1);
        t->sys       = s;
        atomic_init(&t->state, TS_INIT);
        atomic_init(&t->wait_buf, -1);
        atomic_init(&t->held_mask, 0);
        atomic_init(&t->progress, 0);
        atomic_init(&t->abort_req, 0);

        /* Dedektörün "kim çözebilir" sorusu için tampon ilişkileri */
        if (t->out_buf >= 0) {
            buffer_t *b = &s->buffers[t->out_buf];
            b->adders[b->n_adders++] = i;
        }
        if (t->in_buf >= 0) {
            buffer_t *b = &s->buffers[t->in_buf];
            b->removers[b->n_removers++] = i;
        }
    }
}

int main(int argc, char **argv)
{
    const char *cfg_path = NULL, *log_path = NULL, *csv_path = NULL, *dot = NULL;
    log_level_t console = LOG_TRACE;
    int status_ms = 5000, dur_override = 0, opt;

    while ((opt = getopt(argc, argv, "c:o:qig:r:s:t:h")) != -1) {
        switch (opt) {
        case 'c': cfg_path = optarg; break;
        case 'o': log_path = optarg; break;
        case 'q': console = LOG_NOTICE; break;
        case 'i': console = LOG_INFO; break;
        case 'g': dot = optarg; break;
        case 'r': csv_path = optarg; break;
        case 's': status_ms = atoi(optarg); break;
        case 't': dur_override = atoi(optarg); break;
        case 'h': usage(argv[0]); return 0;
        default:  usage(argv[0]); return 1;
        }
    }
    if (!cfg_path && optind < argc) cfg_path = argv[optind];
    if (!cfg_path) { usage(argv[0]); return 1; }

    system_t *s = &g_sys;

    /* --- 1) Yapılandırma --- */
    if (config_load(cfg_path, &s->cfg) != 0)
        return 1;
    if (dur_override > 0) s->cfg.duration_s = dur_override;

    FILE *logf = NULL;
    if (log_path && !(logf = fopen(log_path, "w")))
        die("log dosyası açılamadı: %s", log_path);
    if (logf) setvbuf(logf, NULL, _IOFBF, 1 << 20);   /* büyük tampon: hızlı yazım */

    time_init();
    log_init(logf, console);
    config_print(&s->cfg);

    /* --- 2) Sistem kurulumu --- */
    setup_system(s);
    s->dot_prefix = dot;
    s->status_ms  = status_ms;
    atomic_init(&s->stop, 0);
    atomic_init(&s->next_item_id, 0);

    signal(SIGINT, on_sigint);

    /* --- 3) İş parçacıklarını başlat --- */
    s->start_ms = now_ms();
    log_msg(LOG_NOTICE, "Simülasyon başladı: %d iş parçacığı, %d sn",
            s->n_threads, s->cfg.duration_s);

    for (int i = 0; i < s->n_threads; i++) {
        thread_ctx_t *t = &s->threads[i];
        void *(*fn)(void *) = (t->role == ROLE_PRODUCER) ? producer_main : consumer_main;
        if (pthread_create(&t->tid, NULL, fn, t) != 0)
            die("%s iş parçacığı oluşturulamadı", t->name);
    }
    pthread_t det;
    if (pthread_create(&det, NULL, detector_main, s) != 0)
        die("dedektör iş parçacığı oluşturulamadı");

    /* --- 4) Süre dolana kadar bekle --- */
    double end_at = s->start_ms + s->cfg.duration_s * 1000.0;
    while (now_ms() < end_at && !g_interrupted)
        sleep_ms(50);
    if (g_interrupted) log_msg(LOG_NOTICE, "Kullanıcı tarafından durduruldu (Ctrl+C)");

    /* --- 5) Sonlandır --- */
    s->end_ms = now_ms();                       /* ölçüm penceresi burada biter */
    atomic_store(&s->stop, 1);
    log_msg(LOG_NOTICE, "Süre doldu, iş parçacıkları durduruluyor...");
    for (int b = 0; b < s->n_buffers; b++)      /* bekleyenleri uyandır */
        buf_wake_all(&s->buffers[b]);

    for (int i = 0; i < s->n_threads; i++)
        pthread_join(s->threads[i].tid, NULL);
    pthread_join(det, NULL);
    log_msg(LOG_NOTICE, "Tüm iş parçacıkları sonlandı");

    /* --- 6) Rapor --- */
    metrics_report(s, cfg_path, csv_path);

    for (int b = 0; b < s->n_buffers; b++)
        buf_destroy(&s->buffers[b]);
    log_close();
    return 0;
}
