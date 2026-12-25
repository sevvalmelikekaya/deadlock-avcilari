/*
 * deadlock.c - Kilitlenme tespiti, bekleme grafigi ve kurban secimi.
 *
 * Dedektor her 100 ms'de bir kilit almadan anlik goruntu (snapshot) alir.
 * Ilerleyebilecek is parcaciklarini grafik indirgeme ile isaretler; geriye
 * kalanlar kilitlenmis kabul edilir. Yanlis alarm olmamasi icin ayni durumun
 * ust uste iki taramada degismeden gorulmesi beklenir.
 *
 * Bir thread uc sekilde bloke olabilir:
 *   - X kilidini bekliyor      : sadece kilidin sahibi kurtarabilir
 *                                -> bekleme grafiginde: thread -> sahip
 *   - X dolu, yer bekliyor      : X'ten alan herhangi bir tuketici kurtarabilir
 *                                -> thread -> X'in tuketicileri
 *   - X bos, veri bekliyor      : X'e ureten herhangi bir thread kurtarabilir
 *                                -> thread -> X'in ureticileri
 *
 * Adimlar (her taramada):
 *   1) Anlik goruntu al (take_snapshot)
 *   2) Grafik indirgeme ile hic ilerleyemeyecek threadleri bul (reduce)
 *   3) Bekleme grafigini kur, DFS ile dongusel beklemeyi ara (find_cycle)
 *   4) Iki taramada degismediyse kilitlenmeyi dogrula ve raporla
 *   5) Kurtarma aciksa kilit tutan bir thread'i kurban sec; kurban
 *      kilitlerini birakip (geri alma) biraz sonra tekrar dener
 */
#include "deadlock.h"
#include "buffer.h"
#include "utils.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

// En fazla kac kilitlenme icin .dot grafigi yazilsin (cok dosya olusmasin)
#define MAX_DOT_FILES   5
// Kurban secildigi halde kilitlenme surerse bu kadar ms sonra yeni kurban sec
#define RETRY_VICTIM_MS 200
// Ayrintisi saklanacak en fazla kilitlenme olayi
#define MAX_DL_RECORDS  1024

// Bir taramada alinan anlik goruntu (snapshot): o andaki tum durum
typedef struct {
    double        t;
    // her thread'in durumu (tstate_t)
    int           state[MAX_THREADS];
    // her thread'in bekledigi tampon
    int           wait[MAX_THREADS];
    // her thread'in tuttugu kilitler (bit maskesi)
    unsigned      held[MAX_THREADS];
    // her thread'in ilerleme sayaci
    unsigned long prog[MAX_THREADS];
    // her tamponun kilidini tutan thread (-1: kimse)
    int           owner[MAX_BUFFERS];
    // her tamponun dolulugu
    int           count[MAX_BUFFERS];
} snapshot_t;

/* Ayni thread'in surekli kurban secilmemesi icin kurban sayaclari */
static unsigned g_victim_count[MAX_THREADS];

/* Thread bir bekleme durumunda mi? (kilit, dolu veya bos bekleme) */
static int is_wait_state(int s)
{
    return s == TS_WAIT_LOCK || s == TS_WAIT_NOT_FULL || s == TS_WAIT_NOT_EMPTY;
}

/* Metnin sonuna printf gibi ekleme yapar, tasmayi onler (rapor satirlari icin) */
static void appendf(char *dst, size_t cap, const char *fmt, ...)
{
    size_t len = strlen(dst);
    if (len >= cap - 1) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(dst + len, cap - len, fmt, ap);
    va_end(ap);
}

/* Tum threadlerin ve tamponlarin o anki durumunu kilit ALMADAN okur.
 * Kilit almiyoruz cunku kilitlenme aninda kilitler zaten tutuluyor;
 * dedektor de onlari beklese kendisi de kilitlenirdi. Alanlar atomik
 * oldugu icin kilitsiz okumak guvenli. */
static void take_snapshot(system_t *s, snapshot_t *sn)
{
    sn->t = now_ms();
    for (int i = 0; i < s->n_threads; i++) {
        thread_ctx_t *t = &s->threads[i];
        /* ilerleme sayaci once okunur; durum okunurken degisirse bir sonraki
         * taramada sayac farki yine yakalanir */
        sn->prog[i]  = atomic_load(&t->progress);
        sn->state[i] = atomic_load(&t->state);
        sn->wait[i]  = atomic_load(&t->wait_buf);
        sn->held[i]  = atomic_load(&t->held_mask);
    }
    for (int b = 0; b < s->n_buffers; b++) {
        sn->owner[b] = atomic_load(&s->buffers[b].owner);
        sn->count[b] = atomic_load(&s->buffers[b].count);
    }
}

/*
 * Grafik indirgeme: ilerleyebilecek thread'leri bulur.
 * dead[i] = 1 olanlar kalici olarak bloke (kilitlenmis) demektir.
 */
/* Yontem:
 *   1) Calisan veya uyuyan threadler "ilerleyebilir" (can=1) isaretlenir.
 *   2) Sabit noktaya kadar tekrarlanir: bekleyen bir thread'i kurtarabilecek
 *      biri ilerleyebiliyorsa, o thread de ilerleyebilir sayilir.
 *   3) Isaretlenemeyen bekleyen threadler hicbir zaman uyanamaz -> kilitlenmis.
 * Kilit beklemesinde bu, bekleme grafiginde dongu olmasina denk gelir. */
static int reduce(const system_t *s, const snapshot_t *sn, int *dead)
{
    int can[MAX_THREADS];
    for (int i = 0; i < s->n_threads; i++)
        can[i] = !is_wait_state(sn->state[i]) && sn->state[i] != TS_DONE;

    /* Yeni isaret cikmayana kadar tekrarla */
    int changed = 1;
    while (changed) {
        changed = 0;
        for (int i = 0; i < s->n_threads; i++) {
            if (can[i] || !is_wait_state(sn->state[i]))
                continue;

            int w = sn->wait[i];
            /* gecersiz bilgi (durum degisirken okunmus): calisiyor say */
            if (w < 0 || w >= s->n_buffers) {
                can[i] = 1;
                changed = 1;
                continue;
            }

            const buffer_t *b = &s->buffers[w];
            int ok = 0;

            switch (sn->state[i]) {
            /* KILIT BEKLIYOR: sadece kilidin sahibi kurtarabilir.
             * Kilit bossa veya sahibi ilerleyebiliyorsa bu thread de ilerler. */
            case TS_WAIT_LOCK: {
                int o = sn->owner[w];
                if (o < 0 || o == i)
                    ok = (o < 0);
                else if (can[o])
                    ok = 1;
                /* sahip ayni tamponda kosul bekliyorsa kilidi zaten birakmak uzere */
                else if ((sn->state[o] == TS_WAIT_NOT_FULL ||
                          sn->state[o] == TS_WAIT_NOT_EMPTY) && sn->wait[o] == w)
                    ok = 1;
                break;
            }
            case TS_WAIT_NOT_FULL:
            case TS_WAIT_NOT_EMPTY: {
                /* Kosuldan uyaninca mutex'i tekrar alabilmesi lazim */
                int o = sn->owner[w];
                if (o >= 0 && o != i) {
                    ok = can[o] || ((sn->state[o] == TS_WAIT_NOT_FULL ||
                                     sn->state[o] == TS_WAIT_NOT_EMPTY) && sn->wait[o] == w);
                    break;
                }
                /* DOLU: tampondan alan tuketicilerden biri ilerleyebiliyorsa yer acilir
                 * BOS : tampona ureten threadlerden biri ilerleyebiliyorsa veri gelir */
                if (sn->state[i] == TS_WAIT_NOT_FULL) {
                    if (sn->count[w] < b->capacity) ok = 1;
                    for (int k = 0; !ok && k < b->n_removers; k++)
                        if (can[b->removers[k]]) ok = 1;
                } else {
                    if (sn->count[w] > 0) ok = 1;
                    for (int k = 0; !ok && k < b->n_adders; k++)
                        if (can[b->adders[k]]) ok = 1;
                }
                break;
            }
            }

            if (ok) {
                can[i] = 1;
                changed = 1;
            }
        }
    }

    /* Ilerleyemeyen bekleyen threadler kilitlenmis sayilir */
    int n = 0;
    for (int i = 0; i < s->n_threads; i++) {
        dead[i] = !can[i] && is_wait_state(sn->state[i]);
        n += dead[i];
    }
    return n;
}

/* Kilitlenmis thread'ler icin bekleme grafigini (wait-for graph) kurar */
static void build_wfg(const system_t *s, const snapshot_t *sn, const int *dead,
                      unsigned char adj[MAX_THREADS][MAX_THREADS])
{
    /* adj[i][j] = 1 -> i, j'yi bekliyor (i'den j'ye kenar) */
    memset(adj, 0, sizeof(unsigned char) * MAX_THREADS * MAX_THREADS);
    for (int i = 0; i < s->n_threads; i++) {
        if (!dead[i]) continue;
        int w = sn->wait[i];
        const buffer_t *b = &s->buffers[w];

        switch (sn->state[i]) {
        /* kilit bekleyen -> kilidin sahibine kenar */
        case TS_WAIT_LOCK:
            if (sn->owner[w] >= 0) adj[i][sn->owner[w]] = 1;
            break;
        case TS_WAIT_NOT_FULL:
        case TS_WAIT_NOT_EMPTY: {
            int o = sn->owner[w];
            if (o >= 0 && o != i) {
                adj[i][o] = 1;
                break;
            }
            /* yer bekleyen -> tuketicilere, veri bekleyen -> ureticilere kenar */
            const int *who = (sn->state[i] == TS_WAIT_NOT_FULL) ? b->removers : b->adders;
            int        n   = (sn->state[i] == TS_WAIT_NOT_FULL) ? b->n_removers : b->n_adders;
            for (int k = 0; k < n; k++)
                if (dead[who[k]]) adj[i][who[k]] = 1;
            break;
        }
        }
    }
}

/* DFS ile bekleme grafiginde dongu arar (0: beyaz, 1: gri, 2: siyah) */
static int dfs_cycle(int u, int n, unsigned char adj[MAX_THREADS][MAX_THREADS],
                     int *color, int *parent, int *cyc)
{
    /* gri: su an yigitta (ziyaret ediliyor). Gri bir dugume tekrar
     * gelmek "geri kenar" demektir, yani dongu bulundu. */
    color[u] = 1;
    for (int v = 0; v < n; v++) {
        if (!adj[u][v]) continue;
        if (color[v] == 1) {
            /* Donguyu parent zincirinden geri izleyerek cikar */
            int len = 0;
            for (int x = u; x != v && len < MAX_THREADS; x = parent[x])
                cyc[len++] = x;
            cyc[len++] = v;
            /* v -> ... -> u sirasina cevir */
            for (int a = 0, b = len - 1; a < b; a++, b--) {
                int tmp = cyc[a];
                cyc[a] = cyc[b];
                cyc[b] = tmp;
            }
            return len;
        }
        if (color[v] == 0) {
            parent[v] = u;
            int len = dfs_cycle(v, n, adj, color, parent, cyc);
            if (len) return len;
        }
    }
    /* siyah: bu dugumden cikan tum yollar incelendi */
    color[u] = 2;
    return 0;
}

/* Kilitlenmis threadlerden baslayarak dongu arar. Bulursa donguyu cyc'ye
 * yazar ve uzunlugunu dondurur, bulamazsa 0 doner. */
static int find_cycle(const system_t *s, const int *dead,
                      unsigned char adj[MAX_THREADS][MAX_THREADS], int *cyc)
{
    int color[MAX_THREADS] = {0};
    int parent[MAX_THREADS];
    for (int i = 0; i < s->n_threads; i++)
        parent[i] = -1;

    for (int i = 0; i < s->n_threads; i++) {
        if (dead[i] && color[i] == 0) {
            int len = dfs_cycle(i, s->n_threads, adj, color, parent, cyc);
            if (len) return len;
        }
    }
    return 0;
}

/* Thread'in tuttugu kilitleri "{A,B}" seklinde yazar (rapor icin) */
static void held_str(const system_t *s, unsigned mask, char *out, size_t cap)
{
    out[0] = '\0';
    appendf(out, cap, "{");
    int first = 1;
    for (int b = 0; b < s->n_buffers; b++) {
        if (mask & (1u << b)) {
            appendf(out, cap, "%s%s", first ? "" : ",", s->buffers[b].name);
            first = 0;
        }
    }
    appendf(out, cap, "}");
}

/* Thread'in neyi bekledigini aciklayan metni hazirlar (rapor icin) */
static void wait_str(const system_t *s, const snapshot_t *sn, int i, char *out, size_t cap)
{
    int w = sn->wait[i];
    const char *bn = s->buffers[w].name;
    out[0] = '\0';

    switch (sn->state[i]) {
    case TS_WAIT_LOCK:
        appendf(out, cap, "%s kilidi (sahibi: %s)", bn,
                sn->owner[w] >= 0 ? s->threads[sn->owner[w]].name : "yok");
        break;
    case TS_WAIT_NOT_FULL:
        appendf(out, cap, "%s tamponunda boş yer (doluluk %d/%d)", bn,
                sn->count[w], s->buffers[w].capacity);
        break;
    case TS_WAIT_NOT_EMPTY:
        appendf(out, cap, "%s tamponunda veri (doluluk %d/%d)", bn,
                sn->count[w], s->buffers[w].capacity);
        break;
    }
    if (sn->state[i] != TS_WAIT_LOCK && sn->owner[w] >= 0 && sn->owner[w] != i) {
        appendf(out, cap, "; uyandı ama %s kilidi %s tarafından tutuluyor", bn,
                s->threads[sn->owner[w]].name);
    }
}

/* Kaynak Tahsis Grafigini (RAG) .dot dosyasi olarak kaydeder */
static void write_dot(const system_t *s, const snapshot_t *sn, const int *dead,
                      const int *cyc, int cyc_len, int event_no)
{
    char path[512];
    snprintf(path, sizeof(path), "%s_%d.dot", s->dot_prefix, event_no);
    FILE *f = fopen(path, "w");
    if (!f) {
        log_msg(LOG_ALERT, "uyarı: %s yazılamadı", path);
        return;
    }

    int in_cycle[MAX_THREADS] = {0};
    for (int k = 0; k < cyc_len; k++)
        in_cycle[cyc[k]] = 1;

    fprintf(f, "// Kilitlenme #%d - Kaynak Tahsis Grafigi (t=%.1f ms)\n", event_no, sn->t);
    fprintf(f, "digraph RAG {\n  rankdir=LR;\n  node [fontname=\"Helvetica\"];\n");

    /* threadler daire, donguye dahil olanlar kirmizi */
    for (int i = 0; i < s->n_threads; i++) {
        if (dead[i])
            fprintf(f, "  %s [shape=circle%s];\n", s->threads[i].name,
                    in_cycle[i] ? ", color=red, penwidth=2" : "");
    }
    /* tamponlar (kaynaklar) kutu */
    for (int b = 0; b < s->n_buffers; b++) {
        fprintf(f, "  buf_%s [shape=box, label=\"%s\\n%d/%d\"];\n", s->buffers[b].name,
                s->buffers[b].name, sn->count[b], s->buffers[b].capacity);
    }
    /* tahsis kenari: tampon -> kilidi tutan thread */
    for (int i = 0; i < s->n_threads; i++) {
        if (!dead[i]) continue;
        for (int b = 0; b < s->n_buffers; b++)
            if (sn->held[i] & (1u << b))
                fprintf(f, "  buf_%s -> %s [label=\"tutuyor\"];\n",
                        s->buffers[b].name, s->threads[i].name);
    }
    for (int i = 0; i < s->n_threads; i++) {
        if (!dead[i]) continue;
        /* istek kenari: thread -> bekledigi tampon (kesikli cizgi) */
        const char *lbl = (sn->state[i] == TS_WAIT_LOCK) ? "kilit istiyor"
                        : (sn->state[i] == TS_WAIT_NOT_FULL) ? "yer bekliyor" : "veri bekliyor";
        fprintf(f, "  %s -> buf_%s [style=dashed, label=\"%s\"];\n",
                s->threads[i].name, s->buffers[sn->wait[i]].name, lbl);
    }
    fprintf(f, "}\n");
    fclose(f);
    log_msg(LOG_ALERT, "    Kaynak Tahsis Grafiği yazıldı: %s", path);
}

/* Thread abort istegine kisa surede cevap verebilir mi? */
/* Kilit bekleyen thread 20 ms'de bir abort istegine bakar, hemen cevap verir.
 * Kosul bekleyen thread ise uyaninca mutex'i tekrar almak zorunda; mutex
 * baskasindaysa orada takilir ve istegi goremez. Daha once secilip hala
 * cevap vermemis thread de atlanir. */
static int responsive(const system_t *s, const snapshot_t *sn, int i)
{
    if (atomic_load(&s->threads[i].abort_req)) return 0;
    if (sn->state[i] == TS_WAIT_LOCK) return 1;
    int o = sn->owner[sn->wait[i]];
    return o < 0 || o == i;
}

/* Iki aday arasinda daha iyi kurbani belirler: once daha AZ kurban secilmis
 * olan (aclik/starvation olmasin), esitse daha az ilerlemis olan
 * (geri alininca en az is kaybedilir). */
static int is_better_victim(const snapshot_t *sn, int cand, int best)
{
    if (best < 0) return 1;
    if (g_victim_count[cand] != g_victim_count[best])
        return g_victim_count[cand] < g_victim_count[best];
    return sn->prog[cand] < sn->prog[best];
}

/* Oncelikle dongudeki kilit tutan thread'lerden en az kurban secileni secer */
/* Oncelik sirasi:
 *   1) dongudeki, kilit tutan ve cevap verebilen threadler
 *   2) kilitlenmis kumedeki, kilit tutan ve cevap verebilenler
 *   3) elinde ogeyle yer bekleyen bir donusturucu
 *   4) cevap verebilen herhangi biri */
static int choose_victim(const system_t *s, const snapshot_t *sn, const int *dead,
                         const int *cyc, int cyc_len)
{
    int best = -1;

    for (int k = 0; k < cyc_len; k++) {
        int i = cyc[k];
        if (sn->held[i] && responsive(s, sn, i) && is_better_victim(sn, i, best))
            best = i;
    }
    if (best >= 0) return best;

    for (int i = 0; i < s->n_threads; i++) {
        if (dead[i] && sn->held[i] && responsive(s, sn, i) && is_better_victim(sn, i, best))
            best = i;
    }
    if (best >= 0) return best;

    for (int i = 0; i < s->n_threads; i++) {
        if (dead[i] && sn->state[i] == TS_WAIT_NOT_FULL &&
            s->threads[i].role == ROLE_CONSUMER && responsive(s, sn, i) &&
            is_better_victim(sn, i, best))
            best = i;
    }
    if (best >= 0) return best;

    for (int i = 0; i < s->n_threads; i++) {
        if (dead[i] && responsive(s, sn, i) && is_better_victim(sn, i, best))
            best = i;
    }
    return best;
}

/* Dogrulanmis bir kilitlenmeyi kullaniciya ayrintili olarak gosterir:
 * bloke threadler, bekleme grafigi, dongusel bekleme ve kaynak cekismesi.
 * Kurban olarak secilecek thread'i dondurur. */
static int report_deadlock(system_t *s, const snapshot_t *sn, const int *dead,
                           int n_dead, double first_seen)
{
    deadlock_stats_t *dl = &s->dl;
    /* Olayin zamanlarini kaydet (performans ozetinde kullanilir) */
    int no = ++dl->count;
    if (no <= MAX_DL_RECORDS) {
        dl->first_seen_ms[no - 1] = first_seen - s->start_ms;
        dl->detected_ms[no - 1]   = sn->t - s->start_ms;
        dl->resolved_ms[no - 1]   = -1;
        dl->sizes[no - 1]         = n_dead;
    }

    /* Bekleme grafigini kur ve icinde donguyu bul */
    static unsigned char adj[MAX_THREADS][MAX_THREADS];
    int cyc[MAX_THREADS + 1];
    build_wfg(s, sn, dead, adj);
    int cyc_len = find_cycle(s, dead, adj, cyc);

    char line[1024], tmp[256];
    int in_cycle[MAX_THREADS] = {0};
    for (int k = 0; k < cyc_len; k++)
        in_cycle[cyc[k]] = 1;

    log_msg(LOG_ALERT, "!!! KİLİTLENME TESPİT EDİLDİ (#%d) - %d iş parçacığı kalıcı olarak bloke",
            no, n_dead);

    /* 1) Bloke olmus threadler: ne tutuyor, ne bekliyor */
    log_msg(LOG_ALERT, "    Bloke iş parçacıkları (* = döngüde, - = dolaylı bloke):");
    for (int i = 0; i < s->n_threads; i++) {
        if (!dead[i]) continue;
        char held[128];
        held_str(s, sn->held[i], held, sizeof(held));
        wait_str(s, sn, i, tmp, sizeof(tmp));
        log_msg(LOG_ALERT, "     %c %-4s tutuyor %-6s bekliyor: %s",
                in_cycle[i] ? '*' : '-', s->threads[i].name, held, tmp);
    }

    /* 2) Bekleme grafiginin kenarlari */
    line[0] = '\0';
    for (int i = 0; i < s->n_threads; i++)
        for (int j = 0; j < s->n_threads; j++)
            if (adj[i][j])
                appendf(line, sizeof(line), "%s->%s ", s->threads[i].name, s->threads[j].name);
    log_msg(LOG_ALERT, "    Bekleme grafiği (wait-for) kenarları: %s", line);

    /* 3) Dongusel bekleme (circular wait) */
    if (cyc_len > 0) {
        line[0] = '\0';
        for (int k = 0; k < cyc_len; k++) {
            int i = cyc[k];
            int w = sn->wait[i];
            appendf(line, sizeof(line), "%s =[%s %s]=> ", s->threads[i].name,
                    s->buffers[w].name,
                    sn->state[i] == TS_WAIT_LOCK ? "kilidi" : "koşulu");
        }
        appendf(line, sizeof(line), "%s", s->threads[cyc[0]].name);
        log_msg(LOG_ALERT, "    DÖNGÜSEL BEKLEME (circular wait): %s", line);
    } else {
        log_msg(LOG_ALERT, "    Döngü bulunamadı: kalıcı bekleme (açlık/starvation)");
    }

    /* 4) Kaynak cekismesi: her tamponun sahibi ve kac thread'in bekledigi */
    line[0] = '\0';
    for (int b = 0; b < s->n_buffers; b++) {
        int waiters = 0;
        for (int i = 0; i < s->n_threads; i++)
            if (dead[i] && sn->state[i] == TS_WAIT_LOCK && sn->wait[i] == b)
                waiters++;
        appendf(line, sizeof(line), "%s[sahibi:%s, kilit bekleyen:%d, doluluk:%d/%d] ",
                s->buffers[b].name,
                sn->owner[b] >= 0 ? s->threads[sn->owner[b]].name : "yok",
                waiters, sn->count[b], s->buffers[b].capacity);
    }
    log_msg(LOG_ALERT, "    Kaynak çekişmesi: %s", line);

    /* -g secenegi verildiyse Kaynak Tahsis Grafigini dosyaya yaz */
    if (s->dot_prefix && no <= MAX_DOT_FILES)
        write_dot(s, sn, dead, cyc, cyc_len, no);

    return choose_victim(s, sn, dead, cyc, cyc_len);
}

/* Periyodik durum satiri (varsayilan 5 sn'de bir): kac thread calisiyor,
 * uyuyor, bloke; tamponlarin dolulugu ve son araliktaki cekisme sayisi.
 * Kilitlenme olmasa bile bloke threadleri ve cekismeyi gormeyi saglar. */
static void report_status(system_t *s, const snapshot_t *sn, unsigned long *last_cont)
{
    int cnt[TS_DONE + 1] = {0};
    for (int i = 0; i < s->n_threads; i++)
        cnt[sn->state[i]]++;

    /* Her durumdaki thread sayisini say */
    char line[1024];
    line[0] = '\0';
    appendf(line, sizeof(line),
            "DURUM t=%.1fs | çalışan:%d uyuyan:%d | BLOKE kilit:%d dolu:%d boş:%d |",
            (sn->t - s->start_ms) / 1000.0, cnt[TS_RUNNING], cnt[TS_SLEEPING],
            cnt[TS_WAIT_LOCK], cnt[TS_WAIT_NOT_FULL], cnt[TS_WAIT_NOT_EMPTY]);
    for (int b = 0; b < s->n_buffers; b++) {
        unsigned long c = atomic_load(&s->buffers[b].contention);
        appendf(line, sizeof(line), " %s %d/%d çekişme+%lu |", s->buffers[b].name,
                sn->count[b], s->buffers[b].capacity, c - last_cont[b]);
        last_cont[b] = c;
    }
    appendf(line, sizeof(line), " kilitlenme:%d", s->dl.count);
    log_msg(LOG_NOTICE, "%s", line);
}

/* Dedektor thread'inin ana dongusu */
void *detector_main(void *arg)
{
    system_t *s = (system_t *)arg;

    /* cur: simdiki goruntu, cand: dogrulama bekleyen aday,
     * ep_snap: raporlanmis olayin goruntusu */
    static snapshot_t cur, cand, ep_snap;
    int    dead[MAX_THREADS], cand_dead[MAX_THREADS], ep_dead[MAX_THREADS] = {0};
    /* onceki taramada kilitlenme adayi var mi */
    int    have_cand = 0;
    double cand_since = 0;
    /* su an raporlanmis ve cozulmemis bir kilitlenme var mi */
    int    episode = 0;
    /* son kurban seciminin zamani */
    double last_action = 0;
    unsigned long last_cont[MAX_BUFFERS] = {0};
    double next_status = s->start_ms + s->status_ms;

    memset(g_victim_count, 0, sizeof(g_victim_count));
    log_msg(LOG_TRACE, "DEDEKTÖR başladı (tarama aralığı %d ms)", DETECT_PERIOD_MS);

    while (!atomic_load(&s->stop)) {
        sleep_ms(DETECT_PERIOD_MS);
        if (atomic_load(&s->stop))
            break;

        /* 1) Anlik goruntu al */
        take_snapshot(s, &cur);

        /* Ortalama doluluk icin ornek topla */
        for (int b = 0; b < s->n_buffers; b++) {
            s->buffers[b].occ_sum += cur.count[b];
            s->buffers[b].occ_samples++;
        }

        /* 2) Grafik indirgeme ile kilitlenmis threadleri bul */
        int n_dead = reduce(s, &cur, dead);

        /* Olaydaki thread'lerden biri ilerlediyse kilitlenme cozulmustur */
        int ep_progress = 0;
        if (episode) {
            for (int i = 0; i < s->n_threads; i++) {
                if (ep_dead[i] && cur.prog[i] != ep_snap.prog[i]) {
                    ep_progress = 1;
                    break;
                }
            }
        }

        /* Kilitlenme yok ya da onceki olay cozuldu */
        if (n_dead == 0 || ep_progress) {
            if (episode) {
                int no = s->dl.count;
                if (no <= MAX_DL_RECORDS)
                    s->dl.resolved_ms[no - 1] = cur.t - s->start_ms;
                log_msg(LOG_ALERT, "KİLİTLENME #%d ÇÖZÜLDÜ, sistem ilerliyor "
                        "(tespitten %.1f ms sonra)", no,
                        cur.t - s->start_ms - s->dl.detected_ms[no <= MAX_DL_RECORDS ? no - 1 : 0]);
            }
            episode = 0;
            have_cand = 0;
        }

        /* 3) Kilitlenmis thread var: yanlis alarm olmasin diye ayni threadler,
         *    ayni durumda ve hic ilerlemeden ikinci taramada da gorulmeli */
        if (n_dead > 0) {
            int stable = have_cand;
            for (int i = 0; stable && i < s->n_threads; i++) {
                if (dead[i] != cand_dead[i])
                    stable = 0;
                else if (dead[i] && (cur.prog[i] != cand.prog[i] ||
                                     cur.state[i] != cand.state[i] ||
                                     cur.wait[i] != cand.wait[i]))
                    stable = 0;
            }

            /* yeni aday: bir sonraki taramada dogrulanacak */
            if (!stable) {
                cand = cur;
                memcpy(cand_dead, dead, sizeof(dead));
                if (!have_cand) cand_since = cur.t;
                have_cand = 1;
            } else if (!episode ||
                       (s->cfg.recover && cur.t - last_action > RETRY_VICTIM_MS)) {
                int victim;
                /* 4) DOGRULANMIS YENI KILITLENME: raporla */
                if (!episode) {
                    victim = report_deadlock(s, &cur, dead, n_dead, cand_since);
                    episode = 1;
                    ep_snap = cur;
                    memcpy(ep_dead, dead, sizeof(dead));
                } else {
                    /* kurban secildi ama sistem hala kilitli: yeni kurban */
                    victim = choose_victim(s, &cur, dead, NULL, 0);
                    log_msg(LOG_ALERT, "    Kilitlenme sürüyor, yeni kurban aranıyor");
                }

                /* 5) Kurtarma: kurbana "islemini geri al" istegi gonder */
                if (s->cfg.recover && victim >= 0) {
                    char held[128];
                    held_str(s, cur.held[victim], held, sizeof(held));
                    log_msg(LOG_ALERT, "    KURBAN: %s (tutuyor %s; daha önce %u kez kurban) -> "
                            "işlemi geri alınacak", s->threads[victim].name, held,
                            g_victim_count[victim]);
                    g_victim_count[victim]++;
                    atomic_store(&s->threads[victim].abort_req, 1);
                } else if (!s->cfg.recover) {
                    log_msg(LOG_ALERT, "    Kurtarma kapalı (recover:off): sistem "
                            "süre dolana kadar kilitli kalacak");
                }
                last_action = cur.t;
            }
        }

        /* Periyodik durum raporu */
        if (s->status_ms > 0 && cur.t >= next_status) {
            report_status(s, &cur, last_cont);
            next_status += s->status_ms;
        }
    }

    log_msg(LOG_TRACE, "DEDEKTÖR sonlandı");
    return NULL;
}
