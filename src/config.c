/*
 * config.c
 * ---------------------------------------------------------------------------
 * Yapılandırma dosyası ayrıştırıcısının gerçekleştirimi.
 *
 * Ayrıştırma iki aşamada yapılır:
 *   1) Satır satır okuma: her satır yorumlardan ve boşluklardan temizlenir,
 *      biçimine göre (tampon, süre, bağlantı, zamanlama, seçenek) işlenir.
 *      Bağlantılardaki tampon adları bu aşamada yalnızca METİN olarak
 *      saklanır; çünkü bir tampon tanımlanmadan önce kullanılmış olabilir.
 *   2) Çözümleme ve doğrulama: tampon adları indekslere çevrilir, her iş
 *      parçacığının gerekli bilgileri (bağlantı, zamanlama) olup olmadığı
 *      kontrol edilir.
 * ---------------------------------------------------------------------------
 */
#include "config.h"
#include "utils.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LINE_LEN 256

/* 1. aşamada bağlantıların tampon adlarını geçici olarak tutan yapı */
typedef struct {
    char in_name[NAME_LEN];
    char out_name[NAME_LEN];
} pending_links_t;

/* ---------- küçük yardımcılar ---------- */

/* Satırdaki yorumu ("//" veya "#") kaldırır ve tüm boşlukları siler. */
static void clean_line(char *s)
{
    char *c = strstr(s, "//");
    if (c) *c = '\0';
    c = strchr(s, '#');
    if (c) *c = '\0';

    char *w = s;                       /* yazma işaretçisi */
    for (char *r = s; *r; r++)
        if (!isspace((unsigned char)*r))
            *w++ = *r;
    *w = '\0';
}

/* Metin, pozitif bir tamsayı mı? Değilse -1 döner. */
static int parse_uint(const char *s)
{
    if (!*s) return -1;
    long v = 0;
    for (const char *p = s; *p; p++) {
        if (!isdigit((unsigned char)*p)) return -1;
        v = v * 10 + (*p - '0');
        if (v > 1000000000L) return -1;     /* taşma koruması */
    }
    return (int)v;
}

/* Geçerli bir ad mı? (harf/rakam/_ ve harf ile başlar) */
static int valid_name(const char *s)
{
    size_t n = strlen(s);
    if (n == 0 || n >= NAME_LEN || !isalpha((unsigned char)s[0])) return 0;
    for (size_t i = 0; i < n; i++)
        if (!isalnum((unsigned char)s[i]) && s[i] != '_') return 0;
    return 1;
}

/* Ad bir iş parçacığı kimliği mi? Kural: 'P' veya 'C' + en az bir rakam.
 * Dönüş: 'P', 'C' veya 0 (iş parçacığı değil -> tampon adıdır). */
static char thread_kind(const char *s)
{
    if ((s[0] == 'P' || s[0] == 'C') && s[1] != '\0') {
        for (const char *p = s + 1; *p; p++)
            if (!isdigit((unsigned char)*p)) return 0;
        return s[0];
    }
    return 0;
}

static int find_buffer(const config_t *cfg, const char *name)
{
    for (int i = 0; i < cfg->n_buffers; i++)
        if (strcmp(cfg->buffers[i].name, name) == 0) return i;
    return -1;
}

/* Adı verilen iş parçacığını bulur; yoksa oluşturur. Hata: -1 */
static int get_thread(config_t *cfg, pending_links_t *pl,
                      const char *name, int line)
{
    for (int i = 0; i < cfg->n_threads; i++)
        if (strcmp(cfg->threads[i].name, name) == 0) return i;

    if (cfg->n_threads >= MAX_THREADS) {
        fprintf(stderr, "satır %d: en fazla %d iş parçacığı desteklenir\n",
                line, MAX_THREADS);
        return -1;
    }
    int i = cfg->n_threads++;
    thread_spec_t *t = &cfg->threads[i];
    memset(t, 0, sizeof(*t));
    snprintf(t->name, NAME_LEN, "%s", name);
    t->role    = (name[0] == 'P') ? ROLE_PRODUCER : ROLE_CONSUMER;
    t->in_buf  = -1;
    t->out_buf = -1;
    t->period_ms = -1;                 /* -1: henüz belirtilmedi */
    t->line    = line;
    pl[i].in_name[0] = pl[i].out_name[0] = '\0';
    return i;
}

/* Bir bağlantıda tampon adını kaydeder (aynı alan iki kez yazılamaz). */
static int set_link(char *slot, const char *buf, const char *who,
                    const char *what, int line)
{
    if (slot[0] != '\0' && strcmp(slot, buf) != 0) {
        fprintf(stderr, "satır %d: %s için birden fazla %s tamponu tanımlı "
                "(%s ve %s). Her iş parçacığının en fazla bir %s tamponu olabilir.\n",
                line, who, what, slot, buf, what);
        return -1;
    }
    snprintf(slot, NAME_LEN, "%s", buf);
    return 0;
}

/* ---------- satır türlerine göre işleyiciler ---------- */

/* "X>Y" veya "X>Cn>Y" biçimindeki bağlantı satırı */
static int parse_link(config_t *cfg, pending_links_t *pl, char *s, int line)
{
    char *parts[4];
    int   n = 0;
    char *save = NULL;
    for (char *tok = strtok_r(s, ">", &save); tok && n < 4;
         tok = strtok_r(NULL, ">", &save))
        parts[n++] = tok;

    for (int i = 0; i < n; i++)
        if (!valid_name(parts[i])) {
            fprintf(stderr, "satır %d: geçersiz ad '%s'\n", line, parts[i]);
            return -1;
        }

    if (n == 2 && thread_kind(parts[0]) == 'P' && !thread_kind(parts[1])) {
        /* Pn>X : üretici X'e üretir */
        int ti = get_thread(cfg, pl, parts[0], line);
        if (ti < 0) return -1;
        return set_link(pl[ti].out_name, parts[1], parts[0], "çıkış", line);
    }
    if (n == 2 && !thread_kind(parts[0]) && thread_kind(parts[1]) == 'C') {
        /* X>Cn : tüketici X'ten tüketir */
        int ti = get_thread(cfg, pl, parts[1], line);
        if (ti < 0) return -1;
        return set_link(pl[ti].in_name, parts[0], parts[1], "giriş", line);
    }
    if (n == 3 && !thread_kind(parts[0]) && thread_kind(parts[1]) == 'C' &&
        !thread_kind(parts[2])) {
        /* X>Cn>Y : tüketici X'ten alır, Y'ye üretir (dönüştürücü) */
        int ti = get_thread(cfg, pl, parts[1], line);
        if (ti < 0) return -1;
        if (set_link(pl[ti].in_name, parts[0], parts[1], "giriş", line) < 0)
            return -1;
        return set_link(pl[ti].out_name, parts[2], parts[1], "çıkış", line);
    }
    fprintf(stderr, "satır %d: bağlantı biçimi anlaşılamadı. Beklenen: "
            "Pn>X, X>Cn veya X>Cn>Y\n", line);
    return -1;
}

/* "anahtar:değer" biçimindeki satır (t, zamanlama veya seçenek) */
static int parse_keyvalue(config_t *cfg, pending_links_t *pl, char *s, int line)
{
    char *colon = strchr(s, ':');
    *colon = '\0';
    const char *key = s;
    const char *val = colon + 1;

    if (strcmp(key, "t") == 0) {
        int v = parse_uint(val);
        if (v <= 0) { fprintf(stderr, "satır %d: t pozitif tamsayı olmalı\n", line); return -1; }
        cfg->duration_s = v;
        return 0;
    }
    if (strcmp(key, "mode") == 0) {
        if (strcmp(val, "nested") == 0)       { cfg->nested = 1; cfg->ordered = 0; }
        else if (strcmp(val, "ordered") == 0) { cfg->nested = 1; cfg->ordered = 1; }
        else if (strcmp(val, "safe") == 0)    { cfg->nested = 0; cfg->ordered = 0; }
        else { fprintf(stderr, "satır %d: mode 'safe', 'nested' veya 'ordered' olmalı\n", line); return -1; }
        return 0;
    }
    if (strcmp(key, "hold") == 0) {
        int v = parse_uint(val);
        if (v < 0) { fprintf(stderr, "satır %d: hold negatif olmayan tamsayı olmalı\n", line); return -1; }
        cfg->hold_ms = v;
        return 0;
    }
    if (strcmp(key, "recover") == 0) {
        if (strcmp(val, "on") == 0)        cfg->recover = 1;
        else if (strcmp(val, "off") == 0)  cfg->recover = 0;
        else { fprintf(stderr, "satır %d: recover 'on' veya 'off' olmalı\n", line); return -1; }
        return 0;
    }
    if (strcmp(key, "seed") == 0) {
        int v = parse_uint(val);
        if (v < 0) { fprintf(stderr, "satır %d: seed tamsayı olmalı\n", line); return -1; }
        cfg->seed = (unsigned)v;
        return 0;
    }
    if (thread_kind(key)) {
        /* Pn:ms veya Cn:ms -> zamanlama */
        int v = parse_uint(val);
        if (v <= 0) {
            fprintf(stderr, "satır %d: %s için süre pozitif tamsayı (ms) olmalı\n", line, key);
            return -1;
        }
        int ti = get_thread(cfg, pl, key, line);
        if (ti < 0) return -1;
        cfg->threads[ti].period_ms = v;
        return 0;
    }
    fprintf(stderr, "satır %d: bilinmeyen anahtar '%s'\n", line, key);
    return -1;
}

/* "X[n]" biçimindeki tampon tanımı */
static int parse_buffer(config_t *cfg, char *s, int line)
{
    char *lb = strchr(s, '[');
    char *rb = strchr(s, ']');
    if (!rb || rb < lb || rb[1] != '\0') {
        fprintf(stderr, "satır %d: tampon biçimi X[boyut] olmalı\n", line);
        return -1;
    }
    *lb = '\0';
    *rb = '\0';
    if (!valid_name(s) || thread_kind(s)) {
        fprintf(stderr, "satır %d: geçersiz tampon adı '%s' (Pn/Cn biçimi "
                "iş parçacıklarına ayrılmıştır)\n", line, s);
        return -1;
    }
    int cap = parse_uint(lb + 1);
    if (cap <= 0) {
        fprintf(stderr, "satır %d: tampon boyutu pozitif tamsayı olmalı\n", line);
        return -1;
    }
    int bi = find_buffer(cfg, s);
    if (bi >= 0) {                 /* aynı tampon tekrar tanımlanırsa uyar */
        fprintf(stderr, "satır %d: '%s' tamponu yeniden tanımlandı, yeni boyut %d\n",
                line, s, cap);
        cfg->buffers[bi].capacity = cap;
        return 0;
    }
    if (cfg->n_buffers >= MAX_BUFFERS) {
        fprintf(stderr, "satır %d: en fazla %d tampon desteklenir\n", line, MAX_BUFFERS);
        return -1;
    }
    bi = cfg->n_buffers++;
    snprintf(cfg->buffers[bi].name, NAME_LEN, "%.*s", NAME_LEN - 1, s);
    cfg->buffers[bi].capacity = cap;
    return 0;
}

/* ---------- 2. aşama: çözümleme ve doğrulama ---------- */

static int resolve_and_validate(config_t *cfg, pending_links_t *pl)
{
    int errors = 0;

    if (cfg->duration_s <= 0) {
        fprintf(stderr, "uyarı: 't:' satırı yok, varsayılan 20 sn kullanılacak\n");
        cfg->duration_s = 20;
    }
    if (cfg->n_buffers == 0) {
        fprintf(stderr, "hata: en az bir tampon tanımlanmalı (ör. A[10])\n");
        errors++;
    }
    if (cfg->n_threads < 3) {
        fprintf(stderr, "hata: yapılandırmada en az 3 iş parçacığı olmalı (bulunan: %d)\n",
                cfg->n_threads);
        errors++;
    }

    for (int i = 0; i < cfg->n_threads; i++) {
        thread_spec_t *t = &cfg->threads[i];

        /* Tampon adlarını indekse çevir */
        if (pl[i].in_name[0]) {
            t->in_buf = find_buffer(cfg, pl[i].in_name);
            if (t->in_buf < 0) {
                fprintf(stderr, "hata: %s, tanımsız '%s' tamponunu kullanıyor\n",
                        t->name, pl[i].in_name);
                errors++;
            }
        }
        if (pl[i].out_name[0]) {
            t->out_buf = find_buffer(cfg, pl[i].out_name);
            if (t->out_buf < 0) {
                fprintf(stderr, "hata: %s, tanımsız '%s' tamponunu kullanıyor\n",
                        t->name, pl[i].out_name);
                errors++;
            }
        }

        /* Rol kuralları */
        if (t->role == ROLE_PRODUCER && !pl[i].out_name[0]) {
            fprintf(stderr, "hata: üretici %s için çıkış tamponu yok (ör. %s>A)\n",
                    t->name, t->name);
            errors++;
        }
        if (t->role == ROLE_CONSUMER && !pl[i].in_name[0]) {
            fprintf(stderr, "hata: tüketici %s için giriş tamponu yok (ör. A>%s)\n",
                    t->name, t->name);
            errors++;
        }
        if (t->period_ms <= 0) {
            fprintf(stderr, "hata: %s için zamanlama yok (ör. %s:10)\n", t->name, t->name);
            errors++;
        }
    }

    /* Hiç üreticisi veya tüketicisi olmayan tamponlar için uyarı */
    for (int b = 0; b < cfg->n_buffers; b++) {
        int adders = 0, removers = 0;
        for (int i = 0; i < cfg->n_threads; i++) {
            if (cfg->threads[i].out_buf == b) adders++;
            if (cfg->threads[i].in_buf  == b) removers++;
        }
        if (!adders)
            fprintf(stderr, "uyarı: %s tamponuna hiçbir iş parçacığı üretmiyor\n",
                    cfg->buffers[b].name);
        if (!removers)
            fprintf(stderr, "uyarı: %s tamponundan hiçbir iş parçacığı tüketmiyor "
                    "(tampon dolunca üreticiler süresiz bekler)\n", cfg->buffers[b].name);
    }
    return errors ? -1 : 0;
}

/* ---------- dış arayüz ---------- */

int config_load(const char *path, config_t *cfg)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        perror(path);
        return -1;
    }

    memset(cfg, 0, sizeof(*cfg));
    cfg->recover = 1;           /* varsayılan: kilitlenmeyi çöz */
    cfg->seed    = 12345u;

    pending_links_t pl[MAX_THREADS];
    char  line[LINE_LEN];
    int   lineno = 0, errors = 0;

    while (fgets(line, sizeof(line), f)) {
        lineno++;
        clean_line(line);
        if (line[0] == '\0') continue;          /* boş veya yorum satırı */

        int rc;
        if (strchr(line, '['))       rc = parse_buffer(cfg, line, lineno);
        else if (strchr(line, '>'))  rc = parse_link(cfg, pl, line, lineno);
        else if (strchr(line, ':'))  rc = parse_keyvalue(cfg, pl, line, lineno);
        else {
            fprintf(stderr, "satır %d: anlaşılamayan satır '%s'\n", lineno, line);
            rc = -1;
        }
        if (rc < 0) errors++;
    }
    fclose(f);

    if (errors) {
        fprintf(stderr, "%s: %d satırda hata bulundu\n", path, errors);
        return -1;
    }
    return resolve_and_validate(cfg, pl);
}

void config_print(const config_t *cfg)
{
    log_raw("---------------- YAPILANDIRMA ----------------\n");
    log_raw("Süre: %d sn | Kilit modu: %s", cfg->duration_s,
            cfg->ordered ? "ordered (iç içe, sabit global sıra)"
            : cfg->nested ? "nested (iç içe, zıt sıralı)" : "safe (iç içe kilit yok)");
    if (cfg->nested) log_raw(" | hold: %d ms", cfg->hold_ms);
    log_raw(" | Kurtarma: %s\n", cfg->recover ? "açık" : "kapalı");

    log_raw("Tamponlar:");
    for (int i = 0; i < cfg->n_buffers; i++)
        log_raw(" %s[%d]", cfg->buffers[i].name, cfg->buffers[i].capacity);
    log_raw("\nİş parçacıkları (%d):\n", cfg->n_threads);

    for (int i = 0; i < cfg->n_threads; i++) {
        const thread_spec_t *t = &cfg->threads[i];
        const char *in  = t->in_buf  >= 0 ? cfg->buffers[t->in_buf].name  : "-";
        const char *out = t->out_buf >= 0 ? cfg->buffers[t->out_buf].name : "-";
        const char *rol = t->role == ROLE_PRODUCER ? "üretici"
                        : (t->out_buf >= 0 ? "tüketici+üretici" : "tüketici");
        log_raw("  %-4s %-17s giriş:%-3s çıkış:%-3s periyot:%d ms\n",
                t->name, rol, in, out, t->period_ms);
    }
    log_raw("----------------------------------------------\n");
}
