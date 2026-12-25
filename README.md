# Çoklu İş Parçacıklı Üretici–Tüketici Sistemi ve Kilitlenme Dedektörü

**Grup:** Deadlock Avcıları  
**GitHub deposu:** https://github.com/sevvalmelikekaya/deadlock-avcilari
Sakarya Üniversitesi – Bilgisayar Mühendisliği – İşletim Sistemleri Dersi Projesi (2026–2027 Güz)

Bu projede, üretici ve tüketici iş parçacıkları paylaşılan sınırlı tamponlar (bounded buffer) üzerinde eşzamanlı çalışır. Senkronizasyon POSIX **mutex** ve **koşul değişkenleri** ile yapılır. Ayrı bir **dedektör** iş parçacığı kilitlenmeleri (deadlock) çalışma anında tespit eder, Bekleme Grafiği ve Kaynak Tahsis Grafiği üzerinden raporlar ve isteğe bağlı olarak kurban seçip kilitlenmeyi çözer.

## Derleme ve Çalıştırma

```bash
make                                   # bin/uretici_tuketici oluşturulur
make run                               # ödevdeki örnek yapılandırma (20 sn)
make deneyler                          # tüm deneyler (60'ar sn), çıktılar results/
./bin/uretici_tuketici -c config/deney3_kilitlenme.cfg -q -g results/rag
```

| Seçenek | Açıklama |
|---|---|
| `-c <dosya>` | yapılandırma dosyası (zorunlu) |
| `-o <dosya>` | tüm olayların (kilit al/bırak, üret/tüket, kilitlenme) yazıldığı log |
| `-q` | konsolda yalnızca durum, kilitlenme ve özet |
| `-i` | konsolda üretim/tüketim olayları (kilit olayları gizli) |
| `-g <önek>` | kilitlenme anındaki Kaynak Tahsis Grafiği → `<önek>_N.dot` |
| `-r <dosya>` | metrikleri CSV dosyasına ekle |
| `-s <ms>` | periyodik durum raporu aralığı (varsayılan 5000, 0 = kapalı) |
| `-t <sn>` | yapılandırmadaki `t` değerini geçersiz kıl |

`.dot` dosyaları `dot -Tpng results/rag_1.dot -o rag.png` ile resme dönüştürülebilir.

## Yapılandırma Dosyası

Ödevde verilen biçim aynen desteklenir (`//` veya `#` sonrası yorumdur):

```
A[22]        // A tamponu, 22 kapasite
t:20         // 20 sn çalış
P1>A         // P1, A'ya üretir
A>C1         // C1, A'dan tüketir
B>C3>A       // C3, B'den tüketir, işler, A'ya üretir
P1:2         // P1 her 2 ms'de üretir
C1:2         // C1 her öğe için 2 ms hesaplama yapar
```

İsteğe bağlı ek seçenekler: `mode:safe|nested|ordered`, `hold:<ms>`, `recover:on|off`, `seed:<n>`.

| Mod | Dönüştürücülerin (X>Cn>Y) kilit davranışı |
|---|---|
| `safe` (varsayılan) | Aynı anda tek kilit tutulur; kilitlenme olmaz. |
| `nested` | Giriş kilidi tutulurken çıkış kilidi istenir; zıt yönlü dönüştürücüler kilitleri **zıt sırada** alır, bu da kilitlenme üretir (Deney 3). |
| `ordered` | İki kilit her zaman aynı global sırada alınır ve iki kilit tutulurken koşul beklemesi yapılmaz; kilitlenme **önlenir**. |

## Dizin Yapısı

```
├── Makefile
├── README.md
├── config/            ödev örneği + deney yapılandırmaları
├── scripts/deneyler.sh
├── src/
│   ├── main.c         akış: yapılandırma → iş parçacıkları → süre → özet
│   ├── config.c/h     yapılandırma dosyası ayrıştırıcısı
│   ├── system.h       ortak veri yapıları
│   ├── buffer.c/h     sınırlı tampon, izlenen kilit, koşul beklemeleri
│   ├── producer.c     üretici iş parçacığı
│   ├── consumer.c     tüketici / dönüştürücü iş parçacığı (safe/nested/ordered)
│   ├── worker.c/h     iş parçacıklarının ortak yardımcıları
│   ├── deadlock.c/h   kilitlenme dedektörü (indirgeme, WFG, DFS, kurtarma)
│   ├── metrics.c/h    performans metrikleri ve CSV
│   └── common/
│       ├── utils.c
│       └── utils.h    zaman, sleep, iş parçacığı güvenli loglama
├── results/           deney çıktıları: *_konsol.txt (terminal), *.log.gz (tüm olaylar), *.dot, ozet.csv
└── docs/REPORT.pdf    teknik rapor
```

## Deneyler

| Yapılandırma | Açıklama |
|---|---|
| `deney1_dusuk_yuk` | 2 üretici, 2 tüketici (10 ms), A[6] |
| `deney2_yuksek_yuk` | 10 üretici, 10 tüketici (10 ms), A[20] |
| `deney3_kilitlenme` | 4 üretici, 5 tüketici, A[5], B[5], `mode:nested`: zıt sıralı kilitler |
| `deney3b_kurtarmasiz` | Deney 3, `recover:off` (10 sn): kalıcı kilitlenme gösterimi |
| `deney3c_sirali` | Deney 3, `mode:ordered`: kilitlenme önleme |
| `deney3d_guvenli` | Deney 3, `mode:safe`: iç içe kilit yok |
| `deney4_darbogaz` | 4 üretici (50 ms), 10 tüketici (10 ms), A[5] |
| `deney5_dongusel` | 2 üretici (100 ms), 10 tüketici, A↔B döngüsel bağımlılık |
| `deney5b_dongusel_nested` | Deney 5, `mode:nested` |
## Grup Üyeleri:
| Ad Soyad | Öğrenci No | 
|---|---|
| Fatıma Çakır | B241210089 |
| Beyza Kılınç | B241210381 |
| Şevval Melike Kaya | B241210087 |

