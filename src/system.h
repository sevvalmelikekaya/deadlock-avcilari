/*
 * system.h
 * ---------------------------------------------------------------------------
 * Çalışma zamanında paylaşılan temel veri yapıları:
 *   - item_t        : tampona konan öğe
 *   - buffer_t      : sınırlı (bounded) dairesel tampon + kilidi
 *   - thread_ctx_t  : her iş parçacığının durumu ve istatistikleri
 *   - system_t      : tüm sistemin tek bir yapıda toplanmış hali
 *
 * Neden _Atomic alanlar var?
 *   Kilitlenme dedektörü ayrı bir iş parçacığıdır ve diğer iş parçacıklarının
 *   "şu an ne yaptığını" (durum, beklenen kaynak, tutulan kilitler) okur.
 *   Bu alanları okumak için tampon kilitlerini ALMAMALIDIR; çünkü kilitlenme
 *   anında o kilitler zaten tutuluyordur ve dedektör de kilitlenirdi.
 *   Bu nedenle dedektörün okuduğu alanlar C11 atomik değişkenleridir.
 * ---------------------------------------------------------------------------
 */
#ifndef SYSTEM_H
#define SYSTEM_H

#include <pthread.h>
#include <stdatomic.h>

#include "config.h"

/* ---------- öğe ---------- */
typedef struct {
    unsigned long id;          /* sistem genelinde benzersiz öğe numarası    */
    int           value;       /* taşınan tamsayı değeri                      */
    int           creator;     /* öğeyi oluşturan iş parçacığının indeksi    */
    double        t_created;   /* tampona girmeye hazır olduğu an (ms)       */
} item_t;

/* ---------- iş parçacığı durumu (dedektörün gördüğü) ---------- */
typedef enum {
    TS_INIT = 0,               /* henüz başlamadı                            */
    TS_RUNNING,                /* çalışıyor (kritik bölgede veya arada)       */
    TS_SLEEPING,               /* sleep ile üretim/hesaplama simülasyonu     */
    TS_WAIT_LOCK,              /* bir tamponun kilidini bekliyor (bloke)     */
    TS_WAIT_NOT_FULL,          /* tampon dolu, yer açılmasını bekliyor       */
    TS_WAIT_NOT_EMPTY,         /* tampon boş, veri gelmesini bekliyor        */
    TS_DONE                    /* sonlandı                                   */
} tstate_t;

/* ---------- sınırlı tampon ---------- */
typedef struct {
    char   name[NAME_LEN];
    int    idx;                /* tampon dizisindeki indeksi                 */
    int    capacity;

    /* Dairesel kuyruk: head -> okunacak, tail -> yazılacak konum.
     * Bu alanlar yalnızca 'mutex' tutulurken değiştirilir. */
    item_t *slots;
    int     head, tail;
    _Atomic int count;         /* doluluk (dedektör kilitsiz okuyabilsin)    */

    /* Senkronizasyon araçları */
    pthread_mutex_t mutex;     /* karşılıklı dışlama (mutual exclusion)      */
    pthread_cond_t  not_full;  /* "yer açıldı" sinyali  (üreticiler bekler)  */
    pthread_cond_t  not_empty; /* "veri geldi" sinyali  (tüketiciler bekler) */

    /* Kilit sahipliği bilgisi (Kaynak Tahsis Grafiği için) */
    _Atomic int owner;         /* kilidi tutan iş parçacığı indeksi, -1: boş */

    /* Bu tampona ekleyen / bu tampondan çıkaran iş parçacıkları.
     * Dedektör "bu bekleyişi kim çözebilir?" sorusunu bunlarla yanıtlar. */
    int adders[MAX_THREADS];   int n_adders;
    int removers[MAX_THREADS]; int n_removers;

    /* İstatistikler */
    unsigned long total_in, total_out;          /* mutex altında güncellenir  */
    int           max_count;
    _Atomic unsigned long contention;           /* kilit çekişmesi sayısı     */
    double        occ_sum;                      /* dedektör örneklemesi       */
    unsigned long occ_samples;
} buffer_t;

/* ---------- iş parçacığı istatistikleri ----------
 * Her alan yalnızca sahibi olan iş parçacığı tarafından yazılır,
 * özet ise tüm iş parçacıkları bittikten sonra okunur -> kilide gerek yok. */
typedef struct {
    unsigned long produced;        /* tampona eklenen öğe sayısı              */
    unsigned long consumed;        /* tampondan alınan öğe sayısı             */
    unsigned long aborted;         /* kurban seçilip geri alınan işlem sayısı */
    unsigned long dropped;         /* kurtarma sırasında kaybolan öğe sayısı  */
    unsigned long lock_acq;        /* toplam kilit edinimi                    */
    unsigned long lock_contended;  /* beklemeli (çekişmeli) kilit edinimi     */
    unsigned long cond_waits;      /* dolu/boş nedeniyle bekleme sayısı       */
    double        lock_wait_ms;    /* kilit için bekleyerek geçen süre        */
    double        cond_wait_ms;    /* dolu/boş için bekleyerek geçen süre     */
    double        latency_sum_ms;  /* aldığı öğelerin tamponda bekleme toplamı */
    unsigned long latency_n;
    double        cpu_ms;          /* iş parçacığının CPU zamanı              */
} thread_stats_t;

struct system;

/* ---------- iş parçacığı bağlamı ---------- */
typedef struct {
    int     idx;
    char    name[NAME_LEN];
    role_t  role;
    int     in_buf, out_buf;       /* tampon indeksleri (-1: yok)             */
    int     period_ms;
    pthread_t tid;
    unsigned  rng;                 /* rand_r durumu                            */

    /* Dedektörün okuduğu canlı durum */
    _Atomic int           state;       /* tstate_t                             */
    _Atomic int           wait_buf;    /* beklenen tamponun indeksi            */
    _Atomic unsigned      held_mask;   /* tutulan kilitler (bit i = tampon i)  */
    _Atomic unsigned long progress;    /* her ilerlemede artan sayaç           */
    _Atomic int           abort_req;   /* dedektör: "işlemini geri al"         */

    thread_stats_t st;
    struct system *sys;
} thread_ctx_t;

/* ---------- kilitlenme istatistikleri ---------- */
typedef struct {
    int    count;                  /* tespit edilen kilitlenme sayısı          */
    double first_seen_ms[1024];    /* her olayın ilk görüldüğü an              */
    double detected_ms[1024];      /* doğrulandığı (raporlandığı) an           */
    double resolved_ms[1024];      /* çözüldüğü an (-1: çözülmedi)             */
    int    sizes[1024];            /* olaya dahil iş parçacığı sayısı           */
} deadlock_stats_t;

/* ---------- tüm sistem ---------- */
typedef struct system {
    config_t      cfg;
    buffer_t      buffers[MAX_BUFFERS];
    int           n_buffers;
    thread_ctx_t  threads[MAX_THREADS];
    int           n_threads;

    _Atomic int           stop;        /* 1 olunca herkes çıkış yapar          */
    _Atomic unsigned long next_item_id;
    double        start_ms, end_ms;    /* ölçüm penceresi                       */

    deadlock_stats_t dl;               /* yalnızca dedektör yazar              */
    const char      *dot_prefix;       /* NULL değilse kilitlenme grafiği .dot */
    int              status_ms;        /* periyodik durum raporu aralığı       */
} system_t;

/* Durum adını Türkçe metin olarak döndürür (loglar için). */
const char *state_name(int s);

#endif /* SYSTEM_H */
