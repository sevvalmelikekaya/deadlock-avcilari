// config.h - Yapilandirma dosyasi yapilari ve okuma fonksiyonlari
//
// Desteklenen satirlar (bosluklar ve // sonrasi yorumlar yok sayilir):
//   A[22]     -> 22 kapasiteli A tamponu
//   t:20      -> calisma suresi 20 saniye
//   P1>A      -> P1 ureticisi A tamponuna uretir
//   A>C1      -> C1 tuketicisi A tamponundan tuketir
//   B>C3>A    -> C3, B'den tuketir ve A'ya uretir (donusturucu)
//   P1:2      -> P1 her 2 ms'de bir uretir
//   C1:2      -> C1 her oge icin 2 ms hesaplama yapar
//
// Deneyler icin ekledigimiz istege bagli secenekler:
//   mode:safe     -> (varsayilan) donusturuculer ayni anda tek kilit tutar
//   mode:nested   -> giris kilidi tutulurken cikis kilidi istenir (zit sira, kilitlenme olur)
//   mode:ordered  -> iki kilit hep ayni sirada alinir (kilitlenme onlenir)
//   hold:1        -> iki kilit arasinda bekleme (ms), kilitlenme ihtimalini artirir
//   recover:on/off-> kilitlenmede kurban secip coz / sadece raporla
//   seed:42       -> rastgele sayi baslangic degeri
#ifndef CONFIG_H
#define CONFIG_H

#define MAX_BUFFERS   16   // en fazla tampon sayisi
#define MAX_THREADS   64   // en fazla thread sayisi
#define NAME_LEN      16   // tampon / thread adi uzunlugu

typedef enum {
    ROLE_PRODUCER = 0,  // sadece uretici
    ROLE_CONSUMER = 1   // tuketici (out_buf >= 0 ise donusturucu)
} role_t;

// Bir tamponun ayarlari
typedef struct {
    char name[NAME_LEN];
    int  capacity;
} buffer_spec_t;

// Bir thread'in ayarlari
typedef struct {
    char   name[NAME_LEN];
    role_t role;
    int    in_buf;      // giris tampon indeksi (-1 ise yok)
    int    out_buf;     // cikis tampon indeksi (-1 ise yok)
    int    period_ms;   // uretim/tuketim suresi (ms)
    int    line;        // hata mesajlari icin satir no
} thread_spec_t;

// Dosyadan okunan tum ayarlar
typedef struct {
    buffer_spec_t buffers[MAX_BUFFERS];
    int           n_buffers;
    thread_spec_t threads[MAX_THREADS];
    int           n_threads;
    int           duration_s;  // t degeri (sn)
    int           nested;      // 1: ic ice kilit modu (nested veya ordered)
    int           ordered;     // 1: kilitleri sabit sirada al
    int           hold_ms;     // nested modda iki kilit arasi bekleme
    int           recover;     // 1: kilitlenmede kurban secip coz
    unsigned      seed;        // rastgele sayi baslangic degeri
} config_t;

// Dosyayi okuyup cfg yapisini doldurur (0: basarili, -1: hata)
int  config_load(const char *path, config_t *cfg);

// Okunan ayarlari ekrana / loga okunakli sekilde yazar
void config_print(const config_t *cfg);

#endif
