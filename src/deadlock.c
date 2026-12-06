/*
 * deadlock.c
 * ---------------------------------------------------------------------------
 * Kilitlenme tespit modülünün gerçekleştirimi.
 *
 * MODEL
 * -----
 * Bir iş parçacığı üç şekilde bloke olabilir:
 *   (1) WAIT_LOCK X      : X tamponunun kilidini bekler.
 *                          Kilidi yalnızca SAHİBİ serbest bırakabilir.
 *                          -> Bekleme grafiğinde tek kenar:  T -> sahip(X)
 *   (2) WAIT_NOT_FULL X  : X dolu, yer açılmasını bekler.
 *                          X'ten çıkaran HERHANGİ BİR tüketici bunu çözebilir.
 *                          -> Kenarlar: T -> X'in tüm tüketicileri (VEYA)
 *   (3) WAIT_NOT_EMPTY X : X boş, veri gelmesini bekler.
 *                          X'e ekleyen HERHANGİ BİR iş parçacığı çözebilir.
 *                          -> Kenarlar: T -> X'in tüm üreticileri (VEYA)
 *
 * GRAFİK İNDİRGEME (graph reduction)
 * ---------------------------------
 *   Başlangıçta bloke olmayan (çalışan / uyuyan) iş parçacıkları "ilerleyebilir"
 *   olarak işaretlenir. Sonra sabit noktaya ulaşana kadar:
 *     - WAIT_LOCK X : kilit boşsa veya sahibi ilerleyebiliyorsa -> ilerleyebilir
 *     - WAIT_NOT_FULL X  : X artık dolu değilse veya X'in tüketicilerinden
 *                          biri ilerleyebiliyorsa -> ilerleyebilir
 *     - WAIT_NOT_EMPTY X : X artık boş değilse veya X'in üreticilerinden
 *                          biri ilerleyebiliyorsa -> ilerleyebilir
 *   İşaretlenemeyen iş parçacıkları KİLİTLENMİŞTİR: kimse onları
 *   uyandıramaz. (Kilitler için bu tam olarak "bekleme grafiğinde döngü"
 *   koşuluna, VEYA-beklemeleri için "düğüm (knot)" koşuluna denktir.)
 *
 * YANLIŞ ALARMI ÖNLEME
 * --------------------
 *   Anlık görüntü kilitsiz alındığı için çok kısa süreli tutarsızlıklar
 *   olabilir. Bu yüzden bir kilitlenme ancak ardışık iki taramada
 *   (>= DETECT_PERIOD_MS arayla) AYNI iş parçacıkları, AYNI durumda ve
 *   ilerleme sayaçları HİÇ DEĞİŞMEMİŞ olarak görülürse doğrulanır.
 *
 * KURTARMA (isteğe bağlı)
 * -----------------------
 *   Kilitlenmiş kümeden, kilit tutan ve en az ilerleme kaydetmiş iş
 *   parçacığı "kurban" seçilir; abort_req bayrağı kurulur. Kurban
 *   beklemesinden çıkar, tuttuğu kilitleri bırakır (rollback) ve kısa bir
 *   rastgele süre sonra yeniden dener. Böylece kilitlenme sıklığı
 *   ölçülebilir hale gelir.
 * ---------------------------------------------------------------------------
 */
#include "deadlock.h"
#include "buffer.h"
#include "utils.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define MAX_DOT_FILES   5       /* en fazla kaç olay için .dot yazılsın     */
#define RETRY_VICTIM_MS 200     /* kurtarma sürmüyorsa yeni kurban seçme süresi */
#define MAX_DL_RECORDS  1024

/* Bir taramadaki anlık görüntü */
typedef struct {
    double        t;
    int           state[MAX_THREADS];
    int           wait[MAX_THREADS];
    unsigned      held[MAX_THREADS];
    unsigned long prog[MAX_THREADS];
    int           owner[MAX_BUFFERS];
    int           count[MAX_BUFFERS];
} snapshot_t;

/* ------------------------------------------------------------------ */
/* Yardımcılar                                                         */
/* ------------------------------------------------------------------ */

static int is_wait_state(int s)
{
    return s == TS_WAIT_LOCK || s == TS_WAIT_NOT_FULL || s == TS_WAIT_NOT_EMPTY;
}

/* Sınırlı uzunluklu bir metne güvenli ekleme */
static void appendf(char *dst, size_t cap, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
static void appendf(char *dst, size_t cap, const char *fmt, ...)
{
    size_t len = strlen(dst);
    if (len >= cap - 1) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(dst + len, cap - len, fmt, ap);
    va_end(ap);
}

/* Tüm iş parçacıklarının ve kilitlerin anlık görüntüsünü alır */
static void take_snapshot(system_t *s, snapshot_t *sn)
{
    sn->t = now_ms();
    for (int i = 0; i < s->n_threads; i++) {
        thread_ctx_t *t = &s->threads[i];
        /* ilerleme sayacı önce okunur: sonra durum okunurken değişirse
         * bir sonraki taramada sayaç farkı yine yakalanır */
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
 * Grafik indirgeme. dead[i] = 1 -> i kilitlenmiş.
 * Dönüş: kilitlenmiş iş parçacığı sayısı.
 */
static int reduce(const system_t *s, const snapshot_t *sn, int *dead)
{
    int can[MAX_THREADS];
    for (int i = 0; i < s->n_threads; i++)
        can[i] = !is_wait_state(sn->state[i]) && sn->state[i] != TS_DONE;

    int changed = 1;
    while (changed) {                   /* sabit noktaya kadar tekrarla */
        changed = 0;
        for (int i = 0; i < s->n_threads; i++) {
            if (can[i] || !is_wait_state(sn->state[i])) continue;
            int w = sn->wait[i];
            if (w < 0 || w >= s->n_buffers) { can[i] = 1; changed = 1; continue; }
            const buffer_t *b = &s->buffers[w];
            int ok = 0;

            switch (sn->state[i]) {
            case TS_WAIT_LOCK: {
                int o = sn->owner[w];
                if (o < 0 || o == i) ok = (o < 0);           /* kilit boş */
                else if (can[o]) ok = 1;                      /* sahip ilerler */
                /* sahip, aynı tamponda koşul beklemesindeyse kilidi zaten
                 * bırakmak üzeredir (pthread_cond_wait kilidi bırakır) */
                else if ((sn->state[o] == TS_WAIT_NOT_FULL ||
                          sn->state[o] == TS_WAIT_NOT_EMPTY) && sn->wait[o] == w) ok = 1;
                break;
            }
            case TS_WAIT_NOT_FULL:
            case TS_WAIT_NOT_EMPTY: {
                /* Koşul beklemesinden dönebilmek için önce tamponun mutex'i
                 * yeniden alınmalıdır. Mutex başka birindeyse bu iş parçacığı
                 * fiilen o kilidi bekliyordur (kilit beklemesi gibi ele alınır). */
                int o = sn->owner[w];
                if (o >= 0 && o != i) {
                    ok = can[o] || ((sn->state[o] == TS_WAIT_NOT_FULL ||
                                     sn->state[o] == TS_WAIT_NOT_EMPTY) && sn->wait[o] == w);
                    break;
                }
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
            if (ok) { can[i] = 1; changed = 1; }
        }
    }

    int n = 0;
    for (int i = 0; i < s->n_threads; i++) {
        dead[i] = !can[i] && is_wait_state(sn->state[i]);
        n += dead[i];
    }
    return n;
}

/*
 * Kilitlenmiş küme içinde bekleme grafiği (wait-for graph) kenarlarını
 * oluşturur: adj[i][j] = 1 -> i, j'yi bekliyor.
 */
static void build_wfg(const system_t *s, const snapshot_t *sn, const int *dead,
                      unsigned char adj[MAX_THREADS][MAX_THREADS])
{
    memset(adj, 0, sizeof(unsigned char) * MAX_THREADS * MAX_THREADS);
    for (int i = 0; i < s->n_threads; i++) {
        if (!dead[i]) continue;
        int w = sn->wait[i];
        const buffer_t *b = &s->buffers[w];
        switch (sn->state[i]) {
        case TS_WAIT_LOCK:
            if (sn->owner[w] >= 0) adj[i][sn->owner[w]] = 1;
            break;
        case TS_WAIT_NOT_FULL:
        case TS_WAIT_NOT_EMPTY: {
            int o = sn->owner[w];
            if (o >= 0 && o != i) {            /* mutex'i yeniden alamıyor */
                adj[i][o] = 1;
                break;
            }
            const int *who = sn->state[i] == TS_WAIT_NOT_FULL ? b->removers : b->adders;
            int        n   = sn->state[i] == TS_WAIT_NOT_FULL ? b->n_removers : b->n_adders;
            for (int k = 0; k < n; k++)
                if (dead[who[k]]) adj[i][who[k]] = 1;
            break;
        }
        }
    }
}

/*
 * DFS ile döngü arar. Bulursa döngüdeki düğümleri cyc[] dizisine yazar
 * ve uzunluğu döndürür (bulamazsa 0).
 * Renkler: 0 = ziyaret edilmedi, 1 = yığında (gri), 2 = bitti (siyah).
 * Gri bir düğüme giden kenar = geri kenar = döngü.
 */
static int dfs_cycle(int u, int n, unsigned char adj[MAX_THREADS][MAX_THREADS],
                     int *color, int *parent, int *cyc)
{
    color[u] = 1;
    for (int v = 0; v < n; v++) {
        if (!adj[u][v]) continue;
        if (color[v] == 1) {                    /* geri kenar bulundu */
            int len = 0;
            for (int x = u; x != v && len < MAX_THREADS; x = parent[x])
                cyc[len++] = x;
            cyc[len++] = v;
            /* ters çevir: v -> ... -> u sırası */
            for (int a = 0, b = len - 1; a < b; a++, b--) {
                int tmp = cyc[a]; cyc[a] = cyc[b]; cyc[b] = tmp;
            }
            return len;
        }
        if (color[v] == 0) {
            parent[v] = u;
            int len = dfs_cycle(v, n, adj, color, parent, cyc);
            if (len) return len;
        }
    }
    color[u] = 2;
    return 0;
}

static int find_cycle(const system_t *s, const int *dead,
                      unsigned char adj[MAX_THREADS][MAX_THREADS], int *cyc)
{
    int color[MAX_THREADS] = {0}, parent[MAX_THREADS];
    for (int i = 0; i < s->n_threads; i++) parent[i] = -1;
    for (int i = 0; i < s->n_threads; i++)
        if (dead[i] && color[i] == 0) {
            int len = dfs_cycle(i, s->n_threads, adj, color, parent, cyc);
            if (len) return len;
        }
    return 0;
}

/* Bir iş parçacığının tuttuğu kilitleri "{A,B}" biçiminde yazar */
static void held_str(const system_t *s, unsigned mask, char *out, size_t cap)
{
    out[0] = '\0';
    appendf(out, cap, "{");
    int first = 1;
    for (int b = 0; b < s->n_buffers; b++)
        if (mask & (1u << b)) {
            appendf(out, cap, "%s%s", first ? "" : ",", s->buffers[b].name);
            first = 0;
        }
    appendf(out, cap, "}");
}

/* Bir iş parçacığının neyi beklediğini açıklayan metin */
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
        appendf(out, cap, "%s tamponunda boş yer (doluluk %d/%d)", bn, sn->count[w],
                s->buffers[w].capacity);
        break;
    case TS_WAIT_NOT_EMPTY:
        appendf(out, cap, "%s tamponunda veri (doluluk %d/%d)", bn, sn->count[w],
                s->buffers[w].capacity);
        break;
    }
    if (sn->state[i] != TS_WAIT_LOCK && sn->owner[w] >= 0 && sn->owner[w] != i)
        appendf(out, cap, "; uyandı ama %s kilidi %s tarafından tutuluyor", bn,
                s->threads[sn->owner[w]].name);
}

/* Kaynak Tahsis Grafiğini (RAG) Graphviz .dot biçiminde yazar */
static void write_dot(const system_t *s, const snapshot_t *sn, const int *dead,
                      const int *cyc, int cyc_len, int event_no)
{
    char path[512];
    snprintf(path, sizeof(path), "%s_%d.dot", s->dot_prefix, event_no);
    FILE *f = fopen(path, "w");
    if (!f) { log_msg(LOG_ALERT, "uyarı: %s yazılamadı", path); return; }

    int in_cycle[MAX_THREADS] = {0};
    for (int k = 0; k < cyc_len; k++) in_cycle[cyc[k]] = 1;

    fprintf(f, "// Kilitlenme #%d - Kaynak Tahsis Grafigi (t=%.1f ms)\n", event_no, sn->t);
    fprintf(f, "digraph RAG {\n  rankdir=LR;\n  node [fontname=\"Helvetica\"];\n");
    /* iş parçacıkları: daire; döngüdekiler kırmızı */
    for (int i = 0; i < s->n_threads; i++)
        if (dead[i])
            fprintf(f, "  %s [shape=circle%s];\n", s->threads[i].name,
                    in_cycle[i] ? ", color=red, penwidth=2" : "");
    /* tamponlar (kaynaklar): kutu */
    for (int b = 0; b < s->n_buffers; b++)
        fprintf(f, "  buf_%s [shape=box, label=\"%s\\n%d/%d\"];\n", s->buffers[b].name,
                s->buffers[b].name, sn->count[b], s->buffers[b].capacity);
    /* tahsis kenarları: kaynak -> sahibi */
    for (int i = 0; i < s->n_threads; i++)
        if (dead[i])
            for (int b = 0; b < s->n_buffers; b++)
                if (sn->held[i] & (1u << b))
                    fprintf(f, "  buf_%s -> %s [label=\"tutuyor\"];\n",
                            s->buffers[b].name, s->threads[i].name);
    /* istek kenarları: iş parçacığı -> kaynak */
    for (int i = 0; i < s->n_threads; i++) {
        if (!dead[i]) continue;
        const char *lbl = sn->state[i] == TS_WAIT_LOCK ? "kilit istiyor"
                        : sn->state[i] == TS_WAIT_NOT_FULL ? "yer bekliyor" : "veri bekliyor";
        fprintf(f, "  %s -> buf_%s [style=dashed, label=\"%s\"];\n",
                s->threads[i].name, s->buffers[sn->wait[i]].name, lbl);
    }
    fprintf(f, "}\n");
    fclose(f);
    log_msg(LOG_ALERT, "    Kaynak Tahsis Grafiği yazıldı: %s", path);
}

/*
 * Kurbanın "yanıt verebilir" olup olmadığı:
 *   - Kilit bekleyen (WAIT_LOCK) iş parçacığı zaman aşımlı beklediği için
 *     abort isteğini en geç 20 ms içinde görür.
 *   - Koşul bekleyen iş parçacığı ise pthread_cond_timedwait'ten dönerken
 *     tamponun mutex'ini YENİDEN ALMAK zorundadır; o mutex başkasındaysa
 *     (sahibi kendisi değilse) bu adımda süresiz bekler ve isteği göremez.
 *   - Daha önce kurban seçilip hâlâ yanıt vermemiş olan da atlanır.
 */
static int responsive(const system_t *s, const snapshot_t *sn, int i)
{
    if (atomic_load(&s->threads[i].abort_req)) return 0;
    if (sn->state[i] == TS_WAIT_LOCK) return 1;
    int o = sn->owner[sn->wait[i]];
    return o < 0 || o == i;
}

/* Kurban seçimi (öncelik sırasıyla):
 *   1) döngüdeki, kilit tutan ve yanıt verebilir iş parçacıkları
 *   2) kilitlenmiş kümedeki, kilit tutan ve yanıt verebilir olanlar
 *   3) elinde öğeyle yer bekleyen, yanıt verebilir bir dönüştürücü
 *   4) yanıt verebilir herhangi biri
 * Her grupta önce en az kurban seçilmiş olan (açlığı önlemek için), eşitlikte
 * en az ilerleme kaydetmiş (geri alınınca en az iş kaybı olan) seçilir. */
/* Her iş parçacığının kaç kez kurban seçildiği (yalnızca dedektör yazar).
 * Açlığı (starvation) önlemek için: aynı iş parçacığı sürekli kurban
 * seçilmesin diye önce EN AZ kurban seçilmiş olana bakılır. */
static unsigned g_victim_count[MAX_THREADS];

static int choose_victim(const system_t *s, const snapshot_t *sn, const int *dead,
                         const int *cyc, int cyc_len)
{
    int best = -1;
#define CONSIDER(i) do {                                                        \
        if (best < 0 || g_victim_count[(i)] < g_victim_count[best] ||          \
            (g_victim_count[(i)] == g_victim_count[best] &&                    \
             sn->prog[(i)] < sn->prog[best])) best = (i);                      \
    } while (0)

    for (int k = 0; k < cyc_len; k++) {
        int i = cyc[k];
        if (sn->held[i] && responsive(s, sn, i)) CONSIDER(i);
    }
    if (best >= 0) return best;
    for (int i = 0; i < s->n_threads; i++)
        if (dead[i] && sn->held[i] && responsive(s, sn, i)) CONSIDER(i);
    if (best >= 0) return best;
    for (int i = 0; i < s->n_threads; i++)
        if (dead[i] && sn->state[i] == TS_WAIT_NOT_FULL &&
            s->threads[i].role == ROLE_CONSUMER && responsive(s, sn, i)) CONSIDER(i);
    if (best >= 0) return best;
    for (int i = 0; i < s->n_threads; i++)
        if (dead[i] && responsive(s, sn, i)) CONSIDER(i);
#undef CONSIDER
    return best;
}

/* Doğrulanmış bir kilitlenmeyi kullanıcıya ayrıntılı olarak gösterir */
static int report_deadlock(system_t *s, const snapshot_t *sn, const int *dead,
                           int n_dead, double first_seen)
{
    deadlock_stats_t *dl = &s->dl;
    int no = ++dl->count;
    if (no <= MAX_DL_RECORDS) {
        dl->first_seen_ms[no - 1] = first_seen - s->start_ms;
        dl->detected_ms[no - 1]   = sn->t - s->start_ms;
        dl->resolved_ms[no - 1]   = -1;
        dl->sizes[no - 1]         = n_dead;
    }

    static unsigned char adj[MAX_THREADS][MAX_THREADS];
    int cyc[MAX_THREADS + 1];
    build_wfg(s, sn, dead, adj);
    int cyc_len = find_cycle(s, dead, adj, cyc);

    char line[1024], tmp[256];

    int in_cycle[MAX_THREADS] = {0};
    for (int k = 0; k < cyc_len; k++) in_cycle[cyc[k]] = 1;

    log_msg(LOG_ALERT, "!!! KİLİTLENME TESPİT EDİLDİ (#%d) - %d iş parçacığı kalıcı olarak bloke",
            no, n_dead);

    /* 1) Bloke iş parçacıkları: ne tutuyor, ne bekliyor.
     *    '*' : döngünün parçası, '-' : döngüdekiler yüzünden dolaylı bloke */
    log_msg(LOG_ALERT, "    Bloke iş parçacıkları (* = döngüde, - = dolaylı bloke):");
    for (int i = 0; i < s->n_threads; i++) {
        if (!dead[i]) continue;
        char held[128];
        held_str(s, sn->held[i], held, sizeof(held));
        wait_str(s, sn, i, tmp, sizeof(tmp));
        log_msg(LOG_ALERT, "     %c %-4s tutuyor %-6s bekliyor: %s",
                in_cycle[i] ? '*' : '-', s->threads[i].name, held, tmp);
    }

    /* 2) Bekleme grafiği kenarları */
    line[0] = '\0';
    for (int i = 0; i < s->n_threads; i++)
        for (int j = 0; j < s->n_threads; j++)
            if (adj[i][j])
                appendf(line, sizeof(line), "%s->%s ", s->threads[i].name,
                        s->threads[j].name);
    log_msg(LOG_ALERT, "    Bekleme grafiği (wait-for) kenarları: %s", line);

    /* 3) Döngüsel bekleme */
    if (cyc_len > 0) {
        line[0] = '\0';
        for (int k = 0; k < cyc_len; k++) {
            int i = cyc[k], j = cyc[(k + 1) % cyc_len];
            int w = sn->wait[i];
            appendf(line, sizeof(line), "%s =[%s %s]=> ", s->threads[i].name,
                    s->buffers[w].name,
                    sn->state[i] == TS_WAIT_LOCK ? "kilidi" : "koşulu");
            (void)j;
        }
        appendf(line, sizeof(line), "%s", s->threads[cyc[0]].name);
        log_msg(LOG_ALERT, "    DÖNGÜSEL BEKLEME (circular wait): %s", line);
    } else {
        log_msg(LOG_ALERT, "    Döngü bulunamadı: kalıcı bekleme (açlık/starvation)");
    }

    /* 4) Kaynak çekişmesi: her tamponun sahibi ve bekleyen sayısı */
    line[0] = '\0';
    for (int b = 0; b < s->n_buffers; b++) {
        int waiters = 0;
        for (int i = 0; i < s->n_threads; i++)
            if (dead[i] && sn->state[i] == TS_WAIT_LOCK && sn->wait[i] == b) waiters++;
        appendf(line, sizeof(line), "%s[sahibi:%s, kilit bekleyen:%d, doluluk:%d/%d] ",
                s->buffers[b].name,
                sn->owner[b] >= 0 ? s->threads[sn->owner[b]].name : "yok",
                waiters, sn->count[b], s->buffers[b].capacity);
    }
    log_msg(LOG_ALERT, "    Kaynak çekişmesi: %s", line);

    if (s->dot_prefix && no <= MAX_DOT_FILES)
        write_dot(s, sn, dead, cyc, cyc_len, no);

    return choose_victim(s, sn, dead, cyc, cyc_len);
}

/* Periyodik durum raporu: bloke iş parçacıkları ve kaynak çekişmesi */
static void report_status(system_t *s, const snapshot_t *sn, unsigned long *last_cont)
{
    int cnt[TS_DONE + 1] = {0};
    for (int i = 0; i < s->n_threads; i++) cnt[sn->state[i]]++;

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

/* ------------------------------------------------------------------ */
/* Dedektör iş parçacığı                                               */
/* ------------------------------------------------------------------ */
void *detector_main(void *arg)
{
    system_t *s = (system_t *)arg;

    static snapshot_t cur, cand;     /* şimdiki ve aday görüntü */
    static snapshot_t ep_snap;       /* raporlanan olayın görüntüsü */
    int    dead[MAX_THREADS], cand_dead[MAX_THREADS], ep_dead[MAX_THREADS] = {0};
    int    have_cand = 0;            /* bir önceki taramada kilitlenme adayı var mı */
    double cand_since = 0;
    int    episode = 0;              /* şu an raporlanmış bir kilitlenme var mı */
    double last_action = 0;          /* son kurban seçimi anı */
    unsigned long last_cont[MAX_BUFFERS] = {0};
    double next_status = s->start_ms + s->status_ms;

    log_msg(LOG_TRACE, "DEDEKTÖR başladı (tarama aralığı %d ms)", DETECT_PERIOD_MS);

    while (!atomic_load(&s->stop)) {
        sleep_ms(DETECT_PERIOD_MS);
        if (atomic_load(&s->stop)) break;

        take_snapshot(s, &cur);

        /* Ortalama doluluk için örnekleme */
        for (int b = 0; b < s->n_buffers; b++) {
            s->buffers[b].occ_sum += cur.count[b];
            s->buffers[b].occ_samples++;
        }

        int n_dead = reduce(s, &cur, dead);

        /* Raporlanmış olaydaki iş parçacıklarından biri ilerlediyse olay
         * çözülmüştür. (Kilitlenme 100 ms'den kısa sürede yeniden oluşabilir;
         * yalnızca "kilitli kimse yok" anını beklemek ardışık olayları tek
         * olay sayardı.) */
        int ep_progress = 0;
        if (episode)
            for (int i = 0; i < s->n_threads; i++)
                if (ep_dead[i] && cur.prog[i] != ep_snap.prog[i]) { ep_progress = 1; break; }

        if (n_dead == 0 || ep_progress) {
            /* Kilitlenme yok. Önceden raporlanmış bir olay varsa çözüldü. */
            if (episode) {
                int no = s->dl.count;
                if (no <= MAX_DL_RECORDS) s->dl.resolved_ms[no - 1] = cur.t - s->start_ms;
                log_msg(LOG_ALERT, "KİLİTLENME #%d ÇÖZÜLDÜ, sistem ilerliyor "
                        "(tespitten %.1f ms sonra)", no,
                        cur.t - s->start_ms - s->dl.detected_ms[no <= MAX_DL_RECORDS ? no - 1 : 0]);
            }
            episode = 0;
            have_cand = 0;
        }
        if (n_dead > 0) {
            /* Aday ile karşılaştır: aynı küme, aynı durum, ilerleme yok mu? */
            int stable = have_cand;
            for (int i = 0; stable && i < s->n_threads; i++) {
                if (dead[i] != cand_dead[i]) stable = 0;
                else if (dead[i] && (cur.prog[i] != cand.prog[i] ||
                                     cur.state[i] != cand.state[i] ||
                                     cur.wait[i] != cand.wait[i])) stable = 0;
            }

            if (!stable) {
                /* yeni aday: bir sonraki taramada doğrulanacak */
                cand = cur;
                memcpy(cand_dead, dead, sizeof(dead));
                if (!have_cand) cand_since = cur.t;
                have_cand = 1;
            } else if (!episode ||
                       (s->cfg.recover && cur.t - last_action > RETRY_VICTIM_MS)) {
                int victim;
                if (!episode) {
                    /* --- DOĞRULANMIŞ YENİ KİLİTLENME --- */
                    victim = report_deadlock(s, &cur, dead, n_dead, cand_since);
                    episode = 1;
                    ep_snap = cur;
                    memcpy(ep_dead, dead, sizeof(dead));
                } else {
                    /* kurban seçildi ama sistem hâlâ kilitli -> yeni kurban */
                    victim = choose_victim(s, &cur, dead, NULL, 0);
                    log_msg(LOG_ALERT, "    Kilitlenme sürüyor, yeni kurban aranıyor");
                }
                if (s->cfg.recover && victim >= 0) {
                    char held[128];
                    held_str(s, cur.held[victim], held, sizeof(held));
                    log_msg(LOG_ALERT, "    KURBAN: %s (tutuyor %s; daha önce %u kez kurban) -> "
                            "işlemi geri alınacak", s->threads[victim].name, held,
                            g_victim_count[victim]);
                    g_victim_count[victim]++;
                    atomic_store(&s->threads[victim].abort_req, 1);
                } else if (!s->cfg.recover) {
                    /* Bu dala olay başına yalnızca bir kez girilir */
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
