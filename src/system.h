/*
 * system.h - Tampon, is parcacigi ve genel sistem veri yapilari.
 * Dedektor kilit almadan durum okuyabilsin diye ortak durum alanlari
 * C11 _Atomic olarak tanimlandi.
 *
 * Neden _Atomic?
 *   Kilitlenme dedektoru ayri bir thread'dir ve diger threadlerin o an ne
 *   yaptigini (durum, bekledigi tampon, tuttugu kilitler) okur. Bunu okurken
 *   tampon kilitlerini ALMAMALIDIR, cunku kilitlenme aninda o kilitler zaten
 *   tutuluyordur ve dedektor de kilitlenirdi. Atomik degiskenler kilit
 *   almadan guvenle okunabilir.
 */
#ifndef SYSTEM_H
#define SYSTEM_H

#include <pthread.h>
#include <stdatomic.h>

#include "config.h"

/* Tampona konan oge */
typedef struct {
    unsigned long id;           /* sistem genelinde benzersiz oge numarasi */
    int           value;        /* tasinan tamsayi deger */
    int           creator;      /* ogeyi olusturan thread'in indeksi */
    double        t_created;  /* tampona girdigi an (ms) */
} item_t;

/* Thread'in o anki durumu. Dedektor bu bilgiye bakarak kimin
 * calistigini, kimin neyi bekledigini anlar. */
typedef enum {
    TS_INIT = 0,          /* henuz baslamadi */
    TS_RUNNING,           /* calisiyor */
    TS_SLEEPING,          /* sleep ile uretim/hesaplama simulasyonu yapiyor */
    TS_WAIT_LOCK,         /* bir tamponun kilidini bekliyor (bloke) */
    TS_WAIT_NOT_FULL,     /* tampon dolu, yer acilmasini bekliyor */
    TS_WAIT_NOT_EMPTY,    /* tampon bos, veri gelmesini bekliyor */
    TS_DONE               /* sonlandi */
} tstate_t;

/* Dairesel sinirli tampon */
typedef struct {
    char   name[NAME_LEN];
    int    idx;                 /* tampon dizisindeki sirasi */
    int    capacity;            /* en fazla kac oge tutabilir */

    /* Dairesel kuyruk: head okunacak, tail yazilacak konum.
     * Bu alanlar sadece mutex tutulurken degistirilir. */
    item_t *slots;
    int     head, tail;
    _Atomic int count;          /* doluluk (dedektor kilitsiz okuyabilsin) */

    /* Senkronizasyon araclari */
    pthread_mutex_t mutex;      /* karsilikli dislama (ayni anda tek thread) */
    pthread_cond_t  not_full;   /* "yer acildi" sinyali, ureticiler bekler */
    pthread_cond_t  not_empty;  /* "veri geldi" sinyali, tuketiciler bekler */

    _Atomic int owner;  /* kilidi tutan thread indeksi, yoksa -1 */

    /* Bu tampona ekleyen ve bu tampondan cikaran thread'ler.
     * Dedektor "bu beklemeyi kim cozebilir?" sorusunu bunlarla cevaplar. */
    int adders[MAX_THREADS];   int n_adders;
    int removers[MAX_THREADS]; int n_removers;

    /* Istatistikler */
    unsigned long total_in, total_out;   /* toplam giren / cikan oge */
    int           max_count;             /* gorulen en yuksek doluluk */
    _Atomic unsigned long contention;    /* kilit cekismesi sayisi */
    double        occ_sum;               /* ortalama doluluk icin toplam */
    unsigned long occ_samples;           /* ortalama doluluk icin ornek sayisi */
} buffer_t;

/* Her thread kendi istatistiklerini yazar, sonunda main/metrics okur.
 * Her alana sadece sahibi olan thread yazdigi icin kilit gerekmez. */
typedef struct {
    unsigned long produced;        /* tampona eklenen oge sayisi */
    unsigned long consumed;        /* tampondan alinan oge sayisi */
    unsigned long aborted;         /* kurban secilip geri alinan islem sayisi */
    unsigned long dropped;         /* kurtarma sirasinda kaybolan oge sayisi */
    unsigned long lock_acq;        /* toplam kilit alma sayisi */
    unsigned long lock_contended;  /* beklemek zorunda kalinan kilit alma sayisi */
    unsigned long cond_waits;      /* dolu/bos yuzunden bekleme sayisi */
    double        lock_wait_ms;    /* kilit icin bekleyerek gecen sure */
    double        cond_wait_ms;    /* dolu/bos tampon icin bekleyerek gecen sure */
    double        latency_sum_ms;  /* alinan ogelerin tamponda bekleme toplami */
    unsigned long latency_n;       /* gecikme olculen oge sayisi */
    double        cpu_ms;          /* thread'in harcadigi CPU zamani */
} thread_stats_t;

struct system;

/* Her thread'e ait bilgiler (thread context) */
typedef struct {
    int       idx;              /* thread dizisindeki sirasi */
    char      name[NAME_LEN];   /* P1, C3 gibi */
    role_t    role;             /* uretici mi tuketici mi */
    int       in_buf, out_buf;  /* giris / cikis tampon indeksi (-1: yok) */
    int       period_ms;        /* uretim araligi / tuketim suresi */
    pthread_t tid;
    unsigned  rng;              /* rand_r icin rastgele sayi durumu */

    /* Dedektorun okudugu alanlar */
    _Atomic int           state;      /* tstate_t degeri */
    _Atomic int           wait_buf;   /* bekledigi tamponun indeksi */
    _Atomic unsigned      held_mask;  /* tutulan tampon kilitlerinin bit maskesi */
    _Atomic unsigned long progress;   /* her ilerlemede artan sayac */
    _Atomic int           abort_req;  /* kurban secildiyse 1 olur */

    thread_stats_t st;
    struct system *sys;               /* tum sisteme erisim */
} thread_ctx_t;

/* Kilitlenme istatistikleri (sadece dedektor yazar) */
typedef struct {
    int    count;                 /* tespit edilen kilitlenme sayisi */
    double first_seen_ms[1024];   /* her olayin ilk goruldugu an */
    double detected_ms[1024];     /* dogrulanip raporlandigi an */
    double resolved_ms[1024];     /* cozuldugu an (-1: cozulmedi) */
    int    sizes[1024];           /* olaya karisan thread sayisi */
} deadlock_stats_t;

/* Tum sistem tek bir yapida */
typedef struct system {
    config_t      cfg;
    buffer_t      buffers[MAX_BUFFERS];
    int           n_buffers;
    thread_ctx_t  threads[MAX_THREADS];
    int           n_threads;

    _Atomic int           stop;           /* 1 olunca herkes cikar */
    _Atomic unsigned long next_item_id;   /* sonraki oge numarasi */
    double        start_ms, end_ms;       /* olcum penceresi */

    deadlock_stats_t dl;
    const char      *dot_prefix;          /* NULL degilse .dot grafigi yazilir */
    int              status_ms;           /* periyodik durum raporu araligi */
} system_t;

/* Durum adini metin olarak dondurur (loglar icin) */
const char *state_name(int s);

#endif
