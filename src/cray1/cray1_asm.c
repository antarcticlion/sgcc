#include "cray1_defs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

typedef enum { VAL_PARCEL = 0, VAL_WORD = 1, VAL_BYTE = 2 } ValMode;
#define ASM_HASH_SZ 4096
typedef struct { char name[96]; uint32_t parcel_addr; int next_hash; } Label;
static uint32_t asm_hash(const char *s) {
    uint32_t h = 2166136261u;
    while (*s) { h ^= (uint8_t)(*s++); h *= 16777619u; }
    return h & (ASM_HASH_SZ - 1u);
}
typedef struct { char name[96]; int64_t val; } EquSym;

typedef struct {
    Label **label_blk; int nlabels; int nblk; int hash_head[ASM_HASH_SZ]; bool hash_init;
    EquSym *equs; int nequs; int cap_equs;
    uint16_t *parcels; int pc; int cap_parcels;
    bool count_only; // パス 1: 番地を数えるだけで、中身は溜めない
    bool oom;
    bool has_pending_byte; uint8_t pending_byte;
} AsmState;
// ラベル表は小さな塊で持つ（1 本の表を倍々に伸ばすと、数百 KB の連続領域がいる）
#define LABEL_BLK 128
#define LABEL(st, i) ((st)->label_blk[(i) / LABEL_BLK][(i) % LABEL_BLK])

static void asm_free(AsmState *st) {
    if (!st) return;
    for (int i = 0; i < st->nblk; i++) free(st->label_blk[i]);
    free(st->label_blk); free(st->equs); free(st->parcels); free(st);
}

static int add_label(AsmState *st, const char *name, uint32_t parcel_addr) {
    if (!st->hash_init) { for (int i = 0; i < ASM_HASH_SZ; i++) st->hash_head[i] = -1; st->hash_init = true; }
    uint32_t h = asm_hash(name);
    for (int i = st->hash_head[h]; i >= 0; i = LABEL(st, i).next_hash) {
        if (strcmp(LABEL(st, i).name, name) == 0) { LABEL(st, i).parcel_addr = parcel_addr; return 0; }
    }
    if (st->nlabels >= st->nblk * LABEL_BLK) {
        Label **nb = (Label **)realloc(st->label_blk, (size_t)(st->nblk + 1) * sizeof(*nb));
        if (!nb) { st->oom = true; return -1; }
        st->label_blk = nb;
        nb[st->nblk] = (Label *)malloc(LABEL_BLK * sizeof(Label));
        if (!nb[st->nblk]) { st->oom = true; return -1; }
        st->nblk++;
    }
    int idx = st->nlabels++;
    strncpy(LABEL(st, idx).name, name, 95); LABEL(st, idx).name[95] = '\0';
    LABEL(st, idx).parcel_addr = parcel_addr;
    LABEL(st, idx).next_hash = st->hash_head[h];
    st->hash_head[h] = idx;
    return 0;
}

static int add_equ(AsmState *st, const char *name, int64_t val) {
    for (int i = 0; i < st->nequs; i++) {
        if (strcmp(st->equs[i].name, name) == 0) { st->equs[i].val = val; return 0; }
    }
    if (st->nequs >= st->cap_equs) {
        int ncap = st->cap_equs ? st->cap_equs * 2 : 256;
        EquSym *ne = (EquSym *)realloc(st->equs, (size_t)ncap * sizeof(EquSym));
        if (!ne) return -1;
        st->equs = ne; st->cap_equs = ncap;
    }
    strncpy(st->equs[st->nequs].name, name, 95);
    st->equs[st->nequs].name[95] = '\0';
    st->equs[st->nequs].val = val;
    st->nequs++;
    return 0;
}

static char *trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
    return s;
}

static void strip_comment(char *s) {
    bool in_str = false, in_chr = false;
    for (int i = 0; s[i]; i++) {
        if (s[i] == '"' && !in_chr) in_str = !in_str;
        else if (s[i] == '\'' && !in_str) in_chr = !in_chr;
        else if ((in_str || in_chr) && s[i] == '\\' && s[i + 1]) i++;
        else if (!in_str && !in_chr && (s[i] == ';' || s[i] == '#')) { s[i] = '\0'; break; }
    }
}

static int find_label(const AsmState *st, const char *name, uint64_t *out, ValMode mode) {
    if (!st->hash_init) return 0;
    uint32_t h = asm_hash(name);
    for (int i = st->hash_head[h]; i >= 0; i = LABEL(st, i).next_hash) {
        if (strcmp(LABEL(st, i).name, name) == 0) {
            uint64_t p = LABEL(st, i).parcel_addr;
            if (mode == VAL_WORD) *out = p >> 2;
            else if (mode == VAL_BYTE) *out = p << 1;
            else *out = p;
            return 1;
        }
    }
    return 0;
}

static int find_equ(const AsmState *st, const char *name, int64_t *out) {
    for (int i = 0; i < st->nequs; i++) {
        if (strcmp(st->equs[i].name, name) == 0) { *out = st->equs[i].val; return 1; }
    }
    return 0;
}

static int parse_reg(const char *tok, char prefix) {
    if (!tok || toupper((unsigned char)tok[0]) != prefix || !isdigit((unsigned char)tok[1])) return -1;
    char *end = NULL;
    long v = strtol(tok + 1, &end, 10);
    if (!end || *end != '\0' || v < 0) return -1;
    if ((prefix == 'A' || prefix == 'S' || prefix == 'V') && v > 7) return -1;
    if ((prefix == 'B' || prefix == 'T') && v > 63) return -1;
    return (int)v;
}

static int64_t parse_atom(const AsmState *st, const char *tok, int pass, ValMode def_mode, bool *ok) {
    if (!tok || !*tok) { *ok = false; return 0; }
    if (tok[0] == '\'') {
        if (tok[1] == '\\' && tok[2]) {
            switch (tok[2]) {
            case 'n': return '\n'; case 'r': return '\r'; case 't': return '\t';
            case '0': return '\0'; case '\\': return '\\'; case '\'': return '\'';
            default: return (unsigned char)tok[2];
            }
        }
        return (unsigned char)tok[1];
    }
    if (isdigit((unsigned char)tok[0]) || ((tok[0] == '-' || tok[0] == '+') && isdigit((unsigned char)tok[1]))) {
        char *end = NULL;
        int64_t v = (int64_t)strtoull(tok, &end, 0);
        if (end && *end == '\0') return v;
    }
    size_t len = strlen(tok);
    if (len >= 4 && tok[1] == '(' && tok[len - 1] == ')') {
        char m = (char)toupper((unsigned char)tok[0]);
        if (m == 'W' || m == 'B' || m == 'P') {
            char inner[96];
            size_t ilen = len - 3;
            if (ilen >= sizeof(inner)) ilen = sizeof(inner) - 1;
            memcpy(inner, tok + 2, ilen); inner[ilen] = '\0';
            ValMode vm = (m == 'W') ? VAL_WORD : (m == 'B' ? VAL_BYTE : VAL_PARCEL);
            uint64_t lv = 0;
            if (find_label(st, inner, &lv, vm)) return (int64_t)lv;
            if (pass == 2) *ok = false;
            return 0;
        }
    }
    int64_t ev = 0;
    if (find_equ(st, tok, &ev)) return ev;
    uint64_t lv = 0;
    if (find_label(st, tok, &lv, def_mode)) return (int64_t)lv;
    if (pass == 2) *ok = false;
    return 0;
}

static uint64_t parse_val64(const AsmState *st, const char *tok, int pass, ValMode def_mode, bool *ok) {
    *ok = true;
    if (!tok || !*tok) { *ok = false; return 0; }
    int paren = 0; bool in_chr = false;
    for (int i = 1; tok[i]; i++) {
        if (tok[i] == '\'') in_chr = !in_chr;
        else if (!in_chr && tok[i] == '(') paren++;
        else if (!in_chr && tok[i] == ')') paren--;
        else if (!in_chr && paren == 0 && (tok[i] == '+' || tok[i] == '-')) {
            char lhs[128];
            size_t llen = (size_t)i;
            if (llen >= sizeof(lhs)) llen = sizeof(lhs) - 1;
            memcpy(lhs, tok, llen); lhs[llen] = '\0';
            bool ok1 = true, ok2 = true;
            int64_t v1 = parse_atom(st, lhs, pass, def_mode, &ok1);
            int64_t v2 = (int64_t)parse_val64(st, tok + i + 1, pass, def_mode, &ok2);
            *ok = ok1 && ok2;
            return (uint64_t)(tok[i] == '+' ? (v1 + v2) : (v1 - v2));
        }
    }
    return (uint64_t)parse_atom(st, tok, pass, def_mode, ok);
}

static inline uint16_t enc1(int gh, int i, int j, int k) {
    return (uint16_t)(((gh & 0x7F) << 9) | ((i & 7) << 6) | ((j & 7) << 3) | (k & 7));
}
static inline uint16_t enc1_jk(int gh, int i, int jk) {
    return (uint16_t)(((gh & 0x7F) << 9) | ((i & 7) << 6) | (jk & 0x3F));
}

static int ensure_parcel_cap(AsmState *st, int extra) {
    if (st->pc + extra <= st->cap_parcels) return 0;
    int ncap = st->cap_parcels * 2;
    if (ncap < st->pc + extra) ncap = st->pc + extra;
    uint16_t *np = (uint16_t *)realloc(st->parcels, (size_t)ncap * sizeof(uint16_t));
    if (!np) { st->oom = true; return -1; }
    st->parcels = np; st->cap_parcels = ncap;
    return 0;
}

static void put_parcel(AsmState *st, uint16_t p) {
    if (st->count_only) { st->pc++; return; }
    if (ensure_parcel_cap(st, 1) == 0) st->parcels[st->pc++] = p;
}

static void flush_pending_byte(AsmState *st) {
    if (st->has_pending_byte) {
        put_parcel(st, (uint16_t)((uint16_t)st->pending_byte << 8));
        st->has_pending_byte = false; st->pending_byte = 0;
    }
}

static void emit1(AsmState *st, uint16_t p) {
    flush_pending_byte(st);
    put_parcel(st, p);
}
static void emit2(AsmState *st, int gh, int i, uint32_t exp) {
    emit1(st, enc1_jk(gh, i, (int)((exp >> 16) & 0x3F)));
    emit1(st, (uint16_t)(exp & 0xFFFFu));
}
static void emit_byte(AsmState *st, uint8_t b) {
    if (!st->has_pending_byte) { st->pending_byte = b; st->has_pending_byte = true; }
    else {
        uint16_t p = (uint16_t)(((uint16_t)st->pending_byte << 8) | b);
        st->has_pending_byte = false; st->pending_byte = 0;
        put_parcel(st, p);
    }
}
static void emit_word64(AsmState *st, uint64_t w) {
    flush_pending_byte(st);
    while (st->pc & 3) emit1(st, 0);
    emit1(st, (uint16_t)((w >> 48) & 0xFFFFu));
    emit1(st, (uint16_t)((w >> 32) & 0xFFFFu));
    emit1(st, (uint16_t)((w >> 16) & 0xFFFFu));
    emit1(st, (uint16_t)(w & 0xFFFFu));
}

static int tokenize(char *line, char *toks[], int max_toks) {
    int n = 0; char *p = line;
    while (*p && n < max_toks) {
        while (*p && (isspace((unsigned char)*p) || *p == ',')) p++;
        if (!*p) break;
        if (*p == '"' || *p == '\'') {
            char q = *p;
            toks[n++] = p++;
            while (*p && *p != q) { if (*p == '\\' && p[1]) p++; p++; }
            if (*p == q) p++;
            if (*p) *p++ = '\0';
        } else {
            toks[n++] = p;
            while (*p && !isspace((unsigned char)*p) && *p != ',') p++;
            if (*p) *p++ = '\0';
        }
    }
    return n;
}

static void emit_escaped_string(AsmState *st, const char *quoted, bool nul_term, bool pad_word) {
    const char *s = quoted + 1;
    size_t slen = strlen(s);
    if (slen > 0 && s[slen - 1] == '"') slen--;
    for (size_t i = 0; i < slen; i++) {
        uint8_t ch = (uint8_t)s[i];
        if (ch == '\\' && i + 1 < slen) {
            i++;
            switch (s[i]) {
            case 'n': ch = '\n'; break; case 'r': ch = '\r'; break;
            case 't': ch = '\t'; break; case '0': ch = '\0'; break;
            case '\\': ch = '\\'; break; case '"': ch = '"'; break;
            case 'x': {
                char hx[3] = {0, 0, 0};
                if (i + 1 < slen && isxdigit((unsigned char)s[i + 1])) hx[0] = s[++i];
                if (i + 1 < slen && isxdigit((unsigned char)s[i + 1])) hx[1] = s[++i];
                ch = (uint8_t)strtoul(hx, NULL, 16);
                break;
            }
            default: ch = (uint8_t)s[i]; break;
            }
        }
        emit_byte(st, ch);
    }
    if (nul_term) emit_byte(st, 0);
    if (pad_word) { flush_pending_byte(st); while (st->pc & 3) emit1(st, 0); }
}

static int check_reg(int r, bool *ok) { if (r < 0) { *ok = false; return 0; } return r; }

// 断片の列から 1 行ずつ取り出す（書き換えてよい写しを返す）
typedef struct {
    const cray1_span_t *spans; int nspans, si; size_t off;
    char *buf; size_t cap;
} LineReader;

static char *next_line(AsmState *st, LineReader *r) {
    size_t len = 0;
    bool got = false, done = false;
    while (!done && r->si < r->nspans) {
        const cray1_span_t *s = &r->spans[r->si];
        if (r->off >= s->n) { r->si++; r->off = 0; continue; }
        const char *b = s->p + r->off;
        const char *nl = (const char *)memchr(b, '\n', s->n - r->off);
        size_t n = nl ? (size_t)(nl - b) : s->n - r->off;
        if (len + n + 1 > r->cap) {
            size_t nc = r->cap ? r->cap * 2 : 1024;
            while (nc < len + n + 1) nc *= 2;
            char *nb = (char *)realloc(r->buf, nc);
            if (!nb) { st->oom = true; return NULL; }
            r->buf = nb; r->cap = nc;
        }
        memcpy(r->buf + len, b, n);
        len += n; r->off += n + (nl ? 1u : 0u);
        got = true; done = nl != NULL;
    }
    if (!got) return NULL;
    r->buf[len] = '\0';
    return r->buf;
}

static int assemble_pass(AsmState *st, const cray1_span_t *spans, int nspans, int pass,
                         char *err_buf, size_t err_size) {
    LineReader rd = { .spans = spans, .nspans = nspans };
    st->pc = 0; st->has_pending_byte = false; st->pending_byte = 0;
    st->count_only = (pass == 1);
    int lineno = 0; char *line;
    while ((line = next_line(st, &rd)) != NULL) {
        lineno++;
        strip_comment(line);
        char *t = trim(line);

        while (*t) {
            char *colon = strchr(t, ':');
            if (colon && colon > t && (colon[1] == '\0' || isspace((unsigned char)colon[1]))) {
                bool valid_lbl = true;
                for (char *q = t; q < colon; q++) {
                    if (isspace((unsigned char)*q) || *q == '"' || *q == '\'') { valid_lbl = false; break; }
                }
                if (!valid_lbl) break;
                *colon = '\0';
                char *lbl = trim(t);
                flush_pending_byte(st);
                if (pass == 1 && add_label(st, lbl, (uint32_t)st->pc) != 0) { free(rd.buf); return -1; }
                t = trim(colon + 1);
            } else break;
        }

        if (*t) {
            char *toks[32] = {0};
            int nt = tokenize(t, toks, 32);
            if (nt > 0) {
                char op[32]; size_t k;
                for (k = 0; k < sizeof(op) - 1 && toks[0][k]; k++) op[k] = (char)toupper((unsigned char)toks[0][k]);
                op[k] = '\0';
                bool ok = true;

                if (strcmp(op, ".ALIGN") == 0) { flush_pending_byte(st); while (st->pc & 3) emit1(st, 0001 << 9); }
                else if (strcmp(op, ".ALIGN0") == 0) { flush_pending_byte(st); while (st->pc & 3) emit1(st, 0); }
                else if (strcmp(op, ".EQU") == 0 && nt >= 3) { uint64_t v = parse_val64(st, toks[2], pass, VAL_PARCEL, &ok); if (ok) add_equ(st, toks[1], (int64_t)v); }
                else if (strcmp(op, ".WORD") == 0 && nt >= 2) { for (int idx = 1; idx < nt && ok; idx++) emit_word64(st, parse_val64(st, toks[idx], pass, VAL_BYTE, &ok)); }
                else if (strcmp(op, ".DOUBLE") == 0 && nt >= 2) {
                    for (int idx = 1; idx < nt && ok; idx++) {
                        char *end = NULL; double d = strtod(toks[idx], &end);
                        if (!end || *end != '\0') { ok = false; break; }
                        emit_word64(st, double_to_cray1_fp(d));
                    }
                }
                else if (strcmp(op, ".BYTE") == 0 && nt >= 2) { for (int idx = 1; idx < nt && ok; idx++) emit_byte(st, (uint8_t)(parse_val64(st, toks[idx], pass, VAL_BYTE, &ok) & 0xFFu)); }
                else if (strcmp(op, ".ASCII") == 0 && nt >= 2 && toks[1][0] == '"') { flush_pending_byte(st); while (st->pc & 3) emit1(st, 0); emit_escaped_string(st, toks[1], true, true); }
                else if (strcmp(op, ".ASCIZ") == 0 && nt >= 2 && toks[1][0] == '"') { emit_escaped_string(st, toks[1], true, false); }
                else if (strcmp(op, ".BYTES") == 0 && nt >= 2 && toks[1][0] == '"') { emit_escaped_string(st, toks[1], false, false); }
                else if (strcmp(op, ".SPACE") == 0 && nt >= 2) { uint64_t n = parse_val64(st, toks[1], pass, VAL_BYTE, &ok); for (uint64_t b = 0; b < n; b++) emit_byte(st, 0); }
                else if (strcmp(op, "ERR") == 0 || strcmp(op, "HALT") == 0) emit1(st, enc1(0000, 0, 0, 0));
                else if (strcmp(op, "PASS") == 0 || strcmp(op, "NOP") == 0) emit1(st, enc1(0001, 0, 0, 0));
                else if (strcmp(op, "PUTC") == 0 && nt >= 2) emit1(st, enc1(0001, 1, 0, check_reg(parse_reg(toks[1], 'S'), &ok)));
                else if (strcmp(op, "GETC") == 0 && nt >= 2) emit1(st, enc1(0001, 2, 0, check_reg(parse_reg(toks[1], 'S'), &ok)));
                else if (strcmp(op, "PUTS") == 0 && nt >= 2) emit1(st, enc1(0001, 3, 0, check_reg(parse_reg(toks[1], 'A'), &ok)));
                else if (strcmp(op, "SYSCALL") == 0) emit1(st, enc1(0001, 4, 0, 0));
                else if (strcmp(op, "VL") == 0 && nt >= 2) emit1(st, enc1(0002, 0, 0, check_reg(parse_reg(toks[1], 'A'), &ok)));
                else if (strcmp(op, "VM") == 0 && nt >= 2) emit1(st, enc1(0003, 0, check_reg(parse_reg(toks[1], 'S'), &ok), 0));
                else if (strcmp(op, "EX") == 0) emit1(st, enc1(0004, 0, 0, 0));
                else if (strcmp(op, "J") == 0 && nt >= 2) { int b = parse_reg(toks[1], 'B'); if (b >= 0) emit1(st, enc1_jk(0005, 0, b)); else emit2(st, 0006, 0, (uint32_t)parse_val64(st, toks[1], pass, VAL_PARCEL, &ok)); }
                else if (strcmp(op, "R") == 0 && nt >= 2) emit2(st, 0007, 0, (uint32_t)parse_val64(st, toks[1], pass, VAL_PARCEL, &ok));
                else if (strcmp(op, "JAZ") == 0 && nt >= 2) emit2(st, 0010, 0, (uint32_t)parse_val64(st, toks[1], pass, VAL_PARCEL, &ok));
                else if (strcmp(op, "JAN") == 0 && nt >= 2) emit2(st, 0011, 0, (uint32_t)parse_val64(st, toks[1], pass, VAL_PARCEL, &ok));
                else if (strcmp(op, "JAP") == 0 && nt >= 2) emit2(st, 0012, 0, (uint32_t)parse_val64(st, toks[1], pass, VAL_PARCEL, &ok));
                else if (strcmp(op, "JAM") == 0 && nt >= 2) emit2(st, 0013, 0, (uint32_t)parse_val64(st, toks[1], pass, VAL_PARCEL, &ok));
                else if (strcmp(op, "JSZ") == 0 && nt >= 2) emit2(st, 0014, 0, (uint32_t)parse_val64(st, toks[1], pass, VAL_PARCEL, &ok));
                else if (strcmp(op, "JSN") == 0 && nt >= 2) emit2(st, 0015, 0, (uint32_t)parse_val64(st, toks[1], pass, VAL_PARCEL, &ok));
                else if (strcmp(op, "JSP") == 0 && nt >= 2) emit2(st, 0016, 0, (uint32_t)parse_val64(st, toks[1], pass, VAL_PARCEL, &ok));
                else if (strcmp(op, "JSM") == 0 && nt >= 2) emit2(st, 0017, 0, (uint32_t)parse_val64(st, toks[1], pass, VAL_PARCEL, &ok));
                else if (strcmp(op, "AMOV") == 0 && nt >= 3) { int r = check_reg(parse_reg(toks[1], 'A'), &ok); emit2(st, 0020, r, (uint32_t)parse_val64(st, toks[2], pass, VAL_WORD, &ok)); }
                else if (strcmp(op, "ANEG") == 0 && nt >= 3) { int r = check_reg(parse_reg(toks[1], 'A'), &ok); emit2(st, 0021, r, (uint32_t)parse_val64(st, toks[2], pass, VAL_WORD, &ok)); }
                else if (strcmp(op, "AIMM") == 0 && nt >= 3) { int r = check_reg(parse_reg(toks[1], 'A'), &ok); emit1(st, enc1_jk(0022, r, (int)parse_val64(st, toks[2], pass, VAL_PARCEL, &ok))); }
                else if (strcmp(op, "A2S") == 0 && nt >= 3) emit1(st, enc1(0023, check_reg(parse_reg(toks[1], 'A'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), 0));
                else if (strcmp(op, "A2B") == 0 && nt >= 3) emit1(st, enc1_jk(0024, check_reg(parse_reg(toks[1], 'A'), &ok), check_reg(parse_reg(toks[2], 'B'), &ok)));
                else if (strcmp(op, "B2A") == 0 && nt >= 3) emit1(st, enc1_jk(0025, check_reg(parse_reg(toks[2], 'A'), &ok), check_reg(parse_reg(toks[1], 'B'), &ok)));
                else if (strcmp(op, "SPOP") == 0 && nt >= 3) emit1(st, enc1(0026, check_reg(parse_reg(toks[1], 'A'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), 0));
                else if (strcmp(op, "SPAR") == 0 && nt >= 3) emit1(st, enc1(0026, check_reg(parse_reg(toks[1], 'A'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), 1));
                else if (strcmp(op, "SLZC") == 0 && nt >= 3) emit1(st, enc1(0027, check_reg(parse_reg(toks[1], 'A'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), 0));
                else if (strcmp(op, "AADD") == 0 && nt >= 4) emit1(st, enc1(0030, check_reg(parse_reg(toks[1], 'A'), &ok), check_reg(parse_reg(toks[2], 'A'), &ok), check_reg(parse_reg(toks[3], 'A'), &ok)));
                else if (strcmp(op, "ASUB") == 0 && nt >= 4) emit1(st, enc1(0031, check_reg(parse_reg(toks[1], 'A'), &ok), check_reg(parse_reg(toks[2], 'A'), &ok), check_reg(parse_reg(toks[3], 'A'), &ok)));
                else if (strcmp(op, "AMUL") == 0 && nt >= 4) emit1(st, enc1(0032, check_reg(parse_reg(toks[1], 'A'), &ok), check_reg(parse_reg(toks[2], 'A'), &ok), check_reg(parse_reg(toks[3], 'A'), &ok)));
                else if (strcmp(op, "ARTC") == 0 && nt >= 2) emit1(st, enc1(0033, check_reg(parse_reg(toks[1], 'A'), &ok), 0, 0));
                else if (strcmp(op, "BLD") == 0 && nt >= 3) emit1(st, enc1_jk(0034, check_reg(parse_reg(toks[2], 'A'), &ok), check_reg(parse_reg(toks[1], 'B'), &ok)));
                else if (strcmp(op, "BST") == 0 && nt >= 3) emit1(st, enc1_jk(0035, check_reg(parse_reg(toks[2], 'A'), &ok), check_reg(parse_reg(toks[1], 'B'), &ok)));
                else if (strcmp(op, "TLD") == 0 && nt >= 3) emit1(st, enc1_jk(0036, check_reg(parse_reg(toks[2], 'A'), &ok), check_reg(parse_reg(toks[1], 'T'), &ok)));
                else if (strcmp(op, "TST") == 0 && nt >= 3) emit1(st, enc1_jk(0037, check_reg(parse_reg(toks[2], 'A'), &ok), check_reg(parse_reg(toks[1], 'T'), &ok)));
                else if (strcmp(op, "SMOV") == 0 && nt >= 3) { int r = check_reg(parse_reg(toks[1], 'S'), &ok); emit2(st, 0040, r, (uint32_t)parse_val64(st, toks[2], pass, VAL_BYTE, &ok)); }
                else if (strcmp(op, "SNEG") == 0 && nt >= 3) { int r = check_reg(parse_reg(toks[1], 'S'), &ok); emit2(st, 0041, r, (uint32_t)parse_val64(st, toks[2], pass, VAL_BYTE, &ok)); }
                else if (strcmp(op, "SMASKL") == 0 && nt >= 3) { int r = check_reg(parse_reg(toks[1], 'S'), &ok); emit1(st, enc1_jk(0042, r, (int)parse_val64(st, toks[2], pass, VAL_PARCEL, &ok))); }
                else if (strcmp(op, "SMASKR") == 0 && nt >= 3) { int r = check_reg(parse_reg(toks[1], 'S'), &ok); emit1(st, enc1_jk(0043, r, (int)parse_val64(st, toks[2], pass, VAL_PARCEL, &ok))); }
                else if (strcmp(op, "SAND") == 0 && nt >= 4) emit1(st, enc1(0044, check_reg(parse_reg(toks[1], 'S'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'S'), &ok)));
                else if (strcmp(op, "SANDN") == 0 && nt >= 4) emit1(st, enc1(0045, check_reg(parse_reg(toks[1], 'S'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'S'), &ok)));
                else if (strcmp(op, "SXOR") == 0 && nt >= 4) emit1(st, enc1(0046, check_reg(parse_reg(toks[1], 'S'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'S'), &ok)));
                else if (strcmp(op, "SOR") == 0 && nt >= 4) emit1(st, enc1(0047, check_reg(parse_reg(toks[1], 'S'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'S'), &ok)));
                else if (strcmp(op, "SMERGE") == 0 && nt >= 4) emit1(st, enc1(0050, check_reg(parse_reg(toks[1], 'S'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'S'), &ok)));
                else if (strcmp(op, "SSHL0") == 0 && nt >= 3) emit1(st, enc1_jk(0052, check_reg(parse_reg(toks[1], 'S'), &ok), (int)parse_val64(st, toks[2], pass, VAL_PARCEL, &ok)));
                else if (strcmp(op, "SSHR0") == 0 && nt >= 3) emit1(st, enc1_jk(0053, check_reg(parse_reg(toks[1], 'S'), &ok), (int)parse_val64(st, toks[2], pass, VAL_PARCEL, &ok)));
                else if (strcmp(op, "SSHL") == 0 && nt >= 3) emit1(st, enc1_jk(0054, check_reg(parse_reg(toks[1], 'S'), &ok), (int)parse_val64(st, toks[2], pass, VAL_PARCEL, &ok)));
                else if (strcmp(op, "SSHR") == 0 && nt >= 3) emit1(st, enc1_jk(0055, check_reg(parse_reg(toks[1], 'S'), &ok), (int)parse_val64(st, toks[2], pass, VAL_PARCEL, &ok)));
                else if (strcmp(op, "SVSHL") == 0 && nt >= 4) emit1(st, enc1(0056, check_reg(parse_reg(toks[1], 'S'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'A'), &ok)));
                else if (strcmp(op, "SVSHR") == 0 && nt >= 4) emit1(st, enc1(0057, check_reg(parse_reg(toks[1], 'S'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'A'), &ok)));
                else if (strcmp(op, "SADD") == 0 && nt >= 4) emit1(st, enc1(0060, check_reg(parse_reg(toks[1], 'S'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'S'), &ok)));
                else if (strcmp(op, "SSUB") == 0 && nt >= 4) emit1(st, enc1(0061, check_reg(parse_reg(toks[1], 'S'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'S'), &ok)));
                else if (strcmp(op, "SFADD") == 0 && nt >= 4) emit1(st, enc1(0062, check_reg(parse_reg(toks[1], 'S'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'S'), &ok)));
                else if (strcmp(op, "SFSUB") == 0 && nt >= 4) emit1(st, enc1(0063, check_reg(parse_reg(toks[1], 'S'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'S'), &ok)));
                else if (strcmp(op, "SFMUL") == 0 && nt >= 4) emit1(st, enc1(0064, check_reg(parse_reg(toks[1], 'S'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'S'), &ok)));
                else if (strcmp(op, "SFMULH") == 0 && nt >= 4) emit1(st, enc1(0065, check_reg(parse_reg(toks[1], 'S'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'S'), &ok)));
                else if (strcmp(op, "SFMULR") == 0 && nt >= 4) emit1(st, enc1(0066, check_reg(parse_reg(toks[1], 'S'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'S'), &ok)));
                else if (strcmp(op, "SFRECIT") == 0 && nt >= 4) emit1(st, enc1(0067, check_reg(parse_reg(toks[1], 'S'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'S'), &ok)));
                else if (strcmp(op, "SFREC") == 0 && nt >= 3) emit1(st, enc1(0070, check_reg(parse_reg(toks[1], 'S'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), 0));
                else if (strcmp(op, "S2A") == 0 && nt >= 3) emit1(st, enc1(0071, check_reg(parse_reg(toks[1], 'S'), &ok), check_reg(parse_reg(toks[2], 'A'), &ok), 0));
                else if (strcmp(op, "SRTC") == 0 && nt >= 2) emit1(st, enc1(0072, check_reg(parse_reg(toks[1], 'S'), &ok), 0, 0));
                else if (strcmp(op, "SVM") == 0 && nt >= 2) emit1(st, enc1(0073, check_reg(parse_reg(toks[1], 'S'), &ok), 0, 0));
                else if (strcmp(op, "S2T") == 0 && nt >= 3) emit1(st, enc1_jk(0074, check_reg(parse_reg(toks[1], 'S'), &ok), check_reg(parse_reg(toks[2], 'T'), &ok)));
                else if (strcmp(op, "T2S") == 0 && nt >= 3) emit1(st, enc1_jk(0075, check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[1], 'T'), &ok)));
                else if (strcmp(op, "S2V") == 0 && nt >= 4) emit1(st, enc1(0076, check_reg(parse_reg(toks[1], 'S'), &ok), check_reg(parse_reg(toks[2], 'V'), &ok), check_reg(parse_reg(toks[3], 'A'), &ok)));
                else if (strcmp(op, "V2S") == 0 && nt >= 4) emit1(st, enc1(0077, check_reg(parse_reg(toks[1], 'V'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'A'), &ok)));
                else if ((strcmp(op, "ALD") == 0 || strcmp(op, "AST") == 0 || strcmp(op, "SLD") == 0 || strcmp(op, "SST") == 0) && nt >= 3) {
                    char rtype = (op[0] == 'A') ? 'A' : 'S';
                    int base_op = (strcmp(op, "ALD") == 0) ? 0100 : (strcmp(op, "AST") == 0 ? 0110 : (strcmp(op, "SLD") == 0 ? 0120 : 0130));
                    int ri = check_reg(parse_reg(toks[1], rtype), &ok);
                    uint32_t exp = 0; int rh = 0;
                    if (nt >= 4) { exp = (uint32_t)parse_val64(st, toks[2], pass, VAL_WORD, &ok); rh = check_reg(parse_reg(toks[3], 'A'), &ok); }
                    else { int try_r = parse_reg(toks[2], 'A'); if (try_r >= 0) rh = try_r; else exp = (uint32_t)parse_val64(st, toks[2], pass, VAL_WORD, &ok); }
                    emit2(st, base_op + rh, ri, exp);
                }
                else if (strcmp(op, "VANDS") == 0 && nt >= 4) emit1(st, enc1(0140, check_reg(parse_reg(toks[1], 'V'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'V'), &ok)));
                else if (strcmp(op, "VAND") == 0 && nt >= 4) emit1(st, enc1(0141, check_reg(parse_reg(toks[1], 'V'), &ok), check_reg(parse_reg(toks[2], 'V'), &ok), check_reg(parse_reg(toks[3], 'V'), &ok)));
                else if (strcmp(op, "VORS") == 0 && nt >= 4) emit1(st, enc1(0142, check_reg(parse_reg(toks[1], 'V'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'V'), &ok)));
                else if (strcmp(op, "VOR") == 0 && nt >= 4) emit1(st, enc1(0143, check_reg(parse_reg(toks[1], 'V'), &ok), check_reg(parse_reg(toks[2], 'V'), &ok), check_reg(parse_reg(toks[3], 'V'), &ok)));
                else if (strcmp(op, "VXORS") == 0 && nt >= 4) emit1(st, enc1(0144, check_reg(parse_reg(toks[1], 'V'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'V'), &ok)));
                else if (strcmp(op, "VXOR") == 0 && nt >= 4) emit1(st, enc1(0145, check_reg(parse_reg(toks[1], 'V'), &ok), check_reg(parse_reg(toks[2], 'V'), &ok), check_reg(parse_reg(toks[3], 'V'), &ok)));
                else if (strcmp(op, "VADDS") == 0 && nt >= 4) emit1(st, enc1(0154, check_reg(parse_reg(toks[1], 'V'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'V'), &ok)));
                else if (strcmp(op, "VADD") == 0 && nt >= 4) emit1(st, enc1(0155, check_reg(parse_reg(toks[1], 'V'), &ok), check_reg(parse_reg(toks[2], 'V'), &ok), check_reg(parse_reg(toks[3], 'V'), &ok)));
                else if (strcmp(op, "VSUBS") == 0 && nt >= 4) emit1(st, enc1(0156, check_reg(parse_reg(toks[1], 'V'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'V'), &ok)));
                else if (strcmp(op, "VSUB") == 0 && nt >= 4) emit1(st, enc1(0157, check_reg(parse_reg(toks[1], 'V'), &ok), check_reg(parse_reg(toks[2], 'V'), &ok), check_reg(parse_reg(toks[3], 'V'), &ok)));
                else if (strcmp(op, "VFMULS") == 0 && nt >= 4) emit1(st, enc1(0160, check_reg(parse_reg(toks[1], 'V'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'V'), &ok)));
                else if (strcmp(op, "VFMUL") == 0 && nt >= 4) emit1(st, enc1(0161, check_reg(parse_reg(toks[1], 'V'), &ok), check_reg(parse_reg(toks[2], 'V'), &ok), check_reg(parse_reg(toks[3], 'V'), &ok)));
                else if (strcmp(op, "VFADDS") == 0 && nt >= 4) emit1(st, enc1(0170, check_reg(parse_reg(toks[1], 'V'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'V'), &ok)));
                else if (strcmp(op, "VFADD") == 0 && nt >= 4) emit1(st, enc1(0171, check_reg(parse_reg(toks[1], 'V'), &ok), check_reg(parse_reg(toks[2], 'V'), &ok), check_reg(parse_reg(toks[3], 'V'), &ok)));
                else if (strcmp(op, "VFSUBS") == 0 && nt >= 4) emit1(st, enc1(0172, check_reg(parse_reg(toks[1], 'V'), &ok), check_reg(parse_reg(toks[2], 'S'), &ok), check_reg(parse_reg(toks[3], 'V'), &ok)));
                else if (strcmp(op, "VFSUB") == 0 && nt >= 4) emit1(st, enc1(0173, check_reg(parse_reg(toks[1], 'V'), &ok), check_reg(parse_reg(toks[2], 'V'), &ok), check_reg(parse_reg(toks[3], 'V'), &ok)));
                else if (strcmp(op, "VTEST") == 0 && nt >= 3) emit1(st, enc1(0175, 0, check_reg(parse_reg(toks[1], 'V'), &ok), (int)parse_val64(st, toks[2], pass, VAL_PARCEL, &ok) & 3));
                else if (strcmp(op, "VLD") == 0 && nt >= 3) emit1(st, enc1(0176, check_reg(parse_reg(toks[1], 'V'), &ok), 0, check_reg(parse_reg(toks[2], 'A'), &ok)));
                else if (strcmp(op, "VST") == 0 && nt >= 3) emit1(st, enc1(0177, 0, check_reg(parse_reg(toks[1], 'V'), &ok), check_reg(parse_reg(toks[2], 'A'), &ok)));
                else {
                    if (err_buf) snprintf(err_buf, err_size, "Line %d: unknown/invalid instruction '%s'", lineno, op);
                    free(rd.buf); return -1;
                }
                if (!ok) {
                    if (err_buf) snprintf(err_buf, err_size, "Line %d: undefined label or invalid operand in '%s'", lineno, op);
                    free(rd.buf); return -1;
                }
            }
        }
    }
    flush_pending_byte(st);
    free(rd.buf);
    return st->oom ? -1 : 0;
}

int cray1_assemble_spans(const cray1_span_t *spans, int nspans, uint8_t **out_buf, size_t *out_size,
                         char *err_buf, size_t err_size) {
    if (!spans || !out_buf || !out_size) return -1;
    AsmState *st = (AsmState *)calloc(1, sizeof(AsmState));
    int rc = -1;
    if (st) {
        rc = assemble_pass(st, spans, nspans, 1, err_buf, err_size);
        if (rc == 0) rc = ensure_parcel_cap(st, st->pc + 4) == 0 ? 0 : -1; // 大きさが決まったので 1 回で取る
        if (rc == 0) rc = assemble_pass(st, spans, nspans, 2, err_buf, err_size);
        if (rc == 0) { while (st->pc & 3) emit1(st, 0); }
    }
    if (!st || st->oom) {
        if (err_buf) snprintf(err_buf, err_size, "out of memory");
        rc = -1;
    }
    if (rc != 0) { asm_free(st); return rc; }
    int nparcels = st->pc;
    // 同じ領域の中で上位バイト先頭へ並べ替え、そのまま渡す
    uint8_t *buf = (uint8_t *)st->parcels;
    for (int i = 0; i < nparcels; i++) {
        uint16_t v = st->parcels[i];
        buf[i * 2] = (uint8_t)(v >> 8);
        buf[i * 2 + 1] = (uint8_t)(v & 0xFFu);
    }
    st->parcels = NULL;
    asm_free(st);
    *out_buf = buf; *out_size = (size_t)nparcels * 2;
    return nparcels;
}

int cray1_assemble_buffer(const char *src, uint8_t **out_buf, size_t *out_size,
                          char *err_buf, size_t err_size) {
    if (!src) return -1;
    cray1_span_t one = { src, strlen(src), NULL };
    return cray1_assemble_spans(&one, 1, out_buf, out_size, err_buf, err_size);
}

#ifndef SGNANO_SGX
int cray1_assemble_file(const char *in_path, const char *out_path, char *err_buf, size_t err_size) {
    FILE *fp = fopen(in_path, "rb");
    if (!fp) { if (err_buf) snprintf(err_buf, err_size, "Cannot open input file: %s", in_path); return -1; }
    fseek(fp, 0, SEEK_END); long sz = ftell(fp); fseek(fp, 0, SEEK_SET);
    char *src = (char *)malloc((size_t)sz + 1);
    if (!src) { fclose(fp); return -1; }
    size_t nr = fread(src, 1, (size_t)sz, fp); src[nr] = '\0'; fclose(fp);
    uint8_t *bin = NULL; size_t bin_sz = 0;
    int nparcels = cray1_assemble_buffer(src, &bin, &bin_sz, err_buf, err_size);
    free(src);
    if (nparcels < 0) return nparcels;
    FILE *out = fopen(out_path, "wb");
    if (!out) { if (err_buf) snprintf(err_buf, err_size, "Cannot open output file: %s", out_path); free(bin); return -1; }
    fwrite(bin, 1, bin_sz, out); fclose(out); free(bin);
    return nparcels;
}
#endif
