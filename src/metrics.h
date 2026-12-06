/*
 * metrics.h
 * ---------------------------------------------------------------------------
 * Performans metriklerinin hesaplanması ve raporlanması.
 *
 * Ölçülen metrikler:
 *   - Verim (throughput)           : saniyede tüketilen / üretilen öğe
 *   - Ortalama bekleme süreleri    : öğenin tamponda bekleme süresi,
 *                                    kilit bekleme, dolu/boş bekleme
 *   - İş parçacığı bloke süreleri  : toplam ve çalışma süresine oranı (%)
 *   - Kilitlenme sıklığı           : toplam ve dakika başına
 *   - CPU kullanımı                : getrusage + iş parçacığı CPU saatleri
 * ---------------------------------------------------------------------------
 */
#ifndef METRICS_H
#define METRICS_H

#include "system.h"

/* Özet tabloyu yazar. csv_path NULL değilse sonuçları CSV dosyasına
 * bir satır olarak ekler (deney karşılaştırmaları için). */
void metrics_report(system_t *s, const char *config_path, const char *csv_path);

#endif /* METRICS_H */
