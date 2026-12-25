// metrics.c - Simulasyon bittikten sonra verim, bekleme ve CPU metriklerini
// hesaplayip konsola ve istenirse CSV dosyasina yazar.
//
// Bu fonksiyon tum threadler join ile beklendikten SONRA cagrilir.
// O yuzden istatistik alanlarini kilitsiz okumak guvenlidir.

#include "metrics.h"
#include "utils.h"

#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

// Sifira bolmeyi onleyen bolme (ornegin hic kilit beklemesi yoksa)
static double sdiv(double a, double b)
{
    return b > 0 ? a / b : 0.0;
}

// Performans ozetini ekrana yazar, istenirse CSV'ye ekler
void metrics_report(system_t *s, const char *config_path, const char *csv_path)
{
    // Olcum suresi: threadlerin baslatildigi andan sure dolana kadar
    double dur_ms = s->end_ms - s->start_ms;
    double dur_s  = dur_ms / 1000.0;

    // --- Tum threadlerin istatistiklerini topla ---
    unsigned long produced = 0, consumed = 0, aborted = 0, dropped = 0;
    // sink_consumed: saf tuketicilerin aldigi, yani sistemden cikan ogeler
    unsigned long sink_consumed = 0;
    unsigned long lock_acq = 0, lock_cont = 0, cond_waits = 0, lat_n = 0;
    double lock_wait = 0, cond_wait = 0, lat_sum = 0, cpu_threads = 0;
    double blocked_pct_sum = 0, blocked_pct_prod = 0, blocked_pct_cons = 0;
    int    n_prod = 0, n_cons = 0;

    for (int i = 0; i < s->n_threads; i++) {
        thread_stats_t *st = &s->threads[i].st;
        produced    += st->produced;
        consumed    += st->consumed;
        aborted     += st->aborted;
        dropped     += st->dropped;
        lock_acq    += st->lock_acq;
        lock_cont   += st->lock_contended;
        cond_waits  += st->cond_waits;
        lat_n       += st->latency_n;
        lock_wait   += st->lock_wait_ms;
        cond_wait   += st->cond_wait_ms;
        lat_sum     += st->latency_sum_ms;
        cpu_threads += st->cpu_ms;

        // Cikisi olmayan tuketici = saf tuketici (uctan uca verime sayilir)
        if (s->threads[i].role == ROLE_CONSUMER && s->threads[i].out_buf < 0)
            sink_consumed += st->consumed;

        // Bloke orani: kilit + dolu/bos bekleme suresinin toplam sureye orani
        double pct = sdiv(st->lock_wait_ms + st->cond_wait_ms, dur_ms) * 100.0;
        blocked_pct_sum += pct;
        if (s->threads[i].role == ROLE_PRODUCER) {
            blocked_pct_prod += pct;
            n_prod++;
        } else {
            blocked_pct_cons += pct;
            n_cons++;
        }
    }

    // Surec toplam CPU suresi
    // getrusage: surecin kullanici + cekirdek modunda harcadigi CPU zamani.
    // Duvar saatine bolunce CPU kullanim yuzdesi (1 cekirdege gore) cikar.
    struct rusage ru;
    getrusage(RUSAGE_SELF, &ru);
    double cpu_proc_ms = (double)(ru.ru_utime.tv_sec + ru.ru_stime.tv_sec) * 1000.0 +
                         (double)(ru.ru_utime.tv_usec + ru.ru_stime.tv_usec) / 1000.0;
    long   ncpu    = sysconf(_SC_NPROCESSORS_ONLN);
    double cpu_pct = sdiv(cpu_proc_ms, dur_ms) * 100.0;

    // Kilitlenme tespit ve cozulme sureleri
    deadlock_stats_t *dl = &s->dl;
    // Tespit gecikmesi: kilitlenmenin ilk goruldugu an ile dogrulandigi an arasi
    // Cozulme suresi: dogrulama ile sistemin tekrar ilerlemesi arasi
    int nrec = dl->count < 1024 ? dl->count : 1024;
    double det_lat = 0, res_lat = 0;
    int n_res = 0;
    for (int k = 0; k < nrec; k++) {
        det_lat += dl->detected_ms[k] - dl->first_seen_ms[k];
        if (dl->resolved_ms[k] >= 0) {
            res_lat += dl->resolved_ms[k] - dl->detected_ms[k];
            n_res++;
        }
    }

    // --- Turetilmis metrikler ---
    // Verim (throughput): saniyede tuketilen / uretilen oge
    double thr_cons    = sdiv(consumed, dur_s);
    double thr_prod    = sdiv(produced, dur_s);
    double thr_sink    = sdiv(sink_consumed, dur_s);
    // Ortalama bekleme sureleri
    double avg_lat     = sdiv(lat_sum, lat_n);
    // sadece beklemeli kilit alimlari basina
    double avg_lock_c  = sdiv(lock_wait, lock_cont);
    // tum kilit alimlari basina
    double avg_lock_a  = sdiv(lock_wait, lock_acq);
    // cekisme orani: kilit alimlarinin yuzde kacinda beklemek gerekti
    double cont_ratio  = sdiv(lock_cont, lock_acq) * 100.0;
    double avg_cond    = sdiv(cond_wait, cond_waits);
    double avg_op_wait = sdiv(lock_wait + cond_wait, produced + consumed);
    double blk_avg     = sdiv(blocked_pct_sum, s->n_threads);
    // kilitlenme sikligi (dakika basina)
    double dl_per_min  = sdiv(dl->count, dur_s / 60.0);
    const char *mode_s = s->cfg.ordered ? "ordered" : s->cfg.nested ? "nested" : "safe";

    // --- Ozet ---
    log_raw("\n==================== PERFORMANS ÖZETİ ====================\n");
    log_raw("Yapılandırma        : %s\n", config_path);
    log_raw("Ölçüm süresi        : %.2f s  (%d iş parçacığı, %d tampon, mod: %s)\n",
            dur_s, s->n_threads, s->n_buffers, mode_s);
    log_raw("Üretilen öğe        : %lu   (%.1f öğe/s)\n", produced, thr_prod);
    log_raw("Tüketilen öğe       : %lu   (VERİM: %.1f öğe/s)\n", consumed, thr_cons);
    log_raw("Uçtan uca verim     : %.1f öğe/s (saf tüketicilerce sistemden çıkarılan, %lu öğe)\n",
            thr_sink, sink_consumed);
    log_raw("Ort. tamponda bekleme (öğe): %.3f ms\n", avg_lat);
    log_raw("Kilit edinimi       : %lu, çekişmeli: %lu (%%%.2f)\n", lock_acq, lock_cont, cont_ratio);
    log_raw("Ort. kilit bekleme  : %.4f ms/edinim, %.3f ms/çekişmeli edinim\n", avg_lock_a, avg_lock_c);
    log_raw("Dolu/boş beklemesi  : %lu kez, ort. %.3f ms\n", cond_waits, avg_cond);
    log_raw("Ort. bekleme / işlem: %.3f ms (kilit + koşul)\n", avg_op_wait);
    log_raw("Bloke süresi oranı  : ort. %%%.1f (üretici %%%.1f, tüketici %%%.1f)\n",
            blk_avg, sdiv(blocked_pct_prod, n_prod), sdiv(blocked_pct_cons, n_cons));
    log_raw("Kilitlenme          : %d olay (%.2f / dakika)", dl->count, dl_per_min);
    if (dl->count) {
        log_raw(", ort. tespit gecikmesi %.1f ms", sdiv(det_lat, nrec));
        if (n_res)
            log_raw(", ort. çözülme %.1f ms (%d/%d olay çözüldü)",
                    sdiv(res_lat, n_res), n_res, nrec);
        else
            log_raw(", hiçbiri çözülmedi");
    }
    log_raw("\n");
    log_raw("Kurtarma            : %lu geri alma, %lu kayıp öğe\n", aborted, dropped);
    log_raw("CPU kullanımı       : %%%.1f (1 çekirdeğe göre; %ld çekirdek -> %%%.1f), "
            "iş parçacığı CPU toplamı %.1f ms\n",
            cpu_pct, ncpu, cpu_pct / (double)(ncpu > 0 ? ncpu : 1), cpu_threads);

    // --- Thread tablosu: her thread'in uretim, tuketim ve bekleme sureleri ---
    // (Turkce karakterler UTF-8'de 2 bayt oldugu icin baslik elle hizalandi)
    log_raw("\nID   ROL  YÖN       PER   ÜRETTİ  TÜKETTİ  KİLİT(ms)  KOŞUL(ms)  BLOKE%%  İPTAL\n");
    for (int i = 0; i < s->n_threads; i++) {
        thread_ctx_t *t = &s->threads[i];
        char dir[NAME_LEN * 2 + 4];
        snprintf(dir, sizeof(dir), "%s>%s",
                 t->in_buf  >= 0 ? s->buffers[t->in_buf].name  : "",
                 t->out_buf >= 0 ? s->buffers[t->out_buf].name : "");
        log_raw("%-4s %-4s %-7s %5d %8lu %8lu %10.1f %10.1f %7.1f %6lu\n",
                t->name, t->role == ROLE_PRODUCER ? "P" : (t->out_buf >= 0 ? "C>P" : "C"),
                dir, t->period_ms, t->st.produced, t->st.consumed,
                t->st.lock_wait_ms, t->st.cond_wait_ms,
                sdiv(t->st.lock_wait_ms + t->st.cond_wait_ms, dur_ms) * 100.0,
                t->st.aborted);
    }

    // --- Tampon tablosu: giren/cikan oge, ortalama doluluk, kilit cekismesi ---
    log_raw("\nTAMPON   KAP.     GİREN     ÇIKAN      SON  ORT.DOL.   ÇEKİŞME\n");
    for (int b = 0; b < s->n_buffers; b++) {
        buffer_t *bf = &s->buffers[b];
        log_raw("%-6s %6d %9lu %9lu %8d %9.2f %9lu\n", bf->name, bf->capacity,
                bf->total_in, bf->total_out, atomic_load(&bf->count),
                sdiv(bf->occ_sum, (double)bf->occ_samples),
                (unsigned long)atomic_load(&bf->contention));
    }
    log_raw("==========================================================\n");

    // --- CSV: deneyleri karsilastirmak icin her calistirma bir satir ekler ---
    if (!csv_path)
        return;

    struct stat sb;
    // Dosya yoksa veya bossa once baslik satirini yaz
    int need_header = (stat(csv_path, &sb) != 0 || sb.st_size == 0);
    FILE *f = fopen(csv_path, "a");
    if (!f) {
        perror(csv_path);
        return;
    }
    if (need_header) {
        fprintf(f, "config,mode,duration_s,threads,produced,consumed,throughput_per_s,sink_throughput_per_s,"
                   "avg_item_wait_ms,avg_lock_wait_ms,avg_cond_wait_ms,avg_op_wait_ms,"
                   "contention_pct,blocked_pct,blocked_pct_prod,blocked_pct_cons,"
                   "deadlocks,deadlocks_per_min,avg_detect_ms,aborted,dropped,cpu_pct\n");
    }
    fprintf(f, "%s,%s,%.2f,%d,%lu,%lu,%.2f,%.2f,%.4f,%.5f,%.4f,%.4f,%.3f,%.2f,%.2f,%.2f,"
               "%d,%.3f,%.1f,%lu,%lu,%.2f\n",
            config_path, mode_s, dur_s, s->n_threads,
            produced, consumed, thr_cons, thr_sink, avg_lat, avg_lock_a, avg_cond, avg_op_wait,
            cont_ratio, blk_avg, sdiv(blocked_pct_prod, n_prod), sdiv(blocked_pct_cons, n_cons),
            dl->count, dl_per_min, sdiv(det_lat, nrec), aborted, dropped, cpu_pct);
    fclose(f);
}
