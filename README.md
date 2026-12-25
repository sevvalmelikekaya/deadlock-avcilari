# Çoklu İş Parçacıklı Üretici-Tüketici Sistemi ve Kilitlenme Dedektörü

Sakarya Üniversitesi Bilgisayar Mühendisliği - İşletim Sistemleri Dersi Projesi (2026-2027 Güz)

Grup: Deadlock Avcıları
Depo: https://github.com/sevvalmelikekaya/deadlock-avcilari

## Proje Hakkında

Bu proje, paylaşılan sınırlı tamponlar (bounded buffer) üzerinde eşzamanlı çalışan üretici ve tüketici iş parçacıklarını C dili ve `pthread` kütüphanesi ile gerçekleştirir. Arka planda çalışan dedektör iş parçacığı kilitlenmeleri (deadlock) tespit eder, bekleme grafiği üzerinden raporlar ve kurtarma açıksa bir kurban seçerek sistemi tekrar ilerletir.

## Derleme ve Çalıştırma

```bash
make
make run        # ornek.cfg ile 20 sn calistirir
make deneyler   # tum deneyleri calistirip results/ altina kaydeder
make clean
```

Manuel çalıştırma örneği:

```bash
./bin/uretici_tuketici -c config/deney3_kilitlenme.cfg -q -g results/rag
```

Komut satırı seçenekleri:
- `-c <dosya>`: yapılandırma dosyası (zorunlu)
- `-o <dosya>`: tüm olayların yazılacağı log dosyası
- `-q`: konsolda sadece durum, kilitlenme ve özet satırları
- `-i`: konsolda üretim ve tüketim olaylarını gösterir
- `-g <önek>`: kilitlenme anında kaynak tahsis grafiğini `<önek>_N.dot` olarak yazar
- `-r <dosya>`: performans özetini CSV dosyasına ekler
- `-s <ms>`: durum raporu aralığı (varsayılan 5000 ms, 0 kapatır)
- `-t <sn>`: yapılandırma dosyasındaki `t` süresini geçersiz kılar

Oluşan `.dot` dosyaları Graphviz ile görselleştirilebilir: `dot -Tpng results/rag_1.dot -o rag.png`

## Yapılandırma Dosyası Biçimi

```
A[22]
B[12]
t:20
P1>A
A>C1
B>C3>A
P1:2
C1:2
C3:2
```

Ek isteğe bağlı ayarlar:
- `mode:safe` (varsayılan): dönüştürücüler aynı anda tek kilit tutar, kilitlenme oluşmaz.
- `mode:nested`: dönüştürücüler giriş kilidini bırakmadan çıkış kilidini ister (zıt sırada kilitlenme üretmek için).
- `mode:ordered`: kilitler hep aynı tampon sırasıyla alınır ve iki kilit tutulurken koşul beklemesi yapılmaz.
- `hold:<ms>`: nested/ordered modda iki kilit arasındaki bekleme süresi.
- `recover:on|off`: kilitlenme bulununca kurban seçilip çözülsün mü (varsayılan `on`).
- `seed:<n>`: rastgele sayı başlangıcı.

## Klasör Yapısı

- `Makefile` ve `README.md`
- `src/`: `main.c`, `config.c/h`, `system.h`, `buffer.c/h`, `producer.c`, `consumer.c`, `worker.c/h`, `deadlock.c/h`, `metrics.c/h`
- `src/common/`: `utils.c`, `utils.h`
- `config/`: ödev örneği (`ornek.cfg`) ve deney yapılandırmaları (`deney1`..`deney5b`)
- `scripts/deneyler.sh`: deney çalıştırma betiği
- `results/`: konsol çıktıları, sıkıştırılmış loglar, `.dot` dosyaları ve `ozet.csv`
- `docs/REPORT.pdf`: teknik rapor
