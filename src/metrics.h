// metrics.h - Performans olcumlerini hesaplar ve raporlar
//
// Olculen metrikler (odevde istenenler):
//   - Verim (throughput): saniyede tuketilen / uretilen oge sayisi
//   - Ortalama bekleme sureleri: ogenin tamponda bekleme suresi,
//     kilit bekleme suresi, dolu/bos tampon bekleme suresi
//   - Thread bloke olma sureleri ve calisma suresine orani (%)
//   - Kilitlenme sikligi (toplam ve dakika basina)
//   - CPU kullanimi (istege bagli)
#ifndef METRICS_H
#define METRICS_H

#include "system.h"

// Tum threadler bittikten sonra cagrilir. Ozet tabloyu ekrana yazar;
// csv_path NULL degilse sonuclari CSV dosyasina bir satir olarak ekler.
void metrics_report(system_t *s, const char *config_path, const char *csv_path);

#endif
