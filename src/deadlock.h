/*
 * deadlock.h
 * ---------------------------------------------------------------------------
 * Kilitlenme (deadlock) tespit ve izleme modülü.
 *
 * Ayrı bir "dedektör" iş parçacığı olarak çalışır ve her DETECT_PERIOD_MS
 * milisaniyede bir:
 *   1) Tüm iş parçacıklarının durumunun ve tüm kilitlerin sahiplerinin
 *      anlık görüntüsünü (snapshot) alır.
 *   2) Grafik indirgeme (graph reduction) algoritmasıyla "hiçbir zaman
 *      ilerleyemeyecek" iş parçacıklarını bulur.
 *   3) Bu kümede Bekleme Grafiği (wait-for graph) üzerinde DFS ile
 *      döngüsel bekleme (circular wait) arar.
 *   4) Durum iki ardışık görüntüde değişmemişse kilitlenmeyi DOĞRULAR,
 *      kullanıcıya gösterir, isteğe bağlı olarak Kaynak Tahsis Grafiğini
 *      .dot dosyasına yazar ve (recover:on ise) bir kurban seçip çözer.
 *   5) Periyodik olarak bloke iş parçacıklarını ve kaynak çekişmesini
 *      raporlar.
 * ---------------------------------------------------------------------------
 */
#ifndef DEADLOCK_H
#define DEADLOCK_H

#include "system.h"

#define DETECT_PERIOD_MS 100    /* dedektörün tarama aralığı */

/* Dedektör iş parçacığının giriş noktası (arg: system_t*) */
void *detector_main(void *arg);

#endif /* DEADLOCK_H */
