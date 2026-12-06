/*
 * config.h
 * ---------------------------------------------------------------------------
 * Yapılandırma dosyası ayrıştırıcısı (configuration parser).
 *
 * Desteklenen satır biçimleri (boşluklar yok sayılır, "//" veya "#"
 * sonrası yorumdur):
 *
 *   A[22]        -> A adlı, 22 kapasiteli paylaşılan tampon
 *   t:20         -> çalışma süresi 20 saniye
 *   P1>A         -> P1 üreticisi A tamponuna üretir
 *   A>C1         -> C1 tüketicisi A tamponundan tüketir
 *   B>C3>A       -> C3, B'den tüketir, işler ve A'ya üretir (dönüştürücü)
 *   P1:2         -> P1 her 2 ms'de bir üretir
 *   C1:2         -> C1 her öğe için 2 ms hesaplama yapar
 *
 * Projeye özgü EK seçenekler (ödevdeki biçimle çakışmaz, isteğe bağlıdır):
 *
 *   mode:safe    -> (varsayılan) dönüştürücüler kilitleri İÇ İÇE almaz
 *   mode:nested  -> dönüştürücüler kaynak tamponun kilidini tutarken hedef
 *                   tamponun kilidini ister (atomik aktarım). Zıt yönlü
 *                   dönüştürücüler kilitleri ZIT SIRADA alır -> kilitlenme
 *   mode:ordered -> dönüştürücüler iki kilidi de alır ama HER ZAMAN aynı
 *                   global sırada (tampon tanım sırasına göre). Döngüsel
 *                   bekleme imkansızdır (kilitlenme ÖNLEME yöntemi).
 *   hold:1       -> nested/ordered modda iki kilit arasında bekleme (ms); kilitlenme
 *                   olasılığını yapay olarak artırır
 *   recover:on   -> (varsayılan) kilitlenme bulununca kurban seçip çöz
 *   recover:off  -> yalnızca tespit et ve raporla, çözme
 *   seed:42      -> rastgele sayı üreteci tohumu
 * ---------------------------------------------------------------------------
 */
#ifndef CONFIG_H
#define CONFIG_H

#define MAX_BUFFERS   16      /* en fazla tampon sayısı                 */
#define MAX_THREADS   64      /* en fazla iş parçacığı sayısı           */
#define NAME_LEN      16      /* tampon / iş parçacığı adı uzunluğu     */

/* İş parçacığının rolü */
typedef enum {
    ROLE_PRODUCER = 0,        /* yalnızca üretir                          */
    ROLE_CONSUMER = 1         /* tüketir (çıkışı varsa dönüştürücüdür)    */
} role_t;

/* Bir tamponun yapılandırması */
typedef struct {
    char name[NAME_LEN];
    int  capacity;
} buffer_spec_t;

/* Bir iş parçacığının yapılandırması */
typedef struct {
    char   name[NAME_LEN];
    role_t role;
    int    in_buf;            /* tükettiği tamponun indeksi (-1: yok)     */
    int    out_buf;           /* ürettiği tamponun indeksi  (-1: yok)     */
    int    period_ms;         /* üretim aralığı / tüketim süresi (ms)     */
    int    line;              /* ilk geçtiği satır (hata mesajları için)  */
} thread_spec_t;

/* Tüm yapılandırma */
typedef struct {
    buffer_spec_t buffers[MAX_BUFFERS];
    int           n_buffers;
    thread_spec_t threads[MAX_THREADS];
    int           n_threads;
    int           duration_s;   /* t değeri (saniye)                        */
    int           nested;       /* 1: iç içe kilit (mode:nested / ordered)  */
    int           ordered;      /* 1: iç içe ama sabit sıralı (mode:ordered)*/
    int           hold_ms;      /* nested modda kilitler arası bekleme      */
    int           recover;      /* 1: kilitlenmeyi çöz, 0: sadece raporla   */
    unsigned      seed;         /* rastgele sayı tohumu                     */
} config_t;

/* Dosyayı okuyup cfg yapısını doldurur.
 * Başarıda 0, hata durumunda -1 döner (hata mesajı stderr'e yazılır). */
int  config_load(const char *path, config_t *cfg);

/* Okunan yapılandırmayı loga okunabilir biçimde yazar. */
void config_print(const config_t *cfg);

#endif /* CONFIG_H */
