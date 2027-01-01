// sgcc_link.c — sgcc のリンカースクリプト（GNU ld 風のサブセット、MIT License）
// 2026-12-15
//
// 対応するスクリプトの主な形:
//   ENTRY(symbol)
//   MEMORY { name (attrs) : ORIGIN = expr, LENGTH = expr ... }
//   SECTIONS {
//     .name [address] [(NOLOAD)] : [AT(expr)|AT>region] { *(.text .text.*) ... } > region [AT> region]
//     symbol = expr;   . = ALIGN(n);   PROVIDE(symbol = expr);
//     /DISCARD/ : { *(.comment) }
//   }
// 式は十進/十六進/八進/二進（K/M/G の接尾辞）、+ - * / % & | ^ << >>、
// 比較、ORIGIN()/LENGTH()/ALIGN()/ADDR()/LOADADDR()/SIZEOF()/DEFINED()/ABSOLUTE() を使える。
#include "sgcc_link.h"
#include "sgx_api.h"
#include "fdisasm.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32) && !defined(SGCC_BUILD_SGX)
#include <sys/stat.h>
#endif

// ---- 小道具 ----
static char *ln_strdup_n(const char *s, size_t n) {
    char *r = (char *)malloc(n + 1);
    if (!r) return NULL;
    memcpy(r, s, n);
    r[n] = '\0';
    return r;
}
static char *ln_strdup(const char *s) { return s ? ln_strdup_n(s, strlen(s)) : NULL; }
static bool ln_ci_eq(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        unsigned char x = (unsigned char)*a++, y = (unsigned char)*b++;
        if (x >= 'A' && x <= 'Z') x = (unsigned char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (unsigned char)(y + 32);
        if (x != y) return false;
    }
    return *a == '\0' && *b == '\0';
}

// ---- 字句解析 ----
typedef enum { LT_EOF = 0, LT_IDENT, LT_NUM, LT_STR, LT_PUNCT } lt_kind_t;
typedef struct {
    lt_kind_t kind;
    char *s;
    int64_t num;
    int line;
    bool ws; // 直前が空白・コメントだった
} ltok_t;
typedef struct {
    ltok_t *t;
    int n, cap;
    const char *file;
    sgcc_diag_t *diag;
} ltoks_t;

static bool lt_push(ltoks_t *ts, lt_kind_t kind, const char *s, int64_t num,
                    int line, bool ws) {
    if (ts->n >= ts->cap) {
        int nc = ts->cap ? ts->cap * 2 : 256;
        ltok_t *nt = (ltok_t *)realloc(ts->t, (size_t)nc * sizeof *nt);
        if (!nt) return false;
        ts->t = nt;
        ts->cap = nc;
    }
    ltok_t *t = &ts->t[ts->n++];
    memset(t, 0, sizeof *t);
    t->kind = kind;
    t->s = s ? ln_strdup(s) : NULL;
    t->num = num;
    t->line = line;
    t->ws = ws;
    return true;
}
static bool ln_ident_start(int c) {
    return isalpha((unsigned char)c) || c == '_' || c == '.' || c == '$';
}
static bool ln_ident_char(int c) {
    return isalnum((unsigned char)c) || c == '_' || c == '.' || c == '$';
}
static bool lt_tokenize(ltoks_t *ts, const char *src, const char *file,
                        sgcc_diag_t *diag) {
    memset(ts, 0, sizeof *ts);
    ts->file = file;
    ts->diag = diag;
    const char *p = src;
    int line = 1;
    bool ws = true;
    while (*p) {
        if (isspace((unsigned char)*p)) {
            if (*p == '\n') line++;
            p++;
            ws = true;
            continue;
        }
        if (p[0] == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/')) {
                if (*p == '\n') line++;
                p++;
            }
            if (*p) p += 2;
            ws = true;
            continue;
        }
        if (p[0] == '/' && p[1] == '/') {
            while (*p && *p != '\n') p++;
            ws = true;
            continue;
        }
        if (*p == '#') {
            while (*p && *p != '\n') p++;
            ws = true;
            continue;
        }
        if (*p == '"') {
            const char *st = p++;
            char buf[512];
            size_t l = 0;
            while (*p && *p != '"') {
                // 改行は読んだ字で数える（以前は次の字を見ていて、頭の改行と
                // `\` の後の改行を数えず、後の誤りの行番号がずれた。2026-12-23）
                char ch = *p++;
                if (ch == '\n') line++;
                if (ch == '\\' && *p) {
                    char e = *p++;
                    if (e == '\n') line++;
                    ch = (e == 'n') ? '\n' : (e == 'r') ? '\r' : (e == 't') ? '\t' : e;
                }
                if (l + 1 < sizeof buf) buf[l++] = ch;
            }
            if (*p != '"') {
                sgcc_error(diag, file, line, "unterminated string in linker script");
                return false;
            }
            p++;
            buf[l] = 0;
            if (!lt_push(ts, LT_STR, buf, 0, line, ws)) return false;
            (void)st;
            ws = false;
            continue;
        }
        if (isdigit((unsigned char)*p)) {
            const char *st = p;
            int base = 10;
            if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
                base = 16; p += 2;
                while (isxdigit((unsigned char)*p)) p++;
            } else if (p[0] == '0' && (p[1] == 'b' || p[1] == 'B')) {
                base = 2; p += 2;
                while (*p == '0' || *p == '1') p++;
            } else if (p[0] == '0' && (p[1] == 'o' || p[1] == 'O')) {
                base = 8; p += 2;
                while (*p >= '0' && *p <= '7') p++;
            } else {
                while (isdigit((unsigned char)*p)) p++;
            }
            char tmp[80];
            size_t l = (size_t)(p - st);
            if (l >= sizeof tmp) {
                sgcc_error(diag, file, line, "number is too long in linker script");
                return false;
            }
            memcpy(tmp, st, l); tmp[l] = 0;
            const char *digits = tmp;
            if (base == 16 || base == 2 || base == 8) digits = tmp + 2;
            uint64_t v = strtoull(digits, NULL, base);
            if (*p == 'K' || *p == 'k') { v *= 1024ull; p++; }
            else if (*p == 'M' || *p == 'm') { v *= 1024ull * 1024ull; p++; }
            else if (*p == 'G' || *p == 'g') { v *= 1024ull * 1024ull * 1024ull; p++; }
            if (!lt_push(ts, LT_NUM, tmp, (int64_t)v, line, ws)) return false;
            ws = false;
            continue;
        }
        if (ln_ident_start((unsigned char)*p)) {
            const char *st = p++;
            while (ln_ident_char((unsigned char)*p)) p++;
            size_t l = (size_t)(p - st);
            char *s = ln_strdup_n(st, l);
            if (!s) return false;
            bool ok = lt_push(ts, LT_IDENT, s, 0, line, ws);
            free(s);
            if (!ok) return false;
            ws = false;
            continue;
        }
        static const char *const puncts[] = {
            "<<=", ">>=", "==", "!=", "<=", ">=", "&&", "||", "<<", ">>",
            "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", NULL
        };
        int plen = 0;
        for (int i = 0; puncts[i]; i++) {
            int l = (int)strlen(puncts[i]);
            if (strncmp(p, puncts[i], (size_t)l) == 0) { plen = l; break; }
        }
        if (plen == 0) plen = 1;
        char pp[8];
        memcpy(pp, p, (size_t)plen); pp[plen] = 0;
        if (!lt_push(ts, LT_PUNCT, pp, 0, line, ws)) return false;
        p += plen;
        ws = false;
    }
    if (!lt_push(ts, LT_EOF, "", 0, line, true)) return false;
    return true;
}
static void lt_free(ltoks_t *ts) {
    for (int i = 0; i < ts->n; i++) free(ts->t[i].s);
    free(ts->t);
    memset(ts, 0, sizeof *ts);
}

// ---- 式の構文木 ----
typedef enum {
    EX_NUM = 0, EX_SYM, EX_DOT, EX_UNARY, EX_BIN, EX_CALL
} lexpr_kind_t;
typedef struct lexpr {
    lexpr_kind_t kind;
    int64_t num;
    char *name;   // EX_SYM / EX_CALL
    int op;       // EX_UNARY / EX_BIN
    struct lexpr *a, *b;
    int line;
} lexpr_t;

static lexpr_t *ex_new(lexpr_kind_t k, int line) {
    lexpr_t *e = (lexpr_t *)calloc(1, sizeof *e);
    if (e) { e->kind = k; e->line = line; }
    return e;
}
static void ex_free(lexpr_t *e) {
    if (!e) return;
    ex_free(e->a);
    ex_free(e->b);
    free(e->name);
    free(e);
}

// ---- スクリプトの構造 ----
typedef enum { LI_INPUT, LI_ASSIGN, LI_FILL, LI_ALIGN } litem_kind_t;
typedef struct litem {
    litem_kind_t kind;
    // LI_INPUT
    char **pats;
    int npats;
    // LI_ASSIGN / LI_FILL / LI_ALIGN
    char *sym;
    int assign_op; // 0 =, 1 +=, 2 -=
    bool provide;
    lexpr_t *expr;
    int line;
    struct litem *next;
} litem_t;

typedef struct {
    char *name;
    bool discard, noload;
    lexpr_t *addr_expr, *at_expr, *fill_expr;
    char *at_region, *vma_region;
    litem_t *items;
    int line;
    bool defined;
    int out_index;
    uint32_t vma, lma, size;
    uint8_t fill;
} lsection_t;

typedef struct {
    char *name;
    lexpr_t *origin_expr, *length_expr;
    uint32_t origin, length;
    bool has_origin, has_length, evaluated, busy;
    int line;
} lmem_t;

typedef struct {
    char *name;
    uint32_t value;
    bool defined;
} lsym_t;

typedef enum { TOP_SECTION, TOP_ITEM } ltop_kind_t;
typedef struct {
    ltop_kind_t kind;
    int sec_index; // lsection_t は realloc で動くのでポインタではなく番号を持つ
    litem_t *item;
} ltop_t;

struct sgcc_link_script {
    char *file;
    char *entry;
    lmem_t *mems;
    int nmem, capmem;
    lsection_t *secs;
    int nsec, capsec;
    ltop_t *tops;
    int ntop, captop;
    lsym_t *syms;
    int nsyms, capsyms;
    sgcc_link_output_t *outs;
    int nouts;
};

// lerr はパーサの diag を直接使うため、パーサ側で sgcc_error を呼ぶ補助
#define LERR(parser, tok, ...) \
    sgcc_error((parser)->diag, (parser)->file, (tok)->line, __VA_ARGS__)

static bool str_eq(const ltok_t *t, const char *s) {
    return t && t->kind != LT_EOF && t->s && strcmp(t->s, s) == 0;
}
static bool ci_eq(const ltok_t *t, const char *s) {
    return t && t->s && ln_ci_eq(t->s, s);
}

typedef struct {
    ltoks_t ts;
    int pos;
    const char *file;
    sgcc_diag_t *diag;
    sgcc_link_script_t *ls;
} lparser_t;

static ltok_t *cur(lparser_t *p) { return &p->ts.t[p->pos]; }
static ltok_t *peek(lparser_t *p, int k) {
    int i = p->pos + k;
    if (i >= p->ts.n) i = p->ts.n - 1;
    return &p->ts.t[i];
}
static bool consume_s(lparser_t *p, const char *s) {
    if (str_eq(cur(p), s)) { p->pos++; return true; }
    return false;
}
static bool expect_s(lparser_t *p, const char *s) {
    if (consume_s(p, s)) return true;
    LERR(p, cur(p), "expected '%s' in linker script", s);
    return false;
}
static char *expect_ident(lparser_t *p) {
    if (cur(p)->kind != LT_IDENT) {
        LERR(p, cur(p), "expected name in linker script");
        return NULL;
    }
    char *r = ln_strdup(cur(p)->s);
    p->pos++;
    return r;
}

// 式の解析
static lexpr_t *parse_expr(lparser_t *p);

static lexpr_t *parse_primary(lparser_t *p) {
    const ltok_t *t = cur(p);
    if (t->kind == LT_NUM) {
        lexpr_t *e = ex_new(EX_NUM, t->line);
        if (e) e->num = t->num;
        p->pos++;
        return e;
    }
    if (str_eq(t, "(")) {
        p->pos++;
        lexpr_t *e = parse_expr(p);
        if (!expect_s(p, ")")) { ex_free(e); return NULL; }
        return e;
    }
    if (t->kind == LT_IDENT) {
        char *name = ln_strdup(t->s);
        int line = t->line;
        p->pos++;
        if (consume_s(p, "(")) {
            lexpr_t *e = ex_new(EX_CALL, line);
            if (!e) { free(name); return NULL; }
            e->name = name;
            bool name_arg = ln_ci_eq(name, "ORIGIN") || ln_ci_eq(name, "LENGTH") ||
                            ln_ci_eq(name, "ADDR") || ln_ci_eq(name, "SIZEOF") ||
                            ln_ci_eq(name, "LOADADDR") || ln_ci_eq(name, "DEFINED");
            if (!str_eq(cur(p), ")")) {
                if (name_arg && cur(p)->kind == LT_IDENT && str_eq(peek(p, 1), ")") &&
                    !str_eq(cur(p), ".")) {
                    lexpr_t *a = ex_new(EX_SYM, cur(p)->line);
                    if (a) a->name = ln_strdup(cur(p)->s);
                    p->pos++;
                    e->a = a;
                } else {
                    e->a = parse_expr(p);
                }
                if (consume_s(p, ",")) e->b = parse_expr(p);
            }
            if (!expect_s(p, ")")) { ex_free(e); return NULL; }
            return e;
        }
        if (strcmp(name, ".") == 0) {
            free(name);
            return ex_new(EX_DOT, line);
        }
        lexpr_t *e = ex_new(EX_SYM, line);
        if (e) e->name = name; else free(name);
        return e;
    }
    LERR(p, t, "bad expression in linker script");
    return NULL;
}
static lexpr_t *ex_bin(int op, lexpr_t *a, lexpr_t *b, int line) {
    lexpr_t *e = ex_new(EX_BIN, line);
    if (!e) { ex_free(a); ex_free(b); return NULL; }
    e->op = op; e->a = a; e->b = b;
    return e;
}
static lexpr_t *parse_unary(lparser_t *p) {
    ltok_t *t = cur(p);
    if (str_eq(t, "+") || str_eq(t, "-") || str_eq(t, "~") || str_eq(t, "!")) {
        int op = t->s[0];
        int line = t->line;
        p->pos++;
        lexpr_t *a = parse_unary(p);
        if (!a) return NULL;
        lexpr_t *e = ex_new(EX_UNARY, line);
        if (!e) { ex_free(a); return NULL; }
        e->op = op; e->a = a;
        return e;
    }
    return parse_primary(p);
}
static lexpr_t *parse_mul(lparser_t *p) {
    lexpr_t *a = parse_unary(p);
    while (a && (str_eq(cur(p), "*") || str_eq(cur(p), "/") || str_eq(cur(p), "%"))) {
        int op = cur(p)->s[0], line = cur(p)->line;
        p->pos++;
        lexpr_t *b = parse_unary(p);
        a = ex_bin(op, a, b, line);
    }
    return a;
}
static lexpr_t *parse_add(lparser_t *p) {
    lexpr_t *a = parse_mul(p);
    while (a && (str_eq(cur(p), "+") || str_eq(cur(p), "-"))) {
        int op = cur(p)->s[0], line = cur(p)->line;
        p->pos++;
        lexpr_t *b = parse_mul(p);
        a = ex_bin(op, a, b, line);
    }
    return a;
}
static int op_from_tok(const ltok_t *t) {
    if (!t->s) return 0;
    if (str_eq(t, "<<") || strcmp(t->s, "<<") == 0) return 1001;
    if (strcmp(t->s, ">>") == 0) return 1002;
    if (t->kind == LT_PUNCT && t->s[0] && !t->s[1]) return (unsigned char)t->s[0];
    return 0;
}
static lexpr_t *parse_shift(lparser_t *p) {
    lexpr_t *a = parse_add(p);
    while (a && (str_eq(cur(p), "<<") || str_eq(cur(p), ">>"))) {
        int op = op_from_tok(cur(p)), line = cur(p)->line;
        p->pos++;
        lexpr_t *b = parse_add(p);
        a = ex_bin(op ? op : '<', a, b, line);
    }
    return a;
}
static lexpr_t *parse_rel(lparser_t *p) {
    lexpr_t *a = parse_shift(p);
    while (a && (str_eq(cur(p), "<") || str_eq(cur(p), ">") ||
                 str_eq(cur(p), "<=") || str_eq(cur(p), ">="))) {
        int line = cur(p)->line;
        char buf[4]; snprintf(buf, sizeof buf, "%s",
                              strcmp(cur(p)->s, "<") == 0 ? "<" :
                              strcmp(cur(p)->s, ">") == 0 ? ">" :
                              strcmp(cur(p)->s, "<=") == 0 ? "<=" : ">=");
        int op = strcmp(buf, "<") == 0 ? 2001 : strcmp(buf, ">") == 0 ? 2002 :
                 strcmp(buf, "<=") == 0 ? 2003 : 2004;
        p->pos++;
        lexpr_t *b = parse_shift(p);
        a = ex_bin(op, a, b, line);
    }
    return a;
}
static lexpr_t *parse_eq(lparser_t *p) {
    lexpr_t *a = parse_rel(p);
    while (a && (str_eq(cur(p), "==") || str_eq(cur(p), "!="))) {
        int op = str_eq(cur(p), "==") ? 2005 : 2006, line = cur(p)->line;
        p->pos++;
        lexpr_t *b = parse_rel(p);
        a = ex_bin(op, a, b, line);
    }
    return a;
}
static lexpr_t *parse_bitand(lparser_t *p) {
    lexpr_t *a = parse_eq(p);
    while (a && str_eq(cur(p), "&") && !str_eq(peek(p, 1), "&")) {
        int line = cur(p)->line; p->pos++;
        lexpr_t *b = parse_eq(p);
        a = ex_bin('&', a, b, line);
    }
    return a;
}
static lexpr_t *parse_bitxor(lparser_t *p) {
    lexpr_t *a = parse_bitand(p);
    while (a && str_eq(cur(p), "^")) {
        int line = cur(p)->line; p->pos++;
        lexpr_t *b = parse_bitand(p);
        a = ex_bin('^', a, b, line);
    }
    return a;
}
static lexpr_t *parse_bitor(lparser_t *p) {
    lexpr_t *a = parse_bitxor(p);
    while (a && str_eq(cur(p), "|") && !str_eq(peek(p, 1), "|")) {
        int line = cur(p)->line; p->pos++;
        lexpr_t *b = parse_bitxor(p);
        a = ex_bin('|', a, b, line);
    }
    return a;
}
static lexpr_t *parse_logand(lparser_t *p) {
    lexpr_t *a = parse_bitor(p);
    while (a && str_eq(cur(p), "&&")) {
        int line = cur(p)->line; p->pos++;
        lexpr_t *b = parse_bitor(p);
        a = ex_bin(3001, a, b, line);
    }
    return a;
}
static lexpr_t *parse_expr(lparser_t *p) {
    lexpr_t *a = parse_logand(p);
    while (a && str_eq(cur(p), "||")) {
        int line = cur(p)->line; p->pos++;
        lexpr_t *b = parse_logand(p);
        a = ex_bin(3002, a, b, line);
    }
    return a;
}

// ---- スクリプトの解析 ----
static bool add_pattern(litem_t *it, const char *s) {
    char **np = (char **)realloc(it->pats, (size_t)(it->npats + 1) * sizeof *np);
    if (!np) return false;
    it->pats = np;
    it->pats[it->npats++] = ln_strdup(s);
    return true;
}
static void free_item(litem_t *it) {
    if (!it) return;
    for (int i = 0; i < it->npats; i++) free(it->pats[i]);
    free(it->pats);
    free(it->sym);
    ex_free(it->expr);
    free(it);
}
static litem_t *new_item(litem_kind_t k, int line) {
    litem_t *it = (litem_t *)calloc(1, sizeof *it);
    if (it) { it->kind = k; it->line = line; }
    return it;
}
static void add_item(litem_t **head, litem_t **tail, litem_t *it) {
    if (!it) return;
    if (*tail) (*tail)->next = it; else *head = it;
    *tail = it;
}
static bool parse_pattern_list(lparser_t *p, litem_t *it) {
    // '(' の後から ')' まで。空白で区切られたパターンを拾う。
    char curpat[256];
    curpat[0] = 0;
    bool have = false;
    while (!str_eq(cur(p), ")") && cur(p)->kind != LT_EOF) {
        if (consume_s(p, ",")) {
            if (have) { if (!add_pattern(it, curpat)) return false; curpat[0] = 0; have = false; }
            continue;
        }
        if (ci_eq(cur(p), "EXCLUDE_FILE") && str_eq(peek(p, 1), "(")) {
            p->pos += 2;
            int depth = 1;
            while (cur(p)->kind != LT_EOF && depth > 0) {
                if (str_eq(cur(p), "(")) depth++;
                else if (str_eq(cur(p), ")")) depth--;
                if (depth > 0) p->pos++;
            }
            if (depth == 0) p->pos++;
            continue;
        }
        const ltok_t *t = cur(p);
        if (t->kind == LT_IDENT || t->kind == LT_NUM || t->kind == LT_STR ||
            str_eq(t, "*") || str_eq(t, "?") || str_eq(t, "-") || str_eq(t, "[")) {
            if (have && t->ws) {
                if (!add_pattern(it, curpat)) return false;
                curpat[0] = 0;
            }
            if (t->kind == LT_STR) {
                if (strlen(curpat) + strlen(t->s) >= sizeof curpat) {
                    LERR(p, t, "section pattern is too long"); return false;
                }
                strcat(curpat, t->s);
            } else {
                if (strlen(curpat) + strlen(t->s) >= sizeof curpat) {
                    LERR(p, t, "section pattern is too long"); return false;
                }
                strcat(curpat, t->s);
            }
            have = true;
            p->pos++;
            continue;
        }
        LERR(p, t, "unexpected token in section pattern list");
        return false;
    }
    if (have) if (!add_pattern(it, curpat)) return false;
    if (!expect_s(p, ")")) return false;
    return true;
}
static bool parse_input_spec(lparser_t *p, litem_t **head, litem_t **tail) {
    // selector '(' patterns ')'。selector は '*' かファイル名。
    const ltok_t *sel = cur(p);
    if (!(str_eq(sel, "*") || sel->kind == LT_IDENT || sel->kind == LT_STR)) {
        LERR(p, sel, "expected input section selector in linker script");
        return false;
    }
    p->pos++;
    if (!expect_s(p, "(")) return false;
    litem_t *it = new_item(LI_INPUT, sel->line);
    if (!it) return false;
    if (!parse_pattern_list(p, it)) { free_item(it); return false; }
    add_item(head, tail, it);
    return true;
}
static bool parse_assign(lparser_t *p, litem_t **head, litem_t **tail,
                         bool provide, int line) {
    // 現在位置は代入先の名前（PROVIDE の '(' は消費済み）
    char *sym = NULL;
    if (str_eq(cur(p), ".")) {
        sym = ln_strdup(".");
        p->pos++;
    } else {
        sym = expect_ident(p);
        if (!sym) return false;
    }
    int op = 0;
    if (consume_s(p, "=")) op = 0;
    else if (consume_s(p, "+=")) op = 1;
    else if (consume_s(p, "-=")) op = 2;
    else {
        free(sym);
        LERR(p, cur(p), "expected '=' in linker script assignment");
        return false;
    }
    lexpr_t *e = parse_expr(p);
    if (!e) { free(sym); return false; }
    litem_t *it = new_item(LI_ASSIGN, line);
    if (!it) { free(sym); ex_free(e); return false; }
    it->sym = sym; it->assign_op = op; it->expr = e; it->provide = provide;
    add_item(head, tail, it);
    return true;
}
static bool parse_section_body(lparser_t *p, lsection_t *sec) {
    litem_t *head = NULL, *tail = NULL;
    while (!str_eq(cur(p), "}") && cur(p)->kind != LT_EOF && !p->diag->has_error) {
        if (consume_s(p, ";")) continue;
        if (ci_eq(cur(p), "PROVIDE") || ci_eq(cur(p), "PROVIDE_HIDDEN") ||
            ci_eq(cur(p), "HIDDEN")) {
            int line = cur(p)->line;
            p->pos++;
            if (!expect_s(p, "(")) break;
            if (!parse_assign(p, &head, &tail, true, line)) break;
            if (!expect_s(p, ")")) break;
            consume_s(p, ";");
            continue;
        }
        if (ci_eq(cur(p), "KEEP") || ci_eq(cur(p), "SORT") ||
            ci_eq(cur(p), "SORT_BY_NAME") || ci_eq(cur(p), "SORT_BY_ALIGNMENT") ||
            ci_eq(cur(p), "SORT_BY_INIT_PRIORITY")) {
            p->pos++;
            if (!expect_s(p, "(")) break;
            if (!parse_input_spec(p, &head, &tail)) break;
            if (!expect_s(p, ")")) break;
            continue;
        }
        if (ci_eq(cur(p), "FILL")) {
            int line = cur(p)->line;
            p->pos++;
            if (!expect_s(p, "(")) break;
            lexpr_t *e = parse_expr(p);
            if (!expect_s(p, ")")) { ex_free(e); break; }
            litem_t *it = new_item(LI_FILL, line);
            if (!it) { ex_free(e); break; }
            it->expr = e;
            add_item(&head, &tail, it);
            consume_s(p, ";");
            continue;
        }
        if (ci_eq(cur(p), "ALIGN") && str_eq(peek(p, 1), "(")) {
            int line = cur(p)->line;
            p->pos++;
            if (!expect_s(p, "(")) break;
            lexpr_t *arg = parse_expr(p);
            if (!expect_s(p, ")")) { ex_free(arg); break; }
            lexpr_t *call = ex_new(EX_CALL, line);
            if (!call) { ex_free(arg); break; }
            call->name = ln_strdup("ALIGN");
            call->a = arg;
            litem_t *it = new_item(LI_ASSIGN, line);
            if (!it) { ex_free(call); break; }
            it->sym = ln_strdup(".");
            it->expr = call;
            add_item(&head, &tail, it);
            consume_s(p, ";");
            continue;
        }
        if (ci_eq(cur(p), "BYTE") || ci_eq(cur(p), "SHORT") || ci_eq(cur(p), "LONG") ||
            ci_eq(cur(p), "QUAD")) {
            LERR(p, cur(p), "BYTE/SHORT/LONG/QUAD in a linker script are not supported by sgcc yet");
            break;
        }
        if (ci_eq(cur(p), "ASSERT")) {
            p->pos++;
            if (expect_s(p, "(")) {
                int depth = 1;
                while (cur(p)->kind != LT_EOF && depth > 0) {
                    if (str_eq(cur(p), "(")) depth++;
                    else if (str_eq(cur(p), ")")) depth--;
                    p->pos++;
                }
            }
            consume_s(p, ";");
            continue;
        }
        // 代入: 名前 ('.' を含む) の後ろが = / += / -=
        if ((cur(p)->kind == LT_IDENT) &&
            (str_eq(peek(p, 1), "=") || str_eq(peek(p, 1), "+=") || str_eq(peek(p, 1), "-="))) {
            if (!parse_assign(p, &head, &tail, false, cur(p)->line)) break;
            if (!consume_s(p, ";")) { /* セミコロン省略も許す */ }
            continue;
        }
        if (str_eq(cur(p), "*") || (cur(p)->kind == LT_IDENT && str_eq(peek(p, 1), "("))) {
            if (!parse_input_spec(p, &head, &tail)) break;
            continue;
        }
        if (cur(p)->kind == LT_IDENT) {
            // ファイル名を伴わない裸の入力セクション名
            litem_t *it = new_item(LI_INPUT, cur(p)->line);
            if (!it) break;
            if (!add_pattern(it, cur(p)->s)) { free_item(it); break; }
            p->pos++;
            add_item(&head, &tail, it);
            continue;
        }
        LERR(p, cur(p), "unexpected token in SECTIONS output section");
        break;
    }
    sec->items = head;
    if (!expect_s(p, "}")) return false;
    return true;
}
static bool parse_at_clause(lparser_t *p, lsection_t *sec) {
    // AT は消費済み
    if (consume_s(p, ">")) {
        char *r = expect_ident(p);
        if (!r) return false;
        free(sec->at_region);
        sec->at_region = r;
        return true;
    }
    if (consume_s(p, "(")) {
        lexpr_t *e = parse_expr(p);
        if (!e) return false;
        if (!expect_s(p, ")")) { ex_free(e); return false; }
        ex_free(sec->at_expr);
        sec->at_expr = e;
        return true;
    }
    LERR(p, cur(p), "expected '>' or '(' after AT in linker script");
    return false;
}
static lsection_t *new_section(lparser_t *p, const char *name, bool discard, int line) {
    if (p->ls->nsec >= p->ls->capsec) {
        int nc = p->ls->capsec ? p->ls->capsec * 2 : 16;
        lsection_t *ns = (lsection_t *)realloc(p->ls->secs, (size_t)nc * sizeof *ns);
        if (!ns) { LERR(p, cur(p), "out of memory"); return NULL; }
        p->ls->secs = ns; p->ls->capsec = nc;
    }
    lsection_t *sec = &p->ls->secs[p->ls->nsec++];
    memset(sec, 0, sizeof *sec);
    sec->name = ln_strdup(name);
    sec->discard = discard;
    sec->line = line;
    sec->out_index = -1;
    return sec;
}
static bool parse_output_section(lparser_t *p, lsection_t **out_sec) {
    int line = cur(p)->line;
    bool discard = false;
    char *name = NULL;
    if (str_eq(cur(p), "/") && ci_eq(peek(p, 1), "DISCARD") && str_eq(peek(p, 2), "/")) {
        p->pos += 3;
        discard = true;
        name = ln_strdup("/DISCARD/");
    } else if (cur(p)->kind == LT_IDENT) {
        name = ln_strdup(cur(p)->s);
        p->pos++;
    } else {
        LERR(p, cur(p), "expected output section name in linker script");
        return false;
    }
    lsection_t *sec = new_section(p, name ? name : "?", discard, line);
    free(name);
    if (!sec) return false;
    // ':' の前: アドレス式と (NOLOAD)
    for (;;) {
        if (str_eq(cur(p), ":")) { p->pos++; break; }
        if (str_eq(cur(p), "(") && ci_eq(peek(p, 1), "NOLOAD") && str_eq(peek(p, 2), ")")) {
            p->pos += 3;
            sec->noload = true;
            continue;
        }
        if (!sec->addr_expr && cur(p)->kind != LT_EOF && !str_eq(cur(p), "{")) {
            sec->addr_expr = parse_expr(p);
            if (!sec->addr_expr) return false;
            continue;
        }
        LERR(p, cur(p), "expected ':' in output section");
        return false;
    }
    // ':' と '{' の間の AT(...)
    while (ci_eq(cur(p), "AT")) {
        p->pos++;
        if (!parse_at_clause(p, sec)) return false;
    }
    if (!expect_s(p, "{")) return false;
    if (!parse_section_body(p, sec)) return false;
    // '}' の後ろの > region / AT>region / = fill
    for (;;) {
        if (consume_s(p, ">")) {
            char *r = expect_ident(p);
            if (!r) return false;
            free(sec->vma_region);
            sec->vma_region = r;
            continue;
        }
        if (ci_eq(cur(p), "AT")) {
            p->pos++;
            if (!parse_at_clause(p, sec)) return false;
            continue;
        }
        if (consume_s(p, "=")) {
            lexpr_t *e = parse_expr(p);
            if (!e) return false;
            ex_free(sec->fill_expr);
            sec->fill_expr = e;
            continue;
        }
        if (consume_s(p, ";")) continue;
        break;
    }
    *out_sec = sec;
    return true;
}
static bool parse_memory(lparser_t *p) {
    if (!expect_s(p, "{")) return false;
    while (!str_eq(cur(p), "}") && cur(p)->kind != LT_EOF && !p->diag->has_error) {
        if (consume_s(p, ";")) continue;
        int line = cur(p)->line;
        char *name = expect_ident(p);
        if (!name) return false;
        if (str_eq(cur(p), "(")) {
            int depth = 1; p->pos++;
            while (cur(p)->kind != LT_EOF && depth > 0) {
                if (str_eq(cur(p), "(")) depth++;
                else if (str_eq(cur(p), ")")) depth--;
                p->pos++;
            }
        }
        if (!expect_s(p, ":")) { free(name); return false; }
        lexpr_t *origin = NULL, *length = NULL;
        while (!str_eq(cur(p), ";") && !str_eq(cur(p), "}") &&
               cur(p)->kind != LT_EOF) {
            const ltok_t *key = cur(p);
            char *kname = NULL;
            if (key->kind != LT_IDENT) {
                LERR(p, key, "expected ORIGIN or LENGTH in MEMORY");
                free(name); ex_free(origin); ex_free(length);
                return false;
            }
            kname = ln_strdup(key->s);
            p->pos++;
            if (!expect_s(p, "=")) { free(kname); free(name); ex_free(origin); ex_free(length); return false; }
            lexpr_t *e = parse_expr(p);
            if (!e) { free(kname); free(name); ex_free(origin); ex_free(length); return false; }
            if (ln_ci_eq(kname, "ORIGIN") || ln_ci_eq(kname, "ORG") || ln_ci_eq(kname, "O")) {
                ex_free(origin); origin = e;
            } else if (ln_ci_eq(kname, "LENGTH") || ln_ci_eq(kname, "LEN") || ln_ci_eq(kname, "L")) {
                ex_free(length); length = e;
            } else {
                LERR(p, key, "unknown MEMORY field '%s'", kname);
                free(kname); free(name); ex_free(e); ex_free(origin); ex_free(length);
                return false;
            }
            free(kname);
            if (!consume_s(p, ",")) break;
        }
        if (consume_s(p, ";")) {}
        if (p->ls->nmem >= p->ls->capmem) {
            int nc = p->ls->capmem ? p->ls->capmem * 2 : 8;
            lmem_t *nm = (lmem_t *)realloc(p->ls->mems, (size_t)nc * sizeof *nm);
            if (!nm) { free(name); ex_free(origin); ex_free(length); LERR(p, cur(p), "out of memory"); return false; }
            p->ls->mems = nm; p->ls->capmem = nc;
        }
        lmem_t *m = &p->ls->mems[p->ls->nmem++];
        memset(m, 0, sizeof *m);
        m->name = name; m->origin_expr = origin; m->length_expr = length; m->line = line;
    }
    if (!expect_s(p, "}")) return false;
    consume_s(p, ";");
    return true;
}
// 記号への代入（SECTIONS の中でも外でも書ける）。代入の形でなければ *hit を false にする
static bool parse_top_assign(lparser_t *p, bool *hit) {
    const int line = cur(p)->line;
    const bool prov = ci_eq(cur(p), "PROVIDE") || ci_eq(cur(p), "PROVIDE_HIDDEN") || ci_eq(cur(p), "HIDDEN");
    *hit = prov || (cur(p)->kind == LT_IDENT &&
                    (str_eq(peek(p, 1), "=") || str_eq(peek(p, 1), "+=") || str_eq(peek(p, 1), "-=")));
    if (!*hit) return true;
    litem_t *head = NULL, *tail = NULL;
    if (prov) {
        p->pos++;
        if (!expect_s(p, "(")) return false;
    }
    if (!parse_assign(p, &head, &tail, prov, line)) return false;
    if (prov && !expect_s(p, ")")) { free_item(head); return false; }
    consume_s(p, ";");
    if (!head) return false;
    if (p->ls->ntop >= p->ls->captop) {
        const int nc = p->ls->captop ? p->ls->captop * 2 : 16;
        ltop_t *nt = (ltop_t *)realloc(p->ls->tops, (size_t)nc * sizeof *nt);
        if (!nt) { free_item(head); LERR(p, cur(p), "out of memory"); return false; }
        p->ls->tops = nt; p->ls->captop = nc;
    }
    ltop_t *const top = &p->ls->tops[p->ls->ntop++];
    top->kind = TOP_ITEM; top->sec_index = -1; top->item = head;
    return true;
}
static bool parse_sections(lparser_t *p) {
    if (!expect_s(p, "{")) return false;
    while (!str_eq(cur(p), "}") && cur(p)->kind != LT_EOF && !p->diag->has_error) {
        if (consume_s(p, ";")) continue;
        bool hit = false;
        if (!parse_top_assign(p, &hit)) break;
        if (hit) continue;
        lsection_t *sec = NULL;
        if (!parse_output_section(p, &sec)) break;
        int sec_idx = (int)(sec - p->ls->secs);
        if (p->ls->ntop >= p->ls->captop) {
            int nc = p->ls->captop ? p->ls->captop * 2 : 16;
            ltop_t *nt = (ltop_t *)realloc(p->ls->tops, (size_t)nc * sizeof *nt);
            if (!nt) { LERR(p, cur(p), "out of memory"); return false; }
            p->ls->tops = nt; p->ls->captop = nc;
        }
        ltop_t *top = &p->ls->tops[p->ls->ntop++];
        top->kind = TOP_SECTION; top->sec_index = sec_idx; top->item = NULL;
    }
    if (!expect_s(p, "}")) return false;
    return true;
}
static bool parse_top(lparser_t *p) {
    while (cur(p)->kind != LT_EOF && !p->diag->has_error) {
        if (consume_s(p, ";")) continue;
        if (ci_eq(cur(p), "ENTRY")) {
            p->pos++;
            if (!expect_s(p, "(")) return false;
            if (cur(p)->kind != LT_IDENT) {
                LERR(p, cur(p), "ENTRY needs a symbol name");
                return false;
            }
            free(p->ls->entry);
            p->ls->entry = ln_strdup(cur(p)->s);
            p->pos++;
            if (!expect_s(p, ")")) return false;
            consume_s(p, ";");
            continue;
        }
        if (ci_eq(cur(p), "MEMORY")) {
            p->pos++;
            if (!parse_memory(p)) return false;
            continue;
        }
        if (ci_eq(cur(p), "SECTIONS")) {
            p->pos++;
            if (!parse_sections(p)) return false;
            continue;
        }
        if (ci_eq(cur(p), "OUTPUT_FORMAT") || ci_eq(cur(p), "OUTPUT_ARCH") ||
            ci_eq(cur(p), "TARGET") || ci_eq(cur(p), "SEARCH_DIR") ||
            ci_eq(cur(p), "INPUT") || ci_eq(cur(p), "GROUP") ||
            ci_eq(cur(p), "STARTUP")) {
            p->pos++;
            if (consume_s(p, "(")) {
                int depth = 1;
                while (cur(p)->kind != LT_EOF && depth > 0) {
                    if (str_eq(cur(p), "(")) depth++;
                    else if (str_eq(cur(p), ")")) depth--;
                    p->pos++;
                }
            }
            consume_s(p, ";");
            continue;
        }
        bool hit = false;
        if (!parse_top_assign(p, &hit)) return false;
        if (hit) continue;
        LERR(p, cur(p), "unknown linker script keyword '%s'", cur(p)->s ? cur(p)->s : "?");
        return false;
    }
    return true;
}

// ---- 解放 ----
static void free_script(sgcc_link_script_t *ls) {
    if (!ls) return;
    free(ls->file);
    free(ls->entry);
    for (int i = 0; i < ls->nmem; i++) {
        free(ls->mems[i].name);
        ex_free(ls->mems[i].origin_expr);
        ex_free(ls->mems[i].length_expr);
    }
    free(ls->mems);
    for (int i = 0; i < ls->nsec; i++) {
        lsection_t *s = &ls->secs[i];
        free(s->name);
        free(s->at_region);
        free(s->vma_region);
        ex_free(s->addr_expr);
        ex_free(s->at_expr);
        ex_free(s->fill_expr);
        litem_t *it = s->items;
        while (it) { litem_t *nx = it->next; free_item(it); it = nx; }
    }
    free(ls->secs);
    for (int i = 0; i < ls->ntop; i++) {
        if (ls->tops[i].kind == TOP_ITEM) free_item(ls->tops[i].item);
    }
    free(ls->tops);
    for (int i = 0; i < ls->nsyms; i++) free(ls->syms[i].name);
    free(ls->syms);
    for (int i = 0; i < ls->nouts; i++) free(ls->outs[i].name);
    free(ls->outs);
    free(ls);
}

sgcc_link_script_t *sgcc_link_parse_string(const char *src, const char *filename,
                                           sgcc_diag_t *diag) {
    sgcc_link_script_t *ls = (sgcc_link_script_t *)calloc(1, sizeof *ls);
    if (!ls) { sgcc_error(diag, NULL, 0, "out of memory"); return NULL; }
    ls->file = ln_strdup(filename ? filename : "<linker-script>");
    lparser_t p;
    memset(&p, 0, sizeof p);
    p.file = ls->file;
    p.diag = diag;
    p.ls = ls;
    if (!lt_tokenize(&p.ts, src, p.file, diag)) {
        lt_free(&p.ts);
        free_script(ls);
        return NULL;
    }
    bool ok = parse_top(&p);
    lt_free(&p.ts);
    if (!ok || diag->has_error) {
        free_script(ls);
        return NULL;
    }
    return ls;
}
sgcc_link_script_t *sgcc_link_parse_file(const char *path, sgcc_diag_t *diag) {
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        sgcc_error(diag, path, 0, "cannot open linker script");
        return NULL;
    }
    size_t cap = 4096, len = 0;
    char *buf = (char *)malloc(cap);
    if (!buf) { fclose(fp); sgcc_error(diag, NULL, 0, "out of memory"); return NULL; }
    for (;;) {
        if (len + 4096 > cap) {
            cap *= 2;
            char *nb = (char *)realloc(buf, cap);
            if (!nb) { free(buf); fclose(fp); sgcc_error(diag, NULL, 0, "out of memory"); return NULL; }
            buf = nb;
        }
        size_t got = fread(buf + len, 1, cap - len - 1, fp);
        len += got;
        if (got == 0) break;
    }
    fclose(fp);
    buf[len] = 0;
    sgcc_link_script_t *ls = sgcc_link_parse_string(buf, path, diag);
    free(buf);
    return ls;
}
void sgcc_link_free(sgcc_link_script_t *ls) { free_script(ls); }

// ---- 配置（レイアウト）----
static lmem_t *mem_find(sgcc_link_script_t *ls, const char *name) {
    for (int i = 0; i < ls->nmem; i++)
        if (strcmp(ls->mems[i].name, name) == 0) return &ls->mems[i];
    return NULL;
}
static lsym_t *sym_find(sgcc_link_script_t *ls, const char *name) {
    for (int i = 0; i < ls->nsyms; i++)
        if (strcmp(ls->syms[i].name, name) == 0) return &ls->syms[i];
    return NULL;
}
static void sym_set(sgcc_link_script_t *ls, const char *name, uint32_t value,
                    bool provide) {
    lsym_t *s = sym_find(ls, name);
    if (s) {
        if (!provide || !s->defined) { s->value = value; s->defined = true; }
        return;
    }
    if (ls->nsyms >= ls->capsyms) {
        int nc = ls->capsyms ? ls->capsyms * 2 : 32;
        lsym_t *ns = (lsym_t *)realloc(ls->syms, (size_t)nc * sizeof *ns);
        if (!ns) return;
        ls->syms = ns; ls->capsyms = nc;
    }
    s = &ls->syms[ls->nsyms++];
    s->name = ln_strdup(name); s->value = value; s->defined = true;
}
static lsection_t *sec_find(sgcc_link_script_t *ls, const char *name) {
    for (int i = 0; i < ls->nsec; i++)
        if (strcmp(ls->secs[i].name, name) == 0) return &ls->secs[i];
    return NULL;
}
static bool glob_match(const char *pat, const char *s) {
    if (!pat || !s) return false;
    if (strcmp(pat, "COMMON") == 0) pat = ".bss";
    while (*pat) {
        if (*pat == '*') {
            while (*pat == '*') pat++;
            if (!*pat) return true;
            while (*s) {
                if (glob_match(pat, s)) return true;
                s++;
            }
            return false;
        }
        if (*pat == '?') {
            if (!*s) return false;
        } else if (*pat != *s) {
            return false;
        }
        pat++; s++;
    }
    return *s == '\0';
}
static uint32_t align_up32(uint32_t v, uint32_t a) {
    if (a <= 1) return v;
    uint64_t x = v;
    uint64_t r = (x + a - 1u) / a * a;
    return (uint32_t)r;
}

typedef struct {
    sgcc_link_script_t *ls;
    sgcc_diag_t *diag;
    uint32_t dot;
    bool have_dot;
    int depth;
} leval_t;

static bool eval_expr(lexpr_t *e, leval_t *ev, int64_t *out);
static bool eval_mem_origin(sgcc_link_script_t *ls, lmem_t *m, uint32_t *out,
                            sgcc_diag_t *diag);
static bool eval_mem_length(sgcc_link_script_t *ls, lmem_t *m, uint32_t *out,
                            bool *has, sgcc_diag_t *diag);

static bool eval_call(lexpr_t *e, leval_t *ev, int64_t *out) {
    sgcc_link_script_t *ls = ev->ls;
    const char *n = e->name ? e->name : "";
    if (ln_ci_eq(n, "ORIGIN") || ln_ci_eq(n, "LENGTH")) {
        if (!e->a || e->a->kind != EX_SYM || !e->a->name) {
            sgcc_error(ev->diag, ls->file, e->line, "%s() needs a MEMORY region name", n);
            return false;
        }
        lmem_t *m = mem_find(ls, e->a->name);
        if (!m) {
            sgcc_error(ev->diag, ls->file, e->line, "unknown MEMORY region '%s'", e->a->name);
            return false;
        }
        if (ln_ci_eq(n, "ORIGIN")) {
            uint32_t v = 0;
            if (!eval_mem_origin(ls, m, &v, ev->diag)) return false;
            *out = v;
            return true;
        }
        uint32_t v = 0; bool has = false;
        if (!eval_mem_length(ls, m, &v, &has, ev->diag)) return false;
        *out = has ? v : 0;
        return true;
    }
    if (ln_ci_eq(n, "ALIGN")) {
        int64_t a = 0;
        if (!e->a || !eval_expr(e->a, ev, &a)) return false;
        if (a <= 0) { sgcc_error(ev->diag, ls->file, e->line, "ALIGN() needs a positive value"); return false; }
        int64_t d = ev->have_dot ? (int64_t)ev->dot : 0;
        *out = (d + a - 1) / a * a;
        return true;
    }
    if (ln_ci_eq(n, "ABSOLUTE")) {
        if (!e->a) return false;
        return eval_expr(e->a, ev, out);
    }
    if (ln_ci_eq(n, "MAX") || ln_ci_eq(n, "MIN")) {
        int64_t a = 0, b = 0;
        if (!e->a || !e->b || !eval_expr(e->a, ev, &a) || !eval_expr(e->b, ev, &b))
            return false;
        *out = ln_ci_eq(n, "MAX") ? (a > b ? a : b) : (a < b ? a : b);
        return true;
    }
    if (ln_ci_eq(n, "ADDR") || ln_ci_eq(n, "SIZEOF") || ln_ci_eq(n, "LOADADDR")) {
        if (!e->a || e->a->kind != EX_SYM || !e->a->name) {
            sgcc_error(ev->diag, ls->file, e->line, "%s() needs an output section name", n);
            return false;
        }
        const lsection_t *s = sec_find(ls, e->a->name);
        if (!s || !s->defined) {
            sgcc_error(ev->diag, ls->file, e->line, "unknown or not-yet-placed section '%s'",
                       e->a->name);
            return false;
        }
        if (ln_ci_eq(n, "SIZEOF")) *out = s->size;
        else if (ln_ci_eq(n, "LOADADDR")) *out = s->lma;
        else *out = s->vma;
        return true;
    }
    if (ln_ci_eq(n, "DEFINED")) {
        if (!e->a || e->a->kind != EX_SYM || !e->a->name) {
            sgcc_error(ev->diag, ls->file, e->line, "DEFINED() needs a symbol name");
            return false;
        }
        const lsym_t *s = sym_find(ls, e->a->name);
        *out = (s && s->defined) ? 1 : (mem_find(ls, e->a->name) ? 1 : 0);
        return true;
    }
    sgcc_error(ev->diag, ls->file, e->line, "unknown function '%s()' in linker script", n);
    return false;
}
static bool eval_expr(lexpr_t *e, leval_t *ev, int64_t *out) {
    if (!e) return false;
    if (ev->depth++ > 64) {
        sgcc_error(ev->diag, ev->ls->file, e->line, "expression is too deeply nested or recursive");
        ev->depth--; return false;
    }
    bool ok = false;
    switch (e->kind) {
    case EX_NUM: *out = e->num; ok = true; break;
    case EX_DOT: *out = ev->have_dot ? (int64_t)ev->dot : 0; ok = true; break;
    case EX_SYM: {
        lsym_t *s = sym_find(ev->ls, e->name);
        if (!s || !s->defined) {
            sgcc_error(ev->diag, ev->ls->file, e->line, "undefined symbol '%s' in linker script",
                       e->name ? e->name : "?");
            break;
        }
        *out = (int64_t)(int64_t)(uint32_t)s->value;
        ok = true;
        break;
    }
    case EX_UNARY: {
        int64_t a = 0;
        if (!eval_expr(e->a, ev, &a)) break;
        if (e->op == '-') *out = -a;
        else if (e->op == '~') *out = ~a;
        else if (e->op == '!') *out = !a;
        else *out = a;
        ok = true;
        break;
    }
    case EX_BIN: {
        int64_t a = 0, b = 0;
        if (!eval_expr(e->a, ev, &a) || !eval_expr(e->b, ev, &b)) break;
        switch (e->op) {
        case '+': *out = a + b; ok = true; break;
        case '-': *out = a - b; ok = true; break;
        case '*': *out = a * b; ok = true; break;
        case '/':
            if (b == 0) { sgcc_error(ev->diag, ev->ls->file, e->line, "division by zero in linker script"); break; }
            *out = a / b; ok = true; break;
        case '%':
            if (b == 0) { sgcc_error(ev->diag, ev->ls->file, e->line, "division by zero in linker script"); break; }
            *out = a % b; ok = true; break;
        case '&': *out = a & b; ok = true; break;
        case '|': *out = a | b; ok = true; break;
        case '^': *out = a ^ b; ok = true; break;
        case 1001: *out = (int64_t)((uint64_t)a << (b & 63)); ok = true; break;
        case 1002: *out = (int64_t)((uint64_t)a >> (b & 63)); ok = true; break;
        case 2001: *out = (a < b); ok = true; break;
        case 2002: *out = (a > b); ok = true; break;
        case 2003: *out = (a <= b); ok = true; break;
        case 2004: *out = (a >= b); ok = true; break;
        case 2005: *out = (a == b); ok = true; break;
        case 2006: *out = (a != b); ok = true; break;
        case 3001: *out = (a && b); ok = true; break;
        case 3002: *out = (a || b); ok = true; break;
        default: break;
        }
        break;
    }
    case EX_CALL: ok = eval_call(e, ev, out); break;
    }
    ev->depth--;
    return ok;
}
static bool eval_const_u32(lexpr_t *e, leval_t *ev, uint32_t *out, int line) {
    int64_t v = 0;
    if (!e) { *out = 0; return true; }
    if (!eval_expr(e, ev, &v)) return false;
    if (v < 0 || v > 0xFFFFFFFFLL) {
        sgcc_error(ev->diag, ev->ls->file, line, "value %lld is out of 32-bit range",
                   (long long)v);
        return false;
    }
    *out = (uint32_t)v;
    return true;
}
static bool eval_mem_origin(sgcc_link_script_t *ls, lmem_t *m, uint32_t *out,
                            sgcc_diag_t *diag) {
    if (m->has_origin) { *out = m->origin; return true; }
    if (m->busy) { sgcc_error(diag, ls->file, m->line, "recursive MEMORY expression"); return false; }
    if (!m->origin_expr) { sgcc_error(diag, ls->file, m->line, "MEMORY region '%s' has no ORIGIN", m->name); return false; }
    m->busy = true;
    leval_t ev; memset(&ev, 0, sizeof ev);
    ev.ls = ls; ev.diag = diag;
    uint32_t v = 0;
    bool ok = eval_const_u32(m->origin_expr, &ev, &v, m->line);
    m->busy = false;
    if (!ok) return false;
    m->origin = v; m->has_origin = true;
    *out = v;
    return true;
}
static bool eval_mem_length(sgcc_link_script_t *ls, lmem_t *m, uint32_t *out,
                            bool *has, sgcc_diag_t *diag) {
    if (m->has_length) { *out = m->length; *has = true; return true; }
    if (!m->length_expr) { *has = false; return true; }
    if (m->busy) { sgcc_error(diag, ls->file, m->line, "recursive MEMORY expression"); return false; }
    m->busy = true;
    leval_t ev; memset(&ev, 0, sizeof ev);
    ev.ls = ls; ev.diag = diag;
    uint32_t v = 0;
    bool ok = eval_const_u32(m->length_expr, &ev, &v, m->line);
    m->busy = false;
    if (!ok) return false;
    m->length = v; m->has_length = true;
    *out = v; *has = true;
    return true;
}

static bool chunk_matches_patterns(const sgcc_link_chunk_t *ch, const litem_t *it) {
    for (int i = 0; i < it->npats; i++)
        if (glob_match(it->pats[i], ch->name)) return true;
    return false;
}
static uint32_t section_max_align(const lsection_t *sec, const sgcc_link_chunk_t *chunks,
                                  int nchunks) {
    uint32_t al = 1;
    for (const litem_t *it = sec->items; it; it = it->next) {
        if (it->kind != LI_INPUT) continue;
        for (int i = 0; i < nchunks; i++) {
            if (chunks[i].placed || chunks[i].discarded) continue;
            if (chunk_matches_patterns(&chunks[i], it)) {
                uint32_t a = chunks[i].align > 1 ? chunks[i].align : 1;
                if (a > al) al = a;
            }
        }
    }
    return al;
}
static bool region_check(lmem_t *m, uint32_t start, uint32_t size,
                         sgcc_link_script_t *ls, sgcc_diag_t *diag, int line) {
    if (!m) return true;
    uint32_t origin = 0;
    if (!eval_mem_origin(ls, m, &origin, diag)) return false;
    uint32_t length = 0; bool has = false;
    if (!eval_mem_length(ls, m, &length, &has, diag)) return false;
    uint64_t end = (uint64_t)start + size;
    if (start < origin) {
        sgcc_error(diag, ls->file, line, "section start 0x%X is before MEMORY '%s' origin 0x%X",
                   (unsigned)start, m->name, (unsigned)origin);
        return false;
    }
    if (has && end > (uint64_t)origin + length) {
        sgcc_error(diag, ls->file, line,
                   "section [0x%X,0x%X) overflows MEMORY '%s' [0x%X,0x%X)",
                   (unsigned)start, (unsigned)end, m->name, (unsigned)origin,
                   (unsigned)((uint64_t)origin + length));
        return false;
    }
    return true;
}
static bool apply_assign(lsection_t *sec, litem_t *it, leval_t *ev, uint32_t *dot) {
    sgcc_link_script_t *ls = ev->ls;
    ev->dot = *dot; ev->have_dot = true;
    int64_t val = 0;
    if (!eval_expr(it->expr, ev, &val)) return false;
    if (it->assign_op != 0) {
        int64_t curval = 0;
        if (strcmp(it->sym, ".") == 0) curval = *dot;
        else {
            const lsym_t *s = sym_find(ls, it->sym);
            if (!s || !s->defined) {
                sgcc_error(ev->diag, ls->file, it->line,
                           "undefined symbol '%s' in '%s='", it->sym,
                           it->assign_op == 1 ? "+" : "-");
                return false;
            }
            curval = s->value;
        }
        val = (it->assign_op == 1) ? curval + val : curval - val;
    }
    if (val < 0 || val > 0xFFFFFFFFLL) {
        sgcc_error(ev->diag, ls->file, it->line, "symbol value %lld is out of 32-bit range",
                   (long long)val);
        return false;
    }
    if (strcmp(it->sym, ".") == 0) {
        if ((uint32_t)val < *dot) {
            sgcc_error(ev->diag, ls->file, it->line,
                       "moving the location counter backwards (0x%X -> 0x%X)",
                       (unsigned)*dot, (unsigned)val);
            return false;
        }
        *dot = (uint32_t)val;
        (void)sec;
    } else {
        sym_set(ls, it->sym, (uint32_t)val, it->provide);
    }
    return true;
}
// 領域カーソル（MEMORY ごとに VMA と LMA を別に持つ）
typedef struct {
    lmem_t *m;
    uint32_t vma_cursor, lma_cursor;
    bool vma_init, lma_init;
} lregion_t;

static bool layout_all(sgcc_link_script_t *ls, sgcc_link_chunk_t *chunks,
                       int nchunks, sgcc_diag_t *diag) {
    // 領域カーソルを用意
    lregion_t *regs = (lregion_t *)calloc((size_t)(ls->nmem > 0 ? ls->nmem : 1), sizeof *regs);
    if (!regs) { sgcc_error(diag, NULL, 0, "out of memory"); return false; }
    for (int i = 0; i < ls->nmem; i++) {
        regs[i].m = &ls->mems[i];
        uint32_t o = 0;
        if (!eval_mem_origin(ls, &ls->mems[i], &o, diag)) { free(regs); return false; }
        regs[i].vma_cursor = regs[i].lma_cursor = o;
        regs[i].vma_init = regs[i].lma_init = true;
    }
    uint32_t default_dot = 0;
    for (int ti = 0; ti < ls->ntop && !diag->has_error; ti++) {
        ltop_t *top = &ls->tops[ti];
        if (top->kind == TOP_ITEM) {
            leval_t ev; memset(&ev, 0, sizeof ev);
            ev.ls = ls; ev.diag = diag;
            uint32_t dot = default_dot;
            if (!apply_assign(NULL, top->item, &ev, &dot)) break;
            if (strcmp(top->item->sym, ".") == 0) default_dot = dot;
            continue;
        }
        if (top->sec_index < 0 || top->sec_index >= ls->nsec) {
            sgcc_error(diag, ls->file, 0, "internal section index error");
            break;
        }
        lsection_t *sec = &ls->secs[top->sec_index];
        if (sec->discard) {
            for (litem_t *it = sec->items; it; it = it->next) {
                if (it->kind != LI_INPUT) continue;
                for (int ci = 0; ci < nchunks; ci++) {
                    if (chunks[ci].placed || chunks[ci].discarded) continue;
                    if (chunk_matches_patterns(&chunks[ci], it)) chunks[ci].discarded = true;
                }
            }
            continue;
        }
        if (sec->defined) {
            sgcc_error(diag, ls->file, sec->line, "output section '%s' is defined twice", sec->name);
            break;
        }
        // 結果配列
        sgcc_link_output_t *no = (sgcc_link_output_t *)realloc(ls->outs,
                                                              (size_t)(ls->nouts + 1) * sizeof *no);
        if (!no) { sgcc_error(diag, NULL, 0, "out of memory"); break; }
        ls->outs = no;
        int out_index = ls->nouts++;
        memset(&ls->outs[out_index], 0, sizeof ls->outs[out_index]);
        sec->out_index = out_index;
        ls->outs[out_index].name = ln_strdup(sec->name);
        ls->outs[out_index].noload = sec->noload;
        sec->fill = 0;

        int vri = -1, ari = -1;
        if (sec->vma_region) {
            for (int i = 0; i < ls->nmem; i++)
                if (strcmp(ls->mems[i].name, sec->vma_region) == 0) vri = i;
            if (vri < 0) {
                sgcc_error(diag, ls->file, sec->line, "unknown MEMORY region '%s'", sec->vma_region);
                break;
            }
        }
        if (sec->at_region) {
            for (int i = 0; i < ls->nmem; i++)
                if (strcmp(ls->mems[i].name, sec->at_region) == 0) ari = i;
            if (ari < 0) {
                sgcc_error(diag, ls->file, sec->line, "unknown MEMORY region '%s'", sec->at_region);
                break;
            }
        }
        uint32_t max_align = section_max_align(sec, chunks, nchunks);
        leval_t ev; memset(&ev, 0, sizeof ev);
        ev.ls = ls; ev.diag = diag;
        uint32_t start = 0;
        ev.dot = vri >= 0 ? regs[vri].vma_cursor : default_dot;
        ev.have_dot = true;
        if (sec->addr_expr) {
            if (!eval_const_u32(sec->addr_expr, &ev, &start, sec->line)) break;
        } else if (vri >= 0) {
            start = align_up32(regs[vri].vma_cursor, max_align);
        } else {
            start = align_up32(default_dot, max_align);
        }
        uint32_t lma = start;
        if (sec->at_expr) {
            ev.dot = start; ev.have_dot = true;
            if (!eval_const_u32(sec->at_expr, &ev, &lma, sec->line)) break;
        } else if (ari >= 0) {
            lma = align_up32(regs[ari].lma_cursor, max_align);
        }
        uint32_t sec_vma = start;
        uint32_t cur_vma = start;
        ev.dot = cur_vma; ev.have_dot = true;
        if (sec->fill_expr) {
            uint32_t fv = 0;
            if (!eval_const_u32(sec->fill_expr, &ev, &fv, sec->line)) break;
            if (fv > 255) {
                sgcc_error(diag, ls->file, sec->line, "FILL value is out of 8-bit range");
                break;
            }
            sec->fill = (uint8_t)fv;
        }
        for (litem_t *it = sec->items; it && !diag->has_error; it = it->next) {
            if (it->kind == LI_INPUT) {
                for (int pi = 0; pi < it->npats && !diag->has_error; pi++) {
                    for (int ci = 0; ci < nchunks; ci++) {
                        sgcc_link_chunk_t *ch = &chunks[ci];
                        if (ch->placed || ch->discarded) continue;
                        if (!glob_match(it->pats[pi], ch->name)) continue;
                        uint32_t ca = ch->align > 1 ? ch->align : 1;
                        uint32_t nv = align_up32(cur_vma, ca);
                        if (nv < cur_vma || ch->size > 0xFFFFFFFFu - nv) {
                            sgcc_error(diag, ls->file, sec->line,
                                       "address space overflow in '%s'", sec->name);
                            break;
                        }
                        cur_vma = nv;
                        ch->vma = cur_vma;
                        ch->lma = sec->noload ? cur_vma : lma + (cur_vma - sec_vma);
                        ch->out_index = out_index;
                        ch->noload = sec->noload;
                        ch->placed = true;
                        cur_vma += ch->size;
                    }
                }
            } else if (it->kind == LI_FILL) {
                ev.dot = cur_vma; ev.have_dot = true;
                int64_t fv = 0;
                if (!eval_expr(it->expr, &ev, &fv)) break;
                if (fv < 0 || fv > 255) {
                    sgcc_error(diag, ls->file, it->line, "FILL value is out of 8-bit range");
                    break;
                }
                sec->fill = (uint8_t)fv;
            } else if (it->kind == LI_ASSIGN) {
                if (!apply_assign(sec, it, &ev, &cur_vma)) break;
            }
        }
        if (diag->has_error) break;
        sec->vma = sec_vma;
        sec->lma = lma;
        sec->size = cur_vma - sec_vma;
        sec->defined = true;
        ls->outs[out_index].vma = sec->vma;
        ls->outs[out_index].lma = sec->lma;
        ls->outs[out_index].size = sec->size;
        ls->outs[out_index].fill = sec->fill;
        if (vri >= 0) {
            if (!region_check(&ls->mems[vri], sec->vma, sec->size, ls, diag, sec->line)) break;
            if (cur_vma > regs[vri].vma_cursor) regs[vri].vma_cursor = cur_vma;
        }
        if (!sec->noload) {
            if (ari >= 0) {
                if (!region_check(&ls->mems[ari], sec->lma, sec->size, ls, diag, sec->line)) break;
                if (lma + sec->size > regs[ari].lma_cursor) regs[ari].lma_cursor = lma + sec->size;
            } else if (vri >= 0 && !sec->at_expr) {
                // VMA と同じ場所を読み込むので、その MEMORY の LMA カーソルも進める
                if (lma + sec->size > regs[vri].lma_cursor) regs[vri].lma_cursor = lma + sec->size;
            }
        }
        default_dot = cur_vma;
    }
    free(regs);
    if (diag->has_error) return false;
    // 未配置の断片をチェック
    for (int i = 0; i < nchunks; i++) {
        if (!chunks[i].placed && !chunks[i].discarded) {
            sgcc_error(diag, ls->file, 0,
                       "input section '%s'%s%s is not placed by the linker script",
                       chunks[i].name ? chunks[i].name : "?",
                       chunks[i].owner ? " (" : "",
                       chunks[i].owner ? chunks[i].owner : "");
            return false;
        }
    }
    // VMA の重なりをチェック
    for (int i = 0; i < nchunks; i++) {
        if (!chunks[i].placed || chunks[i].size == 0) continue;
        uint64_t ae = (uint64_t)chunks[i].vma + chunks[i].size;
        for (int j = i + 1; j < nchunks; j++) {
            if (!chunks[j].placed || chunks[j].size == 0) continue;
            uint64_t be = (uint64_t)chunks[j].vma + chunks[j].size;
            if (chunks[i].vma < be && chunks[j].vma < ae) {
                sgcc_error(diag, ls->file, 0,
                           "output sections overlap at 0x%X ('%s' 0x%X..0x%X and '%s' 0x%X..0x%X)",
                           (unsigned)(chunks[i].vma > chunks[j].vma ? chunks[i].vma : chunks[j].vma),
                           chunks[i].owner ? chunks[i].owner : chunks[i].name,
                           (unsigned)chunks[i].vma, (unsigned)ae,
                           chunks[j].owner ? chunks[j].owner : chunks[j].name,
                           (unsigned)chunks[j].vma, (unsigned)be);
                return false;
            }
        }
    }
    // 読み込み像（LMA）の重なりをチェック（NOLOAD と bss は除く）
    for (int i = 0; i < nchunks; i++) {
        if (!chunks[i].placed || chunks[i].size == 0 || chunks[i].noload || chunks[i].is_bss) continue;
        uint64_t ae = (uint64_t)chunks[i].lma + chunks[i].size;
        for (int j = i + 1; j < nchunks; j++) {
            if (!chunks[j].placed || chunks[j].size == 0 || chunks[j].noload || chunks[j].is_bss) continue;
            uint64_t be = (uint64_t)chunks[j].lma + chunks[j].size;
            if (chunks[i].lma < be && chunks[j].lma < ae) {
                sgcc_error(diag, ls->file, 0,
                           "load addresses overlap at 0x%X ('%s' 0x%X..0x%X and '%s' 0x%X..0x%X)",
                           (unsigned)(chunks[i].lma > chunks[j].lma ? chunks[i].lma : chunks[j].lma),
                           chunks[i].owner ? chunks[i].owner : chunks[i].name,
                           (unsigned)chunks[i].lma, (unsigned)ae,
                           chunks[j].owner ? chunks[j].owner : chunks[j].name,
                           (unsigned)chunks[j].lma, (unsigned)be);
                return false;
            }
        }
    }
    return true;
}

bool sgcc_link_layout(sgcc_link_script_t *ls, sgcc_link_chunk_t *chunks,
                      int nchunks, sgcc_diag_t *diag) {
    if (!ls || !diag) return false;
    for (int i = 0; i < ls->nouts; i++) free(ls->outs[i].name);
    free(ls->outs); ls->outs = NULL; ls->nouts = 0;
    for (int i = 0; i < ls->nsec; i++) {
        ls->secs[i].defined = false;
        ls->secs[i].out_index = -1;
    }
    for (int i = 0; i < ls->nsyms; i++) ls->syms[i].defined = false;
    for (int i = 0; i < nchunks; i++) {
        chunks[i].placed = false;
        chunks[i].discarded = false;
        chunks[i].noload = false;
        chunks[i].out_index = -1;
        chunks[i].vma = chunks[i].lma = 0;
    }
    return layout_all(ls, chunks, nchunks, diag);
}

const char *sgcc_link_entry(const sgcc_link_script_t *ls) {
    return ls ? ls->entry : NULL;
}
bool sgcc_link_symbol(const sgcc_link_script_t *ls, const char *name,
                      uint32_t *out) {
    if (!ls || !name) return false;
    for (int i = 0; i < ls->nsyms; i++) {
        if (ls->syms[i].defined && strcmp(ls->syms[i].name, name) == 0) {
            if (out) *out = ls->syms[i].value;
            return true;
        }
    }
    return false;
}
const sgcc_link_output_t *sgcc_link_outputs(const sgcc_link_script_t *ls, int *n_out) {
    if (n_out) *n_out = ls ? ls->nouts : 0;
    return ls ? ls->outs : NULL;
}
const sgcc_link_output_t *sgcc_link_chunk_output(const sgcc_link_script_t *ls,
                                                  const sgcc_link_chunk_t *ch) {
    if (!ls || !ch || ch->out_index < 0 || ch->out_index >= ls->nouts) return NULL;
    return &ls->outs[ch->out_index];
}

// ============================================================================
// ELF32 オブジェクトの出力・読み込み・6502 リンク・逆アセンブリ（2026-12-16）
// システムの <elf.h> に頼らず、必要な ELF32 の形だけを自前で書く/読む。
// ============================================================================
#include <errno.h>
#include <stdint.h>

typedef struct {
    char *name;
    uint32_t align;
    uint8_t *data;
    uint32_t size, cap;
    bool bss;
} se_msec_t;

typedef struct {
    char *name;
    int sec; // -1 = SHN_ABS
    uint32_t value, size;
    int bind, type;
} se_msym_t;

typedef struct {
    int sec;
    uint32_t off, type;
    char *sym;
    int32_t addend;
} se_mrel_t;

struct sgcc_elf_module {
    uint16_t machine;
    uint32_t flags;
    bool be;
    se_msec_t *secs;
    int nsec, capsec;
    se_msym_t *syms;
    int nsym, capsym;
    se_mrel_t *rels;
    int nrel, caprel;
    sgcc_diag_t *diag;
};

struct sgcc_elf_obj {
    char *name;
    uint8_t *data;
    uint32_t len;
    uint16_t machine;
    uint32_t flags;
    bool be;
    int etype;
    struct {
        const char *name;
        uint32_t type, flags;
        uint32_t offset, size;
        uint32_t link, info, align, entsize;
        const uint8_t *data;
    } *secs;
    int nsec;
    struct {
        const char *name;
        uint32_t value, size;
        uint8_t bind, type;
        uint16_t shndx;
    } *syms;
    int nsym;
    struct {
        int sec;
        uint32_t off, type;
        uint32_t sym;
        int32_t addend;
    } *rels;
    int nrel;
};

typedef struct {
    uint8_t *data;
    uint32_t len, cap;
} se_buf_t;

static char *se_strdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *p = (char *)malloc(n + 1);
    if (p) memcpy(p, s, n + 1);
    return p;
}
static void se_buf_reserve(se_buf_t *b, uint32_t add) {
    if (b->len + add <= b->cap) return;
    uint32_t nc = b->cap ? b->cap * 2u : 1024u;
    while (nc < b->len + add) nc *= 2u;
    uint8_t *nd = (uint8_t *)realloc(b->data, nc);
    if (!nd) return;
    b->data = nd;
    b->cap = nc;
}
static void se_buf_byte(se_buf_t *b, uint8_t v) {
    se_buf_reserve(b, 1);
    if (b->len < b->cap) b->data[b->len++] = v;
}
static void se_buf_bytes(se_buf_t *b, const void *p, uint32_t n) {
    se_buf_reserve(b, n);
    if (b->len + n <= b->cap) {
        if (n && p) memcpy(b->data + b->len, p, n);
        else if (n) memset(b->data + b->len, 0, n);
        b->len += n;
    }
}
static void se_buf_u16(se_buf_t *b, uint16_t v, bool be) {
    if (be) {
        se_buf_byte(b, (uint8_t)(v >> 8));
        se_buf_byte(b, (uint8_t)(v & 0xFFu));
    } else {
        se_buf_byte(b, (uint8_t)(v & 0xFFu));
        se_buf_byte(b, (uint8_t)(v >> 8));
    }
}
static void se_buf_u32(se_buf_t *b, uint32_t v, bool be) {
    if (be) {
        se_buf_byte(b, (uint8_t)((v >> 24) & 0xFFu));
        se_buf_byte(b, (uint8_t)((v >> 16) & 0xFFu));
        se_buf_byte(b, (uint8_t)((v >> 8) & 0xFFu));
        se_buf_byte(b, (uint8_t)(v & 0xFFu));
    } else {
        se_buf_byte(b, (uint8_t)(v & 0xFFu));
        se_buf_byte(b, (uint8_t)((v >> 8) & 0xFFu));
        se_buf_byte(b, (uint8_t)((v >> 16) & 0xFFu));
        se_buf_byte(b, (uint8_t)((v >> 24) & 0xFFu));
    }
}
static void se_buf_align(se_buf_t *b, uint32_t a) {
    if (a < 1u) a = 1u;
    while (b->len % a) se_buf_byte(b, 0);
}
static uint16_t se_rd16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t se_rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t se_rd16e(const uint8_t *p, bool be) {
    if (!be) return se_rd16(p);
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}
static uint32_t se_rd32e(const uint8_t *p, bool be) {
    if (!be) return se_rd32(p);
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static void se_wr16e(uint8_t *p, uint16_t v, bool be) {
    if (be) {
        p[0] = (uint8_t)(v >> 8);
        p[1] = (uint8_t)(v & 0xFFu);
    } else {
        p[0] = (uint8_t)(v & 0xFFu);
        p[1] = (uint8_t)(v >> 8);
    }
}
static void se_wr32e(uint8_t *p, uint32_t v, bool be) {
    if (be) {
        p[0] = (uint8_t)((v >> 24) & 0xFFu);
        p[1] = (uint8_t)((v >> 16) & 0xFFu);
        p[2] = (uint8_t)((v >> 8) & 0xFFu);
        p[3] = (uint8_t)(v & 0xFFu);
    } else {
        p[0] = (uint8_t)(v & 0xFFu);
        p[1] = (uint8_t)((v >> 8) & 0xFFu);
        p[2] = (uint8_t)((v >> 16) & 0xFFu);
        p[3] = (uint8_t)((v >> 24) & 0xFFu);
    }
}
static bool se_starts(const char *s, const char *pre) {
    return s && strncmp(s, pre, strlen(pre)) == 0;
}

sgcc_elf_module_t *sgcc_elf_module_new(uint16_t machine, uint32_t flags,
                                       bool big_endian, sgcc_diag_t *diag) {
    sgcc_elf_module_t *m = (sgcc_elf_module_t *)calloc(1, sizeof *m);
    if (!m) {
        if (diag) sgcc_error(diag, NULL, 0, "out of memory");
        return NULL;
    }
    m->machine = machine;
    m->flags = flags;
    m->be = big_endian;
    m->diag = diag;
    return m;
}
void sgcc_elf_module_free(sgcc_elf_module_t *m) {
    if (!m) return;
    for (int i = 0; i < m->nsec; i++) {
        free(m->secs[i].name);
        free(m->secs[i].data);
    }
    free(m->secs);
    for (int i = 0; i < m->nsym; i++) free(m->syms[i].name);
    free(m->syms);
    for (int i = 0; i < m->nrel; i++) free(m->rels[i].sym);
    free(m->rels);
    free(m);
}
int sgcc_elf_module_add_section(sgcc_elf_module_t *m, const char *name,
                                uint32_t align, bool is_bss,
                                sgcc_diag_t *diag) {
    if (!m || !name) return -1;
    for (int i = 0; i < m->nsec; i++)
        if (strcmp(m->secs[i].name, name) == 0) return i;
    if (m->nsec >= m->capsec) {
        int nc = m->capsec ? m->capsec * 2 : 8;
        se_msec_t *ns = (se_msec_t *)realloc(m->secs, (size_t)nc * sizeof *ns);
        if (!ns) { if (diag) sgcc_error(diag, NULL, 0, "out of memory"); return -1; }
        m->secs = ns;
        m->capsec = nc;
    }
    int idx = m->nsec++;
    memset(&m->secs[idx], 0, sizeof m->secs[idx]);
    m->secs[idx].name = se_strdup(name);
    m->secs[idx].align = align ? align : 1u;
    m->secs[idx].bss = is_bss;
    return idx;
}
uint32_t sgcc_elf_module_reserve(sgcc_elf_module_t *m, int sec,
                                 uint32_t size, uint32_t align,
                                 const uint8_t *data, sgcc_diag_t *diag) {
    if (!m || sec < 0 || sec >= m->nsec) return 0;
    se_msec_t *s = &m->secs[sec];
    if (align < 1u) align = 1u;
    if (align > s->align) s->align = align;
    uint32_t oldsz = s->size;
    uint32_t off = (s->size + align - 1u) & ~(align - 1u);
    uint32_t nsz = off + size;
    if (nsz < off) { if (diag) sgcc_error(diag, NULL, 0, "ELF section overflow"); return 0; }
    if (!s->bss && nsz > s->cap) {
        uint32_t nc = s->cap ? s->cap : 64u;
        while (nc < nsz) nc *= 2u;
        uint8_t *nd = (uint8_t *)realloc(s->data, nc);
        if (!nd) { if (diag) sgcc_error(diag, NULL, 0, "out of memory"); return 0; }
        s->data = nd;
        s->cap = nc;
    }
    if (!s->bss) {
        // 整列の隙間は 0 で埋める（未初期化のヒープのバイトをオブジェクトに
        // 漏らさず、同じ入力から同じオブジェクトができるようにする）
        if (off > oldsz) memset(s->data + oldsz, 0, off - oldsz);
        if (size) {
            if (data) memcpy(s->data + off, data, size);
            else memset(s->data + off, 0, size);
        }
    }
    s->size = nsz;
    return off;
}
bool sgcc_elf_module_add_symbol(sgcc_elf_module_t *m, const char *name,
                                int sec, uint32_t value, uint32_t size,
                                int bind, int type, sgcc_diag_t *diag) {
    if (!m || !name || !*name) return false;
    for (int i = 0; i < m->nsym; i++) {
        if (strcmp(m->syms[i].name, name) == 0) {
            if (diag) sgcc_error(diag, NULL, 0, "duplicate ELF symbol '%s'", name);
            return false;
        }
    }
    if (m->nsym >= m->capsym) {
        int nc = m->capsym ? m->capsym * 2 : 64;
        se_msym_t *ns = (se_msym_t *)realloc(m->syms, (size_t)nc * sizeof *ns);
        if (!ns) { if (diag) sgcc_error(diag, NULL, 0, "out of memory"); return false; }
        m->syms = ns;
        m->capsym = nc;
    }
    se_msym_t *s = &m->syms[m->nsym++];
    memset(s, 0, sizeof *s);
    s->name = se_strdup(name);
    s->sec = sec;
    s->value = value;
    s->size = size;
    s->bind = bind;
    s->type = type;
    return true;
}
bool sgcc_elf_module_add_reloc(sgcc_elf_module_t *m, int sec, uint32_t off,
                               uint32_t type, const char *sym,
                               int32_t addend, sgcc_diag_t *diag) {
    if (!m || sec < 0 || sec >= m->nsec) return false;
    if (m->nrel >= m->caprel) {
        int nc = m->caprel ? m->caprel * 2 : 128;
        se_mrel_t *nr = (se_mrel_t *)realloc(m->rels, (size_t)nc * sizeof *nr);
        if (!nr) { if (diag) sgcc_error(diag, NULL, 0, "out of memory"); return false; }
        m->rels = nr;
        m->caprel = nc;
    }
    se_mrel_t *r = &m->rels[m->nrel++];
    memset(r, 0, sizeof *r);
    r->sec = sec;
    r->off = off;
    r->type = type;
    r->sym = sym ? se_strdup(sym) : NULL;
    r->addend = addend;
    return true;
}

typedef struct {
    const char *name;
    int bind, type;
    int sec; // -1 ABS, -2 undef, >=0 section
    uint32_t value, size;
} se_fsym_t;

typedef struct {
    char *name;
    int sec;
    uint32_t off, size, align, type, flags, link, info, entsize;
} se_fsec_t;

static int se_find_fsym(const se_fsym_t *fs, int nf, const char *name) {
    for (int i = 1; i < nf; i++)
        if (fs[i].name && strcmp(fs[i].name, name) == 0) return i;
    return 0;
}
bool sgcc_elf_module_write(sgcc_elf_module_t *m, uint8_t **out,
                           uint32_t *out_len, sgcc_diag_t *diag) {
    if (!m || !out || !out_len) return false;
    #define se_buf_le16(b, v) se_buf_u16((b), (uint16_t)(v), m->be)
    #define se_buf_le32(b, v) se_buf_u32((b), (uint32_t)(v), m->be)
    *out = NULL;
    *out_len = 0;
    const bool e64 = (m->machine == SGCC_ELF_MACHINE_X86_64); // ELFCLASS64
    const uint32_t xal = (e64 ? 8u : 4u);                     // 表の整列
    const uint32_t ehsz = (e64 ? 64u : 52u);
    // 番地・大きさの欄。ELF64 では 8 バイト（上位は 0）
    #define se_buf_xword(b, v) do { se_buf_le32((b), (v)); if (e64) se_buf_le32((b), 0u); } while (0)
    // シンボル表（ローカル → グローバル/弱）を作る。未定義参照はここで足す。
    int maxsym = 1 + m->nsym + m->nrel;
    se_fsym_t *fs = (se_fsym_t *)calloc((size_t)maxsym, sizeof *fs);
    if (!fs) { if (diag) sgcc_error(diag, NULL, 0, "out of memory"); return false; }
    int nf = 1; // index 0 = null
    // locals first
    for (int i = 0; i < m->nsym; i++) {
        if (m->syms[i].bind != SGCC_ELFB_LOCAL) continue;
        se_fsym_t *f = &fs[nf++];
        f->name = m->syms[i].name;
        f->bind = m->syms[i].bind;
        f->type = m->syms[i].type;
        f->sec = m->syms[i].sec;
        f->value = m->syms[i].value;
        f->size = m->syms[i].size;
    }
    int first_global = nf;
    for (int i = 0; i < m->nsym; i++) {
        if (m->syms[i].bind == SGCC_ELFB_LOCAL) continue;
        se_fsym_t *f = &fs[nf++];
        f->name = m->syms[i].name;
        f->bind = m->syms[i].bind;
        f->type = m->syms[i].type;
        f->sec = m->syms[i].sec;
        f->value = m->syms[i].value;
        f->size = m->syms[i].size;
    }
    // 未定義シンボル
    for (int i = 0; i < m->nrel; i++) {
        const char *sn = m->rels[i].sym;
        if (!sn || !*sn) continue;
        bool found = false;
        for (int j = 1; j < nf; j++) {
            if (fs[j].name && strcmp(fs[j].name, sn) == 0) { found = true; break; }
        }
        if (found) continue;
        if (nf >= maxsym) {
            maxsym *= 2;
            se_fsym_t *nfp = (se_fsym_t *)realloc(fs, (size_t)maxsym * sizeof *nfp);
            if (!nfp) { free(fs); if (diag) sgcc_error(diag, NULL, 0, "out of memory"); return false; }
            fs = nfp;
        }
        se_fsym_t *f = &fs[nf++];
        memset(f, 0, sizeof *f);
        f->name = sn;
        f->bind = SGCC_ELFB_GLOBAL;
        f->type = SGCC_ELFT_NOTYPE;
        f->sec = -2;
    }
    // シンボル名の線形探索（C11 の関数内関数は無い）
    #define SE_FIND_SYM(nm) se_find_fsym(fs, nf, (nm))
    // セクション一覧（モジュール + .rela.* + .symtab/.strtab/.shstrtab）
    int nrelsec = 0;
    for (int i = 0; i < m->nsec; i++) {
        for (int j = 0; j < m->nrel; j++)
            if (m->rels[j].sec == i) { nrelsec++; break; }
    }
    int total_sec = 1 + m->nsec + nrelsec + 3;
    se_fsec_t *secs = (se_fsec_t *)calloc((size_t)total_sec, sizeof *secs);
    if (!secs) { free(fs); if (diag) sgcc_error(diag, NULL, 0, "out of memory"); return false; }
    int symtab_idx = 1 + m->nsec + nrelsec;
    int strtab_idx = symtab_idx + 1;
    int shstrtab_idx = symtab_idx + 2;
    // .strtab
    se_buf_t strtab = {0};
    se_buf_byte(&strtab, 0);
    uint32_t *name_off = (uint32_t *)calloc((size_t)nf, sizeof(uint32_t));
    if (!name_off) { free(fs); free(secs); free(strtab.data); if (diag) sgcc_error(diag, NULL, 0, "out of memory"); return false; }
    for (int i = 1; i < nf; i++) {
        name_off[i] = strtab.len;
        se_buf_bytes(&strtab, fs[i].name, (uint32_t)strlen(fs[i].name) + 1u);
    }
    // .symtab
    se_buf_t symtab = {0};
    se_buf_bytes(&symtab, NULL, (e64 ? 24u : 16u)); // null symbol
    for (int i = 1; i < nf; i++) {
        se_buf_le32(&symtab, name_off[i]);
        if (!e64) {
            se_buf_le32(&symtab, fs[i].value);
            se_buf_le32(&symtab, fs[i].size);
        }
        uint8_t info = (uint8_t)(((fs[i].bind & 0xF) << 4) | (fs[i].type & 0xF));
        se_buf_byte(&symtab, info);
        se_buf_byte(&symtab, 0);
        uint16_t shndx;
        if (fs[i].sec < 0) shndx = (uint16_t)(fs[i].sec == -1 ? 0xFFF1u : 0u);
        else shndx = (uint16_t)(fs[i].sec + 1);
        se_buf_le16(&symtab, shndx);
        if (e64) { // Elf64_Sym は値と大きさが後ろにある
            se_buf_xword(&symtab, fs[i].value);
            se_buf_xword(&symtab, fs[i].size);
        }
    }
    // .rela.*
    se_buf_t *relbuf = (se_buf_t *)calloc((size_t)(nrelsec ? nrelsec : 1), sizeof(se_buf_t));
    int *rel_which = (int *)calloc((size_t)(nrelsec ? nrelsec : 1), sizeof(int));
    int ri = 0;
    if (!relbuf || !rel_which) {
        free(relbuf); free(rel_which); free(name_off); free(symtab.data);
        free(fs); free(secs); free(strtab.data);
        if (diag) sgcc_error(diag, NULL, 0, "out of memory");
        return false;
    }
    for (int i = 0; i < m->nsec; i++) {
        bool any = false;
        for (int j = 0; j < m->nrel; j++) if (m->rels[j].sec == i) { any = true; break; }
        if (!any) continue;
        rel_which[ri] = i;
        for (int j = 0; j < m->nrel; j++) {
            if (m->rels[j].sec != i) continue;
            se_mrel_t *r = &m->rels[j];
            uint32_t sidx = 0;
            if (r->sym && *r->sym) {
                int k = SE_FIND_SYM(r->sym);
                if (k <= 0) {
                    if (diag) sgcc_error(diag, NULL, 0, "missing ELF symbol '%s'", r->sym);
                    ri = -1;
                    break;
                }
                sidx = (uint32_t)k;
            }
            se_buf_xword(&relbuf[ri], r->off);
            if (e64) {
                se_buf_le32(&relbuf[ri], r->type);
                se_buf_le32(&relbuf[ri], sidx);
                se_buf_le32(&relbuf[ri], (uint32_t)r->addend);
                se_buf_le32(&relbuf[ri], ((r->addend < 0) ? 0xFFFFFFFFu : 0u));
                continue;
            }
            se_buf_le32(&relbuf[ri], (sidx << 8) | (r->type & 0xFFu));
            se_buf_le32(&relbuf[ri], (uint32_t)r->addend);
        }
        if (ri < 0) break;
        ri++;
    }
    if (ri < 0) {
        for (int k = 0; k < nrelsec; k++) free(relbuf[k].data);
        free(relbuf); free(rel_which); free(name_off); free(symtab.data);
        free(fs); free(secs); free(strtab.data);
        return false;
    }
    // .shstrtab
    se_buf_t shstr = {0};
    se_buf_byte(&shstr, 0);
    uint32_t *shname = (uint32_t *)calloc((size_t)total_sec, sizeof(uint32_t));
    if (!shname) { /* cleanup */
        for (int k = 0; k < nrelsec; k++) free(relbuf[k].data);
        free(relbuf); free(rel_which); free(name_off); free(symtab.data);
        free(fs); free(secs); free(strtab.data); free(shstr.data);
        if (diag) sgcc_error(diag, NULL, 0, "out of memory");
        return false;
    }
    // section 0 null
    secs[0].type = 0;
    // module sections
    for (int i = 0; i < m->nsec; i++) {
        se_fsec_t *sf = &secs[1 + i];
        se_msec_t *ms = &m->secs[i];
        shname[1 + i] = shstr.len;
        se_buf_bytes(&shstr, ms->name, (uint32_t)strlen(ms->name) + 1u);
        sf->name = ms->name;
        sf->align = ms->align ? ms->align : 1u;
        sf->size = ms->size;
        if (ms->bss) {
            sf->type = 8; // SHT_NOBITS
            sf->flags = 1 | 2; // WRITE|ALLOC
        } else if (se_starts(ms->name, ".text")) {
            sf->type = 1; // SHT_PROGBITS
            sf->flags = 2 | 4; // ALLOC|EXECINSTR
        } else if (se_starts(ms->name, ".rodata")) {
            sf->type = 1;
            sf->flags = 2;
        } else if (se_starts(ms->name, ".note.GNU-stack")) {
            sf->type = 1; // 実行できるスタックは要らない、という印だけ
            sf->flags = 0;
        } else {
            sf->type = 1;
            sf->flags = 1 | 2;
        }
    }
    // rela sections
    char **relnames = (char **)calloc((size_t)(nrelsec ? nrelsec : 1), sizeof(char *));
    if (!relnames) {
        for (int k = 0; k < nrelsec; k++) free(relbuf[k].data);
        free(relbuf); free(rel_which); free(shname); free(name_off);
        free(symtab.data); free(fs); free(secs); free(strtab.data); free(shstr.data);
        if (diag) sgcc_error(diag, NULL, 0, "out of memory");
        return false;
    }
    for (int k = 0; k < nrelsec; k++) {
        int si = rel_which[k];
        int ei = 1 + m->nsec + k;
        size_t ln = strlen(m->secs[si].name) + 8u;
        relnames[k] = (char *)malloc(ln);
        if (!relnames[k]) { /* rare */ continue; }
        snprintf(relnames[k], ln, ".rela%s", m->secs[si].name);
        shname[ei] = shstr.len;
        se_buf_bytes(&shstr, relnames[k], (uint32_t)strlen(relnames[k]) + 1u);
        se_fsec_t *sf = &secs[ei];
        sf->type = 4; // SHT_RELA
        sf->flags = 0x40; // SHF_INFO_LINK
        sf->align = xal;
        sf->size = relbuf[k].len;
        sf->link = (uint32_t)symtab_idx;
        sf->info = (uint32_t)(1 + si);
        sf->entsize = (e64 ? 24u : 12u);
    }
    const char *k_sn = ".symtab", *k_st = ".strtab", *k_ss = ".shstrtab";
    shname[symtab_idx] = shstr.len;
    se_buf_bytes(&shstr, k_sn, (uint32_t)strlen(k_sn) + 1u);
    secs[symtab_idx].type = 2; // SHT_SYMTAB
    secs[symtab_idx].align = xal;
    secs[symtab_idx].size = symtab.len;
    secs[symtab_idx].link = (uint32_t)strtab_idx;
    secs[symtab_idx].info = (uint32_t)first_global;
    secs[symtab_idx].entsize = (e64 ? 24u : 16u);
    shname[strtab_idx] = shstr.len;
    se_buf_bytes(&shstr, k_st, (uint32_t)strlen(k_st) + 1u);
    secs[strtab_idx].type = 3;
    secs[strtab_idx].align = 1;
    secs[strtab_idx].size = strtab.len;
    shname[shstrtab_idx] = shstr.len;
    se_buf_bytes(&shstr, k_ss, (uint32_t)strlen(k_ss) + 1u);
    secs[shstrtab_idx].type = 3;
    secs[shstrtab_idx].align = 1;
    secs[shstrtab_idx].size = shstr.len;

    // ファイル像を組む
    se_buf_t file = {0};
    se_buf_bytes(&file, NULL, ehsz);
    // モジュールセクションの内容
    for (int i = 0; i < m->nsec; i++) {
        se_fsec_t *sf = &secs[1 + i];
        const se_msec_t *ms = &m->secs[i];
        se_buf_align(&file, sf->align);
        sf->off = file.len;
        if (!ms->bss) {
            se_buf_bytes(&file, ms->data, ms->size);
            // EOF まで 0 のセクションでは data が NULL のこともある
        }
    }
    for (int k = 0; k < nrelsec; k++) {
        se_fsec_t *sf = &secs[1 + m->nsec + k];
        se_buf_align(&file, xal);
        sf->off = file.len;
        se_buf_bytes(&file, relbuf[k].data, relbuf[k].len);
    }
    se_buf_align(&file, xal);
    secs[symtab_idx].off = file.len;
    se_buf_bytes(&file, symtab.data, symtab.len);
    se_buf_align(&file, 1);
    secs[strtab_idx].off = file.len;
    se_buf_bytes(&file, strtab.data, strtab.len);
    se_buf_align(&file, 1);
    secs[shstrtab_idx].off = file.len;
    se_buf_bytes(&file, shstr.data, shstr.len);
    se_buf_align(&file, xal);
    uint32_t shoff = file.len;
    for (int i = 0; i < total_sec; i++) {
        se_fsec_t *sf = &secs[i];
        se_buf_le32(&file, shname[i]);
        se_buf_le32(&file, sf->type);
        se_buf_xword(&file, sf->flags);
        se_buf_xword(&file, 0);
        se_buf_xword(&file, sf->off);
        se_buf_xword(&file, sf->size);
        se_buf_le32(&file, sf->link);
        se_buf_le32(&file, sf->info);
        se_buf_xword(&file, sf->align ? sf->align : 1u);
        se_buf_xword(&file, sf->entsize);
    }
    if (file.data && file.len >= 52) {
        uint8_t *h = file.data;
        h[0] = 0x7F; h[1] = 'E'; h[2] = 'L'; h[3] = 'F';
        h[4] = 1; // ELFCLASS32
        h[5] = m->be ? 2 : 1; // ELFDATA2LSB / MSB
        h[6] = 1; // EV_CURRENT
        se_wr16e(h + 16, 1, m->be); // ET_REL
        se_wr16e(h + 18, m->machine, m->be);
        se_wr32e(h + 20, 1, m->be); // EV_CURRENT
        if (e64) { // e_entry・e_phoff・e_shoff が 8 バイト（残りは 0 のまま）
            h[4] = 2; // ELFCLASS64
            se_wr32e(h + 40, shoff, m->be);
            se_wr32e(h + 48, m->flags, m->be);
            se_wr16e(h + 52, 64, m->be);
            se_wr16e(h + 58, 64, m->be);
            se_wr16e(h + 60, (uint16_t)total_sec, m->be);
            se_wr16e(h + 62, (uint16_t)shstrtab_idx, m->be);
        } else {
            se_wr32e(h + 24, 0, m->be);
            se_wr32e(h + 28, 0, m->be);
            se_wr32e(h + 32, shoff, m->be);
            se_wr32e(h + 36, m->flags, m->be);
            se_wr16e(h + 40, 52, m->be);
            se_wr16e(h + 42, 0, m->be);
            se_wr16e(h + 44, 0, m->be);
            se_wr16e(h + 46, 40, m->be);
            se_wr16e(h + 48, (uint16_t)total_sec, m->be);
            se_wr16e(h + 50, (uint16_t)shstrtab_idx, m->be);
        }
        *out = file.data;
        *out_len = file.len;
    }
    for (int k = 0; k < nrelsec; k++) { free(relbuf[k].data); free(relnames[k]); }
    free(relbuf); free(rel_which); free(relnames); free(shname); free(name_off);
    free(symtab.data); free(strtab.data); free(shstr.data); free(fs); free(secs);
    #undef SE_FIND_SYM
    #undef se_buf_le16
    #undef se_buf_le32
    #undef se_buf_xword
    if (!*out) { if (diag) sgcc_error(diag, NULL, 0, "out of memory"); return false; }
    return true;
}

// 番地・大きさの欄を読む。ELF64 で 32 ビットに収まらない値は 0xFFFFFFFF（範囲の検査で断られる）
static uint32_t se_rdx(const uint8_t *p, bool be, bool e64) {
    if (!e64) return se_rd32e(p, be);
    const uint32_t lo = se_rd32e(p + (be ? 4 : 0), be), hi = se_rd32e(p + (be ? 0 : 4), be);
    return ((hi != 0u) ? 0xFFFFFFFFu : lo);
}

sgcc_elf_obj_t *sgcc_elf_parse_memory(const uint8_t *data, uint32_t len,
                                      const char *name, sgcc_diag_t *diag) {
    if (!data || len < 52) {
        if (diag) sgcc_error(diag, NULL, 0, "ELF: file is too short");
        return NULL;
    }
    if (data[0] != 0x7F || data[1] != 'E' || data[2] != 'L' || data[3] != 'F' ||
        (data[4] != 1 && data[4] != 2) || (data[5] != 1 && data[5] != 2)) {
        if (diag) sgcc_error(diag, NULL, 0, "ELF: not an ELF file");
        return NULL;
    }
    bool be = (data[5] == 2);
    const bool e64 = (data[4] == 2);
    if (e64 && (len < 64 || se_rd16e(data + 18, be) != SGCC_ELF_MACHINE_X86_64)) {
        if (diag) sgcc_error(diag, NULL, 0, "ELF: this ELF64 machine is not supported (x86-64 only)");
        return NULL;
    }
    sgcc_elf_obj_t *o = (sgcc_elf_obj_t *)calloc(1, sizeof *o);
    if (!o) { if (diag) sgcc_error(diag, NULL, 0, "out of memory"); return NULL; }
    o->name = se_strdup(name ? name : "<memory>");
    o->data = (uint8_t *)malloc(len ? len : 1);
    if (!o->name || !o->data) {
        free(o->name); free(o->data); free(o);
        if (diag) sgcc_error(diag, NULL, 0, "out of memory");
        return NULL;
    }
    memcpy(o->data, data, len);
    o->len = len;
    o->be = be;
    o->etype = (int)se_rd16e(data + 16, be);
    o->machine = se_rd16e(data + 18, be);
    const int ho = (e64 ? 12 : 0); // ELF64 のヘッダは e_flags から後ろが 12 バイトずれる
    o->flags = se_rd32e(data + 36 + ho, be);
    uint32_t shoff = se_rdx(data + (e64 ? 40 : 32), be, e64);
    uint16_t shentsize = se_rd16e(data + 46 + ho, be);
    uint16_t shnum = se_rd16e(data + 48 + ho, be);
    uint16_t shstrndx = se_rd16e(data + 50 + ho, be);
    if (o->etype != 1 || shentsize < (e64 ? 64 : 40) || shnum == 0 ||
        shnum == 0xFFFFu || shstrndx >= shnum ||
        (uint64_t)shoff + (uint64_t)shnum * shentsize > len) {
        if (diag) sgcc_error(diag, NULL, 0, "ELF: bad section header table");
        sgcc_elf_obj_free(o);
        return NULL;
    }
    // セクション表を読む
    o->secs = (__typeof__(o->secs))calloc(shnum, sizeof *o->secs);
    if (!o->secs) goto oom;
    o->nsec = shnum;
    const uint8_t *sh = o->data + shoff;
    for (int i = 0; i < shnum; i++) {
        const uint8_t *p = sh + (uint32_t)i * shentsize;
        o->secs[i].name = ""; // 後で shstrtab で解決
        o->secs[i].type = se_rd32e(p + 4, be);
        o->secs[i].flags = se_rd32e(p + 8, be);
        if (e64) {
            o->secs[i].offset = se_rdx(p + 24, be, true);
            o->secs[i].size = se_rdx(p + 32, be, true);
            o->secs[i].link = se_rd32e(p + 40, be);
            o->secs[i].info = se_rd32e(p + 44, be);
            o->secs[i].align = se_rdx(p + 48, be, true);
            o->secs[i].entsize = se_rdx(p + 56, be, true);
            continue;
        }
        o->secs[i].offset = se_rd32e(p + 16, be);
        o->secs[i].size = se_rd32e(p + 20, be);
        o->secs[i].link = se_rd32e(p + 24, be);
        o->secs[i].info = se_rd32e(p + 28, be);
        o->secs[i].align = se_rd32e(p + 32, be);
        o->secs[i].entsize = se_rd32e(p + 36, be);
    }
    const uint8_t *shstr = NULL;
    uint32_t shstr_len = 0;
    if (o->secs[shstrndx].type == 3 && o->secs[shstrndx].offset <= len &&
        o->secs[shstrndx].size <= len - o->secs[shstrndx].offset) {
        shstr = o->data + o->secs[shstrndx].offset;
        shstr_len = o->secs[shstrndx].size;
    }
    if (!shstr) { if (diag) sgcc_error(diag, NULL, 0, "ELF: missing section string table"); goto fail; }
    for (int i = 0; i < shnum; i++) {
        const uint8_t *p = sh + (uint32_t)i * shentsize;
        uint32_t noff = se_rd32e(p, be);
        o->secs[i].name = (noff < shstr_len) ? (const char *)(shstr + noff) : "";
        if (o->secs[i].type == 8) { // SHT_NOBITS
            o->secs[i].data = NULL;
        } else {
            if (o->secs[i].offset > len || o->secs[i].size > len - o->secs[i].offset) {
                if (diag) sgcc_error(diag, NULL, 0, "ELF: section '%s' is out of range",
                                     o->secs[i].name);
                goto fail;
            }
            o->secs[i].data = o->data + o->secs[i].offset;
        }
    }
    // シンボル表
    int symtab = -1;
    for (int i = 0; i < shnum; i++) {
        if (o->secs[i].type == 2) { symtab = i; break; } // SHT_SYMTAB
    }
    if (symtab >= 0) {
        uint32_t link = o->secs[symtab].link;
        uint32_t esz = o->secs[symtab].entsize ? o->secs[symtab].entsize : (e64 ? 24u : 16u);
        if (link >= (uint32_t)shnum || o->secs[link].type != 3 || esz < (e64 ? 24u : 16u)) {
            if (diag) sgcc_error(diag, NULL, 0, "ELF: bad symbol table");
            goto fail;
        }
        const uint8_t *str = o->secs[link].data;
        uint32_t slen = o->secs[link].size;
        const uint8_t *st = o->secs[symtab].data;
        uint32_t ssz = o->secs[symtab].size;
        if (!str && slen) { if (diag) sgcc_error(diag, NULL, 0, "ELF: bad string table"); goto fail; }
        o->nsym = (int)(ssz / esz);
        o->syms = (__typeof__(o->syms))calloc((size_t)(o->nsym > 0 ? o->nsym : 1), sizeof *o->syms);
        if (!o->syms) goto oom;
        for (int i = 0; i < o->nsym; i++) {
            const uint8_t *p = st + (uint32_t)i * esz;
            uint32_t noff = se_rd32e(p, be);
            o->syms[i].name = (noff < slen && str) ? (const char *)(str + noff) : "";
            o->syms[i].value = (e64 ? se_rdx(p + 8, be, true) : se_rd32e(p + 4, be));
            o->syms[i].size = (e64 ? se_rdx(p + 16, be, true) : se_rd32e(p + 8, be));
            uint8_t info = p[e64 ? 4 : 12];
            o->syms[i].bind = (uint8_t)(info >> 4);
            o->syms[i].type = (uint8_t)(info & 0x0F);
            o->syms[i].shndx = se_rd16e(p + (e64 ? 6 : 14), be);
        }
    } else {
        o->syms = NULL;
        o->nsym = 0;
    }
    // 再配置（SHT_RELA のみ。REL は使わない）
    int nrela = 0;
    const uint32_t rela_sz = (e64 ? 24u : 12u);
    for (int i = 0; i < shnum; i++) {
        if (o->secs[i].type != 4) continue;
        uint32_t esz = o->secs[i].entsize ? o->secs[i].entsize : rela_sz;
        if (esz < rela_sz || !o->secs[i].data || o->secs[i].size % esz) {
            if (diag) sgcc_error(diag, NULL, 0, "ELF: bad relocation section '%s'",
                                 o->secs[i].name);
            goto fail;
        }
        nrela += (int)(o->secs[i].size / esz);
    }
    if (nrela > 0) {
        o->rels = (__typeof__(o->rels))calloc((size_t)nrela, sizeof *o->rels);
        if (!o->rels) goto oom;
        int k = 0;
        for (int i = 0; i < shnum; i++) {
            if (o->secs[i].type != 4) continue;
            uint32_t esz = o->secs[i].entsize ? o->secs[i].entsize : rela_sz;
            uint32_t cnt = o->secs[i].size / esz;
            uint32_t tgt = o->secs[i].info;
            if (tgt == 0 || tgt >= (uint32_t)shnum) {
                if (diag) sgcc_error(diag, NULL, 0, "ELF: relocation section '%s' has bad target",
                                     o->secs[i].name);
                goto fail;
            }
            for (uint32_t j = 0; j < cnt; j++) {
                const uint8_t *p = o->secs[i].data + j * esz;
                o->rels[k].sec = (int)tgt;
                if (e64) { // Elf64_Rela: 番地 8・種別 4・シンボル 4・加数 8（リトルエンディアン）
                    o->rels[k].off = se_rdx(p, be, true);
                    o->rels[k].type = se_rd32e(p + 8, be);
                    o->rels[k].sym = se_rd32e(p + 12, be);
                    o->rels[k].addend = (int32_t)se_rd32e(p + 16, be);
                } else {
                    uint32_t info = se_rd32e(p + 4, be);
                    o->rels[k].off = se_rd32e(p, be);
                    o->rels[k].type = info & 0xFFu;
                    o->rels[k].sym = info >> 8;
                    o->rels[k].addend = (int32_t)se_rd32e(p + 8, be);
                }
                if (o->rels[k].sym >= (uint32_t)o->nsym) {
                    if (diag) sgcc_error(diag, NULL, 0, "ELF: relocation symbol is out of range");
                    goto fail;
                }
                k++;
            }
        }
        o->nrel = k;
    }
    return o;
oom:
    if (diag) sgcc_error(diag, NULL, 0, "out of memory");
fail:
    sgcc_elf_obj_free(o);
    return NULL;
}

sgcc_elf_obj_t *sgcc_elf_parse_file(const char *path, sgcc_diag_t *diag) {
    if (!path) {
        if (diag) sgcc_error(diag, NULL, 0, "input path is missing");
        return NULL;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        if (diag) sgcc_error(diag, NULL, 0, "cannot open '%s'", path);
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); if (diag) sgcc_error(diag, NULL, 0, "cannot seek '%s'", path); return NULL; }
    long sz = ftell(fp);
    if (sz < 0 || sz > 0x7FFFFFFFL) { fclose(fp); if (diag) sgcc_error(diag, NULL, 0, "bad file size '%s'", path); return NULL; }
    rewind(fp);
    uint8_t *buf = (uint8_t *)malloc((size_t)(sz > 0 ? sz : 1));
    if (!buf) { fclose(fp); if (diag) sgcc_error(diag, NULL, 0, "out of memory"); return NULL; }
    size_t got = (sz > 0) ? fread(buf, 1, (size_t)sz, fp) : 0;
    fclose(fp);
    if (got != (size_t)sz) {
        free(buf);
        if (diag) sgcc_error(diag, NULL, 0, "cannot read '%s'", path);
        return NULL;
    }
    sgcc_elf_obj_t *o = sgcc_elf_parse_memory(buf, (uint32_t)sz, path, diag);
    free(buf);
    return o;
}

void sgcc_elf_obj_free(sgcc_elf_obj_t *o) {
    if (!o) return;
    free(o->name);
    free(o->data);
    free(o->secs);
    free(o->syms);
    free(o->rels);
    free(o);
}
uint16_t sgcc_elf_obj_machine(const sgcc_elf_obj_t *o) { return o ? o->machine : 0; }
uint32_t sgcc_elf_obj_flags(const sgcc_elf_obj_t *o) { return o ? o->flags : 0; }
const char *sgcc_elf_obj_name(const sgcc_elf_obj_t *o) { return o && o->name ? o->name : "?"; }

bool sgcc_elf_is_elf_file(const char *path) {
    if (!path) return false;
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    uint8_t b[4] = {0, 0, 0, 0};
    size_t n = fread(b, 1, 4, fp);
    fclose(fp);
    return n == 4 && b[0] == 0x7F && b[1] == 'E' && b[2] == 'L' && b[3] == 'F';
}

// x86-64 は gcc などが作った .o と混ぜて使える。そちらは標準関数を普通の名前で呼ぶので、
// 誰も定義していなければ実行時の名前へ付け替える（引数の渡し方は同じ）
static void el_alias_std_names(sgcc_elf_obj_t *const *objs, int nobjs) {
    static const char *const k_std[] = {
        "printf", "sprintf", "snprintf", "vsnprintf", "fabs", "fabsf", "sqrt", "sqrtf", "copysign", "ldexp", "trunc", "floor",
        "ceil", "round", "fmod", "remainder", "sin", "cos", "tan", "atan", "asin", "acos", "atan2", "exp", "exp2", "expm1",
        "log", "log2", "log10", "log1p", "pow", "hypot", "cbrt", "sinh", "cosh", "tanh", "asinh", "acosh", "atanh", "fma"};
    static char names[sizeof k_std / sizeof k_std[0]][24];
    for (int oi = 0; oi < nobjs; oi++) {
        sgcc_elf_obj_t *const o = objs[oi];
        if (!o || o->machine != SGCC_ELF_MACHINE_X86_64) continue;
        for (int i = 0; i < o->nsym; i++) {
            const char *const nm = o->syms[i].name;
            if (!nm || o->syms[i].shndx != 0 || o->syms[i].bind == SGCC_ELFB_LOCAL) continue;
            for (size_t k = 0; k < sizeof k_std / sizeof k_std[0]; k++) {
                if (strcmp(nm, k_std[k]) != 0) continue;
                if (sgcc_elf_defines(objs, nobjs, nm)) break;
                snprintf(names[k], sizeof names[k], "__sgcc_std_%s", nm);
                o->syms[i].name = names[k];
                break;
            }
        }
    }
}

void sgcc_elf_runtime_needs(sgcc_elf_obj_t *const *objs, int nobjs,
                            bool *need_base, bool *need_math, int *need_stdio) {
    el_alias_std_names(objs, nobjs);
    bool nb = false, nm = false;
    int ns = -1; // 使う書式の種類（sgcc_soft_stdio.c の SGCC_IO）。負は stdio が要らない
    for (int oi = 0; oi < nobjs; oi++) {
        sgcc_elf_obj_t *o = objs[oi];
        if (!o) continue;
        for (int i = 0; i < o->nsym; i++) {
            const char *nm2 = o->syms[i].name;
            if (!nm2 || !*nm2 || o->syms[i].shndx != 0) continue;
            if (o->syms[i].bind == SGCC_ELFB_LOCAL) continue;
            if (strncmp(nm2, "__sgcc_std_", 11) == 0) {
                nb = true;
                const char *sfx = nm2 + 11;
                // 末尾の .m数 は使う書式の種類。読んだら外す（無ければ全部）
                int io = 255;
                char *dot = strstr((char *)(uintptr_t)nm2, ".m"); // 付け替えた名前には付かない
                if (dot != NULL) {
                    io = atoi(dot + 2);
                    *dot = '\0';
                }
                if (strcmp(sfx, "printf") == 0 || strcmp(sfx, "sprintf") == 0 ||
                    strcmp(sfx, "snprintf") == 0 || strcmp(sfx, "vsnprintf") == 0)
                    ns = ((ns < 0) ? io : (ns | io));
                else
                    nm = true;
            } else if (strncmp(nm2, "__sgcc_", 7) == 0) {
                nb = true;
            }
        }
    }
    if (need_base) *need_base = nb;
    if (need_math) *need_math = nm;
    if (need_stdio) *need_stdio = ns;
}

bool sgcc_elf_defines(sgcc_elf_obj_t *const *objs, int nobjs, const char *name) {
    for (int oi = 0; oi < nobjs; oi++) {
        const sgcc_elf_obj_t *const o = objs[oi];
        for (int i = 0; (o != NULL) && (i < o->nsym); i++) {
            const char *const nm = o->syms[i].name;
            if ((nm != NULL) && (o->syms[i].shndx != 0) &&
                (o->syms[i].bind != SGCC_ELFB_LOCAL) && (strcmp(nm, name) == 0)) return true;
        }
    }
    return false;
}

void sgcc_elf_strip_optional(sgcc_elf_obj_t *const *objs, int nobjs) {
    for (int oi = 0; oi < nobjs; oi++) {
        sgcc_elf_obj_t *const o = objs[oi];
        for (int i = 0; (o != NULL) && (i < o->nsym); i++) {
            const char *const nm = o->syms[i].name;
            if ((nm == NULL) || (o->syms[i].shndx != 0)) continue;
            const size_t n = strlen(nm);
            if ((n < 2u) || (nm[n - 1u] != '?')) continue;
            ((char *)o->data)[(nm - (const char *)o->data) + (ptrdiff_t)n - 1] = '\0';
        }
    }
}

bool sgcc_elf_collect_undefined(sgcc_elf_obj_t *const *objs, int nobjs,
                                char ***out_names, int *out_n) {
    if (!out_names || !out_n) return false;
    *out_names = NULL;
    *out_n = 0;
    int cap = 32, n = 0;
    char **names = (char **)calloc((size_t)cap, sizeof *names);
    if (!names) return false;
    for (int oi = 0; oi < nobjs; oi++) {
        sgcc_elf_obj_t *o = objs[oi];
        if (!o) continue;
        for (int i = 0; i < o->nsym; i++) {
            const char *nm = o->syms[i].name;
            if (!nm || !*nm || o->syms[i].shndx != 0) continue;
            if (o->syms[i].bind == SGCC_ELFB_LOCAL) continue;
            bool dup = false;
            for (int k = 0; k < n; k++) if (strcmp(names[k], nm) == 0) { dup = true; break; }
            if (dup) continue;
            if (n >= cap) {
                int nc = cap * 2;
                char **nn = (char **)realloc(names, (size_t)nc * sizeof *nn);
                if (!nn) { sgcc_elf_free_names(names, n); return false; }
                names = nn; cap = nc;
            }
            names[n] = se_strdup(nm);
            if (!names[n]) { sgcc_elf_free_names(names, n); return false; }
            n++;
        }
    }
    *out_names = names;
    *out_n = n;
    return true;
}
void sgcc_elf_free_names(char **names, int n) {
    if (!names) return;
    for (int i = 0; i < n; i++) free(names[i]);
    free(names);
}
typedef struct { uint8_t len; char text[56]; } se_insn_t;
// ---- 6502 / 65C02 逆アセンブラ（fdisasm.c と同じ命令表・記法）----
enum {
    SE_D6502_IMP = 0,
    SE_D6502_ACC,
    SE_D6502_IMM,
    SE_D6502_ZP,
    SE_D6502_ZPX,
    SE_D6502_ZPY,
    SE_D6502_ABS,
    SE_D6502_ABSX,
    SE_D6502_ABSY,
    SE_D6502_IND,
    SE_D6502_INDX,
    SE_D6502_INDY,
    SE_D6502_ZPIND,
    SE_D6502_ABSINDX,
    SE_D6502_REL
};

typedef struct {
    uint8_t opcode;
    const char *mnem;
    uint8_t mode;
    uint8_t len;
} se_d6502_t;

static const se_d6502_t se_k6502[] = {
    {0, "BRK", SE_D6502_IMP, 1},
    {1, "ORA", SE_D6502_INDX, 2},
    {4, "TSB", SE_D6502_ZP, 2},
    {5, "ORA", SE_D6502_ZP, 2},
    {6, "ASL", SE_D6502_ZP, 2},
    {8, "PHP", SE_D6502_IMP, 1},
    {9, "ORA", SE_D6502_IMM, 2},
    {10, "ASL", SE_D6502_ACC, 1},
    {12, "TSB", SE_D6502_ABS, 3},
    {13, "ORA", SE_D6502_ABS, 3},
    {14, "ASL", SE_D6502_ABS, 3},
    {16, "BPL", SE_D6502_REL, 2},
    {17, "ORA", SE_D6502_INDY, 2},
    {18, "ORA", SE_D6502_ZPIND, 2},
    {20, "TRB", SE_D6502_ZP, 2},
    {21, "ORA", SE_D6502_ZPX, 2},
    {22, "ASL", SE_D6502_ZPX, 2},
    {24, "CLC", SE_D6502_IMP, 1},
    {25, "ORA", SE_D6502_ABSY, 3},
    {26, "INC", SE_D6502_ACC, 1},
    {28, "TRB", SE_D6502_ABS, 3},
    {29, "ORA", SE_D6502_ABSX, 3},
    {30, "ASL", SE_D6502_ABSX, 3},
    {32, "JSR", SE_D6502_ABS, 3},
    {33, "AND", SE_D6502_INDX, 2},
    {36, "BIT", SE_D6502_ZP, 2},
    {37, "AND", SE_D6502_ZP, 2},
    {38, "ROL", SE_D6502_ZP, 2},
    {40, "PLP", SE_D6502_IMP, 1},
    {41, "AND", SE_D6502_IMM, 2},
    {42, "ROL", SE_D6502_ACC, 1},
    {44, "BIT", SE_D6502_ABS, 3},
    {45, "AND", SE_D6502_ABS, 3},
    {46, "ROL", SE_D6502_ABS, 3},
    {48, "BMI", SE_D6502_REL, 2},
    {49, "AND", SE_D6502_INDY, 2},
    {50, "AND", SE_D6502_ZPIND, 2},
    {52, "BIT", SE_D6502_ZPX, 2},
    {53, "AND", SE_D6502_ZPX, 2},
    {54, "ROL", SE_D6502_ZPX, 2},
    {56, "SEC", SE_D6502_IMP, 1},
    {57, "AND", SE_D6502_ABSY, 3},
    {58, "DEC", SE_D6502_ACC, 1},
    {60, "BIT", SE_D6502_ABSX, 3},
    {61, "AND", SE_D6502_ABSX, 3},
    {62, "ROL", SE_D6502_ABSX, 3},
    {64, "RTI", SE_D6502_IMP, 1},
    {65, "EOR", SE_D6502_INDX, 2},
    {69, "EOR", SE_D6502_ZP, 2},
    {70, "LSR", SE_D6502_ZP, 2},
    {72, "PHA", SE_D6502_IMP, 1},
    {73, "EOR", SE_D6502_IMM, 2},
    {74, "LSR", SE_D6502_ACC, 1},
    {76, "JMP", SE_D6502_ABS, 3},
    {77, "EOR", SE_D6502_ABS, 3},
    {78, "LSR", SE_D6502_ABS, 3},
    {80, "BVC", SE_D6502_REL, 2},
    {81, "EOR", SE_D6502_INDY, 2},
    {82, "EOR", SE_D6502_ZPIND, 2},
    {85, "EOR", SE_D6502_ZPX, 2},
    {86, "LSR", SE_D6502_ZPX, 2},
    {88, "CLI", SE_D6502_IMP, 1},
    {89, "EOR", SE_D6502_ABSY, 3},
    {90, "PHY", SE_D6502_IMP, 1},
    {93, "EOR", SE_D6502_ABSX, 3},
    {94, "LSR", SE_D6502_ABSX, 3},
    {96, "RTS", SE_D6502_IMP, 1},
    {97, "ADC", SE_D6502_INDX, 2},
    {100, "STZ", SE_D6502_ZP, 2},
    {101, "ADC", SE_D6502_ZP, 2},
    {102, "ROR", SE_D6502_ZP, 2},
    {104, "PLA", SE_D6502_IMP, 1},
    {105, "ADC", SE_D6502_IMM, 2},
    {106, "ROR", SE_D6502_ACC, 1},
    {108, "JMP", SE_D6502_IND, 3},
    {109, "ADC", SE_D6502_ABS, 3},
    {110, "ROR", SE_D6502_ABS, 3},
    {112, "BVS", SE_D6502_REL, 2},
    {113, "ADC", SE_D6502_INDY, 2},
    {114, "ADC", SE_D6502_ZPIND, 2},
    {116, "STZ", SE_D6502_ZPX, 2},
    {117, "ADC", SE_D6502_ZPX, 2},
    {118, "ROR", SE_D6502_ZPX, 2},
    {120, "SEI", SE_D6502_IMP, 1},
    {121, "ADC", SE_D6502_ABSY, 3},
    {122, "PLY", SE_D6502_IMP, 1},
    {124, "JMP", SE_D6502_ABSINDX, 3},
    {125, "ADC", SE_D6502_ABSX, 3},
    {126, "ROR", SE_D6502_ABSX, 3},
    {128, "BRA", SE_D6502_REL, 2},
    {129, "STA", SE_D6502_INDX, 2},
    {132, "STY", SE_D6502_ZP, 2},
    {133, "STA", SE_D6502_ZP, 2},
    {134, "STX", SE_D6502_ZP, 2},
    {136, "DEY", SE_D6502_IMP, 1},
    {137, "BIT", SE_D6502_IMM, 2},
    {138, "TXA", SE_D6502_IMP, 1},
    {140, "STY", SE_D6502_ABS, 3},
    {141, "STA", SE_D6502_ABS, 3},
    {142, "STX", SE_D6502_ABS, 3},
    {144, "BCC", SE_D6502_REL, 2},
    {145, "STA", SE_D6502_INDY, 2},
    {146, "STA", SE_D6502_ZPIND, 2},
    {148, "STY", SE_D6502_ZPX, 2},
    {149, "STA", SE_D6502_ZPX, 2},
    {150, "STX", SE_D6502_ZPY, 2},
    {152, "TYA", SE_D6502_IMP, 1},
    {153, "STA", SE_D6502_ABSY, 3},
    {154, "TXS", SE_D6502_IMP, 1},
    {156, "STZ", SE_D6502_ABS, 3},
    {157, "STA", SE_D6502_ABSX, 3},
    {158, "STZ", SE_D6502_ABSX, 3},
    {160, "LDY", SE_D6502_IMM, 2},
    {161, "LDA", SE_D6502_INDX, 2},
    {162, "LDX", SE_D6502_IMM, 2},
    {164, "LDY", SE_D6502_ZP, 2},
    {165, "LDA", SE_D6502_ZP, 2},
    {166, "LDX", SE_D6502_ZP, 2},
    {168, "TAY", SE_D6502_IMP, 1},
    {169, "LDA", SE_D6502_IMM, 2},
    {170, "TAX", SE_D6502_IMP, 1},
    {172, "LDY", SE_D6502_ABS, 3},
    {173, "LDA", SE_D6502_ABS, 3},
    {174, "LDX", SE_D6502_ABS, 3},
    {176, "BCS", SE_D6502_REL, 2},
    {177, "LDA", SE_D6502_INDY, 2},
    {178, "LDA", SE_D6502_ZPIND, 2},
    {180, "LDY", SE_D6502_ZPX, 2},
    {181, "LDA", SE_D6502_ZPX, 2},
    {182, "LDX", SE_D6502_ZPY, 2},
    {184, "CLV", SE_D6502_IMP, 1},
    {185, "LDA", SE_D6502_ABSY, 3},
    {186, "TSX", SE_D6502_IMP, 1},
    {188, "LDY", SE_D6502_ABSX, 3},
    {189, "LDA", SE_D6502_ABSX, 3},
    {190, "LDX", SE_D6502_ABSY, 3},
    {192, "CPY", SE_D6502_IMM, 2},
    {193, "CMP", SE_D6502_INDX, 2},
    {196, "CPY", SE_D6502_ZP, 2},
    {197, "CMP", SE_D6502_ZP, 2},
    {198, "DEC", SE_D6502_ZP, 2},
    {200, "INY", SE_D6502_IMP, 1},
    {201, "CMP", SE_D6502_IMM, 2},
    {202, "DEX", SE_D6502_IMP, 1},
    {204, "CPY", SE_D6502_ABS, 3},
    {205, "CMP", SE_D6502_ABS, 3},
    {206, "DEC", SE_D6502_ABS, 3},
    {208, "BNE", SE_D6502_REL, 2},
    {209, "CMP", SE_D6502_INDY, 2},
    {210, "CMP", SE_D6502_ZPIND, 2},
    {213, "CMP", SE_D6502_ZPX, 2},
    {214, "DEC", SE_D6502_ZPX, 2},
    {216, "CLD", SE_D6502_IMP, 1},
    {217, "CMP", SE_D6502_ABSY, 3},
    {218, "PHX", SE_D6502_IMP, 1},
    {221, "CMP", SE_D6502_ABSX, 3},
    {222, "DEC", SE_D6502_ABSX, 3},
    {224, "CPX", SE_D6502_IMM, 2},
    {225, "SBC", SE_D6502_INDX, 2},
    {228, "CPX", SE_D6502_ZP, 2},
    {229, "SBC", SE_D6502_ZP, 2},
    {230, "INC", SE_D6502_ZP, 2},
    {232, "INX", SE_D6502_IMP, 1},
    {233, "SBC", SE_D6502_IMM, 2},
    {234, "NOP", SE_D6502_IMP, 1},
    {236, "CPX", SE_D6502_ABS, 3},
    {237, "SBC", SE_D6502_ABS, 3},
    {238, "INC", SE_D6502_ABS, 3},
    {240, "BEQ", SE_D6502_REL, 2},
    {241, "SBC", SE_D6502_INDY, 2},
    {242, "SBC", SE_D6502_ZPIND, 2},
    {245, "SBC", SE_D6502_ZPX, 2},
    {246, "INC", SE_D6502_ZPX, 2},
    {248, "SED", SE_D6502_IMP, 1},
    {249, "SBC", SE_D6502_ABSY, 3},
    {250, "PLX", SE_D6502_IMP, 1},
    {253, "SBC", SE_D6502_ABSX, 3},
    {254, "INC", SE_D6502_ABSX, 3},
};

static const se_d6502_t *se_d6502_find(uint8_t op) {
    unsigned lo = 0, hi = (unsigned)(sizeof se_k6502 / sizeof se_k6502[0]);
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2u;
        if (se_k6502[mid].opcode < op) lo = mid + 1u;
        else hi = mid;
    }
    if (lo < (sizeof se_k6502 / sizeof se_k6502[0]) && se_k6502[lo].opcode == op)
        return &se_k6502[lo];
    return NULL;
}

static bool se_dec6502(const uint8_t *p, uint32_t n, uint32_t addr,
                       se_insn_t *o) {
    const se_d6502_t *e = se_d6502_find(p[0]);
    if (!e || e->len > n) {
        o->len = 1;
        snprintf(o->text, sizeof o->text, ".byte $%02X", p[0]);
        return true;
    }
    o->len = e->len;
    const char *m = e->mnem;
    unsigned b1 = (e->len > 1) ? p[1] : 0;
    unsigned b2 = (e->len > 2) ? p[2] : 0;
    unsigned w = b1 | (b2 << 8);
    switch (e->mode) {
    case SE_D6502_IMP:
        snprintf(o->text, sizeof o->text, "%s", m);
        break;
    case SE_D6502_ACC:
        snprintf(o->text, sizeof o->text, "%s a", m);
        break;
    case SE_D6502_IMM:
        snprintf(o->text, sizeof o->text, "%s #$%02X", m, b1);
        break;
    case SE_D6502_ZP:
        snprintf(o->text, sizeof o->text, "%s $%02X", m, b1);
        break;
    case SE_D6502_ZPX:
        snprintf(o->text, sizeof o->text, "%s $%02X,x", m, b1);
        break;
    case SE_D6502_ZPY:
        snprintf(o->text, sizeof o->text, "%s $%02X,y", m, b1);
        break;
    case SE_D6502_ABS:
        snprintf(o->text, sizeof o->text, "%s $%04X", m, w);
        break;
    case SE_D6502_ABSX:
        snprintf(o->text, sizeof o->text, "%s $%04X,x", m, w);
        break;
    case SE_D6502_ABSY:
        snprintf(o->text, sizeof o->text, "%s $%04X,y", m, w);
        break;
    case SE_D6502_IND:
        snprintf(o->text, sizeof o->text, "%s ($%04X)", m, w);
        break;
    case SE_D6502_INDX:
        snprintf(o->text, sizeof o->text, "%s ($%02X,x)", m, b1);
        break;
    case SE_D6502_INDY:
        snprintf(o->text, sizeof o->text, "%s ($%02X),y", m, b1);
        break;
    case SE_D6502_ZPIND:
        snprintf(o->text, sizeof o->text, "%s ($%02X)", m, b1);
        break;
    case SE_D6502_ABSINDX:
        snprintf(o->text, sizeof o->text, "%s ($%04X,x)", m, w);
        break;
    case SE_D6502_REL: {
        int8_t r = (int8_t)b1;
        uint32_t t = (uint32_t)((int32_t)addr + 2 + r);
        snprintf(o->text, sizeof o->text, "%s $%04X", m, (unsigned)(t & 0xFFFFu));
        break;
    }
    default:
        snprintf(o->text, sizeof o->text, ".byte $%02X", p[0]);
        break;
    }
    return true;
}


// ---- 6502 リンク（CP/M-65 再配置可能 .COM）----
typedef struct {
    char *name;
    uint32_t value;
    int bind;
    int strong;
} se_gsym_t;

typedef struct {
    char *name;
    uint32_t addr;
    char kind;
    bool global;
    bool is_abs;
} se_outsym_t;

typedef struct {
    int oi, si;
    char *sname;
    uint32_t base, size, align, type, flags;
    bool bss, exec;
    int cat;
} se_place_t;

static int se_cmp_u32(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}
static void se_sort_unique_u32(uint32_t *a, int *n) {
    if (*n <= 1) return;
    qsort(a, (size_t)*n, sizeof(uint32_t), se_cmp_u32);
    int w = 1;
    for (int i = 1; i < *n; i++)
        if (a[i] != a[w - 1]) a[w++] = a[i];
    *n = w;
}
static void se_append_reloc_stream(se_buf_t *out, const uint32_t *sites, int n) {
    se_buf_t nib = {0};
    uint32_t prev = 0;
    for (int i = 0; i < n; i++) {
        uint32_t diff = sites[i] - prev;
        while (diff >= 14u) { se_buf_byte(&nib, 0x0E); diff -= 14u; }
        se_buf_byte(&nib, (uint8_t)diff);
        prev = sites[i];
    }
    se_buf_byte(&nib, 0x0F);
    for (uint32_t i = 0; i < nib.len; i += 2) {
        uint8_t hi = nib.data[i];
        uint8_t lo = (i + 1 < nib.len) ? nib.data[i + 1] : 0;
        se_buf_byte(out, (uint8_t)((hi << 4) | (lo & 0x0Fu)));
    }
    free(nib.data);
}
static const char *se_rel_name(uint32_t t) {
    switch (t) {
    case 1: return "ABS16";
    case 2: return "ABS_LO";
    case 3: return "ABS_HI";
    case 4: return "BR8";
    case 5: return "ZP";
    default: return "?";
    }
}
static int se_cmp_outsym(const void *a, const void *b) {
    const se_outsym_t *x = (const se_outsym_t *)a, *y = (const se_outsym_t *)b;
    if (x->addr != y->addr) return (x->addr > y->addr) ? 1 : -1;
    return strcmp(x->name, y->name);
}
static int se_cmp_gsym(const void *a, const void *b) {
    const se_gsym_t *x = (const se_gsym_t *)a, *y = (const se_gsym_t *)b;
    return strcmp(x->name, y->name);
}
static se_gsym_t *se_find_g(se_gsym_t *g, int n, const char *name) {
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = strcmp(g[mid].name, name);
        if (c == 0) return &g[mid];
        if (c < 0) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}
static void se_decode_line(FILE *out, uint32_t addr, const uint8_t *p,
                           uint32_t avail, uint32_t off) {
    se_insn_t in;
    memset(&in, 0, sizeof in);
    if (!se_dec6502(p, avail, addr, &in) || in.len == 0) {
        in.len = 1;
        snprintf(in.text, sizeof in.text, ".byte $%02X", p[0]);
    }
    fprintf(out, "  %04X: ", (unsigned)(addr & 0xFFFFu));
    for (uint32_t i = 0; i < in.len; i++) fprintf(out, "%02X ", p[i]);
    for (uint32_t i = in.len; i < 4; i++) fprintf(out, "   ");
    fprintf(out, " %s\n", in.text);
    (void)off;
}

static bool se_write_linked_disasm(const char *path, se_place_t *pl, int npl,
                                   const uint8_t *img, uint32_t max_end,
                                   const se_outsym_t *syms, int nsym,
                                   sgcc_diag_t *diag) {
    FILE *fp = fopen(path, "wb");
    if (!fp) {
        if (diag) sgcc_error(diag, NULL, 0, "cannot open disassembly '%s' for writing", path);
        return false;
    }
    fprintf(fp, "; sgcc 6502 linked disassembly\n");
    fprintf(fp, "; image 0x%X bytes, entry 0x0007\n", (unsigned)max_end);
    // 配置順はカテゴリ順なので pl は既にその順に近い。実行セクションを番地順に並べる。
    int *idx = (int *)calloc((size_t)(npl > 0 ? npl : 1), sizeof(int));
    if (!idx) { fclose(fp); if (diag) sgcc_error(diag, NULL, 0, "out of memory"); return false; }
    int ni = 0;
    for (int i = 0; i < npl; i++) if (pl[i].exec && pl[i].size > 0) idx[ni++] = i;
    for (int i = 1; i < ni; i++) {
        int v = idx[i], j = i - 1;
        while (j >= 0 && pl[idx[j]].base > pl[v].base) { idx[j + 1] = idx[j]; j--; }
        idx[j + 1] = v;
    }
    for (int k = 0; k < ni; k++) {
        se_place_t *p = &pl[idx[k]];
        if (p->base + p->size > max_end) continue;
        fprintf(fp, "\n; --- %s (0x%04X, %u bytes) ---\n",
                p->sname ? p->sname : "?", (unsigned)p->base, (unsigned)p->size);
        uint32_t i = 0;
        int last_sym = -1;
        while (i < p->size) {
            uint32_t a = p->base + i;
            // この位置のラベルを出す（同じ位置の最初の 1 個だけ）
            if (last_sym != (int)a) {
                for (int s = 0; s < nsym; s++) {
                    if (syms[s].addr == a && !syms[s].is_abs) {
                        fprintf(fp, "%s:\n", syms[s].name);
                        last_sym = (int)a;
                        break;
                    }
                }
            }
            se_decode_line(fp, a, img + a, p->size - i, i);
            se_insn_t in;
            if (!se_dec6502(img + a, p->size - i, a, &in) || in.len == 0) in.len = 1;
            i += in.len;
        }
    }
    free(idx);
    fclose(fp);
    return true;
}

bool sgcc_elf_link_6502(sgcc_elf_obj_t *const *objs, int nobjs,
                        const char *out_path, const char *map_path,
                        const char *disasm_path, sgcc_diag_t *diag) {
    if (!objs || nobjs <= 0) {
        if (diag) sgcc_error(diag, NULL, 0, "6502: no input objects");
        return false;
    }
    uint32_t cflags = objs[0]->flags;
    for (int i = 0; i < nobjs; i++) {
        if (!objs[i] || objs[i]->machine != SGCC_ELF_MACHINE_6502) {
            if (diag) sgcc_error(diag, NULL, 0,
                                 "6502: '%s' is not a 6502 ELF object",
                                 objs[i] ? sgcc_elf_obj_name(objs[i]) : "?");
            return false;
        }
        if (objs[i]->flags != cflags) {
            if (diag) sgcc_error(diag, NULL, 0,
                                 "6502: CPU mismatch between input objects (%s)",
                                 sgcc_elf_obj_name(objs[i]));
            return false;
        }
    }
    // 配置するセクションを集める
    int total_sec = 0;
    for (int i = 0; i < nobjs; i++) total_sec += objs[i]->nsec;
    se_place_t *pl = (se_place_t *)calloc((size_t)(total_sec ? total_sec : 1), sizeof *pl);
    uint32_t **bases = (uint32_t **)calloc((size_t)nobjs, sizeof *bases);
    bool dec_ok = pl && bases;
    if (dec_ok) {
        for (int i = 0; i < nobjs; i++) {
            bases[i] = (uint32_t *)calloc((size_t)(objs[i]->nsec ? objs[i]->nsec : 1),
                                          sizeof(uint32_t));
            if (!bases[i]) dec_ok = false;
        }
    }
    if (!dec_ok) {
        if (diag) sgcc_error(diag, NULL, 0, "out of memory");
        if (bases) for (int i = 0; i < nobjs; i++) free(bases[i]);
        free(bases); free(pl);
        return false;
    }
    int npl = 0;
    int nstartup = 0;
    for (int oi = 0; oi < nobjs; oi++) {
        sgcc_elf_obj_t *o = objs[oi];
        for (int si = 0; si < o->nsec; si++) {
            if (!(o->secs[si].flags & 2u)) continue; // SHF_ALLOC
            if (o->secs[si].size == 0) continue;
            se_place_t *p = &pl[npl++];
            memset(p, 0, sizeof *p);
            p->oi = oi; p->si = si;
            p->sname = (char *)o->secs[si].name;
            p->size = o->secs[si].size;
            p->align = o->secs[si].align ? o->secs[si].align : 1u;
            p->type = o->secs[si].type;
            p->flags = o->secs[si].flags;
            p->bss = (o->secs[si].type == 8);
            p->exec = ((o->secs[si].flags & 4u) != 0);
            if (p->sname && strcmp(p->sname, ".text.startup") == 0) {
                p->cat = 0;
                p->align = 1;
                nstartup++;
            } else if (p->bss) p->cat = 4;
            else if (p->exec) p->cat = 1;
            else if (!(p->flags & 1u)) p->cat = 2;
            else p->cat = 3;
        }
    }
    if (nstartup != 1) {
        if (diag) sgcc_error(diag, NULL, 0,
                             nstartup == 0 ? "6502: main()/startup code is not defined"
                                           : "6502: duplicate symbol 'main' (multiple startup sections)");
        for (int i = 0; i < nobjs; i++) free(bases[i]);
        free(bases); free(pl);
        return false;
    }
    // カテゴリ順（startup, text, rodata, data, bss）に安定配置する
    uint32_t cursor = 7;
    for (int cat = 0; cat <= 4; cat++) {
        for (int i = 0; i < npl; i++) {
            se_place_t *p = &pl[i];
            if (p->cat != cat) continue;
            uint32_t al = p->align ? p->align : 1u;
            if (al > 1u) {
                while (cursor % al) cursor++;
            }
            p->base = cursor;
            bases[p->oi][p->si] = cursor;
            if (p->size > 0xFFFFu || cursor + p->size < cursor) {
                if (diag) sgcc_error(diag, NULL, 0, "6502: section placement overflow");
                for (int k = 0; k < nobjs; k++) free(bases[k]);
                free(bases); free(pl);
                return false;
            }
            cursor += p->size;
        }
    }
    uint32_t max_end = cursor;
    uint8_t *img = (uint8_t *)calloc((size_t)(max_end ? max_end : 1), 1);
    if (!img) {
        if (diag) sgcc_error(diag, NULL, 0, "out of memory");
        for (int i = 0; i < nobjs; i++) free(bases[i]);
        free(bases); free(pl);
        return false;
    }
    for (int i = 0; i < npl; i++) {
        se_place_t *p = &pl[i];
        if (p->bss) continue;
        const sgcc_elf_obj_t *o = objs[p->oi];
        if (!o->secs[p->si].data || o->secs[p->si].size > p->size) {
            if (diag) sgcc_error(diag, NULL, 0, "6502: bad section contents");
            free(img);
            for (int k = 0; k < nobjs; k++) free(bases[k]);
            free(bases); free(pl);
            return false;
        }
        memcpy(img + p->base, o->secs[p->si].data, p->size);
    }
    // シンボル解決表（グローバル・弱）
    int maxg = 0;
    for (int i = 0; i < nobjs; i++) maxg += objs[i]->nsym;
    se_gsym_t *gs = (se_gsym_t *)calloc((size_t)(maxg > 0 ? maxg : 1), sizeof *gs);
    se_outsym_t *outs = (se_outsym_t *)calloc((size_t)(maxg > 0 ? maxg : 1), sizeof *outs);
    if (!gs || !outs) {
        if (diag) sgcc_error(diag, NULL, 0, "out of memory");
        free(gs); free(outs); free(img);
        for (int i = 0; i < nobjs; i++) free(bases[i]);
        free(bases); free(pl);
        return false;
    }
    int ngs = 0, nouts = 0;
    bool ok = true;
    for (int oi = 0; oi < nobjs && ok; oi++) {
        sgcc_elf_obj_t *o = objs[oi];
        for (int si = 0; si < o->nsym; si++) {
            if (!o->syms[si].name || !*o->syms[si].name) continue;
            uint16_t sh = o->syms[si].shndx;
            if (sh == 0) continue;
            uint32_t val = o->syms[si].value;
            bool is_abs = false;
            char kind = '?';
            if (sh == 0xFFF1u) {
                is_abs = true;
            } else if (sh < 1u || sh >= (uint16_t)o->nsec) {
                continue;
            } else {
                if (!(o->secs[sh].flags & 2u)) continue;
                val += bases[oi][sh];
                if (o->secs[sh].type == 8) kind = 'B';
                else if (o->secs[sh].flags & 4u) kind = 'T';
                else if (!(o->secs[sh].flags & 1u)) kind = 'R';
                else kind = 'D';
            }
            bool local = (o->syms[si].bind == SGCC_ELFB_LOCAL);
            se_outsym_t *out = &outs[nouts++];
            out->name = (char *)o->syms[si].name;
            out->addr = val;
            out->kind = kind;
            out->global = !local;
            out->is_abs = is_abs;
            if (local || is_abs) continue;
            const char *nm = o->syms[si].name;
            // 既存の定義と照合
            int found = -1;
            for (int k = 0; k < ngs; k++)
                if (strcmp(gs[k].name, nm) == 0) { found = k; break; }
            int strong = (o->syms[si].bind != SGCC_ELFB_WEAK);
            if (found < 0) {
                gs[ngs].name = (char *)nm;
                gs[ngs].value = val;
                gs[ngs].bind = o->syms[si].bind;
                gs[ngs].strong = strong;
                ngs++;
            } else if (strong && gs[found].strong) {
                if (diag) sgcc_error(diag, NULL, 0,
                                     "6502: duplicate symbol '%s'", nm);
                ok = false;
                break;
            } else if (strong) {
                gs[found].value = val;
                gs[found].bind = o->syms[si].bind;
                gs[found].strong = 1;
            }
        }
    }
    if (ok && ngs > 1) qsort(gs, (size_t)ngs, sizeof *gs, se_cmp_gsym);
    if (!ok) {
        free(gs); free(outs); free(img);
        for (int i = 0; i < nobjs; i++) free(bases[i]);
        free(bases); free(pl);
        return false;
    }
    // 再配置を適用
    uint32_t *zp_sites = NULL, *mem_sites = NULL;
    int nzp = 0, cap_zp = 0, nmem = 0, cap_mem = 0;
    #define SE_PUSH(arr, n, cap, v) do { \
        if ((n) >= (cap)) { int _nc = (cap) ? (cap) * 2 : 64; \
            uint32_t *_na = (uint32_t *)realloc((arr), (size_t)_nc * sizeof(uint32_t)); \
            if (!_na) { ok = false; break; } (arr) = _na; (cap) = _nc; } \
        (arr)[(n)++] = (v); } while (0)
    for (int oi = 0; oi < nobjs && ok; oi++) {
        sgcc_elf_obj_t *o = objs[oi];
        for (int ri = 0; ri < o->nrel && ok; ri++) {
            int sec = o->rels[ri].sec;
            if (sec < 0 || sec >= o->nsec || !(o->secs[sec].flags & 2u)) {
                if (diag) sgcc_error(diag, NULL, 0, "6502: bad relocation target section");
                ok = false; break;
            }
            uint32_t sbase = bases[oi][sec];
            uint32_t P = sbase + o->rels[ri].off;
            uint32_t type = o->rels[ri].type;
            if (type == 5) { // ZP
                if (P >= max_end) { if (diag) sgcc_error(diag, NULL, 0, "6502: ZP site out of range"); ok = false; break; }
                SE_PUSH(zp_sites, nzp, cap_zp, P);
                continue;
            }
            uint32_t si = o->rels[ri].sym;
            if (si == 0 || si >= (uint32_t)o->nsym) {
                if (diag) sgcc_error(diag, NULL, 0, "6502: relocation has no symbol");
                ok = false; break;
            }
            const char *nm = o->syms[si].name;
            uint32_t symval = 0;
            if (o->syms[si].shndx == 0) {
                if (strcmp(nm, "__sgcc_base") == 0) {
                    symval = 0; // 6502 の .COM 先頭（ヘッダ位置）。ABS16 の再配置で基点になる
                } else {
                    const se_gsym_t *g = se_find_g(gs, ngs, nm);
                    if (!g) {
                        if (diag) sgcc_error(diag, NULL, 0, "6502: undefined reference to '%s'", nm);
                        ok = false; break;
                    }
                    symval = g->value;
                }
            } else if (o->syms[si].bind == SGCC_ELFB_LOCAL) {
                uint16_t sh = o->syms[si].shndx;
                if (sh == 0xFFF1u) symval = o->syms[si].value;
                else if (sh >= 1u && sh < (uint16_t)o->nsec) symval = bases[oi][sh] + o->syms[si].value;
                else { if (diag) sgcc_error(diag, NULL, 0, "6502: bad symbol '%s'", nm); ok = false; break; }
            } else {
                const se_gsym_t *g = se_find_g(gs, ngs, nm);
                if (!g) {
                    if (diag) sgcc_error(diag, NULL, 0, "6502: undefined reference to '%s'", nm);
                    ok = false; break;
                }
                symval = g->value;
            }
            int64_t a = (int64_t)symval + (int64_t)o->rels[ri].addend;
            if (type == 4) { // BR8
                int64_t diff = a - (int64_t)(P + 1);
                if (P >= max_end) { if (diag) sgcc_error(diag, NULL, 0, "6502: branch relocation out of range"); ok = false; break; }
                if (diff < -128 || diff > 127) {
                    if (diag) sgcc_error(diag, NULL, 0,
                                         "6502: relative branch to '%s' is out of range (%lld bytes)",
                                         nm, (long long)diff);
                    ok = false; break;
                }
                img[P] = (uint8_t)(diff & 0xFF);
                continue;
            }
            if (a < 0 || a > 0xFFFF) {
                if (diag) sgcc_error(diag, NULL, 0,
                                     "6502: address of '%s' is out of 16-bit range (%lld)",
                                     nm, (long long)a);
                ok = false; break;
            }
            uint32_t v = (uint32_t)a & 0xFFFFu;
            if (type == 1) { // ABS16
                if (P + 1u >= max_end) { if (diag) sgcc_error(diag, NULL, 0, "6502: relocation out of range"); ok = false; break; }
                img[P] = (uint8_t)(v & 0xFF);
                img[P + 1u] = (uint8_t)(v >> 8);
                SE_PUSH(mem_sites, nmem, cap_mem, P + 1u);
            } else if (type == 2) { // ABS_LO
                if (P >= max_end) { if (diag) sgcc_error(diag, NULL, 0, "6502: relocation out of range"); ok = false; break; }
                img[P] = (uint8_t)(v & 0xFF);
            } else if (type == 3) { // ABS_HI
                if (P >= max_end) { if (diag) sgcc_error(diag, NULL, 0, "6502: relocation out of range"); ok = false; break; }
                img[P] = (uint8_t)(v >> 8);
                SE_PUSH(mem_sites, nmem, cap_mem, P);
            } else {
                if (diag) sgcc_error(diag, NULL, 0, "6502: unknown relocation type %u", (unsigned)type);
                ok = false; break;
            }
        }
    }
    #undef SE_PUSH
    if (ok) {
        // 先頭の再配置表を指す語の上位バイト（位置 3）も再配置する
        if (nmem >= cap_mem) {
            uint32_t *na = (uint32_t *)realloc(mem_sites, (size_t)(cap_mem ? cap_mem * 2 : 64) * sizeof(uint32_t));
            if (na) { mem_sites = na; mem_sites[nmem++] = 3; } else ok = false;
        } else {
            mem_sites[nmem++] = 3;
        }
    }
    if (ok) {
        se_sort_unique_u32(zp_sites, &nzp);
        se_sort_unique_u32(mem_sites, &nmem);
        se_buf_t outbuf = {0};
        se_buf_bytes(&outbuf, img, max_end);
        uint32_t rel_offset = outbuf.len;
        if (rel_offset > 0xFFFFu) {
            if (diag) sgcc_error(diag, NULL, 0, "6502: image is too large for a 16-bit .COM");
            ok = false;
        } else {
            se_append_reloc_stream(&outbuf, zp_sites, nzp);
            se_append_reloc_stream(&outbuf, mem_sites, nmem);
            uint32_t file_len = outbuf.len;
            uint32_t need_end = rel_offset + 165u;
            if (file_len > need_end) need_end = file_len;
            uint32_t pages = (need_end + 255u) / 256u;
            if (pages == 0) pages = 1;
            if (pages > 255u || file_len > 0xFF00u) {
                if (diag) sgcc_error(diag, NULL, 0,
                                     "6502: linked .COM image is too large (%lu bytes)",
                                     (unsigned long)file_len);
                ok = false;
            } else if (outbuf.data && outbuf.len >= 7) {
                outbuf.data[0] = 40; // ZP_USAGE
                outbuf.data[1] = (uint8_t)pages;
                outbuf.data[2] = (uint8_t)(rel_offset & 0xFF);
                outbuf.data[3] = (uint8_t)(rel_offset >> 8);
                outbuf.data[4] = 0x4C;
                outbuf.data[5] = 0;
                outbuf.data[6] = 0;
                FILE *fp = fopen(out_path, "wb");
                if (!fp) {
                    if (diag) sgcc_error(diag, NULL, 0,
                                         "6502: cannot open '%s' for writing", out_path);
                    ok = false;
                } else {
                    if (outbuf.len && fwrite(outbuf.data, 1, outbuf.len, fp) != outbuf.len) ok = false;
                    fclose(fp);
                }
            } else ok = false;
        }
        if (ok && map_path) {
            FILE *mf = fopen(map_path, "wb");
            if (!mf) {
                if (diag) sgcc_error(diag, NULL, 0,
                                     "6502: cannot open map file '%s' for writing", map_path);
                ok = false;
            } else {
                fprintf(mf, "sgcc 6502 link map\n");
                fprintf(mf, "output: %s\n", out_path ? out_path : "");
                fprintf(mf, "image: 0x%X bytes, file: %lu bytes, entry: 0x0007\n",
                        (unsigned)max_end, (unsigned long)outbuf.len);
                fprintf(mf, "\nsections:\n");
                if (npl > 0) {
                    int *sidx = (int *)malloc((size_t)npl * sizeof(int));
                    if (sidx) {
                        for (int i = 0; i < npl; i++) sidx[i] = i;
                        for (int i = 1; i < npl; i++) {
                            int v = sidx[i], j = i - 1;
                            while (j >= 0 && (pl[sidx[j]].base > pl[v].base ||
                                              (pl[sidx[j]].base == pl[v].base &&
                                               pl[sidx[j]].oi > pl[v].oi))) {
                                sidx[j + 1] = sidx[j]; j--;
                            }
                            sidx[j + 1] = v;
                        }
                        for (int k = 0; k < npl; k++) {
                            se_place_t *p = &pl[sidx[k]];
                            fprintf(mf, "  0x%04X 0x%04X %s:%s (%s)\n",
                                    (unsigned)p->base, (unsigned)p->size,
                                    sgcc_elf_obj_name(objs[p->oi]), p->sname ? p->sname : "?",
                                    p->bss ? "bss" : "load");
                        }
                        free(sidx);
                    }
                }
                if (nouts > 1) qsort(outs, (size_t)nouts, sizeof *outs, se_cmp_outsym);
                fprintf(mf, "\nsymbols:\n");
                for (int i = 0; i < nouts; i++) {
                    if (outs[i].is_abs) continue;
                    fprintf(mf, "  0x%04X %c %s %s\n", (unsigned)outs[i].addr,
                            outs[i].kind, outs[i].global ? "global" : "local", outs[i].name);
                }
                fclose(mf);
            }
        }
        if (ok && disasm_path) {
            ok = se_write_linked_disasm(disasm_path, pl, npl, img, max_end,
                                        outs, nouts, diag);
        }
        free(outbuf.data);
    }
    free(zp_sites); free(mem_sites);
    free(gs); free(outs); free(img);
    for (int i = 0; i < nobjs; i++) free(bases[i]);
    free(bases); free(pl);
    return ok;
}

// ============================================================================
// 複数ターゲットの ELF オブジェクトリンク（2026-12-17）
// ============================================================================
typedef struct {
    sgcc_elf_obj_t *obj;
    int oi, si;
    const char *orig_name;
    const char *chunk_name;
    char *owner;
    const uint8_t *data;
    uint32_t size, align, flags;
    uint32_t vma, lma;
    int out_index;
    bool is_bss, is_exec, is_write, is_startup;
} elink_sec_t;

typedef struct {
    char *name;
    uint32_t value;
    bool defined, is_code, is_func, is_abs;
    int bind;
    int sec_idx;
    int oi;
} elink_sym_t;

typedef struct {
    sgcc_elf_obj_t *const *objs;
    int nobjs;
    const sgcc_target_t *tgt;
    const char *target_name;
    const sgcc_opts_t *opts;
    sgcc_diag_t *diag;
    sgcc_link_script_t *script;
    elink_sec_t *secs;
    int nsec, capsec;
    sgcc_link_chunk_t *chunks;
    int **secmap;
    int *secmap_n;
    elink_sym_t *gsyms;
    int ngsyms, capgsyms;
    elink_sym_t *xsyms;
    int nxsyms, capxsyms;
} elink_ctx_t;

// 32 ビット x86 の CPU 種別（e_flags の下位 8 ビット）→ 逆アセンブラの種別
static fdis_cpu_t el_i386_fdis_cpu(uint32_t i386_cpu) {
    return i386_cpu == SGCC_ELF_I386_CPU_CT386 ? FDIS_I386_CT386
         : i386_cpu == SGCC_ELF_I386_CPU_CYRIX ? FDIS_I386_CYRIX : FDIS_I386;
}

static bool el_write_linked_disasm(elink_ctx_t *L, const char *path,
                                   const char *label, fdis_cpu_t cpu,
                                   const uint8_t *mem, uint32_t mem_base,
                                   uint32_t mem_len, uint32_t entry);
static void el_err(elink_ctx_t *L, const char *fmt, ...)
    SGCC_PRINTF_ATTR(2, 3);
static void el_err(elink_ctx_t *L, const char *fmt, ...) {
    if (!L || !L->diag) return;
    char msg[384];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    sgcc_error(L->diag, NULL, 0, "%s", msg);
}

static void wr16le_at(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)(v >> 8);
}
static void wr32le_at(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}
static void wr16be_at(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFFu);
}
static void wr32be_at(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xFFu);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}

static bool el_align_ok(uint32_t a) {
    return a <= 0x1000000u && (a & (a - 1u)) == 0;
}

static void el_ctx_free(elink_ctx_t *L) {
    if (!L) return;
    if (L->secs) {
        for (int i = 0; i < L->nsec; i++) free(L->secs[i].owner);
    }
    free(L->secs);
    free(L->chunks);
    if (L->secmap) {
        for (int i = 0; i < L->nobjs; i++) free(L->secmap[i]);
    }
    free(L->secmap);
    free(L->secmap_n);
    if (L->gsyms) {
        for (int i = 0; i < L->ngsyms; i++) free(L->gsyms[i].name);
    }
    free(L->gsyms);
    if (L->xsyms) {
        for (int i = 0; i < L->nxsyms; i++) free(L->xsyms[i].name);
    }
    free(L->xsyms);
    sgcc_link_free(L->script);
    memset(L, 0, sizeof *L);
}

static bool el_add_section(elink_ctx_t *L, int oi, int si) {
    sgcc_elf_obj_t *o = L->objs[oi];
    if (si < 0 || si >= o->nsec) return false;
    if (L->nsec >= L->capsec) return false;
    int idx = L->nsec++;
    elink_sec_t *s = &L->secs[idx];
    const uint8_t *sd = o->secs[si].data;
    uint32_t sz = o->secs[si].size;
    uint32_t al = o->secs[si].align ? o->secs[si].align : 1u;
    if (!el_align_ok(al)) {
        el_err(L, "%s: section '%s' has bad alignment %u",
               L->target_name, o->secs[si].name, (unsigned)al);
        return false;
    }
    memset(s, 0, sizeof *s);
    s->obj = o;
    s->oi = oi;
    s->si = si;
    s->orig_name = o->secs[si].name;
    s->is_startup = (strcmp(s->orig_name, ".text.startup") == 0);
    s->chunk_name = s->is_startup ? ".text" : s->orig_name;
    size_t ol = strlen(o->name ? o->name : "?") + strlen(s->orig_name ? s->orig_name : "?") + 2;
    s->owner = (char *)malloc(ol);
    if (!s->owner) { el_err(L, "out of memory"); return false; }
    snprintf(s->owner, ol, "%s:%s", o->name ? o->name : "?", s->orig_name ? s->orig_name : "?");
    s->data = (o->secs[si].type == 8) ? NULL : sd;
    s->size = sz;
    s->align = al;
    s->flags = o->secs[si].flags;
    s->is_bss = (o->secs[si].type == 8);
    s->is_exec = (s->flags & 4u) != 0;
    s->is_write = (s->flags & 1u) != 0;
    sgcc_link_chunk_t *ch = &L->chunks[idx];
    memset(ch, 0, sizeof *ch);
    ch->name = s->chunk_name;
    ch->owner = s->owner;
    ch->size = sz;
    ch->align = al;
    ch->is_bss = s->is_bss;
    ch->user = (void *)(intptr_t)idx;
    L->secmap[oi][si] = idx;
    return true;
}

static bool el_ctx_init(elink_ctx_t *L, sgcc_elf_obj_t *const *objs, int nobjs,
                        const sgcc_target_t *tgt, const sgcc_opts_t *opts,
                        sgcc_diag_t *diag) {
    memset(L, 0, sizeof *L);
    L->objs = objs;
    L->nobjs = nobjs;
    L->tgt = tgt;
    L->target_name = (tgt && tgt->name) ? tgt->name : "?";
    L->opts = opts;
    L->diag = diag;
    if (opts && opts->linker_script) {
        L->script = sgcc_link_parse_file(opts->linker_script, diag);
        if (!L->script) return false;
    }
    int total = 0;
    for (int i = 0; i < nobjs; i++) {
        const sgcc_elf_obj_t *o = objs[i];
        if (!o) continue;
        for (int k = 0; k < o->nsec; k++) {
            if (!(o->secs[k].flags & 2u) || o->secs[k].size == 0) continue;
            total++;
        }
    }
    L->capsec = total;
    L->nsec = 0;
    L->secs = (elink_sec_t *)calloc((size_t)(total > 0 ? total : 1), sizeof *L->secs);
    L->chunks = (sgcc_link_chunk_t *)calloc((size_t)(total > 0 ? total : 1), sizeof *L->chunks);
    L->secmap = (int **)calloc((size_t)(nobjs > 0 ? nobjs : 1), sizeof *L->secmap);
    L->secmap_n = (int *)calloc((size_t)(nobjs > 0 ? nobjs : 1), sizeof *L->secmap_n);
    if (!L->secs || !L->chunks || !L->secmap || !L->secmap_n) {
        el_err(L, "out of memory");
        el_ctx_free(L);
        return false;
    }
    for (int i = 0; i < nobjs; i++) {
        const sgcc_elf_obj_t *o = objs[i];
        if (!o) continue;
        L->secmap_n[i] = o->nsec;
        L->secmap[i] = (int *)malloc((size_t)(o->nsec > 0 ? o->nsec : 1) * sizeof(int));
        if (!L->secmap[i]) {
            el_err(L, "out of memory");
            el_ctx_free(L);
            return false;
        }
        for (int k = 0; k < o->nsec; k++) L->secmap[i][k] = -1;
    }
    // 起動コードの節を先頭に集める（スクリプトの *(.text) で先に置かれるように）
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < nobjs; i++) {
            const sgcc_elf_obj_t *o = objs[i];
            if (!o) continue;
            for (int k = 0; k < o->nsec; k++) {
                if (!(o->secs[k].flags & 2u) || o->secs[k].size == 0) continue;
                bool startup = (strcmp(o->secs[k].name, ".text.startup") == 0);
                if ((pass == 0) != startup) continue;
                if (!el_add_section(L, i, k)) { el_ctx_free(L); return false; }
            }
        }
    }
    return true;
}

static bool el_layout_script(elink_ctx_t *L) {
    if (!L->script) return false;
    if (!sgcc_link_layout(L->script, L->chunks, L->nsec, L->diag))
        return false;
    for (int i = 0; i < L->nsec; i++) {
        L->secs[i].vma = L->chunks[i].vma;
        L->secs[i].lma = L->chunks[i].lma;
        L->secs[i].out_index = L->chunks[i].out_index;
    }
    return true;
}

static bool el_place_at(elink_ctx_t *L, int idx, uint64_t *cursor,
                        uint64_t limit, uint32_t align_min,
                        const char *limit_msg) {
    elink_sec_t *s = &L->secs[idx];
    uint32_t al = s->align;
    if (align_min > al) al = align_min;
    if (!el_align_ok(al)) {
        el_err(L, "%s: section '%s' has bad alignment", L->target_name, s->orig_name);
        return false;
    }
    uint64_t v = (*cursor + (uint64_t)al - 1u) & ~((uint64_t)al - 1u);
    if (v > 0xFFFFFFFFu || v + s->size > 0xFFFFFFFFu ||
        (limit != 0 && v + s->size > limit)) {
        if (limit_msg) el_err(L, "%s", limit_msg);
        else el_err(L, "%s: section '%s' does not fit", L->target_name, s->orig_name);
        return false;
    }
    s->vma = s->lma = (uint32_t)v;
    s->out_index = -1;
    sgcc_link_chunk_t *ch = &L->chunks[idx];
    ch->placed = true;
    ch->discarded = false;
    ch->noload = false;
    ch->vma = ch->lma = (uint32_t)v;
    ch->out_index = -1;
    *cursor = v + s->size;
    return true;
}

static int el_sec_cat(const elink_sec_t *s) {
    if (s->is_startup) return 0;
    if (s->is_exec) return 1;
    if (s->is_bss) return 4;
    if (!s->is_write) return 2;
    return 3;
}

// 既定配置: 起動→実行→読取専用→書込み→bss の順に詰める。order に節番号を入れて返す。
static int el_default_order(elink_ctx_t *L, int *order) {
    int n = 0;
    for (int cat = 0; cat <= 4; cat++) {
        for (int i = 0; i < L->nsec; i++) {
            if (el_sec_cat(&L->secs[i]) == cat) order[n++] = i;
        }
    }
    return n;
}

static bool el_layout_default(elink_ctx_t *L, uint32_t base, uint64_t limit,
                              uint32_t bss_align, uint64_t *out_end,
                              const char *limit_msg) {
    int *order = (int *)malloc((size_t)(L->nsec > 0 ? L->nsec : 1) * sizeof(int));
    if (!order) { el_err(L, "out of memory"); return false; }
    int n = el_default_order(L, order);
    uint64_t cur_at = base;
    bool ok = true;
    bool in_bss = false;
    for (int k = 0; k < n && ok; k++) {
        const elink_sec_t *s = &L->secs[order[k]];
        if (s->is_bss) {
            if (!in_bss && bss_align > 1) {
                cur_at = (cur_at + bss_align - 1u) & ~((uint64_t)bss_align - 1u);
            }
            in_bss = true;
            ok = el_place_at(L, order[k], &cur_at, 0, 1, NULL);
        } else {
            ok = el_place_at(L, order[k], &cur_at, 0, 1, NULL);
        }
    }
    if (ok && limit != 0 && cur_at > limit) {
        el_err(L, "%s", limit_msg ? limit_msg : "image is too large");
        ok = false;
    }
    *out_end = cur_at;
    free(order);
    return ok;
}

static elink_sym_t *el_find_sym(elink_sym_t *tab, int n, const char *name) {
    for (int i = 0; i < n; i++)
        if (tab[i].name && strcmp(tab[i].name, name) == 0) return &tab[i];
    return NULL;
}

static bool el_add_xsym(elink_ctx_t *L, const char *name, uint32_t value,
                        bool is_code, bool is_func) {
    elink_sym_t *e = el_find_sym(L->xsyms, L->nxsyms, name);
    if (!e) {
        if (L->nxsyms >= L->capxsyms) {
            int nc = L->capxsyms ? L->capxsyms * 2 : 16;
            elink_sym_t *nt = (elink_sym_t *)realloc(L->xsyms, (size_t)nc * sizeof *nt);
            if (!nt) { el_err(L, "out of memory"); return false; }
            L->xsyms = nt;
            L->capxsyms = nc;
        }
        e = &L->xsyms[L->nxsyms++];
        memset(e, 0, sizeof *e);
        e->name = se_strdup(name);
        if (!e->name) { el_err(L, "out of memory"); return false; }
    }
    e->value = value;
    e->defined = true;
    e->is_code = is_code;
    e->is_func = is_func;
    e->is_abs = false;
    e->sec_idx = -1;
    e->oi = -1;
    return true;
}

static bool el_collect_globals(elink_ctx_t *L) {
    for (int oi = 0; oi < L->nobjs; oi++) {
        sgcc_elf_obj_t *o = L->objs[oi];
        if (!o) continue;
        for (int si = 0; si < o->nsym; si++) {
            sgcc_elf_obj_t *obj = o;
            (void)obj;
            uint32_t sh = o->syms[si].shndx;
            const char *nm = o->syms[si].name;
            if (!nm || !*nm) continue;
            if (o->syms[si].bind == SGCC_ELFB_LOCAL) continue;
            if (sh == 0) continue;
            uint32_t val = o->syms[si].value;
            bool abs = false, is_code = false, is_func = (o->syms[si].type == SGCC_ELFT_FUNC);
            int sec_idx = -1;
            if (sh == 0xFFF1u) {
                abs = true;
            } else if (sh < (uint16_t)o->nsec) {
                int li = L->secmap[oi][sh];
                if (li < 0) continue;
                val += L->secs[li].vma;
                is_code = L->secs[li].is_exec;
                sec_idx = li;
            } else {
                continue;
            }
            elink_sym_t *e = el_find_sym(L->gsyms, L->ngsyms, nm);
            bool strong = (o->syms[si].bind == SGCC_ELFB_GLOBAL);
            if (!e) {
                if (L->ngsyms >= L->capgsyms) {
                    int nc = L->capgsyms ? L->capgsyms * 2 : 64;
                    elink_sym_t *nt = (elink_sym_t *)realloc(L->gsyms, (size_t)nc * sizeof *nt);
                    if (!nt) { el_err(L, "out of memory"); return false; }
                    L->gsyms = nt;
                    L->capgsyms = nc;
                }
                e = &L->gsyms[L->ngsyms++];
                memset(e, 0, sizeof *e);
                e->name = se_strdup(nm);
                if (!e->name) { el_err(L, "out of memory"); return false; }
                e->bind = o->syms[si].bind;
            } else {
                bool old_strong = (e->bind == SGCC_ELFB_GLOBAL);
                if (strong && old_strong) {
                    el_err(L, "%s: duplicate symbol '%s'", L->target_name, nm);
                    return false;
                }
                if (!strong) continue; // weak は既存を残す
                e->bind = o->syms[si].bind;
            }
            e->value = val;
            e->defined = true;
            e->is_code = is_code;
            e->is_func = is_func;
            e->is_abs = abs;
            e->sec_idx = sec_idx;
            e->oi = oi;
        }
    }
    return true;
}

static bool el_lookup_defined(elink_ctx_t *L, const char *name,
                              uint32_t *value, bool *is_code,
                              bool *is_func, bool *is_abs) {
    if (!name || !*name) return false;
    uint32_t sv = 0;
    if (L->script && sgcc_link_symbol(L->script, name, &sv)) {
        *value = sv;
        *is_code = false;
        *is_func = false;
        *is_abs = false;
        return true;
    }
    const elink_sym_t *e = el_find_sym(L->xsyms, L->nxsyms, name);
    if (e && e->defined) {
        *value = e->value;
        *is_code = e->is_code;
        *is_func = e->is_func;
        *is_abs = e->is_abs;
        return true;
    }
    e = el_find_sym(L->gsyms, L->ngsyms, name);
    if (e && e->defined) {
        *value = e->value;
        *is_code = e->is_code;
        *is_func = e->is_func;
        *is_abs = e->is_abs;
        return true;
    }
    return false;
}

static bool el_resolve_sym(elink_ctx_t *L, int oi, uint32_t symidx,
                           uint32_t *value, bool *is_code, bool *is_func,
                           const char **errname) {
    if (oi < 0 || oi >= L->nobjs || !L->objs[oi]) return false;
    sgcc_elf_obj_t *o = L->objs[oi];
    if (symidx == 0 || symidx >= (uint32_t)o->nsym) return false;
    const sgcc_elf_obj_t *co = o;
    const char *nm = co->syms[symidx].name;
    if (errname) *errname = nm ? nm : "?";
    if (co->syms[symidx].bind == SGCC_ELFB_LOCAL) {
        uint16_t sh = co->syms[symidx].shndx;
        if (sh == 0xFFF1u) {
            *value = co->syms[symidx].value;
            *is_code = (co->syms[symidx].type == SGCC_ELFT_FUNC);
            *is_func = (co->syms[symidx].type == SGCC_ELFT_FUNC);
            return true;
        }
        if (sh >= 1 && sh < (uint16_t)co->nsec) {
            int li = L->secmap[oi][sh];
            if (li < 0) return false;
            *value = L->secs[li].vma + co->syms[symidx].value;
            *is_code = L->secs[li].is_exec;
            *is_func = (co->syms[symidx].type == SGCC_ELFT_FUNC);
            return true;
        }
        return false;
    }
    bool abs = false;
    if (!el_lookup_defined(L, nm, value, is_code, is_func, &abs)) return false;
    return true;
}

// リンク結果のマップを書く。image_size/file_size/entry は形式ごとに渡す。
static bool el_write_map(elink_ctx_t *L, const char *path, const char *label,
                         uint32_t image_size, uint32_t file_size, uint32_t entry) {
    if (!path) return true;
    FILE *mf = fopen(path, "wb");
    if (!mf) {
        el_err(L, "%s: cannot open map file '%s' for writing", L->target_name, path);
        return false;
    }
    fprintf(mf, "sgcc %s link map\n", label);
    fprintf(mf, "output: %s\n", L->opts && L->opts->out_path ? L->opts->out_path : "");
    fprintf(mf, "image: 0x%08X bytes, file: %lu bytes, entry: 0x%08X\n",
            (unsigned)image_size, (unsigned long)file_size, (unsigned)entry);
    fprintf(mf, "\nsections:\n");
    int *idx = (int *)malloc((size_t)(L->nsec > 0 ? L->nsec : 1) * sizeof(int));
    if (!idx) { fclose(mf); el_err(L, "out of memory"); return false; }
    int np = 0;
    for (int i = 0; i < L->nsec; i++) if (L->chunks[i].placed) idx[np++] = i;
    for (int i = 1; i < np; i++) {
        int v = idx[i], j = i - 1;
        while (j >= 0 && (L->secs[idx[j]].vma > L->secs[v].vma ||
                          (L->secs[idx[j]].vma == L->secs[v].vma &&
                           idx[j] > v))) {
            idx[j + 1] = idx[j]; j--;
        }
        idx[j + 1] = v;
    }
    for (int k = 0; k < np; k++) {
        elink_sec_t *s = &L->secs[idx[k]];
        fprintf(mf, "  0x%08X 0x%08X %s (%s)\n",
                (unsigned)s->vma, (unsigned)s->size,
                s->owner ? s->owner : "?", s->is_bss ? "bss" : "load");
    }
    free(idx);
    fprintf(mf, "\nsymbols:\n");
    for (int oi = 0; oi < L->nobjs; oi++) {
        sgcc_elf_obj_t *o = L->objs[oi];
        if (!o) continue;
        for (int si = 0; si < o->nsym; si++) {
            const char *nm = o->syms[si].name;
            uint16_t sh = o->syms[si].shndx;
            if (!nm || !*nm || sh == 0 || sh == 0xFFF1u) continue;
            if (sh >= (uint16_t)o->nsec) continue;
            int li = L->secmap[oi][sh];
            if (li < 0) continue;
            elink_sec_t *s = &L->secs[li];
            uint32_t val = s->vma + o->syms[si].value;
            char kind = s->is_bss ? 'B' : (s->is_exec ? 'T' : (s->is_write ? 'D' : 'R'));
            bool local = (o->syms[si].bind == SGCC_ELFB_LOCAL);
            fprintf(mf, "  0x%08X %c %s %s\n", (unsigned)val, kind,
                    local ? "local" : "global", nm);
        }
    }
    if (ferror(mf)) {
        fclose(mf);
        el_err(L, "%s: cannot write map file '%s'", L->target_name, path);
        return false;
    }
    fclose(mf);
    return true;
}

// ---- Z80 オブジェクトリンク（CP/M-80 .COM）----
static bool el_link_z80(elink_ctx_t *L, const char *out_path) {
    const uint32_t fixed_end = 0x0100u + 3u + 40u; // JP + ZP_USAGE(40)
    const uint32_t max_end_limit = 0xFE00u;
    int nstartup = 0, startup_idx = -1;
    for (int i = 0; i < L->nsec; i++) {
        if (L->secs[i].is_startup) { nstartup++; startup_idx = i; }
    }
    if (nstartup != 1) {
        el_err(L, "Z80: %s", nstartup == 0 ? "main()/startup code is not defined"
                                           : "duplicate startup code (multiple .text.startup sections)");
        return false;
    }
    uint64_t end64 = fixed_end;
    if (L->script) {
        if (!el_layout_script(L)) return false;
        for (int i = 0; i < L->nsec; i++) {
            elink_sec_t *s = &L->secs[i];
            if (!L->chunks[i].placed) continue;
            if (s->vma < fixed_end) {
                el_err(L, "Z80: section '%s' at 0x%04X overlaps the CP/M header/work area (0x0100..0x%04X)",
                       s->owner ? s->owner : s->orig_name, (unsigned)s->vma,
                       (unsigned)(fixed_end - 1u));
                return false;
            }
            uint64_t e = (uint64_t)s->vma + s->size;
            if (e > 0x10000u) {
                el_err(L, "Z80: section '%s' overflows the 16-bit address space",
                       s->owner ? s->owner : s->orig_name);
                return false;
            }
            if (e > end64) end64 = e;
        }
    } else {
        uint64_t cur_at = fixed_end;
        char lim[128];
        snprintf(lim, sizeof lim, "Z80: .COM image is too large");
        if (!el_layout_default(L, fixed_end, 0x10000u, 1, &cur_at, lim)) return false;
        end64 = cur_at;
    }
    if (end64 > max_end_limit) {
        el_err(L, "Z80: .COM image is too large (%lu bytes)",
               (unsigned long)(end64 - 0x0100u));
        return false;
    }
    if (!el_collect_globals(L)) return false;
    // malloc のヒープの始まり。入力の全部の .bss の後ろ
    if (!el_add_xsym(L, "__bss_end", (uint32_t)end64, false, false)) return false;
    uint32_t max_end = (uint32_t)end64;
    uint32_t image_base = 0x0100u;
    uint32_t file_len = max_end - image_base;
    uint8_t *buf = (uint8_t *)calloc(1, file_len > 0 ? file_len : 1);
    if (!buf) { el_err(L, "Z80: out of memory"); return false; }
    int nouts = 0;
    const sgcc_link_output_t *outs = sgcc_link_outputs(L->script, &nouts);
    for (int i = 0; i < nouts; i++) {
        if (outs[i].fill == 0 || outs[i].size == 0) continue;
        uint64_t end = (uint64_t)outs[i].vma + outs[i].size;
        if (outs[i].vma < image_base || end > max_end) continue;
        memset(buf + (outs[i].vma - image_base), outs[i].fill, outs[i].size);
    }
    for (int i = 0; i < L->nsec; i++) {
        elink_sec_t *s = &L->secs[i];
        if (!L->chunks[i].placed) continue;
        if (s->vma < fixed_end || (uint64_t)s->vma + s->size > max_end) {
            el_err(L, "Z80: internal section placement error");
            free(buf); return false;
        }
        uint8_t *d = buf + (s->vma - image_base);
        if (s->is_bss) memset(d, 0, s->size);
        else if (s->data && s->size) memcpy(d, s->data, s->size);
    }
    // 起動入口 __start（起動コードの節の中のローカルシンボル）
    uint32_t entry = 0;
    bool have_entry = false;
    for (int oi = 0; oi < L->nobjs && !have_entry; oi++) {
        sgcc_elf_obj_t *o = L->objs[oi];
        if (!o) continue;
        for (int si = 0; si < o->nsym; si++) {
            if (strcmp(o->syms[si].name, "__start") == 0 &&
                o->syms[si].shndx == (uint16_t)L->secs[startup_idx].si &&
                o->syms[si].shndx != 0) {
                entry = L->secs[startup_idx].vma + o->syms[si].value;
                have_entry = true;
                break;
            }
        }
    }
    if (!have_entry) {
        el_err(L, "Z80: startup symbol '__start' is not defined");
        free(buf); return false;
    }
    if (entry < fixed_end || entry > 0xFFFFu) {
        el_err(L, "Z80: startup entry 0x%04X is outside the .COM image", (unsigned)entry);
        free(buf); return false;
    }
    buf[0] = 0xC3u;
    buf[1] = (uint8_t)(entry & 0xFFu);
    buf[2] = (uint8_t)(entry >> 8);
    // 再配置を適用
    for (int oi = 0; oi < L->nobjs; oi++) {
        sgcc_elf_obj_t *o = L->objs[oi];
        if (!o) continue;
        for (int ri = 0; ri < o->nrel; ri++) {
            sgcc_elf_obj_t *ro = o;
            int rsec = ro->rels[ri].sec;
            if (rsec < 0 || rsec >= ro->nsec || !(ro->secs[rsec].flags & 2u)) {
                el_err(L, "Z80: bad relocation target section");
                free(buf); return false;
            }
            int li = L->secmap[oi][rsec];
            if (li < 0) {
                el_err(L, "Z80: relocation target section is not placed");
                free(buf); return false;
            }
            const elink_sec_t *ts = &L->secs[li];
            uint32_t P = ts->vma + ro->rels[ri].off;
            uint32_t type = ro->rels[ri].type;
            uint32_t sval = 0;
            bool is_code = false, is_func = false;
            const char *en = "?";
            if (!el_resolve_sym(L, oi, ro->rels[ri].sym, &sval, &is_code, &is_func, &en)) {
                el_err(L, "Z80: undefined reference to '%s'", en);
                free(buf); return false;
            }
            int64_t a = (int64_t)sval + (int64_t)ro->rels[ri].addend;
            if (type == SGCC_ELF_R_Z80_BR8) {
                int64_t diff = a - (int64_t)(P + 1u);
                if (diff < -128 || diff > 127) {
                    el_err(L, "Z80: relative branch to '%s' is out of range (%lld bytes)", en, (long long)diff);
                    free(buf); return false;
                }
                if (P < image_base || P >= max_end) {
                    el_err(L, "Z80: internal fixup out of range");
                    free(buf); return false;
                }
                buf[P - image_base] = (uint8_t)(diff & 0xFF);
                continue;
            }
            if (a < 0 || a > 0xFFFF) {
                el_err(L, "Z80: address of '%s' is out of 16-bit range (%lld)", en, (long long)a);
                free(buf); return false;
            }
            uint32_t v = (uint32_t)a & 0xFFFFu;
            if (P < image_base || P >= max_end) {
                el_err(L, "Z80: internal fixup out of range");
                free(buf); return false;
            }
            uint8_t *p = buf + (P - image_base);
            if (type == SGCC_ELF_R_Z80_16) {
                if (P + 1u >= max_end) { el_err(L, "Z80: internal fixup out of range"); free(buf); return false; }
                p[0] = (uint8_t)(v & 0xFFu);
                p[1] = (uint8_t)(v >> 8);
            } else if (type == SGCC_ELF_R_Z80_8) {
                p[0] = (uint8_t)(v & 0xFFu);
            } else if (type == SGCC_ELF_R_Z80_ABS_HI) {
                p[0] = (uint8_t)(v >> 8);
            } else {
                el_err(L, "Z80: unknown relocation type %u", (unsigned)type);
                free(buf); return false;
            }
        }
    }
    FILE *fp = fopen(out_path, "wb");
    bool ok = true;
    if (!fp) {
        el_err(L, "Z80: cannot open '%s' for writing", out_path);
        ok = false;
    } else {
        if (file_len > 0 && fwrite(buf, 1, file_len, fp) != file_len) {
            el_err(L, "Z80: cannot write '%s'", out_path);
            ok = false;
        }
        fclose(fp);
    }
    if (ok && !el_write_map(L, L->opts ? L->opts->map_path : NULL, "Z80",
                            max_end, file_len, entry))
        ok = false;
    if (ok && !el_write_linked_disasm(L, L->opts ? L->opts->disasm_out : NULL,
                                      "Z80", FDIS_Z80, buf, 0x0100u,
                                      file_len, entry))
        ok = false;
    free(buf);
    return ok;
}

// ---- x86 オブジェクトリンク（MS-DOS .COM）----
static bool el_link_x86(elink_ctx_t *L, const char *out_path) {
    int nstartup = 0, startup_idx = -1;
    for (int i = 0; i < L->nsec; i++) {
        if (L->secs[i].is_startup) { nstartup++; startup_idx = i; }
    }
    if (nstartup != 1) {
        el_err(L, "x86: %s", nstartup == 0 ? "main() is not defined"
                                           : "duplicate startup code (multiple .text.startup sections)");
        return false;
    }
    if (L->script) {
        if (!el_layout_script(L)) return false;
        for (int i = 0; i < L->nsec; i++) {
            elink_sec_t *s = &L->secs[i];
            sgcc_link_chunk_t *ch = &L->chunks[i];
            if (!ch->placed) continue;
            if (s->vma < 0x0100u) {
                el_err(L, "x86: section '%s' at 0x%04X is below the .COM load address 0x0100",
                       s->owner ? s->owner : s->orig_name, (unsigned)s->vma);
                return false;
            }
            if ((uint64_t)s->vma + s->size > 0x10000u) {
                el_err(L, "x86: section '%s' overflows the 16-bit address space",
                       s->owner ? s->owner : s->orig_name);
                return false;
            }
            if (!s->is_bss) {
                if (ch->noload) {
                    el_err(L, "x86: code/data section '%s' cannot be NOLOAD in a .COM image",
                           s->owner ? s->owner : s->orig_name);
                    return false;
                }
                if (ch->lma != ch->vma) {
                    el_err(L, "x86: .COM requires VMA == LMA for section '%s' (0x%04X != 0x%04X)",
                           s->owner ? s->owner : s->orig_name, (unsigned)ch->vma, (unsigned)ch->lma);
                    return false;
                }
            }
        }
    } else {
        uint64_t cur_at = 0x0100u;
        if (!el_layout_default(L, 0x0100u, 0x10000u, 2, &cur_at,
                               "x86: .COM image is too large"))
            return false;
    }
    if (!L->chunks[startup_idx].placed || L->secs[startup_idx].vma != 0x0100u) {
        el_err(L, "x86: .COM startup code must be placed at 0x0100");
        return false;
    }
    // 配置後のシンボル（グローバル）を集める
    if (!el_collect_globals(L)) return false;
    uint32_t file_end = 0x0100u;
    uint32_t bss_lo = 0xFFFFFFFFu, bss_hi = 0;
    for (int i = 0; i < L->nsec; i++) {
        const elink_sec_t *s = &L->secs[i];
        if (!L->chunks[i].placed) continue;
        uint64_t end = (uint64_t)s->vma + s->size;
        if (s->is_bss) {
            if (s->size == 0) continue;
            if (s->vma < bss_lo) bss_lo = s->vma;
            if (end > bss_hi) bss_hi = (uint32_t)end;
        } else if (end > file_end) {
            file_end = (uint32_t)end;
        }
    }
    uint32_t zero_start = 0, zero_end = 0;
    if (bss_hi > bss_lo) {
        zero_start = bss_lo & ~1u;
        zero_end = (bss_hi + 1u) & ~1u;
        for (int i = 0; i < L->nsec; i++) {
            elink_sec_t *s = &L->secs[i];
            if (!L->chunks[i].placed || s->is_bss || s->size == 0) continue;
            uint32_t a = s->vma, e = s->vma + s->size;
            if (a < zero_end && zero_start < e) {
                el_err(L, "x86: .bss region [0x%04X,0x%04X) overlaps loaded section '%s'",
                       (unsigned)zero_start, (unsigned)zero_end,
                       s->owner ? s->owner : s->orig_name);
                return false;
            }
        }
    }
    if (file_end < 0x0101u) file_end = 0x0101u;
    uint32_t file_len = file_end - 0x0100u;
    uint8_t *buf = (uint8_t *)calloc(1, file_len > 0 ? file_len : 1);
    if (!buf) { el_err(L, "x86: out of memory"); return false; }
    int nouts = 0;
    const sgcc_link_output_t *outs = sgcc_link_outputs(L->script, &nouts);
    for (int i = 0; i < nouts; i++) {
        if (outs[i].fill == 0 || outs[i].size == 0 || outs[i].vma < 0x0100u) continue;
        uint64_t a = outs[i].vma, e = (uint64_t)outs[i].vma + outs[i].size;
        if (a >= file_end) continue;
        if (e > file_end) e = file_end;
        memset(buf + (a - 0x0100u), outs[i].fill, (size_t)(e - a));
    }
    for (int i = 0; i < L->nsec; i++) {
        elink_sec_t *s = &L->secs[i];
        if (!L->chunks[i].placed || s->is_bss || s->size == 0) continue;
        if (s->vma < 0x0100u || (uint64_t)s->vma + s->size > file_end) {
            el_err(L, "x86: internal section placement error");
            free(buf); return false;
        }
        if (s->data) memcpy(buf + (s->vma - 0x0100u), s->data, s->size);
    }
    uint32_t bss_words = zero_end > zero_start ? (zero_end - zero_start) / 2u : 0u;
    if (bss_words > 0xFFFFu) {
        el_err(L, "x86: bss is too large for a .COM file");
        free(buf); return false;
    }
    // BSS クリアの即値をシンボルとして提供する
    const uint32_t image_end = (zero_end > file_end) ? zero_end : ((file_end + 1u) & ~1u);
    if (!el_add_xsym(L, "__x86_bss_start", zero_start, false, false) ||
        !el_add_xsym(L, "__bss_end", image_end, false, false) ||
        !el_add_xsym(L, "__x86_bss_words", bss_words, false, false)) {
        free(buf); return false;
    }
    const elink_sym_t *gm = el_find_sym(L->gsyms, L->ngsyms, "main");
    if (!gm || !gm->defined) {
        el_err(L, "x86: main() is not defined");
        free(buf); return false;
    }
    // 再配置を適用
    for (int oi = 0; oi < L->nobjs; oi++) {
        sgcc_elf_obj_t *o = L->objs[oi];
        if (!o) continue;
        for (int ri = 0; ri < o->nrel; ri++) {
            int rsec = o->rels[ri].sec;
            if (rsec < 0 || rsec >= o->nsec || !(o->secs[rsec].flags & 2u)) {
                el_err(L, "x86: bad relocation target section");
                free(buf); return false;
            }
            int li = L->secmap[oi][rsec];
            if (li < 0) {
                el_err(L, "x86: relocation target section is not placed");
                free(buf); return false;
            }
            const elink_sec_t *ts = &L->secs[li];
            uint32_t P = ts->vma + o->rels[ri].off;
            uint32_t type = o->rels[ri].type;
            uint32_t sval = 0;
            bool is_code = false, is_func = false;
            const char *en = "?";
            if (!el_resolve_sym(L, oi, o->rels[ri].sym, &sval, &is_code, &is_func, &en)) {
                el_err(L, "x86: undefined reference to '%s'", en);
                free(buf); return false;
            }
            if (P < 0x0100u || P >= file_end) {
                el_err(L, "x86: internal fixup out of range");
                free(buf); return false;
            }
            uint8_t *p = buf + (P - 0x0100u);
            if (type == 20) { // R_386_16
                if (P + 1u >= file_end) { el_err(L, "x86: internal fixup out of range"); free(buf); return false; }
                uint32_t v = (uint32_t)((int64_t)sval + (int64_t)o->rels[ri].addend) & 0xFFFFu;
                wr16le_at(p, (uint16_t)v);
            } else if (type == 21) { // R_386_PC16
                if (P + 1u >= file_end) { el_err(L, "x86: internal fixup out of range"); free(buf); return false; }
                int64_t d = (int64_t)sval + (int64_t)o->rels[ri].addend - (int64_t)P;
                // 64KB の区画の中では IP が 16 ビットで一周するので、どこへでも届く
                wr16le_at(p, (uint16_t)((int32_t)d & 0xFFFF));
            } else {
                el_err(L, "x86: unknown relocation type %u", (unsigned)type);
                free(buf); return false;
            }
        }
    }
    uint32_t max_end = file_end;
    if (zero_end > max_end) max_end = zero_end;
    if ((uint64_t)(max_end - 0x0100u) >= 0xF000u) {
        el_err(L, "x86: .COM image is too large (%lu bytes)",
               (unsigned long)(max_end - 0x0100u));
        free(buf); return false;
    }
    FILE *fp = fopen(out_path, "wb");
    bool ok = true;
    if (!fp) {
        el_err(L, "x86: cannot open output file for writing");
        ok = false;
    } else {
        if (file_len > 0 && fwrite(buf, 1, file_len, fp) != file_len) {
            el_err(L, "x86: cannot write output file");
            ok = false;
        }
        fclose(fp);
    }
    if (ok && !el_write_map(L, L->opts ? L->opts->map_path : NULL, "x86",
                            max_end, file_len, 0x0100u))
        ok = false;
    if (ok && !el_write_linked_disasm(L, L->opts ? L->opts->disasm_out : NULL,
                                      "x86", FDIS_X86, buf, 0x0100u,
                                      file_len, 0x0100u))
        ok = false;
    free(buf);
    return ok;
}

// ---- ARM Cortex-M33 (SGX) オブジェクトリンク ----
static void el_arm_patch_bw(uint8_t *buf, uint32_t inst_off, uint32_t target_off, bool is_bl) {
    int32_t diff = (int32_t)target_off - (int32_t)(inst_off + 4u);
    uint32_t u = (uint32_t)diff;
    uint16_t S = (uint16_t)((u >> 24) & 1u);
    uint16_t I1 = (uint16_t)((u >> 23) & 1u);
    uint16_t I2 = (uint16_t)((u >> 22) & 1u);
    uint16_t J1 = (uint16_t)((~(I1 ^ S)) & 1u);
    uint16_t J2 = (uint16_t)((~(I2 ^ S)) & 1u);
    uint16_t imm10 = (uint16_t)((u >> 12) & 0x3FFu);
    uint16_t imm11 = (uint16_t)((u >> 1) & 0x7FFu);
    uint16_t hw1 = (uint16_t)(0xF000u | (S << 10) | imm10);
    uint16_t hw2 = (uint16_t)((is_bl ? 0xD000u : 0x9000u) | (J1 << 13) | (J2 << 11) | imm11);
    wr16le_at(buf + inst_off, hw1);
    wr16le_at(buf + inst_off + 2u, hw2);
}
static void el_arm_patch_bcond_w(uint8_t *buf, uint32_t inst_off,
                                 uint32_t target_off, uint16_t cond) {
    int32_t diff = (int32_t)target_off - (int32_t)(inst_off + 4u);
    uint32_t u = (uint32_t)diff;
    uint16_t S = (uint16_t)((u >> 20) & 1u);
    uint16_t J2 = (uint16_t)((u >> 19) & 1u);
    uint16_t J1 = (uint16_t)((u >> 18) & 1u);
    uint16_t imm6 = (uint16_t)((u >> 12) & 0x3Fu);
    uint16_t imm11 = (uint16_t)((u >> 1) & 0x7FFu);
    uint16_t hw1 = (uint16_t)(0xF000u | (S << 10) | ((cond & 0xFu) << 6) | imm6);
    uint16_t hw2 = (uint16_t)(0x8000u | (J1 << 13) | (J2 << 11) | imm11);
    wr16le_at(buf + inst_off, hw1);
    wr16le_at(buf + inst_off + 2u, hw2);
}
static int el_cmp_u32(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

static bool el_link_m33(elink_ctx_t *L, const char *out_path) {
    if (L->script) {
        if (!el_layout_script(L)) return false;
    } else {
        uint64_t cur_at = 0;
        if (!el_layout_default(L, 84u, 0, 4, &cur_at, NULL)) return false;
    }
    uint32_t loaded_end = 0;
    uint32_t bss_lo = 0xFFFFFFFFu, bss_hi = 0;
    bool have_bss = false;
    for (int i = 0; i < L->nsec; i++) {
        elink_sec_t *s = &L->secs[i];
        sgcc_link_chunk_t *ch = &L->chunks[i];
        if (!ch->placed) continue;
        if (s->is_bss) {
            if (s->size == 0) continue;
            if (!have_bss) bss_lo = s->vma;
            have_bss = true;
            uint64_t e = (uint64_t)s->vma + s->size;
            if (e > bss_hi) bss_hi = (uint32_t)e;
        } else {
            if (s->vma < (uint32_t)sizeof(sgx_header_t)) {
                el_err(L, "arm: section '%s' at 0x%X overlaps the SGX header (0x0..0x%X)",
                       s->owner ? s->owner : s->orig_name, (unsigned)s->vma,
                       (unsigned)(sizeof(sgx_header_t) - 1u));
                return false;
            }
            if (ch->noload) {
                el_err(L, "arm: code/data section '%s' cannot be NOLOAD in an SGX image",
                       s->owner ? s->owner : s->orig_name);
                return false;
            }
            if (ch->lma != ch->vma) {
                el_err(L, "arm: SGX images require VMA == LMA for section '%s' (0x%X != 0x%X)",
                       s->owner ? s->owner : s->orig_name, (unsigned)ch->vma, (unsigned)ch->lma);
                return false;
            }
            uint64_t e = (uint64_t)s->vma + s->size;
            if (e > 0xFFFFFFFFu) {
                el_err(L, "arm: section '%s' overflows 32-bit address space",
                       s->owner ? s->owner : s->orig_name);
                return false;
            }
            if (e > loaded_end) loaded_end = (uint32_t)e;
        }
    }
    uint32_t image_size = 84u;
    uint32_t bss_size = 0;
    if (have_bss) {
        if (bss_lo < loaded_end) {
            el_err(L, "arm: .bss at 0x%X is before the end of loaded sections 0x%X (SGX .bss must follow the image)",
                   (unsigned)bss_lo, (unsigned)loaded_end);
            return false;
        }
        for (int i = 0; i < L->nsec; i++) {
            elink_sec_t *s = &L->secs[i];
            if (!L->chunks[i].placed || s->is_bss) continue;
            uint32_t a = s->vma, e = s->vma + s->size;
            if (a < bss_hi && bss_lo < e) {
                el_err(L, "arm: SGX .bss must be contiguous; loaded section '%s' lies inside the .bss range",
                       s->owner ? s->owner : s->orig_name);
                return false;
            }
        }
        if (bss_lo & 3u) {
            el_err(L, "arm: SGX .bss start 0x%X must be 4-byte aligned", (unsigned)bss_lo);
            return false;
        }
        image_size = bss_lo;
        bss_size = bss_hi - bss_lo;
    } else {
        image_size = loaded_end;
        while (image_size & 3u) image_size++;
    }
    if (image_size < 84u) image_size = 84u;
    if ((uint64_t)image_size + bss_size > (uint64_t)SGX_LOAD_MAX) {
        el_err(L, "arm: image + .bss (%lu bytes) exceeds the SGX limit (%u bytes)",
               (unsigned long)((uint64_t)image_size + bss_size), (unsigned)SGX_LOAD_MAX);
        return false;
    }
    if (!el_collect_globals(L)) return false;
    uint32_t entry_addr = 0;
    const char *entry_name = sgcc_link_entry(L->script);
    if (entry_name && *entry_name) {
        uint32_t v = 0;
        bool ic = false, ifn = false, ab = false;
        if (!el_lookup_defined(L, entry_name, &v, &ic, &ifn, &ab)) {
            // オブジェクト内のローカルシンボルも探す
            bool found = false;
            for (int oi = 0; oi < L->nobjs && !found; oi++) {
                sgcc_elf_obj_t *o = L->objs[oi];
                for (int si = 0; si < o->nsym; si++) {
                    if (strcmp(o->syms[si].name, entry_name) == 0 && o->syms[si].shndx != 0 &&
                        o->syms[si].shndx < (uint16_t)o->nsec) {
                        int li = L->secmap[oi][o->syms[si].shndx];
                        if (li >= 0) {
                            v = L->secs[li].vma + o->syms[si].value;
                            found = true;
                            break;
                        }
                    }
                }
            }
            if (!found) {
                el_err(L, "arm: ENTRY symbol '%s' is undefined", entry_name);
                return false;
            }
        }
        entry_addr = v | 1u;
    } else {
        const elink_sym_t *st = el_find_sym(L->gsyms, L->ngsyms, "_sgcc_start");
        if (!st || !st->defined) {
            el_err(L, "arm: main()/startup code (_sgcc_start) is not defined");
            return false;
        }
        entry_addr = st->value | 1u;
    }
    if (entry_addr < 84u || entry_addr >= image_size || !(entry_addr & 1u)) {
        el_err(L, "arm: ENTRY address 0x%X is outside the SGX image (image_size=0x%X)",
               (unsigned)entry_addr, (unsigned)image_size);
        return false;
    }
    uint8_t *buf = (uint8_t *)calloc(1, image_size > 0 ? image_size : 1);
    if (!buf) { el_err(L, "arm: out of memory"); return false; }
    int nouts = 0;
    const sgcc_link_output_t *outs = sgcc_link_outputs(L->script, &nouts);
    for (int i = 0; i < nouts; i++) {
        if (outs[i].fill == 0 || outs[i].size == 0) continue;
        uint64_t a = outs[i].vma, e = (uint64_t)outs[i].vma + outs[i].size;
        if (a >= image_size) continue;
        if (e > image_size) e = image_size;
        memset(buf + a, outs[i].fill, (size_t)(e - a));
    }
    for (int i = 0; i < L->nsec; i++) {
        elink_sec_t *s = &L->secs[i];
        if (!L->chunks[i].placed || s->is_bss || s->size == 0) continue;
        if ((uint64_t)s->vma + s->size > image_size) {
            el_err(L, "arm: loaded section '%s' is outside image_size",
                   s->owner ? s->owner : s->orig_name);
            free(buf); return false;
        }
        if (s->data) memcpy(buf + s->vma, s->data, s->size);
    }
    // 再配置（ABSOLUTE32 / Thumb 分岐）
    uint32_t *rel_sites = NULL;
    int nrel = 0, caprel = 0;
    #define EL_PUSH_REL(v) do { \
        if (nrel >= caprel) { \
            int nc = caprel ? caprel * 2 : 64; \
            uint32_t *na = (uint32_t *)realloc(rel_sites, (size_t)nc * sizeof(uint32_t)); \
            if (!na) { el_err(L, "arm: out of memory"); free(buf); free(rel_sites); return false; } \
            rel_sites = na; caprel = nc; \
        } \
        rel_sites[nrel++] = (v); \
    } while (0)
    EL_PUSH_REL((uint32_t)offsetof(sgx_header_t, entry));
    for (int oi = 0; oi < L->nobjs; oi++) {
        sgcc_elf_obj_t *o = L->objs[oi];
        if (!o) continue;
        for (int ri = 0; ri < o->nrel; ri++) {
            int rsec = o->rels[ri].sec;
            if (rsec < 0 || rsec >= o->nsec || !(o->secs[rsec].flags & 2u)) {
                el_err(L, "arm: bad relocation target section");
                free(buf); free(rel_sites); return false;
            }
            int li = L->secmap[oi][rsec];
            if (li < 0) { el_err(L, "arm: relocation target section is not placed"); free(buf); free(rel_sites); return false; }
            const elink_sec_t *ts = &L->secs[li];
            if (ts->is_bss) { el_err(L, "arm: relocation in .bss"); free(buf); free(rel_sites); return false; }
            uint32_t P = ts->vma + o->rels[ri].off;
            uint32_t type = o->rels[ri].type;
            uint32_t sval = 0;
            bool is_code = false, is_func = false;
            const char *en = "?";
            if (!el_resolve_sym(L, oi, o->rels[ri].sym, &sval, &is_code, &is_func, &en)) {
                el_err(L, "arm: undefined reference to '%s'", en);
                free(buf); free(rel_sites); return false;
            }
            if (P < 84u || P >= image_size) {
                el_err(L, "arm: relocation site 0x%X is outside the image", (unsigned)P);
                free(buf); free(rel_sites); return false;
            }
            if (type == 2) { /* R_ARM_ABS32 */
                if (P + 4u > image_size) { el_err(L, "arm: relocation out of range"); free(buf); free(rel_sites); return false; }
                uint32_t val = (uint32_t)((int64_t)sval + (int64_t)o->rels[ri].addend);
                wr32le_at(buf + P, val);
                EL_PUSH_REL(P);
            } else if (type == 10 || type == 30) { /* R_ARM_THM_CALL / JUMP24 */
                if (P + 4u > image_size) { el_err(L, "arm: relocation out of range"); free(buf); free(rel_sites); return false; }
                uint32_t tgt = (uint32_t)((int64_t)sval + (int64_t)o->rels[ri].addend) & ~1u;
                el_arm_patch_bw(buf, P, tgt, type == 10);
            } else if (type == 51) { /* R_ARM_THM_JUMP19 (Bcc.W) */
                if (P + 4u > image_size) { el_err(L, "arm: relocation out of range"); free(buf); free(rel_sites); return false; }
                uint16_t hw1 = (uint16_t)(buf[P] | ((uint16_t)buf[P + 1] << 8));
                uint16_t cond = (uint16_t)((hw1 >> 6) & 0xFu);
                uint32_t tgt = (uint32_t)((int64_t)sval + (int64_t)o->rels[ri].addend) & ~1u;
                el_arm_patch_bcond_w(buf, P, tgt, cond);
            } else {
                el_err(L, "arm: unknown relocation type %u", (unsigned)type);
                free(buf); free(rel_sites); return false;
            }
        }
    }
    #undef EL_PUSH_REL
    if (nrel > 1) {
        qsort(rel_sites, (size_t)nrel, sizeof(uint32_t), el_cmp_u32);
        int w = 1;
        for (int i = 1; i < nrel; i++)
            if (rel_sites[i] != rel_sites[w - 1]) rel_sites[w++] = rel_sites[i];
        nrel = w;
    }
    sgx_header_t hdr;
    memset(&hdr, 0, sizeof hdr);
    hdr.magic = SGX_MAGIC;
    hdr.abi_major = SGX_ABI_MAJOR;
    hdr.abi_minor = 43;
    hdr.header_size = (uint32_t)sizeof(sgx_header_t);
    hdr.link_base = SGX_LINK_BASE;
    hdr.image_size = image_size;
    hdr.bss_size = bss_size;
    hdr.entry = entry_addr;
    hdr.stack_size = 0;
    hdr.flags = 0;
    snprintf(hdr.name, sizeof hdr.name, "%s",
             (L->opts && L->opts->app_name) ? L->opts->app_name : "sgcc_app");
    hdr.reloc_count = (uint32_t)nrel;
    memcpy(buf, &hdr, sizeof hdr);
    FILE *fp = fopen(out_path, "wb");
    bool ok = true;
    if (!fp) {
        el_err(L, "arm: cannot open output file for writing");
        ok = false;
    } else {
        if (image_size > 0 && fwrite(buf, 1, image_size, fp) != image_size) ok = false;
        for (int i = 0; ok && i < nrel; i++) {
            uint8_t le[4];
            wr32le_at(le, rel_sites[i]);
            if (fwrite(le, 1, 4, fp) != 4) ok = false;
        }
        if (!ok) el_err(L, "arm: cannot write output file");
        fclose(fp);
    }
    if (ok && !el_write_map(L, L->opts ? L->opts->map_path : NULL, "M33",
                            image_size, image_size + (uint32_t)nrel * 4u, entry_addr))
        ok = false;
    if (ok && !el_write_linked_disasm(L, L->opts ? L->opts->disasm_out : NULL,
                                      "M33", FDIS_M33, buf, 0, image_size, entry_addr))
        ok = false;
    free(buf);
    free(rel_sites);
    return ok;
}

// ---- 68000 オブジェクトリンク（フラット / Human68k / CP/M-68K / OS-9）----
static bool el_find_sym_value(elink_ctx_t *L, const char *name,
                              uint32_t *out, int prefer_sec) {
    if (prefer_sec >= 0 && prefer_sec < L->nsec && L->secs[prefer_sec].obj) {
        elink_sec_t *ps = &L->secs[prefer_sec];
        sgcc_elf_obj_t *o = ps->obj;
        for (int si = 0; si < o->nsym; si++) {
            if (o->syms[si].shndx == (uint16_t)ps->si &&
                strcmp(o->syms[si].name, name) == 0) {
                *out = ps->vma + o->syms[si].value;
                return true;
            }
        }
    }
    bool ic = false, ifn = false, ab = false;
    if (el_lookup_defined(L, name, out, &ic, &ifn, &ab)) return true;
    for (int oi = 0; oi < L->nobjs; oi++) {
        sgcc_elf_obj_t *o = L->objs[oi];
        if (!o) continue;
        for (int si = 0; si < o->nsym; si++) {
            if (strcmp(o->syms[si].name, name) != 0) continue;
            uint16_t sh = o->syms[si].shndx;
            if (sh == 0 || sh >= (uint16_t)o->nsec) continue;
            int li = L->secmap[oi][sh];
            if (li < 0) continue;
            *out = L->secs[li].vma + o->syms[si].value;
            return true;
        }
    }
    return false;
}

static uint32_t el_os9_crc(const uint8_t *p, uint32_t n) {
    uint32_t crc = 0x00FFFFFFu;
    for (uint32_t i = 0; i < n; i++) {
        crc ^= (uint32_t)p[i] << 16;
        for (int b = 0; b < 8; b++) {
            if (crc & 0x00800000u)
                crc = ((crc << 1) ^ 0x00800063u) & 0x00FFFFFFu;
            else
                crc = (crc << 1) & 0x00FFFFFFu;
        }
    }
    return crc;
}

// 68000 オブジェクトの形式別フラグがターゲットと合うか
static bool el_m68k_format_of_target(const char *tn, uint32_t *fmt) {
    if (strcmp(tn, "68000") == 0) { *fmt = 0; return true; }
    if (strcmp(tn, "68000-human") == 0) { *fmt = 1; return true; }
    if (strcmp(tn, "68000-cpm") == 0) { *fmt = 2; return true; }
    if (strcmp(tn, "68000-os9") == 0) { *fmt = 3; return true; }
    return false;
}

static bool el_m68k_flat(elink_ctx_t *L, const char *out_path) {
    int nstartup = 0, startup_idx = -1;
    for (int i = 0; i < L->nsec; i++)
        if (L->secs[i].is_startup) { nstartup++; startup_idx = i; }
    if (nstartup != 1) {
        el_err(L, "68000: %s", nstartup == 0 ? "main() is not defined (startup code is missing)"
                                             : "duplicate startup code");
        return false;
    }
    if (L->script) {
        if (!el_layout_script(L)) return false;
        for (int i = 0; i < L->nsec; i++) {
            elink_sec_t *s = &L->secs[i];
            sgcc_link_chunk_t *ch = &L->chunks[i];
            if (!ch->placed) continue;
            if (s->vma < 0x0100u) {
                el_err(L, "68000: section '%s' at 0x%X overlaps the fixed vector table (0x0000..0x00FF)",
                       s->owner ? s->owner : s->orig_name, (unsigned)s->vma);
                return false;
            }
            uint64_t end = (uint64_t)s->vma + s->size;
            if (end > 0x1000000u) {
                el_err(L, "68000: section '%s' overflows the 24-bit address space",
                       s->owner ? s->owner : s->orig_name);
                return false;
            }
            if (!s->is_bss) {
                if (ch->noload) {
                    el_err(L, "68000: code/data section '%s' cannot be NOLOAD",
                           s->owner ? s->owner : s->orig_name);
                    return false;
                }
                if (ch->lma != ch->vma) {
                    el_err(L, "68000: image requires VMA == LMA for section '%s' (0x%X != 0x%X)",
                           s->owner ? s->owner : s->orig_name,
                           (unsigned)ch->vma, (unsigned)ch->lma);
                    return false;
                }
            }
        }
    } else {
        uint64_t cur_at = 0;
        if (!el_layout_default(L, 0x0100u, 0x1000000u, 4, &cur_at,
                               "68000: image overflows the 24-bit address space"))
            return false;
    }
    uint32_t loaded_end = 0x0100u;
    uint32_t bss_lo = 0xFFFFFFFFu, bss_hi = 0;
    for (int i = 0; i < L->nsec; i++) {
        const elink_sec_t *s = &L->secs[i];
        if (!L->chunks[i].placed) continue;
        uint64_t end = (uint64_t)s->vma + s->size;
        if (s->is_bss) {
            if (s->size == 0) continue;
            if (s->vma < bss_lo) bss_lo = s->vma;
            if (end > bss_hi) bss_hi = (uint32_t)end;
        } else if (end > loaded_end) {
            loaded_end = (uint32_t)end;
        }
    }
    if (bss_lo == 0xFFFFFFFFu) { bss_lo = 0; bss_hi = 0; }
    for (int i = 0; i < L->nsec; i++) {
        elink_sec_t *s = &L->secs[i];
        if (!L->chunks[i].placed || s->is_bss || s->size == 0) continue;
        uint64_t end = (uint64_t)s->vma + s->size;
        if (s->vma < bss_hi && end > bss_lo) {
            el_err(L, "68000: .bss range overlaps loaded section '%s'",
                   s->owner ? s->owner : s->orig_name);
            return false;
        }
    }
    if (!el_collect_globals(L)) return false;
    if (!el_add_xsym(L, "__bss_start", bss_lo, false, false) ||
        !el_add_xsym(L, "__bss_end", bss_hi, false, false))
        return false;
    uint32_t max_end = loaded_end > 0x0100u ? loaded_end : 0x0100u;
    uint8_t *buf = (uint8_t *)calloc(1, max_end > 0 ? max_end : 1);
    if (!buf) { el_err(L, "68000: out of memory"); return false; }
    int nouts = 0;
    const sgcc_link_output_t *outs = sgcc_link_outputs(L->script, &nouts);
    for (int i = 0; i < nouts; i++) {
        if (outs[i].fill == 0 || outs[i].size == 0 || outs[i].noload) continue;
        if (outs[i].vma >= max_end) continue;
        uint64_t e = (uint64_t)outs[i].vma + outs[i].size;
        if (e > max_end) e = max_end;
        memset(buf + outs[i].vma, outs[i].fill, (size_t)(e - outs[i].vma));
    }
    for (int i = 0; i < L->nsec; i++) {
        elink_sec_t *s = &L->secs[i];
        if (!L->chunks[i].placed || s->is_bss || s->size == 0) continue;
        if ((uint64_t)s->vma + s->size > max_end) {
            el_err(L, "68000: internal section placement error");
            free(buf); return false;
        }
        if (s->data) memcpy(buf + s->vma, s->data, s->size);
    }
    // vector 0: __stack_top（スクリプト優先、既定 0x000FF000）
    uint32_t stack_top = 0x000FF000u;
    uint32_t sv = 0;
    if (L->script && sgcc_link_symbol(L->script, "__stack_top", &sv))
        stack_top = sv;
    // vector 4: ENTRY か起動コードの __start
    uint32_t entry = 0;
    const char *entry_name = sgcc_link_entry(L->script);
    if (entry_name && *entry_name) {
        if (!el_find_sym_value(L, entry_name, &entry, -1)) {
            el_err(L, "68000: ENTRY symbol '%s' is not defined", entry_name);
            free(buf); return false;
        }
    } else if (!el_find_sym_value(L, "__start", &entry, startup_idx)) {
        el_err(L, "68000: startup symbol '__start' is not defined");
        free(buf); return false;
    }
    uint32_t trap15 = 0;
    if (!el_find_sym_value(L, "__trap15", &trap15, -1)) {
        el_err(L, "68000: undefined reference to '__trap15'");
        free(buf); return false;
    }
    // 再配置を適用
    for (int oi = 0; oi < L->nobjs; oi++) {
        sgcc_elf_obj_t *o = L->objs[oi];
        if (!o) continue;
        for (int ri = 0; ri < o->nrel; ri++) {
            int rsec = o->rels[ri].sec;
            if (rsec < 0 || rsec >= o->nsec || !(o->secs[rsec].flags & 2u)) {
                el_err(L, "68000: bad relocation target section");
                free(buf); return false;
            }
            int li = L->secmap[oi][rsec];
            if (li < 0 || L->secs[li].is_bss) {
                el_err(L, "68000: relocation target section is not placed");
                free(buf); return false;
            }
            const elink_sec_t *ts = &L->secs[li];
            uint32_t P = ts->vma + o->rels[ri].off;
            uint32_t type = o->rels[ri].type;
            uint32_t sval = 0;
            bool is_code = false, is_func = false;
            const char *en = "?";
            if (!el_resolve_sym(L, oi, o->rels[ri].sym, &sval, &is_code, &is_func, &en)) {
                el_err(L, "68000: undefined reference to '%s'", en);
                free(buf); return false;
            }
            int64_t av = (int64_t)sval + (int64_t)o->rels[ri].addend;
            if (type == 1) { // R_68K_32
                if (P + 4u > max_end || av < 0 || av > 0xFFFFFFFFLL) {
                    el_err(L, "68000: relocation out of range"); free(buf); return false;
                }
                wr32be_at(buf + P, (uint32_t)av);
            } else if (type == 5) { // R_68K_PC16
                if (P + 2u > max_end) { el_err(L, "68000: relocation out of range"); free(buf); return false; }
                int64_t d = av - (int64_t)P;
                if (d < -32768 || d > 32767) {
                    el_err(L, "68000: PC-relative reference to '%s' is out of range (%lld)", en, (long long)d);
                    free(buf); return false;
                }
                wr16be_at(buf + P, (uint16_t)((int32_t)d & 0xFFFF));
            } else {
                el_err(L, "68000: unknown relocation type %u", (unsigned)type);
                free(buf); return false;
            }
        }
    }
    wr32be_at(buf + 0, stack_top);
    wr32be_at(buf + 4, entry);
    wr32be_at(buf + 0xBCu, trap15);
    FILE *fp = fopen(out_path, "wb");
    bool ok = true;
    if (!fp) { el_err(L, "68000: cannot open output file for writing"); ok = false; }
    else {
        if (max_end > 0 && fwrite(buf, 1, max_end, fp) != max_end) { el_err(L, "68000: cannot write output file"); ok = false; }
        fclose(fp);
    }
    if (ok && !el_write_map(L, L->opts ? L->opts->map_path : NULL, "68000",
                            max_end, max_end, entry))
        ok = false;
    if (ok && !el_write_linked_disasm(L, L->opts ? L->opts->disasm_out : NULL,
                                      "68000", FDIS_68000, buf, 0, max_end, entry))
        ok = false;
    free(buf);
    return ok;
}

static bool el_m68k_human_cpm(elink_ctx_t *L, const char *out_path, bool human) {
    if (L->script) {
        el_err(L, "68000: linker script (-T) is only available for flat images");
        return false;
    }
    int nstartup = 0, startup_idx = -1;
    for (int i = 0; i < L->nsec; i++)
        if (L->secs[i].is_startup) { nstartup++; startup_idx = i; }
    if (nstartup != 1) {
        el_err(L, "68000: %s", nstartup == 0 ? "main() is not defined (startup code is missing)"
                                             : "duplicate startup code");
        return false;
    }
    uint64_t cur_at = 0;
    if (!el_layout_default(L, 0, 0, 4, &cur_at,
                           "68000: image is too large"))
        return false;
    uint32_t loaded_end = 0, bss_lo = 0xFFFFFFFFu, bss_hi = 0;
    for (int i = 0; i < L->nsec; i++) {
        const elink_sec_t *s = &L->secs[i];
        if (!L->chunks[i].placed) continue;
        uint64_t end = (uint64_t)s->vma + s->size;
        if (s->is_bss) {
            if (s->size == 0) continue;
            if (s->vma < bss_lo) bss_lo = s->vma;
            if (end > bss_hi) bss_hi = (uint32_t)end;
        } else if (end > loaded_end) loaded_end = (uint32_t)end;
    }
    bool have_bss = (bss_lo != 0xFFFFFFFFu);
    uint32_t text_len = have_bss ? bss_lo : ((loaded_end + 3u) & ~3u);
    if (!have_bss) { bss_lo = text_len; bss_hi = text_len; }
    uint32_t bss_len = bss_hi > bss_lo ? bss_hi - bss_lo : 0;
    if (!el_collect_globals(L)) return false;
    if (!el_add_xsym(L, "__bss_start", bss_lo, false, false) ||
        !el_add_xsym(L, "__bss_end", bss_hi, false, false))
        return false;
    uint8_t *img = (uint8_t *)calloc(1, text_len > 0 ? text_len : 1);
    if (!img) { el_err(L, "68000: out of memory"); return false; }
    for (int i = 0; i < L->nsec; i++) {
        elink_sec_t *s = &L->secs[i];
        if (!L->chunks[i].placed || s->is_bss || s->size == 0) continue;
        if ((uint64_t)s->vma + s->size > text_len) {
            el_err(L, "68000: internal section placement error");
            free(img); return false;
        }
        if (s->data) memcpy(img + s->vma, s->data, s->size);
    }
    uint32_t entry = 0;
    if (!el_find_sym_value(L, "__start", &entry, startup_idx)) {
        el_err(L, "68000: startup symbol '__start' is not defined");
        free(img); return false;
    }
    // 再配置の位置と値を集める（text/data 内の ABS32）
    int nfix = 0, capfix = 0;
    uint32_t *fixes = NULL;
    bool ok = true;
    for (int oi = 0; oi < L->nobjs && ok; oi++) {
        sgcc_elf_obj_t *o = L->objs[oi];
        if (!o) continue;
        for (int ri = 0; ri < o->nrel && ok; ri++) {
            int rsec = o->rels[ri].sec;
            if (rsec < 0 || rsec >= o->nsec || !(o->secs[rsec].flags & 2u)) {
                el_err(L, "68000: bad relocation target section"); ok = false; break;
            }
            int li = L->secmap[oi][rsec];
            if (li < 0 || L->secs[li].is_bss) {
                el_err(L, "68000: relocation target section is not placed"); ok = false; break;
            }
            const elink_sec_t *ts = &L->secs[li];
            uint32_t P = ts->vma + o->rels[ri].off;
            uint32_t type = o->rels[ri].type;
            uint32_t sval = 0;
            bool is_code = false, is_func = false;
            const char *en = "?";
            if (!el_resolve_sym(L, oi, o->rels[ri].sym, &sval, &is_code, &is_func, &en)) {
                el_err(L, "68000: undefined reference to '%s'", en); ok = false; break;
            }
            if (type != 1) {
                if (type == 5) {
                    int64_t d = (int64_t)sval + o->rels[ri].addend - (int64_t)P;
                    if (P + 2u > text_len || d < -32768 || d > 32767) {
                        el_err(L, "68000: PC-relative reference to '%s' is out of range", en); ok = false; break;
                    }
                    wr16be_at(img + P, (uint16_t)((int32_t)d & 0xFFFF));
                    continue;
                }
                el_err(L, "68000: unknown relocation type %u in %s", (unsigned)type,
                       human ? "Human68k image" : "CP/M-68K image");
                ok = false; break;
            }
            int64_t av = (int64_t)sval + (int64_t)o->rels[ri].addend;
            if (P + 4u > text_len || av < 0 || av > 0xFFFFFFFFLL) {
                el_err(L, "68000: relocation out of range"); ok = false; break;
            }
            wr32be_at(img + P, (uint32_t)av);
            if (nfix >= capfix) {
                int nc = capfix ? capfix * 2 : 64;
                uint32_t *nf = (uint32_t *)realloc(fixes, (size_t)nc * sizeof *nf);
                if (!nf) { el_err(L, "68000: out of memory"); ok = false; break; }
                fixes = nf; capfix = nc;
            }
            fixes[nfix++] = P;
        }
    }
    if (ok && nfix > 1) {
        qsort(fixes, (size_t)nfix, sizeof *fixes, el_cmp_u32);
        int w = 1;
        for (int i = 1; i < nfix; i++)
            if (fixes[i] != fixes[w - 1]) fixes[w++] = fixes[i];
        nfix = w;
    }
    if (!ok) { free(img); free(fixes); return false; }
    if (human) {
        se_buf_t rel = {0};
        uint32_t prev = 0;
        for (int i = 0; i < nfix; i++) {
            uint32_t d = fixes[i] - prev;
            if (d <= 0xFFFEu) {
                se_buf_u16(&rel, (uint16_t)d, true);
            } else {
                se_buf_u16(&rel, 1u, true);
                se_buf_u32(&rel, d, true);
            }
            prev = fixes[i];
        }
        uint8_t hdr[0x40];
        memset(hdr, 0, sizeof hdr);
        wr16be_at(hdr + 0, 0x4855u);
        hdr[3] = 0;
        wr32be_at(hdr + 4, 0);
        wr32be_at(hdr + 8, entry);
        wr32be_at(hdr + 0x0C, text_len);
        wr32be_at(hdr + 0x10, 0);
        wr32be_at(hdr + 0x14, bss_len);
        wr32be_at(hdr + 0x18, rel.len);
        uint32_t total = 0x40u + text_len + rel.len;
        uint8_t *out = (uint8_t *)calloc(1, total > 0 ? total : 1);
        if (!out) { el_err(L, "68000: out of memory"); free(rel.data); free(img); free(fixes); return false; }
        memcpy(out, hdr, 0x40);
        if (text_len) memcpy(out + 0x40, img, text_len);
        if (rel.len) memcpy(out + 0x40 + text_len, rel.data, rel.len);
        FILE *fp = fopen(out_path, "wb");
        ok = fp != NULL;
        if (!fp) el_err(L, "68000: cannot open output file for writing");
        else {
            if (total > 0 && fwrite(out, 1, total, fp) != total) {
                el_err(L, "68000: cannot write output file"); ok = false;
            }
            fclose(fp);
        }
        free(out); free(rel.data);
        if (ok) ok = el_write_map(L, L->opts ? L->opts->map_path : NULL, "68000-human",
                                  text_len + bss_len, total, entry);
        if (ok) ok = el_write_linked_disasm(L, L->opts ? L->opts->disasm_out : NULL,
                                            "68000-human", FDIS_68000, img, 0,
                                            text_len, entry);
        free(img); free(fixes);
        return ok;
    } else {
        if (text_len & 1u) {
            el_err(L, "68000: internal CP/M-68K text size error");
            free(img); free(fixes); return false;
        }
        uint32_t nwords = text_len / 2u;
        uint16_t *rtab = (uint16_t *)calloc(nwords > 0 ? nwords : 1, sizeof *rtab);
        if (!rtab) { el_err(L, "68000: out of memory"); free(img); free(fixes); return false; }
        for (int i = 0; i < nfix && ok; i++) {
            uint32_t idx = fixes[i] / 2u;
            if (idx + 1u >= nwords || (idx > 0 && rtab[idx - 1] == 5u)) {
                el_err(L, "68000: CP/M-68K relocation overlaps at 0x%X", (unsigned)fixes[i]);
                ok = false; break;
            }
            rtab[idx] = 5u;
            rtab[idx + 1u] = 2u;
        }
        uint8_t hdr[28];
        memset(hdr, 0, sizeof hdr);
        if (ok) {
            wr16be_at(hdr + 0, 0x601Au);
            wr32be_at(hdr + 2, text_len);
            wr32be_at(hdr + 6, 0);
            wr32be_at(hdr + 10, bss_len);
            wr32be_at(hdr + 14, 0);
            wr32be_at(hdr + 18, 0);
            wr32be_at(hdr + 22, 0);
            wr16be_at(hdr + 26, nfix > 0 ? 0u : 0xFFFFu);
        }
        uint32_t relb = nfix > 0 ? nwords * 2u : 0u;
        uint32_t total = 28u + text_len + relb;
        uint8_t *out = NULL;
        if (ok) {
            out = (uint8_t *)calloc(1, total > 0 ? total : 1);
            if (!out) { el_err(L, "68000: out of memory"); ok = false; }
        }
        if (ok) {
            memcpy(out, hdr, 28);
            if (text_len) memcpy(out + 28, img, text_len);
            if (nfix > 0) {
                uint8_t *rp = out + 28 + text_len;
                for (uint32_t i = 0; i < nwords; i++) wr16be_at(rp + i * 2u, rtab[i]);
            }
            FILE *fp = fopen(out_path, "wb");
            if (!fp) { el_err(L, "68000: cannot open output file for writing"); ok = false; }
            else {
                if (total > 0 && fwrite(out, 1, total, fp) != total) {
                    el_err(L, "68000: cannot write output file"); ok = false;
                }
                fclose(fp);
            }
        }
        free(out); free(rtab);
        if (ok) ok = el_write_map(L, L->opts ? L->opts->map_path : NULL, "68000-cpm",
                                  text_len + bss_len, total, entry);
        if (ok) ok = el_write_linked_disasm(L, L->opts ? L->opts->disasm_out : NULL,
                                            "68000-cpm", FDIS_68000, img, 0,
                                            text_len, entry);
        free(img); free(fixes);
        return ok;
    }
}

// 飛び先の表の何本目か（無ければ -1）
static int el_os9_far_index(const uint32_t *to, int n, uint32_t target) {
    for (int i = 0; i < n; i++)
        if (to[i] == target) return i;
    return -1;
}

// コードの置き場所が決まったところで、16 ビットの PC 相対で届かない先を重なりなく集める
static bool el_os9_far_targets(elink_ctx_t *L, uint32_t **out, int *nout) {
    int cap = 0;
    for (int oi = 0; oi < L->nobjs; oi++) {
        const sgcc_elf_obj_t *o = L->objs[oi];
        for (int ri = 0; o && ri < o->nrel; ri++) {
            const int rsec = o->rels[ri].sec;
            if (o->rels[ri].type != 5u || rsec < 0 || rsec >= o->nsec || !(o->secs[rsec].flags & 2u)) continue;
            const int li = L->secmap[oi][rsec];
            uint32_t v = 0;
            bool is_code = false, is_func = false;
            if (li < 0 || !L->secs[li].is_exec ||
                !el_resolve_sym(L, oi, o->rels[ri].sym, &v, &is_code, &is_func, NULL) || !is_code) continue;
            v += (uint32_t)o->rels[ri].addend;
            const int64_t d = (int64_t)v - (int64_t)(L->secs[li].vma + o->rels[ri].off);
            if ((d >= -32768 && d <= 32767) || el_os9_far_index(*out, *nout, v) >= 0) continue;
            if (*nout >= cap) {
                cap = cap ? cap * 2 : 64;
                uint32_t *na = (uint32_t *)realloc(*out, (size_t)cap * sizeof *na);
                if (!na) { el_err(L, "68000: out of memory"); return false; }
                *out = na;
            }
            (*out)[(*nout)++] = v;
        }
    }
    return true;
}

static bool el_m68k_os9(elink_ctx_t *L, const char *out_path) {
    if (L->script) {
        el_err(L, "68000: linker script (-T) is only available for flat images");
        return false;
    }
    int nstartup = 0, startup_idx = -1;
    for (int i = 0; i < L->nsec; i++)
        if (L->secs[i].is_startup) { nstartup++; startup_idx = i; }
    if (nstartup != 1) {
        el_err(L, "68000: %s", nstartup == 0 ? "main() is not defined (startup code is missing)"
                                             : "duplicate startup code");
        return false;
    }
    // コード（実行）とデータ（初期値あり→bss）を別々に配置する
    uint64_t code_cur = 0;
    uint64_t data_cur = 0;
    int *code_idx = (int *)malloc((size_t)(L->nsec > 0 ? L->nsec : 1) * sizeof(int));
    int *data_idx = (int *)malloc((size_t)(L->nsec > 0 ? L->nsec : 1) * sizeof(int));
    int *bss_idx = (int *)malloc((size_t)(L->nsec > 0 ? L->nsec : 1) * sizeof(int));
    if (!code_idx || !data_idx || !bss_idx) {
        el_err(L, "68000: out of memory");
        free(code_idx); free(data_idx); free(bss_idx); return false;
    }
    int nc = 0, nd = 0, nb = 0;
    for (int i = 0; i < L->nsec; i++) {
        const elink_sec_t *s = &L->secs[i];
        if (s->is_startup) code_idx[nc++] = i;
    }
    for (int i = 0; i < L->nsec; i++) {
        const elink_sec_t *s = &L->secs[i];
        if (s->is_startup) continue;
        if (s->is_exec) code_idx[nc++] = i;
        else if (s->is_bss) bss_idx[nb++] = i;
        else if (!s->is_write) data_idx[nd++] = i;
    }
    for (int i = 0; i < L->nsec; i++) {
        const elink_sec_t *s = &L->secs[i];
        if (s->is_startup || s->is_exec || s->is_bss) continue;
        if (s->is_write) data_idx[nd++] = i;
    }
    bool ok = true;
    for (int k = 0; k < nc && ok; k++) {
        elink_sec_t *s = &L->secs[code_idx[k]];
        uint64_t v = (code_cur + s->align - 1u) & ~((uint64_t)s->align - 1u);
        if (v + s->size > 0x1000000u) { el_err(L, "68000: OS-9 code area overflows"); ok = false; break; }
        s->vma = s->lma = (uint32_t)v;
        L->chunks[code_idx[k]].placed = true;
        L->chunks[code_idx[k]].vma = L->chunks[code_idx[k]].lma = (uint32_t)v;
        code_cur = v + s->size;
    }
    for (int k = 0; k < nd && ok; k++) {
        elink_sec_t *s = &L->secs[data_idx[k]];
        uint64_t v = (data_cur + s->align - 1u) & ~((uint64_t)s->align - 1u);
        if (v + s->size > 0x10000u) { el_err(L, "68000: OS-9 data area is over 64 KB"); ok = false; break; }
        s->vma = s->lma = (uint32_t)v;
        L->chunks[data_idx[k]].placed = true;
        L->chunks[data_idx[k]].vma = L->chunks[data_idx[k]].lma = (uint32_t)v;
        data_cur = v + s->size;
    }
    // 16 ビットの PC 相対で届かない先を集め、初期化データのあとに飛び先の表の場所を取る
    uint32_t *far_to = NULL;
    int nfar = 0;
    if (ok) ok = el_collect_globals(L) && el_os9_far_targets(L, &far_to, &nfar);
    const uint32_t far_tab = ((uint32_t)data_cur + 1u) & ~1u;
    if (nfar > 0) data_cur = (uint64_t)far_tab + (uint64_t)nfar * SGCC_M68K_FAR_SIZE;
    if (ok && data_cur > 0x10000u) { el_err(L, "68000: OS-9 data area is over 64 KB"); ok = false; }
    uint32_t data_loaded_len = (uint32_t)data_cur;
    uint32_t bss_start_off = (data_loaded_len + 3u) & ~3u;
    uint32_t bss_cur = bss_start_off;
    for (int k = 0; k < nb && ok; k++) {
        elink_sec_t *s = &L->secs[bss_idx[k]];
        uint32_t al = s->align < 4u ? 4u : s->align;
        uint64_t v = (bss_cur + (uint64_t)al - 1u) & ~((uint64_t)al - 1u);
        if (v + s->size > 0x10000u) { el_err(L, "68000: OS-9 data area is over 64 KB"); ok = false; break; }
        s->vma = s->lma = (uint32_t)v;
        L->chunks[bss_idx[k]].placed = true;
        L->chunks[bss_idx[k]].vma = L->chunks[bss_idx[k]].lma = (uint32_t)v;
        bss_cur = (uint32_t)(v + s->size);
    }
    uint32_t data_total = (bss_cur + 3u) & ~3u;
    uint32_t data_block_len = data_loaded_len > 0 ? bss_start_off : 0u;
    free(code_idx); free(data_idx); free(bss_idx);
    if (!ok) { free(far_to); return false; }
    if (data_total > 0x10000u) {
        el_err(L, "68000: OS-9 data area is over 64 KB");
        free(far_to);
        return false;
    }
    for (int i = 0; i < L->ngsyms; i++) { // 集めたときは .bss の場所が決まっていなかった
        elink_sym_t *e = &L->gsyms[i];
        if (e->sec_idx >= 0 && L->secs[e->sec_idx].is_bss) e->value += L->secs[e->sec_idx].vma;
    }
    if (!el_add_xsym(L, "__bss_start", bss_start_off, false, false) ||
        !el_add_xsym(L, "__bss_end", bss_cur, false, false)) {
        free(far_to);
        return false;
    }
    uint32_t code_len = (uint32_t)code_cur;
    uint8_t *code = (uint8_t *)calloc(1, code_len > 0 ? code_len : 1);
    uint8_t *data = (uint8_t *)calloc(1, data_block_len > 0 ? data_block_len : 1);
    if (!code || !data) {
        el_err(L, "68000: out of memory"); free(far_to); free(code); free(data); return false;
    }
    for (int i = 0; i < L->nsec; i++) {
        elink_sec_t *s = &L->secs[i];
        if (!L->chunks[i].placed || s->is_bss || s->size == 0) continue;
        if (s->is_exec) {
            if (s->data && (uint64_t)s->vma + s->size <= code_len)
                memcpy(code + s->vma, s->data, s->size);
        } else if (s->data && (uint64_t)s->vma + s->size <= data_block_len) {
            memcpy(data + s->vma, s->data, s->size);
        }
    }
    char mname[64];
    const char *base = (L->opts && L->opts->app_name) ? L->opts->app_name : "PROG";
    unsigned mn = 0;
    while (base[mn] && base[mn] != '.' && mn < sizeof mname - 1u) {
        char ch = base[mn];
        if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
        mname[mn++] = ch;
    }
    if (mn == 0) { mname[0] = 'P'; mname[1] = 'R'; mname[2] = 'O'; mname[3] = 'G'; mn = 4; }
    mname[mn] = 0;
    uint32_t code_file_off = 0x48u + (uint32_t)mn + 1u;
    code_file_off = (code_file_off + 1u) & ~1u;
    uint32_t entry = 0;
    if (!el_find_sym_value(L, "__start", &entry, startup_idx)) {
        el_err(L, "68000: startup symbol '__start' is not defined");
        free(far_to); free(code); free(data); return false;
    }
    int nrc = 0, caprc = nfar, nrd = 0, caprd = 0;
    uint32_t *ref_code = NULL, *ref_data = NULL;
    bool rok = true;
    if (nfar > 0) {
        ref_code = (uint32_t *)malloc((size_t)nfar * sizeof *ref_code);
        if (!ref_code) { el_err(L, "68000: out of memory"); rok = false; }
        for (int k = 0; k < nfar && rok; k++) {
            uint32_t at = far_tab + (uint32_t)k * SGCC_M68K_FAR_SIZE;
            wr16be_at(data + at, 0x4EF9u); // JMP 絶対番地
            wr32be_at(data + at + 2u, code_file_off + far_to[k]);
            ref_code[nrc++] = at + 2u;
        }
    }
    for (int oi = 0; oi < L->nobjs && rok; oi++) {
        sgcc_elf_obj_t *o = L->objs[oi];
        if (!o) continue;
        for (int ri = 0; ri < o->nrel && rok; ri++) {
            int rsec = o->rels[ri].sec;
            if (rsec < 0 || rsec >= o->nsec || !(o->secs[rsec].flags & 2u)) {
                el_err(L, "68000: bad relocation target section"); rok = false; break;
            }
            int li = L->secmap[oi][rsec];
            if (li < 0 || L->secs[li].is_bss) {
                el_err(L, "68000: relocation target section is not placed"); rok = false; break;
            }
            const elink_sec_t *ts = &L->secs[li];
            uint32_t P = ts->vma + o->rels[ri].off;
            uint32_t type = o->rels[ri].type;
            uint32_t sval = 0;
            bool is_code = false, is_func = false;
            const char *en = "?";
            if (!el_resolve_sym(L, oi, o->rels[ri].sym, &sval, &is_code, &is_func, &en)) {
                el_err(L, "68000: undefined reference to '%s'", en); rok = false; break;
            }
            if (type == 5) { // R_68K_PC16
                if (!ts->is_exec) {
                    el_err(L, "68000: PC-relative relocation in data section"); rok = false; break;
                }
                if (!is_code) {
                    el_err(L, "68000: PC-relative reference to data '%s'", en); rok = false; break;
                }
                int64_t d = (int64_t)sval + o->rels[ri].addend - (int64_t)P;
                const int k = el_os9_far_index(far_to, nfar, sval + (uint32_t)o->rels[ri].addend);
                if (k >= 0 && P >= 2u && P + 2u <= code_len && (d < -32768 || d > 32767)) {
                    const uint16_t op = sgcc_m68k_far_op((uint16_t)((code[P - 2u] << 8) | code[P - 1u]));
                    if (op) {
                        wr16be_at(code + P - 2u, op);
                        wr16be_at(code + P, sgcc_m68k_far_disp(far_tab, k, op));
                        continue;
                    }
                }
                if (P + 2u > code_len || d < -32768 || d > 32767) {
                    el_err(L, "68000: OS-9 PC-relative branch out of range (%s)", en); rok = false; break;
                }
                wr16be_at(code + P, (uint16_t)((int32_t)d & 0xFFFF));
            } else if (type == SGCC_ELF_R68K_A6D16) {
                if (!ts->is_exec) {
                    el_err(L, "68000: A6-relative relocation in data section"); rok = false; break;
                }
                if (is_code) {
                    el_err(L, "68000: A6-relative reference to code '%s'", en); rok = false; break;
                }
                int64_t off = (int64_t)sval + (int64_t)o->rels[ri].addend;
                int64_t d = off - 0x8000;
                if (P + 2u > code_len || d < -32768 || d > 32767) {
                    el_err(L, "68000: OS-9 data reference out of range (%s)", en); rok = false; break;
                }
                wr16be_at(code + P, (uint16_t)((int32_t)d & 0xFFFF));
            } else if (type == 1) { // R_68K_32（データ内ポインタ）
                if (ts->is_exec) {
                    el_err(L, "68000: absolute fixup is not available in OS-9 PIC mode");
                    rok = false; break;
                }
                if (P + 4u > data_block_len) {
                    el_err(L, "68000: OS-9 data fixup out of range"); rok = false; break;
                }
                int64_t val = is_code
                    ? (int64_t)code_file_off + (int64_t)sval + (int64_t)o->rels[ri].addend
                    : (int64_t)sval + (int64_t)o->rels[ri].addend;
                if (val < 0 || val > 0xFFFFFFFFLL) {
                    el_err(L, "68000: OS-9 pointer value is negative"); rok = false; break;
                }
                wr32be_at(data + P, (uint32_t)val);
                if (P > 0xFFFFu) { el_err(L, "68000: OS-9 pointer reference out of range"); rok = false; break; }
                if (is_code) {
                    if (nrc >= caprc) {
                        int nc2 = caprc ? caprc * 2 : 16;
                        uint32_t *na = (uint32_t *)realloc(ref_code, (size_t)nc2 * sizeof *na);
                        if (!na) { el_err(L, "68000: out of memory"); rok = false; break; }
                        ref_code = na; caprc = nc2;
                    }
                    ref_code[nrc++] = P;
                } else {
                    if (nrd >= caprd) {
                        int nc2 = caprd ? caprd * 2 : 16;
                        uint32_t *na = (uint32_t *)realloc(ref_data, (size_t)nc2 * sizeof *na);
                        if (!na) { el_err(L, "68000: out of memory"); rok = false; break; }
                        ref_data = na; caprd = nc2;
                    }
                    ref_data[nrd++] = P;
                }
            } else {
                el_err(L, "68000: unknown relocation type %u in OS-9 object", (unsigned)type);
                rok = false; break;
            }
        }
    }
    if (rok && nrc > 1) {
        qsort(ref_code, (size_t)nrc, sizeof *ref_code, el_cmp_u32);
        int w = 1;
        for (int i = 1; i < nrc; i++) if (ref_code[i] != ref_code[w - 1]) ref_code[w++] = ref_code[i];
        nrc = w;
    }
    if (rok && nrd > 1) {
        qsort(ref_data, (size_t)nrd, sizeof *ref_data, el_cmp_u32);
        int w = 1;
        for (int i = 1; i < nrd; i++) if (ref_data[i] != ref_data[w - 1]) ref_data[w++] = ref_data[i];
        nrd = w;
    }
    free(far_to);
    if (!rok) { free(code); free(data); free(ref_code); free(ref_data); return false; }
    se_buf_t mod = {0};
    for (unsigned i = 0; i < 0x48u; i++) se_buf_byte(&mod, 0);
    for (unsigned i = 0; i <= mn; i++) se_buf_byte(&mod, (uint8_t)mname[i]);
    while (mod.len < code_file_off) se_buf_byte(&mod, 0);
    se_buf_bytes(&mod, code, code_len);
    while (mod.len & 1u) se_buf_byte(&mod, 0);
    uint32_t midata = 0;
    if (data_block_len > 0) {
        midata = mod.len;
        se_buf_u32(&mod, 0, true);
        se_buf_u32(&mod, data_block_len, true);
        se_buf_bytes(&mod, data, data_block_len);
        while (mod.len & 1u) se_buf_byte(&mod, 0);
    }
    uint32_t midref = 0;
    if (nrc > 0 || nrd > 0) {
        midref = mod.len;
        for (int tab = 0; tab < 2; tab++) {
            const uint32_t *arr = tab == 0 ? ref_code : ref_data;
            int n = tab == 0 ? nrc : nrd;
            if (n > 0) {
                se_buf_u16(&mod, 0, true);
                se_buf_u16(&mod, (uint16_t)n, true);
                for (int i = 0; i < n; i++) se_buf_u16(&mod, (uint16_t)(arr[i] & 0xFFFFu), true);
            }
            se_buf_u16(&mod, 0, true);
            se_buf_u16(&mod, 0, true);
        }
    }
    for (int i = 0; i < 4; i++) se_buf_byte(&mod, 0);
    uint32_t msize = mod.len;
    uint8_t *m = mod.data;
    wr16be_at(m + 0, 0x4AFCu);
    wr16be_at(m + 2, 1u);
    wr32be_at(m + 4, msize);
    wr32be_at(m + 8, 0);
    wr32be_at(m + 12, 0x48u);
    wr16be_at(m + 0x10, 0x0555u);
    m[0x12] = 1; m[0x13] = 1; m[0x14] = 0x80; m[0x15] = 1;
    wr32be_at(m + 0x30, code_file_off + entry);
    wr32be_at(m + 0x34, 0);
    wr32be_at(m + 0x38, data_total);
    wr32be_at(m + 0x3C, 0x1000u);
    wr32be_at(m + 0x40, midata);
    wr32be_at(m + 0x44, midref);
    uint16_t px = 0;
    for (uint32_t i = 0; i < 0x30u; i += 2u)
        px ^= (uint16_t)((m[i] << 8) | m[i + 1]);
    wr16be_at(m + 0x2E, (uint16_t)(~px));
    uint32_t crc = el_os9_crc(m, msize - 3u);
    uint32_t comp = (~crc) & 0x00FFFFFFu;
    m[msize - 3u] = (uint8_t)(comp >> 16);
    m[msize - 2u] = (uint8_t)(comp >> 8);
    m[msize - 1u] = (uint8_t)comp;
    FILE *fp = fopen(out_path, "wb");
    bool okw = true;
    if (!fp) { el_err(L, "68000: cannot open output file for writing"); okw = false; }
    else {
        if (msize > 0 && fwrite(m, 1, msize, fp) != msize) {
            el_err(L, "68000: cannot write output file"); okw = false;
        }
        fclose(fp);
    }
    if (okw) okw = el_write_map(L, L->opts ? L->opts->map_path : NULL, "68000-os9",
                                code_len + data_total, msize, code_file_off + entry);
    if (okw) okw = el_write_linked_disasm(L, L->opts ? L->opts->disasm_out : NULL,
                                         "68000-os9", FDIS_68000, code, 0,
                                         code_len, entry);
    free(mod.data); free(code); free(data); free(ref_code); free(ref_data);
    return okw;
}

static bool el_link_68000(elink_ctx_t *L, const char *out_path) {
    uint32_t fmt = 0;
    if (!el_m68k_format_of_target(L->target_name, &fmt)) {
        el_err(L, "68000: internal target name error");
        return false;
    }
    for (int i = 0; i < L->nobjs; i++) {
        if (!L->objs[i]) continue;
        if (L->objs[i]->machine != SGCC_ELF_MACHINE_68000 ||
            (L->objs[i]->flags & SGCC_ELF_68K_FMT_MASK) != fmt) {
            el_err(L, "68000: input object has wrong machine/format for target '%s'", L->target_name);
            return false;
        }
    }
    if (fmt == 0) return el_m68k_flat(L, out_path);
    if (fmt == 1) return el_m68k_human_cpm(L, out_path, true);
    if (fmt == 2) return el_m68k_human_cpm(L, out_path, false);
    return el_m68k_os9(L, out_path);
}


static sgcc_h10_link_hooks_t g_h10_hooks;
void sgcc_h10_register_link_hooks(const sgcc_h10_link_hooks_t *hooks) {
    if (hooks) g_h10_hooks = *hooks;
    else memset(&g_h10_hooks, 0, sizeof g_h10_hooks);
}
static void el_h10_disasm_w(uint16_t addr, uint16_t w, char *out, size_t cap) {
    if (g_h10_hooks.disasm_word) g_h10_hooks.disasm_word(addr, w, out, cap);
    else snprintf(out, cap, "DC    X\"%04X\"", (unsigned)w);
}

static bool el_h10_cpu_name_is_basic(const char *s, bool *out_basic) {
    if (!s || !*s) return false;
    char lo[32];
    size_t n = strlen(s);
    if (n >= sizeof lo) return false;
    for (size_t i = 0; i <= n; i++) {
        char c = s[i];
        lo[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
    }
    if (strcmp(lo, "basic") == 0 || strcmp(lo, "std") == 0 || strcmp(lo, "hitac10-basic") == 0) {
        *out_basic = true; return true;
    }
    if (strcmp(lo, "ext") == 0 || strcmp(lo, "extended") == 0 ||
        strcmp(lo, "hitac10-ext") == 0 || strcmp(lo, "hitac10") == 0) {
        *out_basic = false; return true;
    }
    return false;
}

static bool el_h10_write_disasm_img(const char *path, const uint16_t *mem,
                                    const uint8_t *is_code, uint32_t file_words,
                                    uint16_t entry_word, elink_ctx_t *L) {
    if (!path) return true;
    FILE *df = fopen(path, "wb");
    if (!df) {
        el_err(L, "hitac10: cannot open disasm file '%s' for writing", path);
        return false;
    }
    char line[64];
    fprintf(df, "; sgcc hitac10 linked H10X disassembly (%u words, entry 0x%04X)\n",
            (unsigned)file_words, (unsigned)entry_word);
    for (uint32_t a = 0; a < file_words; a++) {
        if (a >= 0x0200u) {
            for (int i = 0; i < L->ngsyms; i++) {
                if (L->gsyms[i].defined && (L->gsyms[i].value >> 1) == a && L->gsyms[i].name)
                    fprintf(df, "; <%s>\n", L->gsyms[i].name);
            }
            for (int i = 0; i < L->nxsyms; i++) {
                if (L->xsyms[i].defined && L->xsyms[i].is_func &&
                    (L->xsyms[i].value >> 1) == a && L->xsyms[i].name)
                    fprintf(df, "; <%s>\n", L->xsyms[i].name);
            }
        }
        if (is_code && is_code[a]) el_h10_disasm_w((uint16_t)a, mem[a], line, sizeof line);
        else                       snprintf(line, sizeof line, "DC    X\"%04X\"", (unsigned)mem[a]);
        fprintf(df, "  %04X: %04X  %s\n", (unsigned)a, (unsigned)mem[a], line);
    }
    fclose(df);
    return true;
}

static bool el_link_hitac10(elink_ctx_t *L, const char *out_path) {
    const uint32_t H10_WORDS = 32768u;
    const uint32_t H10_START_WORD = 0x0200u;
    const uint32_t H10_START_NWORDS = 26u;
    const uint32_t H10_FIXED_END_WORD = H10_START_WORD + H10_START_NWORDS; /* 0x021A */
    const uint32_t H10_FIXED_END_BYTE = H10_FIXED_END_WORD * 2u;           /* 0x0434 */

    if (!g_h10_hooks.is_builtin || !g_h10_hooks.link_support) {
        el_err(L, "hitac10: target link hooks are not registered");
        return false;
    }
    if (L->nobjs <= 0 || !L->objs[0]) {
        el_err(L, "hitac10: no input objects");
        return false;
    }
    uint32_t flags = L->objs[0]->flags;
    bool cpu_basic = (flags & SGCC_ELF_H10_CPU_BASIC) != 0u;
    for (int i = 0; i < L->nobjs; i++) {
        if (!L->objs[i]) continue;
        if (L->objs[i]->machine != SGCC_ELF_MACHINE_HITAC10) {
            el_err(L, "hitac10: input object '%s' has wrong ELF machine 0x%x",
                   sgcc_elf_obj_name(L->objs[i]), (unsigned)L->objs[i]->machine);
            return false;
        }
        if ((L->objs[i]->flags & SGCC_ELF_H10_CPU_BASIC) != (flags & SGCC_ELF_H10_CPU_BASIC)) {
            el_err(L, "hitac10: cannot mix --cpu=ext and --cpu=basic objects");
            return false;
        }
    }
    if (L->opts && L->opts->cpu_name && *L->opts->cpu_name) {
        bool want_basic = false;
        if (!el_h10_cpu_name_is_basic(L->opts->cpu_name, &want_basic)) {
            el_err(L, "hitac10: unknown CPU '%s' (use ext or basic)", L->opts->cpu_name);
            return false;
        }
        if (want_basic != cpu_basic) {
            el_err(L, "hitac10: --cpu=%s conflicts with object CPU mode (%s)",
                   L->opts->cpu_name, cpu_basic ? "basic" : "ext");
            return false;
        }
    }

    /* 1. Scan executable sections for Page-0 runtime vector calls (BAL ,I 0x0047..0x005A) */
    uint32_t rt_vec_mask = 0u;
    for (int oi = 0; oi < L->nobjs; oi++) {
        sgcc_elf_obj_t *o = L->objs[oi];
        if (!o) continue;
        for (int si = 0; si < o->nsec; si++) {
            if (!(o->secs[si].flags & 4u) || o->secs[si].type != 1u || !o->secs[si].data) continue;
            const uint8_t *p = o->secs[si].data;
            uint32_t sz = o->secs[si].size;
            for (uint32_t off = 0; off + 1u < sz; off += 2u) {
                uint16_t w = (uint16_t)(((uint16_t)p[off] << 8) | p[off + 1u]);
                /* Skip 1-word inline data operand after 2-word Page-0 helpers */
                if ((w >= 0x4C34u && w <= 0x4C37u) || (w >= 0x4C5Bu && w <= 0x4C65u)) {
                    off += 2u;
                    continue;
                }
                if (w >= 0x4C47u && w <= 0x4C5Au) {
                    rt_vec_mask |= (1u << (w - 0x4C47u));
                }
            }
        }
    }

    /* 2. Collect undefined built-in symbols not defined by any user object */
    const char *builtins[32];
    int n_builtins = 0;
    for (int oi = 0; oi < L->nobjs; oi++) {
        sgcc_elf_obj_t *o = L->objs[oi];
        if (!o) continue;
        for (int si = 0; si < o->nsym; si++) {
            const char *nm = o->syms[si].name;
            if (!nm || !*nm || o->syms[si].shndx != 0u || o->syms[si].bind == SGCC_ELFB_LOCAL) continue;
            if (!g_h10_hooks.is_builtin(nm)) continue;
            if (sgcc_elf_defines(L->objs, L->nobjs, nm)) continue;
            bool dup = false;
            for (int k = 0; k < n_builtins; k++) {
                if (strcmp(builtins[k], nm) == 0) { dup = true; break; }
            }
            if (!dup && n_builtins < 32) builtins[n_builtins++] = nm;
        }
    }

    uint16_t *mem = (uint16_t *)calloc(H10_WORDS, sizeof(uint16_t));
    uint8_t *is_code = (uint8_t *)calloc(H10_WORDS, sizeof(uint8_t));
    if (!mem || !is_code) {
        free(mem); free(is_code);
        el_err(L, "hitac10: out of memory");
        return false;
    }

    sgcc_h10_rt_sym_t rt_syms[32];
    int n_rt_syms = 0;
    uint32_t rt_end_word = H10_FIXED_END_WORD;
    uint64_t end64 = H10_FIXED_END_BYTE;

    /* 3. Lay out sections & emit Page 0 + builtins + runtimes */
    if (!L->script) {
        if (!g_h10_hooks.link_support(cpu_basic, rt_vec_mask, builtins, n_builtins,
                                   mem, is_code, &rt_end_word,
                                   rt_syms, 32, &n_rt_syms, L->diag)) {
            free(mem); free(is_code);
            return false;
        }
        uint32_t user_base = rt_end_word * 2u;
        if (!el_layout_default(L, user_base, 0x10000u, 2u, &end64,
                               "hitac10: image exceeds 32K words (64 KB)")) {
            free(mem); free(is_code);
            return false;
        }
    } else {
        if (!el_layout_script(L)) {
            free(mem); free(is_code);
            return false;
        }
        for (int i = 0; i < L->nsec; i++) {
            elink_sec_t *s = &L->secs[i];
            if (!L->chunks[i].placed) continue;
            if ((s->vma & 1u) != 0u) {
                el_err(L, "hitac10: section '%s' VMA 0x%04X must be 2-byte aligned",
                       s->owner ? s->owner : s->orig_name, (unsigned)s->vma);
                free(mem); free(is_code);
                return false;
            }
            if (s->vma < H10_FIXED_END_BYTE) {
                el_err(L, "hitac10: section '%s' at 0x%04X overlaps Page 0 / startup (0x0000..0x%04X)",
                       s->owner ? s->owner : s->orig_name, (unsigned)s->vma,
                       (unsigned)(H10_FIXED_END_BYTE - 1u));
                free(mem); free(is_code);
                return false;
            }
            uint64_t e = (uint64_t)s->vma + s->size;
            if (e > 0x10000u) {
                el_err(L, "hitac10: section '%s' overflows 64 KB address space",
                       s->owner ? s->owner : s->orig_name);
                free(mem); free(is_code);
                return false;
            }
            if (e > end64) end64 = e;
        }
        int nouts0 = 0;
        const sgcc_link_output_t *outs0 = sgcc_link_outputs(L->script, &nouts0);
        for (int i = 0; i < nouts0; i++) {
            if (outs0[i].size == 0u) continue;
            uint64_t oe = (uint64_t)outs0[i].vma + outs0[i].size;
            if (oe > 0x10000u) {
                el_err(L, "hitac10: output section '%s' overflows 64 KB address space",
                       outs0[i].name ? outs0[i].name : "?");
                free(mem); free(is_code);
                return false;
            }
            if (oe > end64) end64 = oe;
        }
        rt_end_word = (uint32_t)((end64 + 1u) >> 1);
        if (!g_h10_hooks.link_support(cpu_basic, rt_vec_mask, builtins, n_builtins,
                                   mem, is_code, &rt_end_word,
                                   rt_syms, 32, &n_rt_syms, L->diag)) {
            free(mem); free(is_code);
            return false;
        }
        if ((uint64_t)rt_end_word * 2u > end64) end64 = (uint64_t)rt_end_word * 2u;
    }

    /* 4. Compute load_end_word, bss_start_word, bss_end_word, and verify stack headroom */
    uint32_t load_end_word = rt_end_word;
    uint32_t bss_min_byte = 0xFFFFFFFFu;
    uint32_t bss_max_byte = 0u;
    for (int i = 0; i < L->nsec; i++) {
        elink_sec_t *s = &L->secs[i];
        if (!L->chunks[i].placed) continue;
        uint32_t e_even = (s->vma + s->size + 1u) & ~1u;
        if (s->is_bss) {
            if (s->size > 0u) {
                if (s->vma < bss_min_byte) bss_min_byte = s->vma;
                if (e_even > bss_max_byte) bss_max_byte = e_even;
            }
        } else {
            uint32_t ew = e_even >> 1;
            if (ew > load_end_word) load_end_word = ew;
        }
    }
    uint32_t max_used_word = (uint32_t)((end64 + 1u) >> 1);
    if (load_end_word > max_used_word) max_used_word = load_end_word;
    if (max_used_word + 64u > H10_WORDS) {
        el_err(L, "hitac10: image + BSS (%u words) leaves < 64 words for stack",
               (unsigned)max_used_word);
        free(mem); free(is_code);
        return false;
    }

    uint16_t bss_start_word = (bss_min_byte != 0xFFFFFFFFu)
                                  ? (uint16_t)(bss_min_byte >> 1)
                                  : (uint16_t)load_end_word;
    uint16_t bss_end_word = (bss_min_byte != 0xFFFFFFFFu)
                                ? (uint16_t)(bss_max_byte >> 1)
                                : bss_start_word;

    /* 5. Collect global symbols, register synthesized built-ins and __bss_start/__bss_end */
    if (!el_collect_globals(L)) {
        free(mem); free(is_code);
        return false;
    }
    for (int i = 0; i < n_rt_syms; i++) {
        if (!el_add_xsym(L, rt_syms[i].name, (uint32_t)rt_syms[i].word_addr * 2u, true, true)) {
            free(mem); free(is_code);
            return false;
        }
    }
    if (!el_find_sym(L->gsyms, L->ngsyms, "__bss_start")) {
        if (!el_add_xsym(L, "__bss_start", (uint32_t)bss_start_word * 2u, false, false)) {
            free(mem); free(is_code);
            return false;
        }
    }
    if (!el_find_sym(L->gsyms, L->ngsyms, "__bss_end")) {
        if (!el_add_xsym(L, "__bss_end", (uint32_t)bss_end_word * 2u, false, false)) {
            free(mem); free(is_code);
            return false;
        }
    }

    /* 6. Resolve entry point (ENTRY(...) or default main) */
    const char *entry_sym = (L->script && sgcc_link_entry(L->script))
                                ? sgcc_link_entry(L->script)
                                : "main";
    uint32_t entry_byte = 0u;
    bool e_code = false, e_func = false, e_abs = false;
    if (!el_lookup_defined(L, entry_sym, &entry_byte, &e_code, &e_func, &e_abs)) {
        el_err(L, "hitac10: entry symbol '%s' is not defined", entry_sym);
        free(mem); free(is_code);
        return false;
    }
    if ((entry_byte & 1u) != 0u || (entry_byte >> 1) >= H10_WORDS) {
        el_err(L, "hitac10: invalid entry address 0x%04X for '%s'",
               (unsigned)entry_byte, entry_sym);
        free(mem); free(is_code);
        return false;
    }
    uint16_t entry_target_word = (uint16_t)(entry_byte >> 1);

    /* 7. Populate boot vector (0x0000..0x0001) and __start (0x0200..0x0219, 26 words) */
    mem[0x0000u] = 0x4401u; is_code[0x0000u] = 1u; /* B ,I X"0001" */
    mem[0x0001u] = (uint16_t)H10_START_WORD;       /* DC X"0200"   */
    {
        uint32_t spc = H10_START_WORD;
        static const uint16_t k_start_tmpl[26] = {
            0x082Bu, /* 00: L   ZP_C_SP_INIT */
            0x3810u, /* 01: ST  ZP_SP        */
            0x3811u, /* 02: ST  ZP_FP        */
            0x4C34u, /* 03: BAL ,I ZP_VEC_IMM16 */
            0x0000u, /* 04: DC  bss_start_word */
            0x3817u, /* 05: ST  ZP_WA        */
            0x4C34u, /* 06: BAL ,I ZP_VEC_IMM16 */
            0x0000u, /* 07: DC  bss_end_word */
            0x1817u, /* 08: S   ZP_WA        */
            0x6862u, /* 09: KNA              */
            0x4215u, /* 0A: B   X"0215" (cur)*/
            0x3818u, /* 0B: ST  ZP_T0        */
            0x0820u, /* 0C: L   ZP_C_0       */
            0x1818u, /* 0D: S   ZP_T0        */
            0x3818u, /* 0E: ST  ZP_T0        */
            0x0820u, /* 0F: L   ZP_C_0       */
            0x3C17u, /* 10: ST  ,I ZP_WA     */
            0x5017u, /* 11: KCT ZP_WA        */
            0x6800u, /* 12: NE               */
            0x5018u, /* 13: KCT ZP_T0        */
            0x420Fu, /* 14: B   X"020F" (cur)*/
            0x4C34u, /* 15: BAL ,I ZP_VEC_IMM16 */
            0x0000u, /* 16: DC  entry_target_word */
            0x381Fu, /* 17: ST  ZP_CALLT     */
            0x4C1Fu, /* 18: BAL ,I ZP_CALLT  */
            0x6F00u  /* 19: HLT              */
        };
        for (uint32_t k = 0; k < 26u; k++) {
            mem[spc + k] = k_start_tmpl[k];
            is_code[spc + k] = (k == 4u || k == 7u || k == 22u) ? 0u : 1u;
        }
        mem[spc + 4u]  = bss_start_word;
        mem[spc + 7u]  = bss_end_word;
        mem[spc + 22u] = entry_target_word;
    }

    /* 8. Apply script output FILL(...) if present, then copy placed non-BSS sections into mem */
    int nouts = 0;
    const sgcc_link_output_t *outs = sgcc_link_outputs(L->script, &nouts);
    for (int i = 0; i < nouts; i++) {
        if (outs[i].fill == 0u || outs[i].size == 0u || outs[i].noload) continue;
        uint16_t fw = (uint16_t)(((uint16_t)outs[i].fill << 8) | outs[i].fill);
        uint32_t w0 = outs[i].vma >> 1;
        uint32_t w1 = (outs[i].vma + outs[i].size + 1u) >> 1;
        for (uint32_t w = w0; w < w1 && w < H10_WORDS; w++) mem[w] = fw;
    }
    for (int i = 0; i < L->nsec; i++) {
        elink_sec_t *s = &L->secs[i];
        if (!L->chunks[i].placed || s->is_bss || s->size == 0u || !s->data) continue;
        uint32_t w0 = s->vma >> 1;
        uint32_t nw = (s->size + 1u) >> 1;
        if (w0 + nw > H10_WORDS) {
            el_err(L, "hitac10: internal section placement overflow");
            free(mem); free(is_code);
            return false;
        }
        for (uint32_t w = 0; w < nw; w++) {
            uint32_t bi = w * 2u;
            uint8_t hi = (bi < s->size) ? s->data[bi] : 0u;
            uint8_t lo = (bi + 1u < s->size) ? s->data[bi + 1u] : 0u;
            mem[w0 + w] = (uint16_t)(((uint16_t)hi << 8) | lo);
            is_code[w0 + w] = s->is_exec ? 1u : 0u;
        }
    }

    /* 9. Apply RELA relocations across all input objects */
    for (int oi = 0; oi < L->nobjs; oi++) {
        sgcc_elf_obj_t *o = L->objs[oi];
        if (!o) continue;
        for (int ri = 0; ri < o->nrel; ri++) {
            int rsec = o->rels[ri].sec;
            if (rsec < 0 || rsec >= o->nsec || !(o->secs[rsec].flags & 2u)) {
                el_err(L, "hitac10: bad relocation target section");
                free(mem); free(is_code);
                return false;
            }
            int li = L->secmap[oi][rsec];
            if (li < 0) {
                el_err(L, "hitac10: relocation target section is not placed");
                free(mem); free(is_code);
                return false;
            }
            elink_sec_t *ts = &L->secs[li];
            uint32_t P = ts->vma + o->rels[ri].off;
            if ((P & 1u) != 0u || (P >> 1) >= H10_WORDS) {
                el_err(L, "hitac10: misaligned or out-of-range relocation at 0x%04X", (unsigned)P);
                free(mem); free(is_code);
                return false;
            }
            uint32_t sval = 0u;
            bool r_code = false, r_func = false;
            const char *en = "?";
            if (!el_resolve_sym(L, oi, o->rels[ri].sym, &sval, &r_code, &r_func, &en)) {
                el_err(L, "hitac10: undefined reference to '%s'", en);
                free(mem); free(is_code);
                return false;
            }
            uint32_t rtype = o->rels[ri].type;
            int64_t val = 0;
            if (rtype == SGCC_ELF_R_H10_WORD16) {
                if ((sval & 1u) != 0u) {
                    el_err(L, "hitac10: odd word relocation target '%s' (0x%04X)", en, (unsigned)sval);
                    free(mem); free(is_code);
                    return false;
                }
                val = (int64_t)(sval >> 1) + (int64_t)o->rels[ri].addend;
            } else if (rtype == SGCC_ELF_R_H10_BYTE16) {
                val = (int64_t)sval + (int64_t)o->rels[ri].addend;
            } else if (rtype == SGCC_ELF_R_H10_AUTO16) {
                if (r_func) {
                    if ((sval & 1u) != 0u) {
                        el_err(L, "hitac10: odd function symbol '%s' (0x%04X)", en, (unsigned)sval);
                        free(mem); free(is_code);
                        return false;
                    }
                    val = (int64_t)(sval >> 1) + (int64_t)o->rels[ri].addend;
                } else {
                    val = (int64_t)sval + (int64_t)o->rels[ri].addend;
                }
            } else {
                el_err(L, "hitac10: unknown relocation type %u", (unsigned)rtype);
                free(mem); free(is_code);
                return false;
            }
            mem[P >> 1] = (uint16_t)(val & 0xFFFF);
            if (ts->is_exec) is_code[P >> 1] = 0u; /* inline data word */
        }
    }

    /* 10. Write H10X executable (10-byte header + big-endian words) */
    uint16_t cnt = (uint16_t)load_end_word;
    size_t tot = 10u + (size_t)cnt * 2u;
    uint8_t *buf = (uint8_t *)malloc(tot);
    if (!buf) {
        free(mem); free(is_code);
        el_err(L, "hitac10: out of memory");
        return false;
    }
    buf[0] = 'H'; buf[1] = '1'; buf[2] = '0'; buf[3] = 1u;
    buf[4] = 0u;  buf[5] = 0u;
    buf[6] = (uint8_t)(H10_START_WORD >> 8);
    buf[7] = (uint8_t)(H10_START_WORD & 0xFFu);
    buf[8] = (uint8_t)(cnt >> 8);
    buf[9] = (uint8_t)(cnt & 0xFFu);
    for (uint32_t i = 0; i < cnt; i++) {
        buf[10u + i * 2u]      = (uint8_t)(mem[i] >> 8);
        buf[10u + i * 2u + 1u] = (uint8_t)(mem[i] & 0xFFu);
    }

    bool ok = true;
    FILE *fp = fopen(out_path, "wb");
    if (!fp) {
        el_err(L, "hitac10: cannot open '%s' for writing", out_path);
        ok = false;
    } else {
        if (fwrite(buf, 1, tot, fp) != tot) {
            el_err(L, "hitac10: write failed for '%s'", out_path);
            ok = false;
        }
        fclose(fp);
    }
    free(buf);

    if (ok && L->opts && L->opts->map_path) {
        ok = el_write_map(L, L->opts->map_path, "hitac10",
                          max_used_word * 2u, (uint32_t)tot, H10_START_WORD * 2u);
    }
    if (ok && L->opts && L->opts->disasm_out) {
        ok = el_h10_write_disasm_img(L->opts->disasm_out, mem, is_code,
                                     cnt, (uint16_t)H10_START_WORD, L);
    }
    free(mem);
    free(is_code);
    return ok;
}

static sgcc_i386_rt_hook_fn g_i386_rt_hook = NULL;
void sgcc_i386_register_rt_hook(sgcc_i386_rt_hook_fn fn) { g_i386_rt_hook = fn; }
static sgcc_x86_64_rt_hook_fn g_x86_64_rt_hook = NULL;
void sgcc_x86_64_register_rt_hook(sgcc_x86_64_rt_hook_fn fn) { g_x86_64_rt_hook = fn; }
static sgcc_m6809_rt_hook_fn g_m6809_rt_hook = NULL;
void sgcc_m6809_register_rt_hook(sgcc_m6809_rt_hook_fn fn) { g_m6809_rt_hook = fn; }
static sgcc_vax_rt_hook_fn g_vax_rt_hook = NULL;
void sgcc_vax_register_rt_hook(sgcc_vax_rt_hook_fn fn) { g_vax_rt_hook = fn; }

static uint32_t rd32le(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static void wr32le_i386(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

// ---- i386 32-bit ELF32 / flat オブジェクトリンク ----
static bool el_link_i386(elink_ctx_t *L, const char *out_path) {
    const bool is_flat = (L->script != NULL) ||
                         (L->opts && L->opts->fmt_name && strcmp(L->opts->fmt_name, "flat") == 0);
    const uint32_t base_vma = is_flat ? 0u : 0x08048000u;
    const uint32_t hdr_end = is_flat ? 0u : 0x80u;

    uint32_t rx_filesz = 0, data_file_off = 0, data_vma = 0, rw_filesz = 0, rw_memsz = 0;
    uint32_t min_vma = 0xFFFFFFFFu, max_file_vma = 0, max_mem_vma = 0;

    if (L->script) {
        if (!el_layout_script(L)) return false;
        for (int i = 0; i < L->nsec; i++) {
            const elink_sec_t *s = &L->secs[i];
            if (!L->chunks[i].placed) continue;
            if (!s->is_bss && s->size > 0) {
                if (s->vma < min_vma) min_vma = s->vma;
                if (s->vma + s->size > max_file_vma) max_file_vma = s->vma + s->size;
            }
            if (s->vma + s->size > max_mem_vma) max_mem_vma = s->vma + s->size;
        }
        if (min_vma == 0xFFFFFFFFu) min_vma = 0;
    } else if (is_flat) {
        uint64_t cur_at = 0;
        if (!el_layout_default(L, 0u, 0x40000000u, 4, &cur_at, "i386: flat image too large"))
            return false;
        min_vma = 0;
        for (int i = 0; i < L->nsec; i++) {
            const elink_sec_t *s = &L->secs[i];
            if (!L->chunks[i].placed) continue;
            if (!s->is_bss && s->vma + s->size > max_file_vma) max_file_vma = s->vma + s->size;
            if (s->vma + s->size > max_mem_vma) max_mem_vma = s->vma + s->size;
        }
    } else {
        // ELF32 two-segment layout: RX (.text/.rodata) then page-aligned RW (.data/.bss)
        uint32_t cur = base_vma + hdr_end;
        // Pass 1: code (.text*)
        for (int i = 0; i < L->nsec; i++) {
            elink_sec_t *s = &L->secs[i];
            if (s->is_bss || !s->is_exec) continue;
            uint32_t al = s->align > 4u ? s->align : 4u;
            cur = (cur + al - 1u) & ~(al - 1u);
            s->vma = s->lma = cur;
            L->chunks[i].placed = true;
            L->chunks[i].vma = L->chunks[i].lma = cur;
            cur += s->size;
        }
        // Pass 2: rodata (non-code, non-bss, non-writable: .rodata*)
        for (int i = 0; i < L->nsec; i++) {
            elink_sec_t *s = &L->secs[i];
            if (L->chunks[i].placed || s->is_bss || s->is_exec || s->is_write) continue;
            uint32_t al = s->align > 8u ? s->align : 8u;
            cur = (cur + al - 1u) & ~(al - 1u);
            s->vma = s->lma = cur;
            L->chunks[i].placed = true;
            L->chunks[i].vma = L->chunks[i].lma = cur;
            cur += s->size;
        }
        rx_filesz = cur - base_vma;
        data_file_off = (rx_filesz + 0xFFFu) & ~0xFFFu;
        data_vma = base_vma + data_file_off;
        cur = data_vma;
        // Pass 3: .data (non-bss remaining)
        for (int i = 0; i < L->nsec; i++) {
            elink_sec_t *s = &L->secs[i];
            if (L->chunks[i].placed || s->is_bss) continue;
            uint32_t al = s->align > 4u ? s->align : 4u;
            cur = (cur + al - 1u) & ~(al - 1u);
            s->vma = s->lma = cur;
            L->chunks[i].placed = true;
            L->chunks[i].vma = L->chunks[i].lma = cur;
            cur += s->size;
        }
        rw_filesz = cur - data_vma;
        // Pass 4: .bss
        for (int i = 0; i < L->nsec; i++) {
            elink_sec_t *s = &L->secs[i];
            if (L->chunks[i].placed || !s->is_bss) continue;
            uint32_t al = s->align > 4u ? s->align : 4u;
            cur = (cur + al - 1u) & ~(al - 1u);
            s->vma = s->lma = cur;
            L->chunks[i].placed = true;
            L->chunks[i].vma = L->chunks[i].lma = cur;
            cur += s->size;
        }
        rw_memsz = cur - data_vma;
        min_vma = base_vma;
        max_file_vma = (rw_filesz > 0 || rw_memsz > 0) ? (data_vma + rw_filesz) : (base_vma + rx_filesz);
        max_mem_vma = (rw_memsz > 0) ? (data_vma + rw_memsz) : (base_vma + rx_filesz);
    }

    if (!el_collect_globals(L)) return false;

    uint32_t entry_vma = is_flat ? min_vma : (base_vma + hdr_end);
    const elink_sym_t *es = el_find_sym(L->gsyms, L->ngsyms, "_start");
    if (!es || !es->defined) es = el_find_sym(L->gsyms, L->ngsyms, "main");
    if (es && es->defined) entry_vma = es->value;

    uint32_t file_len = (max_file_vma > min_vma) ? (max_file_vma - min_vma) : 1u;
    uint8_t *buf = (uint8_t *)calloc(1, file_len);
    if (!buf) { el_err(L, "i386: out of memory"); return false; }

    for (int i = 0; i < L->nsec; i++) {
        const elink_sec_t *s = &L->secs[i];
        if (!L->chunks[i].placed || s->is_bss || s->size == 0 || !s->data) continue;
        if (s->vma < min_vma || s->vma + s->size > min_vma + file_len) {
            el_err(L, "i386: internal section placement error");
            free(buf); return false;
        }
        memcpy(buf + (s->vma - min_vma), s->data, s->size);
    }

    // Apply R_386_32 (1) and R_386_PC32 (2) relocations
    for (int oi = 0; oi < L->nobjs; oi++) {
        sgcc_elf_obj_t *o = L->objs[oi];
        if (!o) continue;
        for (int ri = 0; ri < o->nrel; ri++) {
            int rsec = o->rels[ri].sec;
            if (rsec < 0 || rsec >= o->nsec) {
                el_err(L, "i386: bad relocation section");
                free(buf); return false;
            }
            int li = L->secmap[oi][rsec];
            if (li < 0 || !L->chunks[li].placed) continue;
            const elink_sec_t *ts = &L->secs[li];
            uint32_t P = ts->vma + o->rels[ri].off;
            uint32_t type = o->rels[ri].type;
            uint32_t sval = 0;
            bool is_code = false, is_func = false;
            const char *en = "?";
            if (!el_resolve_sym(L, oi, o->rels[ri].sym, &sval, &is_code, &is_func, &en)) {
                el_err(L, "i386: undefined reference to '%s'", en);
                free(buf); return false;
            }
            if (P < min_vma || P + 4u > min_vma + file_len) {
                el_err(L, "i386: relocation out of range");
                free(buf); return false;
            }
            uint8_t *p = buf + (P - min_vma);
            if (type == 1u) { // R_386_32: S + A
                wr32le_i386(p, (uint32_t)((int64_t)sval + (int64_t)o->rels[ri].addend));
            } else if (type == 2u) { // R_386_PC32: S + A - P
                wr32le_i386(p, (uint32_t)((int64_t)sval + (int64_t)o->rels[ri].addend - (int64_t)P));
            } else {
                el_err(L, "i386: unsupported relocation type %u", (unsigned)type);
                free(buf); return false;
            }
        }
    }

    if (!is_flat) {
        // Fill ELF32 Header + Program Headers at buf[0..115]
        buf[0] = 0x7F; buf[1] = 'E'; buf[2] = 'L'; buf[3] = 'F';
        buf[4] = 1; buf[5] = 1; buf[6] = 1; buf[7] = 0;
        wr16le_at(buf + 16, 2);        // ET_EXEC
        wr16le_at(buf + 18, 3);        // EM_386
        wr32le_i386(buf + 20, 1);
        wr32le_i386(buf + 24, entry_vma);
        wr32le_i386(buf + 28, 52);
        wr16le_at(buf + 40, 52);
        wr16le_at(buf + 42, 32);
        wr16le_at(buf + 44, (rw_memsz > 0 || rw_filesz > 0) ? 2 : 1);
        wr16le_at(buf + 46, 40);
        // Phdr 0 (RX)
        uint8_t *ph0 = buf + 52;
        wr32le_i386(ph0 + 0, 1);
        wr32le_i386(ph0 + 4, 0);
        wr32le_i386(ph0 + 8, base_vma);
        wr32le_i386(ph0 + 12, base_vma);
        wr32le_i386(ph0 + 16, rx_filesz);
        wr32le_i386(ph0 + 20, rx_filesz);
        wr32le_i386(ph0 + 24, 5);
        wr32le_i386(ph0 + 28, 0x1000u);
        if (rw_memsz > 0 || rw_filesz > 0) {
            uint8_t *ph1 = buf + 84;
            wr32le_i386(ph1 + 0, 1);
            wr32le_i386(ph1 + 4, data_file_off);
            wr32le_i386(ph1 + 8, data_vma);
            wr32le_i386(ph1 + 12, data_vma);
            wr32le_i386(ph1 + 16, rw_filesz);
            wr32le_i386(ph1 + 20, rw_memsz);
            wr32le_i386(ph1 + 24, 6);
            wr32le_i386(ph1 + 28, 0x1000u);
        }
    }

    bool ok = true;
    FILE *fp = fopen(out_path, "wb");
    if (!fp) {
        el_err(L, "i386: cannot open '%s' for writing", out_path);
        ok = false;
    } else {
        if (fwrite(buf, 1, file_len, fp) != file_len) {
            el_err(L, "i386: write failed for '%s'", out_path);
            ok = false;
        }
        fclose(fp);
#if !defined(_WIN32) && !defined(SGCC_BUILD_SGX)
        if (ok && !is_flat) (void)chmod(out_path, 0755);
#endif
    }
    if (ok && L->opts && L->opts->map_path) {
        ok = el_write_map(L, L->opts->map_path, "i386", max_mem_vma, file_len, entry_vma);
    }
    if (ok && L->opts && L->opts->disasm_out) {
        // 先頭は合成したスタートアップのことがあるので、種別は最後の（利用者の）オブジェクトから取る
        ok = el_write_linked_disasm(L, L->opts->disasm_out, "i386",
                                    el_i386_fdis_cpu(SGCC_ELF_I386_CPU(L->objs[L->nobjs - 1]->flags)),
                                    buf, min_vma, file_len, entry_vma);
    }
    free(buf);
    return ok;
}

static void wr64le_x64(uint8_t *p, uint64_t v) {
    wr32le_i386(p, (uint32_t)v);
    wr32le_i386(p + 4, (uint32_t)(v >> 32));
}

// ---- x86-64（ELF64、静的リンク） ----
// 番地 0x400000 から、命令と定数の区画（読み・実行）と、変数の区画（読み・書き）の 2 つに置く。
// gcc の .o が使う GOT 経由の参照には、変数の後ろに表を作って応じる
static bool el_link_x86_64(elink_ctx_t *L, const char *out_path) {
    const uint32_t base = 0x400000u, hdr = 0x100u;
    if (L->script || (L->opts && L->opts->fmt_name && strcmp(L->opts->fmt_name, "flat") == 0)) {
        el_err(L, "x86-64: linker scripts and --fmt=flat are not supported");
        return false;
    }
    uint32_t ngot = 0;
    for (int oi = 0; oi < L->nobjs; oi++)
        for (int ri = 0; L->objs[oi] && ri < L->objs[oi]->nrel; ri++) {
            const uint32_t t = L->objs[oi]->rels[ri].type;
            if (t == 9u || t == 41u || t == 42u) ngot++;
        }
    uint64_t cur = (uint64_t)base + hdr;
    uint32_t rx_end = 0, data_vma = 0, data_end = 0, got_vma = 0;
    // 0 = 命令、1 = 定数、2 = 変数、3 = 0 で始まる変数
    for (int pass = 0; pass < 4; pass++) {
        if (pass == 2) {
            rx_end = (uint32_t)cur;
            cur = (cur + 0xFFFu) & ~(uint64_t)0xFFFu;
            data_vma = (uint32_t)cur;
        } else if (pass == 3) {
            cur = (cur + 7u) & ~(uint64_t)7u;
            got_vma = (uint32_t)cur;
            cur += (uint64_t)ngot * 8u;
            data_end = (uint32_t)cur;
        }
        for (int i = 0; i < L->nsec; i++) {
            const elink_sec_t *s = &L->secs[i];
            const int kind = s->is_bss ? 3 : s->is_exec ? 0 : s->is_write ? 2 : 1;
            if (kind != pass) continue;
            if (!el_place_at(L, i, &cur, 0x7FFF0000u, 1, "x86-64: the image is too large")) return false;
        }
    }
    const uint32_t mem_end = (uint32_t)cur;
    if (!el_collect_globals(L)) return false;
    const elink_sym_t *es = el_find_sym(L->gsyms, L->ngsyms, "_start");
    if (!es || !es->defined) { el_err(L, "x86-64: no entry point (_start or main)"); return false; }
    const uint32_t entry = es->value, file_len = data_end - base;
    uint8_t *buf = (uint8_t *)calloc(1, file_len);
    if (!buf) { el_err(L, "x86-64: out of memory"); return false; }
    bool ok = true;
    for (int i = 0; i < L->nsec; i++) {
        const elink_sec_t *s = &L->secs[i];
        if (!s->is_bss && s->size > 0 && s->data) memcpy(buf + (s->vma - base), s->data, s->size);
    }
    uint32_t used = 0;
    for (int oi = 0; ok && oi < L->nobjs; oi++) {
        const sgcc_elf_obj_t *o = L->objs[oi];
        for (int ri = 0; ok && o && ri < o->nrel; ri++) {
            const __typeof__(o->rels[0]) *r = &o->rels[ri];
            const int li = L->secmap[oi][r->sec];
            if (li < 0) continue; // デバッグ情報など、置かない区画
            const elink_sec_t *ts = &L->secs[li];
            const uint32_t width = ((r->type == 1u || r->type == 24u) ? 8u : 4u);
            if (r->type == 0u) continue;
            if (ts->is_bss || r->off > ts->size || ts->size - r->off < width) {
                el_err(L, "x86-64: relocation out of range");
                ok = false;
                break;
            }
            uint32_t sv = 0;
            bool is_code = false, is_func = false;
            const char *en = "?";
            if (!el_resolve_sym(L, oi, r->sym, &sv, &is_code, &is_func, &en)) {
                if (o->syms[r->sym].bind != SGCC_ELFB_WEAK || o->syms[r->sym].shndx != 0) {
                    el_err(L, "x86-64: undefined reference to '%s'", en);
                    ok = false;
                    break;
                }
                sv = 0; // 定義のない弱いシンボルは 0
            }
            const uint32_t P = ts->vma + r->off;
            uint8_t *p = buf + (P - base);
            int64_t v = (int64_t)sv + r->addend;
            switch (r->type) {
            case 1:  // R_X86_64_64
                wr64le_x64(p, (uint64_t)v);
                break;
            case 24: // R_X86_64_PC64
                wr64le_x64(p, (uint64_t)(v - (int64_t)P));
                break;
            case 9: case 41: case 42: { // GOTPCREL / GOTPCRELX / REX_GOTPCRELX
                uint32_t k = 0;
                uint8_t *got = buf + (got_vma - base);
                while (k < used && se_rd32e(got + k * 8u, false) != sv) k++;
                if (k == used) wr64le_x64(got + 8u * used++, sv);
                wr32le_i386(p, (uint32_t)((int64_t)got_vma + (int64_t)k * 8 + r->addend - (int64_t)P));
                break;
            }
            case 2: case 4: // R_X86_64_PC32 / PLT32
                v -= (int64_t)P;
                // fall through
            case 11: // R_X86_64_32S
            case 10: // R_X86_64_32
                if ((r->type == 10u) ? (v < 0 || v > 0xFFFFFFFFll) : (v < INT32_MIN || v > INT32_MAX)) {
                    el_err(L, "x86-64: relocation for '%s' does not fit in 32 bits", en);
                    ok = false;
                    break;
                }
                wr32le_i386(p, (uint32_t)v);
                break;
            default:
                el_err(L, "x86-64: unsupported relocation type %u", (unsigned)r->type);
                ok = false;
                break;
            }
        }
    }
    static const uint8_t id[24] = {0x7F, 'E', 'L', 'F', 2, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 62, 0, 1};
    memcpy(buf, id, sizeof id);
    wr64le_x64(buf + 24, entry);
    wr64le_x64(buf + 32, 64); // e_phoff
    wr16le_at(buf + 52, 64);
    wr16le_at(buf + 54, 56);
    wr16le_at(buf + 56, 3);
    wr16le_at(buf + 58, 64);
    const struct { uint32_t type, flags, off, vma, fsz, msz, align; } ph[3] = {
        {1, 5, 0, base, rx_end - base, rx_end - base, 0x1000u},
        {1, 6, data_vma - base, data_vma, data_end - data_vma, mem_end - data_vma, 0x1000u},
        {0x6474E551u, 6, 0, 0, 0, 0, 16}, // PT_GNU_STACK: スタックは実行しない
    };
    for (int i = 0; i < 3; i++) {
        uint8_t *q = buf + 64 + i * 56;
        wr32le_i386(q, ph[i].type);
        wr32le_i386(q + 4, ph[i].flags);
        wr64le_x64(q + 8, ph[i].off);
        wr64le_x64(q + 16, ph[i].vma);
        wr64le_x64(q + 24, ph[i].vma);
        wr64le_x64(q + 32, ph[i].fsz);
        wr64le_x64(q + 40, ph[i].msz);
        wr64le_x64(q + 48, ph[i].align);
    }
    if (ok) {
        FILE *fp = fopen(out_path, "wb");
        if (!fp) {
            el_err(L, "x86-64: cannot open '%s' for writing", out_path);
            ok = false;
        } else {
            if (fwrite(buf, 1, file_len, fp) != file_len) {
                el_err(L, "x86-64: write failed for '%s'", out_path);
                ok = false;
            }
            fclose(fp);
#if !defined(_WIN32) && !defined(SGCC_BUILD_SGX)
            if (ok) (void)chmod(out_path, 0755);
#endif
        }
    }
    if (ok && L->opts && L->opts->map_path)
        ok = el_write_map(L, L->opts->map_path, "x86-64", mem_end - base, file_len, entry);
    if (ok && L->opts && L->opts->disasm_out)
        ok = el_write_linked_disasm(L, L->opts->disasm_out, "x86-64", FDIS_X86_64, buf, base, file_len, entry);
    free(buf);
    return ok;
}

// ---- 6809（フラットイメージと OS-9/6809 のモジュール）----
enum { EL_M09_DATA = 0x10000 }; // OS-9 のデータ領域の番地は、コード側と見分けるためにここから数える

// スクリプトの記号の値を決める。SECTIONS があれば配置もする
static bool el_m09_script(elink_ctx_t *L, bool sections) {
    if (!L->script) return true;
    return sections ? el_layout_script(L) : sgcc_link_layout(L->script, NULL, 0, L->diag);
}
static uint32_t el_m09_param(elink_ctx_t *L, const char *name, uint32_t def) { // スクリプトで変えられる値
    uint32_t v = def;
    if (L->script) (void)sgcc_link_symbol(L->script, name, &v);
    return v;
}
static bool el_m09_entry(elink_ctx_t *L, uint32_t *entry) {
    const char *const en = sgcc_link_entry(L->script);
    if (el_find_sym_value(L, (en && *en) ? en : "_start", entry, -1)) return true;
    el_err(L, "6809: entry point '%s' is not defined", (en && *en) ? en : "_start");
    return false;
}
static bool el_m09_write(elink_ctx_t *L, const char *out_path, const uint8_t *buf, uint32_t n) {
    FILE *const fp = fopen(out_path, "wb");
    if (!fp) { el_err(L, "6809: cannot open output file for writing"); return false; }
    const bool ok = fwrite(buf, 1, n, fp) == n;
    if (fclose(fp) != 0 || !ok) { el_err(L, "6809: cannot write output file"); return false; }
    return true;
}
// 1 つの再配置の置き場と、指す先の番地を求める
static bool el_m09_rel(elink_ctx_t *L, int oi, int ri, uint32_t *P, int64_t *to, int *sec, const char **nm) {
    const sgcc_elf_obj_t *const o = L->objs[oi];
    const __typeof__(o->rels[0]) *const r = &o->rels[ri];
    if (r->sec < 0 || r->sec >= o->nsec || L->secmap[oi][r->sec] < 0 || L->secs[L->secmap[oi][r->sec]].is_bss) {
        el_err(L, "6809: bad relocation target section");
        return false;
    }
    *sec = L->secmap[oi][r->sec];
    const uint32_t w = (r->type == SGCC_ELF_R_M09_OSREF) ? 3u : 2u;
    if ((uint64_t)r->off + w > L->secs[*sec].size) { el_err(L, "6809: relocation out of range"); return false; }
    *P = L->secs[*sec].vma + r->off;
    uint32_t v = 0;
    bool ic = false, ifn = false;
    if (!el_resolve_sym(L, oi, r->sym, &v, &ic, &ifn, nm)) { el_err(L, "6809: undefined reference to '%s'", *nm); return false; }
    *to = (int64_t)v + r->addend;
    return true;
}

static bool el_m09_flat(elink_ctx_t *L, const char *out_path) {
    const bool script = L->script && L->script->nsec > 0;
    uint64_t end = 0;
    if (!el_m09_script(L, script)) return false;
    const uint32_t stack_top = el_m09_param(L, "__stack_top", 0xDF00u), io = el_m09_param(L, "__io_base", 0xE000u);
    if (!script && !el_layout_default(L, 0x10u, 0x10000u, 1, &end, "6809: the image does not fit in 64 KB")) return false;
    uint32_t lo = 0x10000u, hi = 0, blo = 0x10000u, bhi = 0;
    for (int i = 0; i < L->nsec; i++) {
        const elink_sec_t *const s = &L->secs[i];
        if (!L->chunks[i].placed || s->size == 0) continue;
        const uint64_t e = (uint64_t)s->vma + s->size;
        if (e > 0x10000u) { el_err(L, "6809: section '%s' is outside the 64 KB address space", s->owner ? s->owner : s->orig_name); return false; }
        if (s->is_bss) {
            if (s->vma < blo) blo = s->vma;
            if (e > bhi) bhi = (uint32_t)e;
        } else {
            if (L->chunks[i].noload || L->chunks[i].lma != s->vma) { el_err(L, "6809: section '%s' needs VMA == LMA", s->owner ? s->owner : s->orig_name); return false; }
            if (s->vma < lo) lo = s->vma;
            if (e > hi) hi = (uint32_t)e;
        }
    }
    if (hi == 0) { el_err(L, "6809: nothing to link"); return false; }
    if (bhi == 0) blo = bhi = hi;
    for (int i = 0; i < L->nsec; i++) {
        const elink_sec_t *const s = &L->secs[i];
        if (L->chunks[i].placed && !s->is_bss && s->size && s->vma < bhi && s->vma + s->size > blo) {
            el_err(L, "6809: .bss range overlaps loaded section '%s'", s->owner ? s->owner : s->orig_name);
            return false;
        }
    }
    // 既定の配置では、像と変数のあとにスタックが要る
    if (!script && (bhi > hi ? bhi : hi) + 256u > stack_top) {
        el_err(L, "6809: the program is too large: it ends at $%04X but the stack starts at $%04X",
               (unsigned)(bhi > hi ? bhi : hi), (unsigned)stack_top);
        return false;
    }
    if (!el_collect_globals(L) || !el_add_xsym(L, "__bss_start", blo, false, false) || !el_add_xsym(L, "__bss_end", bhi, false, false) ||
        !el_add_xsym(L, "__stack_top", stack_top, false, false) || !el_add_xsym(L, "__io_base", io, false, false)) return false;
    uint32_t entry = 0;
    if (!el_m09_entry(L, &entry)) return false;
    const bool head = lo >= 0x10u && (!script || lo == 0x10u); // 先頭の 16 バイトは sgcc の目印つきの入口
    const uint32_t base = head ? 0u : lo;
    uint8_t *const mem = (uint8_t *)calloc(1, 0x10000u);
    if (!mem) { el_err(L, "6809: out of memory"); return false; }
    int no = 0;
    const sgcc_link_output_t *const outs = sgcc_link_outputs(L->script, &no);
    for (int i = 0; i < no; i++)
        if (outs[i].fill && outs[i].size && !outs[i].noload && (uint64_t)outs[i].vma + outs[i].size <= 0x10000u)
            memset(mem + outs[i].vma, outs[i].fill, outs[i].size);
    for (int i = 0; i < L->nsec; i++) {
        const elink_sec_t *const s = &L->secs[i];
        if (L->chunks[i].placed && !s->is_bss && s->size && s->data) memcpy(mem + s->vma, s->data, s->size);
    }
    bool ok = true;
    for (int oi = 0; ok && oi < L->nobjs; oi++)
        for (int ri = 0; ok && L->objs[oi] && ri < L->objs[oi]->nrel; ri++) {
            uint32_t P = 0;
            int64_t to = 0;
            int sec = 0;
            const char *nm = "?";
            ok = el_m09_rel(L, oi, ri, &P, &to, &sec, &nm);
            if (!ok) break;
            const uint32_t t = L->objs[oi]->rels[ri].type;
            if (t == SGCC_ELF_R_M09_16) wr16be_at(mem + P, (uint16_t)to);
            else if (t == SGCC_ELF_R_M09_PC16) wr16be_at(mem + P, (uint16_t)(to - (int64_t)P - 2));
            else { el_err(L, "6809: unknown relocation type %u", (unsigned)t); ok = false; }
        }
    if (head) { // LBRA entry / "SG6809" / 版
        mem[0] = 0x16;
        wr16be_at(mem + 1, (uint16_t)(entry - 3u));
        memcpy(mem + 3, "SG6809", 6);
        mem[9] = 1;
    }
    ok = ok && el_m09_write(L, out_path, mem + base, hi - base) &&
         el_write_map(L, L->opts ? L->opts->map_path : NULL, "6809", (bhi > hi ? bhi : hi) - base, hi - base, entry) &&
         el_write_linked_disasm(L, L->opts ? L->opts->disasm_out : NULL, "6809", FDIS_6809, mem, 0, 0x10000u, entry);
    free(mem);
    return ok;
}

static bool el_m09_os9(elink_ctx_t *L, const char *out_path) {
    if (L->script && L->script->nsec > 0) {
        el_err(L, "6809: SECTIONS is only available for flat images (an OS-9 module may only set symbols such as __stack_size)");
        return false;
    }
    if (!el_m09_script(L, false)) return false;
    const uint32_t stack = el_m09_param(L, "__stack_size", 2048u);
    // 名前は出力の名前から（英字で始まり、英数字と _ .）
    char nm[32];
    unsigned n = 0;
    const char *const app = (L->opts && L->opts->app_name) ? L->opts->app_name : "prog";
    for (unsigned i = 0; app[i] && app[i] != '.' && n < sizeof nm - 2u; i++) {
        const char ch = app[i];
        const bool al = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
        if (n == 0 && !al) nm[n++] = 'p';
        nm[n++] = (al || (ch >= '0' && ch <= '9')) ? ch : '_';
    }
    if (n == 0) nm[n++] = 'p';
    // モジュール: 頭 13・名前・コード・定数・__m09_init の表・CRC。データ: 初期値あり、0 の順
    uint64_t at = 13u + n, da = EL_M09_DATA;
    uint32_t data_end = EL_M09_DATA;
    for (int pass = 0; pass < 4; pass++) {
        for (int i = 0; i < L->nsec; i++) {
            const elink_sec_t *const s = &L->secs[i];
            const int k = s->is_bss ? 3 : s->is_exec ? 0 : s->is_write ? 2 : 1;
            if (k != pass) continue;
            if (!el_place_at(L, i, pass < 2 ? &at : &da, pass < 2 ? 0x10000u : 0x20000u, 1,
                             pass < 2 ? "6809: the OS-9 module is over 64 KB" : "6809: the OS-9 data area is over 64 KB")) return false;
        }
        if (pass == 2) data_end = (uint32_t)da;
    }
    const uint32_t init = (uint32_t)at, bss_end = (uint32_t)da, ndata = data_end - EL_M09_DATA;
    if (!el_collect_globals(L) || !el_add_xsym(L, "__bss_start", data_end, false, false) || !el_add_xsym(L, "__bss_end", bss_end, false, false) ||
        !el_add_xsym(L, "__m09_init", init, true, false)) return false;
    uint32_t entry = 0;
    if (!el_m09_entry(L, &entry)) return false;
    uint8_t *const mod = (uint8_t *)calloc(1, 0x20000u), *const dat = (uint8_t *)calloc(1, 0x10000u + 1u);
    uint32_t *fix = NULL;
    int nfix = 0, capfix = 0, nd = 0;
    bool ok = mod && dat;
    if (!ok) el_err(L, "6809: out of memory");
    for (int i = 0; ok && i < L->nsec; i++) {
        const elink_sec_t *const s = &L->secs[i];
        if (s->is_bss || !s->size || !s->data) continue;
        memcpy(s->vma >= EL_M09_DATA ? dat + (s->vma - EL_M09_DATA) : mod + s->vma, s->data, s->size);
    }
    for (int oi = 0; ok && oi < L->nobjs; oi++)
        for (int ri = 0; ok && L->objs[oi] && ri < L->objs[oi]->nrel; ri++) {
            uint32_t P = 0;
            int64_t to = 0;
            int sec = 0;
            const char *sn = "?";
            ok = el_m09_rel(L, oi, ri, &P, &to, &sec, &sn);
            if (!ok) break;
            const __typeof__(L->objs[0]->rels[0]) *const r = &L->objs[oi]->rels[ri];
            const bool to_data = to - r->addend >= EL_M09_DATA, in_data = P >= EL_M09_DATA;
            if (r->type == SGCC_ELF_R_M09_16 && in_data) { // 起動のときに、データの先頭か __m09_init の番地を足す
                P -= EL_M09_DATA;
                wr16be_at(dat + P, (uint16_t)(to - (to_data ? EL_M09_DATA : (int64_t)init)));
                if (nfix >= capfix) {
                    capfix = capfix ? capfix * 2 : 64;
                    uint32_t *const nf = (uint32_t *)realloc(fix, (size_t)capfix * sizeof *fix);
                    if (!nf) { el_err(L, "6809: out of memory"); ok = false; break; }
                    fix = nf;
                }
                fix[nfix++] = P | (to_data ? 0u : 0x10000u);
                nd += to_data;
            } else if (r->type == SGCC_ELF_R_M09_PC16 && !in_data && !to_data) {
                wr16be_at(mod + P, (uint16_t)(to - (int64_t)P - 2));
            } else if (r->type == SGCC_ELF_R_M09_OSREF && !in_data) {
                if (to_data) wr16be_at(mod + P + 1u, (uint16_t)(to - EL_M09_DATA));
                else {
                    mod[P] = (uint8_t)((mod[P] & 0x10u) | 0x8Du);
                    wr16be_at(mod + P + 1u, (uint16_t)(to - (int64_t)P - 3));
                }
            } else {
                el_err(L, "6809: reference to '%s' is not position independent in an OS-9 module", sn);
                ok = false;
            }
        }
    uint32_t len = init;
#define M09_W16(v) do { wr16be_at(mod + len, (uint16_t)(v)); len += 2u; } while (0)
    if (ok && (uint64_t)init + 8u + ndata + 2u * (unsigned)nfix + 3u > 0xFFFFu) { el_err(L, "6809: the OS-9 module is over 64 KB"); ok = false; }
    const uint64_t mem = (uint64_t)(bss_end - EL_M09_DATA) + stack;
    if (ok && mem > 0xFF00u) { el_err(L, "6809: the OS-9 data area is over 64 KB"); ok = false; }
    if (ok) {
        M09_W16(ndata);
        memcpy(mod + len, dat, ndata);
        len += ndata;
        M09_W16(bss_end - data_end);
        for (int k = 0; k < 2; k++) {
            M09_W16(k == 0 ? nd : nfix - nd);
            for (int i = 0; i < nfix; i++)
                if ((fix[i] >= 0x10000u) == (k == 1)) M09_W16(fix[i]);
        }
        len += 3u;
        mod[0] = 0x87;
        mod[1] = 0xCD;
        wr16be_at(mod + 2, (uint16_t)len);
        wr16be_at(mod + 4, 13u);
        mod[6] = 0x11; // プログラム・6809 の命令
        mod[7] = 0x81; // 再入可能・版 1
        for (unsigned i = 0; i < 8u; i++) mod[8] ^= mod[i];
        mod[8] = (uint8_t)~mod[8];
        wr16be_at(mod + 9, (uint16_t)entry);
        wr16be_at(mod + 11, (uint16_t)mem);
        memcpy(mod + 13, nm, n);
        mod[13u + n - 1u] |= 0x80u;
        const uint32_t crc = ~el_os9_crc(mod, len - 3u);
        mod[len - 3u] = (uint8_t)(crc >> 16);
        mod[len - 2u] = (uint8_t)(crc >> 8);
        mod[len - 1u] = (uint8_t)crc;
    }
#undef M09_W16
    ok = ok && el_m09_write(L, out_path, mod, len) &&
         el_write_map(L, L->opts ? L->opts->map_path : NULL, "6809-os9", len + (uint32_t)mem, len, entry) &&
         el_write_linked_disasm(L, L->opts ? L->opts->disasm_out : NULL, "6809-os9", FDIS_6809, mod, 0, len, entry);
    free(mod);
    free(dat);
    free(fix);
    return ok;
}
static bool el_link_6809(elink_ctx_t *L, const char *out_path) {
    const bool os9 = strcmp(L->target_name, "6809-os9") == 0;
    for (int i = 0; i < L->nobjs; i++)
        if (L->objs[i] && (L->objs[i]->machine != SGCC_ELF_MACHINE_6809 || ((L->objs[i]->flags & SGCC_ELF_M09_OS9) != 0u) != os9)) {
            el_err(L, "6809: input object has wrong machine/format for target '%s'", L->target_name);
            return false;
        }
    return os9 ? el_m09_os9(L, out_path) : el_m09_flat(L, out_path);
}

// ---- 16 ビット DOS の .EXE（small / compact / medium / large / huge）----
// 節の vma はセグメントの中の位置、lma はセグメント（読み込み先から数えたパラグラフ）
#define XE_SEG_MAX 0xFFF0u
typedef struct {
    elink_ctx_t *L;
    uint8_t *img;
    uint32_t img_len, img_cap;
    uint8_t *rel; // MZ の再配置表（4 バイトずつ）
    uint32_t nrel, rel_cap;
    bool far_code, far_data, huge, medium;
    uint32_t dgroup; // DGROUP のパラグラフ
    int rt;          // 残した実行時の節（-1 は無し）
    uint32_t *thk;   // medium: CSEG0 に置く中継の行き先（節 << 16 | 位置）
    uint32_t nthk, thk_at;
} el_xe_t;
typedef struct {
    uint32_t para, off;
    int sec; // コードの節。ほかは -1
} el_xe_sym_t;

static bool el_xe_room(uint8_t **p, uint32_t *cap, uint32_t need) {
    if (need <= *cap) return true;
    uint32_t nc = *cap ? *cap : 4096u;
    while (nc < need) nc *= 2u;
    uint8_t *const np = (uint8_t *)realloc(*p, nc);
    if (!np) return false;
    memset(np + *cap, 0, nc - *cap);
    *p = np;
    *cap = nc;
    return true;
}
static bool el_xe_sym(const el_xe_t *x, int oi, uint32_t si, el_xe_sym_t *r, const char **en) {
    elink_ctx_t *const L = x->L;
    const sgcc_elf_obj_t *const o = L->objs[oi];
    r->sec = -1;
    *en = "?";
    if (si == 0 || si >= (uint32_t)o->nsym) return false;
    *en = o->syms[si].name ? o->syms[si].name : "?";
    int li = -1;
    uint32_t v = o->syms[si].value;
    const bool local = o->syms[si].bind == SGCC_ELFB_LOCAL;
    const uint16_t sh = o->syms[si].shndx;
    if (local && sh >= 1 && sh < (uint16_t)o->nsec) li = L->secmap[oi][sh];
    // 実行時の関数は、どれかのファイルが自分で定義していればそちらを使う
    if (!local || (li >= 0 && strcmp(L->secs[li].orig_name, SGCC_ELF_X86_RT_SEC) == 0)) {
        const elink_sym_t *const e = el_find_sym(L->gsyms, L->ngsyms, *en);
        if (e && e->defined && e->sec_idx >= 0) {
            li = e->sec_idx;
            v = e->value - L->secs[li].vma;
        } else if (!local) {
            const elink_sym_t *const k = el_find_sym(L->xsyms, L->nxsyms, *en);
            if (!k) return false;
            r->para = k->value >> 16;
            r->off = k->value & 0xFFFFu;
            return true;
        }
    }
    if (li < 0) return false;
    r->para = L->secs[li].lma;
    r->off = L->secs[li].vma + v;
    if (L->secs[li].is_exec) r->sec = li;
    return true;
}
// 節をセグメントへ詰める。入らなければ次のセグメント（split のとき）
static bool el_xe_pack(el_xe_t *x, int i, bool split, uint32_t *base, uint32_t *off, uint32_t *end,
                       const char *what) {
    elink_sec_t *const s = &x->L->secs[i];
    uint32_t at = (*off + 1u) & ~1u;
    if (at + s->size > XE_SEG_MAX && split && at > 0u) {
        *base = *end;
        at = 0;
    }
    if (at + s->size > XE_SEG_MAX && !(x->huge && split && at == 0u)) {
        el_err(x->L, "x86: %s is over 64KB (%lu bytes at '%s')", what, (unsigned long)at + s->size, s->owner);
        return false;
    }
    s->vma = at;
    s->lma = *base;
    *off = at + s->size;
    *end = *base + ((*off + 15u) >> 4);
    if (*off > XE_SEG_MAX) { // 64KB を越える物の後ろには続けない
        *base = *end;
        *off = 0;
    }
    return true;
}
static int el_xe_thunk(el_xe_t *x, const el_xe_sym_t *r, bool add) {
    const uint32_t key = ((uint32_t)r->sec << 16) | (r->off - x->L->secs[r->sec].vma);
    for (uint32_t i = 0; i < x->nthk; i++)
        if (x->thk[i] == key) return (int)i;
    if (!add) return -1;
    uint32_t *const nt = (uint32_t *)realloc(x->thk, (x->nthk + 1u) * sizeof *nt);
    if (!nt) return -1;
    x->thk = nt;
    x->thk[x->nthk] = key;
    return (int)x->nthk++;
}
static bool el_xe_mzrel(el_xe_t *x, uint32_t para, uint32_t off) {
    if (x->nrel >= 0xFFFFu || !el_xe_room(&x->rel, &x->rel_cap, (x->nrel + 1u) * 4u)) {
        el_err(x->L, "x86: too many MZ relocations");
        return false;
    }
    wr16le_at(x->rel + x->nrel * 4u, (uint16_t)(off & 15u));
    wr16le_at(x->rel + x->nrel * 4u + 2u, (uint16_t)(para + (off >> 4)));
    x->nrel++;
    return true;
}
// 全部の再配置をたどる。find のときは medium の中継の要る関数を集めるだけ
static bool el_xe_relocs(el_xe_t *x, bool find) {
    elink_ctx_t *const L = x->L;
    for (int oi = 0; oi < L->nobjs; oi++) {
        sgcc_elf_obj_t *const o = L->objs[oi];
        for (int ri = 0; o && ri < o->nrel; ri++) {
            const int rs = o->rels[ri].sec;
            const int li = (rs >= 0 && rs < o->nsec) ? L->secmap[oi][rs] : -1;
            if (li < 0) { el_err(L, "x86: bad relocation target section"); return false; }
            const elink_sec_t *const ts = &L->secs[li];
            if (strcmp(ts->orig_name, SGCC_ELF_X86_RT_SEC) == 0 && li != x->rt) continue; // 省いた実行時
            const uint32_t type = o->rels[ri].type, at = o->rels[ri].off;
            const int32_t add = o->rels[ri].addend;
            el_xe_sym_t r;
            const char *en;
            if (!el_xe_sym(x, oi, o->rels[ri].sym, &r, &en)) {
                el_err(L, "x86: undefined reference to '%s'", en);
                return false;
            }
            const bool thunk = x->medium && type == 20u && r.sec >= 0 && r.sec != x->rt;
            if (find) {
                if (thunk && el_xe_thunk(x, &r, true) < 0) { el_err(L, "x86: out of memory"); return false; }
                continue;
            }
            const uint32_t need = type == SGCC_ELF_R_X86_LDFAR ? 5u : (type == SGCC_ELF_R_X86_FAR32 ? 4u : 2u);
            if (ts->is_bss || (uint64_t)at + need > ts->size) {
                el_err(L, "x86: internal fixup out of range");
                return false;
            }
            uint8_t *const p = x->img + ts->lma * 16u + ts->vma + at;
            switch (type) {
            case 20u: // R_386_16
                if (thunk) r.off = x->thk_at + 5u * (uint32_t)el_xe_thunk(x, &r, false);
                wr16le_at(p, (uint16_t)(r.off + (uint32_t)add));
                break;
            case 21u: // R_386_PC16
                if (r.para != ts->lma) {
                    el_err(L, "x86: near call to '%s' in another segment", en);
                    return false;
                }
                wr16le_at(p, (uint16_t)(r.off + (uint32_t)add - (ts->vma + at)));
                break;
            case SGCC_ELF_R_X86_SEG16:
                wr16le_at(p, (uint16_t)r.para);
                if (!el_xe_mzrel(x, ts->lma, ts->vma + at)) return false;
                break;
            case SGCC_ELF_R_X86_FAR32:
            case SGCC_ELF_R_X86_LDFAR: {
                const int32_t off = (int32_t)r.off + add;
                if (add != 0 && (x->huge || off < 0 || off > 0xFFFF)) {
                    const uint32_t lin = r.para * 16u + (uint32_t)off;
                    r.para = lin >> 4;
                    r.off = lin & 15u;
                } else {
                    r.off = (uint32_t)off;
                }
                const uint32_t sp = type == SGCC_ELF_R_X86_LDFAR ? 3u : 2u;
                wr16le_at(p, (uint16_t)r.off);
                wr16le_at(p + sp, (uint16_t)r.para);
                if (!el_xe_mzrel(x, ts->lma, ts->vma + at + sp)) return false;
                break;
            }
            default:
                el_err(L, "x86: unknown relocation type %u", (unsigned)type);
                return false;
            }
        }
    }
    return true;
}
static bool el_xe_link(el_xe_t *x, const char *out_path) {
    elink_ctx_t *const L = x->L;
    const unsigned pw = x->far_data ? 4u : 2u;
    int startup = -1, nstart = 0;
    uint32_t base = 0, off = 0, end = 0;
#define XE_RT(i) (strcmp(L->secs[i].orig_name, SGCC_ELF_X86_RT_SEC) == 0)
#define XE_SYM(n, para, o) el_add_xsym(L, (n), ((uint32_t)(para) << 16) | (uint32_t)(o), false, false)
    for (int i = 0; i < L->nsec; i++) {
        if (L->secs[i].is_startup) { startup = i; nstart++; }
        if (x->rt < 0 && XE_RT(i)) x->rt = i;
    }
    if (nstart != 1) {
        el_err(L, "x86: %s", nstart == 0 ? "main() is not defined" : "main() is defined more than once");
        return false;
    }
    // 番地はまだ 0 のまま、名前だけを集めて中継の数を決める
    static const char *const names[] = {"__x86_dgroup", "__x86_cseg0", "__x86_bss_start", "__x86_bss_words", "__x86_ebss",
                                        "__x86_ebss_paras", "__x86_heap_start", "__x86_heap_cur", "__x86_heap_end",
                                        "__bss_end", "stdin", "stdout", "stderr", "errno", "_sgcc_sig_tbl"};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (!XE_SYM(names[i], 0, 0)) return false;
    if (!el_collect_globals(L) || !el_xe_relocs(x, true)) return false;

    // コード: 起動・実行時・中継・残り
    if (!el_xe_pack(x, startup, false, &base, &off, &end, "startup code")) return false;
    if (x->rt >= 0 && !el_xe_pack(x, x->rt, false, &base, &off, &end, "runtime code")) return false;
    x->thk_at = off;
    off += x->nthk * 5u;
    end = (off + 15u) >> 4;
    for (int i = 0; i < L->nsec; i++) {
        if (!L->secs[i].is_exec || i == startup || i == x->rt) continue;
        if (XE_RT(i)) {
            L->secs[i].vma = L->secs[x->rt].vma;
            continue;
        }
        if (!el_xe_pack(x, i, x->far_code, &base, &off, &end, "code segment")) return false;
    }
    // データ: DGROUP の先頭 16 バイトは NULL のために空ける。far の組み込み変数もここ
    x->dgroup = base = end;
    off = 16u;
    const uint32_t biv = off;
    if (x->far_data) off += 82u;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < L->nsec; i++) {
            const elink_sec_t *const s = &L->secs[i];
            if (s->is_exec || s->is_bss || (strcmp(s->orig_name, SGCC_ELF_X86_FP_SEC) == 0) != (pass == 0)) continue;
            if (!el_xe_pack(x, i, pass == 1 && x->far_data, &base, &off, &end, "data segment")) return false;
        }
    }
    if (((off + 15u) >> 4) + base > end) end = base + ((off + 15u) >> 4);
    const uint32_t img_end = end;
    uint32_t sp = 0xFFFEu, ss = x->dgroup, minalloc, bi = biv;
    const uint32_t ebss = end;
    if (x->far_data) {
        base = end;
        off = 0;
    }
    const uint32_t bss0 = (off + 1u) & ~1u;
    for (int i = 0; i < L->nsec; i++)
        if (L->secs[i].is_bss && !el_xe_pack(x, i, x->far_data, &base, &off, &end, "data + bss segment")) return false;
    if (x->far_data) {
        if (end + 0x0900u > 0x9000u) {
            el_err(L, "x86: image + BSS exceeds DOS conventional memory (%lu KB)", (unsigned long)(end / 64u));
            return false;
        }
        ss = end; // .bss の後ろに専用の 32KB
        sp = 0x8000u;
        minalloc = (end + 0x0800u - img_end) + 0x0100u;
        if (!XE_SYM("__x86_heap_start", end + 0x0800u, 0) || !XE_SYM("__x86_ebss", ebss, 0) ||
            !XE_SYM("__x86_ebss_paras", 0, end - ebss) || !XE_SYM("__x86_heap_cur", x->dgroup, biv + 78u) ||
            !XE_SYM("__x86_heap_end", x->dgroup, biv + 80u) || !XE_SYM("__bss_end", x->dgroup, biv + 82u))
            return false;
    } else {
        bi = (off + 1u) & ~1u;
        off = bi + 40u;
        if (off >= 0xF000u) {
            el_err(L, "x86: data + bss is over the 64KB data segment (%lu bytes)", (unsigned long)off);
            return false;
        }
        minalloc = 0x1000u - (img_end - x->dgroup);
        if (!XE_SYM("__x86_bss_start", 0, bss0) || !XE_SYM("__x86_bss_words", 0, (off - bss0) / 2u) ||
            !XE_SYM("__bss_end", x->dgroup, off))
            return false;
    }
    if (!XE_SYM("__x86_dgroup", x->dgroup, 0) || !XE_SYM("stdin", x->dgroup, bi) || !XE_SYM("stdout", x->dgroup, bi + pw) ||
        !XE_SYM("stderr", x->dgroup, bi + 2u * pw) || !XE_SYM("errno", x->dgroup, bi + 3u * pw) ||
        !XE_SYM("_sgcc_sig_tbl", x->dgroup, bi + 3u * pw + 2u))
        return false;
    // 位置が決まったので、記号の表を作り直す
    for (int i = 0; i < L->ngsyms; i++) free(L->gsyms[i].name);
    L->ngsyms = 0;
    if (!el_collect_globals(L)) return false;

    x->img_len = img_end * 16u;
    if (!el_xe_room(&x->img, &x->img_cap, x->img_len)) { el_err(L, "x86: out of memory"); return false; }
    for (int i = 0; i < L->nsec; i++) {
        const elink_sec_t *const s = &L->secs[i];
        if (!s->is_bss && s->data && !(XE_RT(i) && i != x->rt)) memcpy(x->img + s->lma * 16u + s->vma, s->data, s->size);
    }
    for (uint32_t i = 0; i < x->nthk; i++) { // JMP FAR 行き先
        const elink_sec_t *const s = &L->secs[x->thk[i] >> 16];
        const uint32_t at = x->thk_at + 5u * i;
        x->img[at] = 0xEAu;
        wr16le_at(x->img + at + 1u, (uint16_t)(s->vma + (x->thk[i] & 0xFFFFu)));
        wr16le_at(x->img + at + 3u, (uint16_t)s->lma);
        if (!el_xe_mzrel(x, 0, at + 3u)) return false;
    }
    if (!el_xe_relocs(x, false)) return false;
#undef XE_RT
#undef XE_SYM

    const uint32_t hl = (28u + x->nrel * 4u + 15u) & ~15u, total = hl + x->img_len;
    uint8_t h[28] = {'M', 'Z'};
    const struct { uint8_t at; uint32_t v; } f[] = {{2, total % 512u}, {4, (total + 511u) / 512u}, {6, x->nrel},
                                                     {8, hl >> 4}, {10, minalloc}, {12, 0xFFFFu}, {14, ss}, {16, sp}, {24, 28u}};
    for (size_t i = 0; i < sizeof f / sizeof f[0]; i++) wr16le_at(h + f[i].at, (uint16_t)f[i].v);
    static const uint8_t pad[16] = {0};
    FILE *const fp = fopen(out_path, "wb");
    if (!fp) { el_err(L, "x86: cannot open output file for writing"); return false; }
    bool ok = fwrite(h, 1, sizeof h, fp) == sizeof h;
    ok = ok && (x->nrel == 0 || fwrite(x->rel, 4, x->nrel, fp) == x->nrel);
    ok = ok && fwrite(pad, 1, hl - 28u - x->nrel * 4u, fp) == hl - 28u - x->nrel * 4u;
    ok = ok && fwrite(x->img, 1, x->img_len, fp) == x->img_len;
    ok = (fclose(fp) == 0) && ok;
    if (!ok) el_err(L, "x86: cannot write output file");
    return ok;
}
static bool el_link_x86_exe(elink_ctx_t *L, const char *out_path) {
    const uint32_t model = L->objs[0] ? SGCC_ELF_X86_MODEL(L->objs[0]->flags) : 0u;
    if (L->opts && (L->opts->linker_script || L->opts->map_path || L->opts->disasm_out)) {
        el_err(L, "x86-exe target does not support -T, -Map or --disasm-out");
        return false;
    }
    if (model < 1u || model > 5u) {
        el_err(L, "x86: input object was not compiled for an .EXE memory model");
        return false;
    }
    el_xe_t x = {.L = L, .rt = -1, .medium = (model == 3u), .far_code = (model >= 3u),
                 .far_data = (model == 2u || model >= 4u), .huge = (model == 5u)};
    const bool ok = el_xe_link(&x, out_path);
    free(x.img);
    free(x.rel);
    free(x.thk);
    return ok;
}

// ---- VAX（素の像 "SGVAX" と 4.3BSD の a.out）----
// 素の像は 0x1000 から、a.out は 0 から。a.out の text は 1024 の倍数まで詰め物を入れ、data を続ける
static bool el_link_vax(elink_ctx_t *L, const char *out_path) {
    const bool bsd = strcmp(L->target_name, "vax-bsd") == 0;
    const char *const fmt = L->opts ? L->opts->fmt_name : NULL;
    const bool omagic = bsd && fmt && strcmp(fmt, "omagic") == 0;
    const uint32_t page = (bsd && !omagic) ? 1024u : 4u, base = bsd ? 0u : 0x1000u;
    for (int i = 0; i < L->nobjs; i++)
        if (L->objs[i] && L->objs[i]->machine != SGCC_ELF_MACHINE_VAX) {
            el_err(L, "vax: input object has wrong machine for target '%s'", L->target_name);
            return false;
        }
    if (L->script && L->script->nsec > 0) {
        el_err(L, "vax: SECTIONS is not supported (the script may only set symbols and ENTRY)");
        return false;
    }
    if (L->script && !sgcc_link_layout(L->script, NULL, 0, L->diag)) return false;
    uint64_t at = base;
    uint32_t etext = base, edata = base, bss = base;
    for (int cat = 0; cat <= 4; cat++) { // 実行・読み取り専用 -> 書き込み -> bss
        for (int i = 0; i < L->nsec; i++)
            if (el_sec_cat(&L->secs[i]) == cat && !el_place_at(L, i, &at, 0x7FFF0000u, 4, "vax: the program is too large")) return false;
        if (cat == 2) { at = (at + page - 1u) & ~(uint64_t)(page - 1u); etext = (uint32_t)at; }
        if (cat == 3) { at = (at + page - 1u) & ~(uint64_t)(page - 1u); edata = bss = (uint32_t)at; }
    }
    const uint32_t end = (uint32_t)((at + 3u) & ~(uint64_t)3u), file = edata - base;
    if (file == 0) { el_err(L, "vax: nothing to link"); return false; }
    if (!el_collect_globals(L) || !el_add_xsym(L, "__bss_start", bss, false, false) || !el_add_xsym(L, "__bss_end", end, false, false) ||
        !el_add_xsym(L, "_etext", etext, false, false) || !el_add_xsym(L, "_edata", edata, false, false) ||
        !el_add_xsym(L, "_end", end, false, false)) return false;
    const char *const en = sgcc_link_entry(L->script);
    uint32_t entry = 0, stack = 0;
    if (!el_find_sym_value(L, (en && *en) ? en : "_start", &entry, -1)) {
        el_err(L, "vax: entry point '%s' is not defined", (en && *en) ? en : "_start");
        return false;
    }
    if (L->script) (void)sgcc_link_symbol(L->script, "__stack_size", &stack);
    uint8_t *const mem = (uint8_t *)calloc(1, (size_t)file + 4u);
    if (!mem) { el_err(L, "vax: out of memory"); return false; }
    for (int i = 0; i < L->nsec; i++) {
        const elink_sec_t *const s = &L->secs[i];
        if (!s->is_bss && s->size && s->data) memcpy(mem + (s->vma - base), s->data, s->size);
    }
    bool ok = true;
    for (int oi = 0; ok && oi < L->nobjs; oi++)
        for (int ri = 0; ok && L->objs[oi] && ri < L->objs[oi]->nrel; ri++) {
            const sgcc_elf_obj_t *const o = L->objs[oi];
            const __typeof__(o->rels[0]) *const r = &o->rels[ri];
            const uint32_t t = r->type;
            const unsigned w = (t == SGCC_ELF_R_VAX_32 || t == SGCC_ELF_R_VAX_PC32) ? 4u
                             : (t == SGCC_ELF_R_VAX_16 || t == SGCC_ELF_R_VAX_PC16) ? 2u : 1u;
            const int li = (r->sec >= 0 && r->sec < o->nsec) ? L->secmap[oi][r->sec] : -1;
            const char *nm = "?";
            uint32_t v = 0;
            bool ic = false, ifn = false;
            ok = false;
            if (li < 0 || L->secs[li].is_bss || (uint64_t)r->off + w > L->secs[li].size) { el_err(L, "vax: bad relocation"); break; }
            if (t < SGCC_ELF_R_VAX_32 || t > SGCC_ELF_R_VAX_PC8) { el_err(L, "vax: unknown relocation type %u", (unsigned)t); break; }
            if (!el_resolve_sym(L, oi, r->sym, &v, &ic, &ifn, &nm)) { el_err(L, "vax: undefined reference to '%s'", nm); break; }
            const uint32_t P = L->secs[li].vma + r->off;
            v += (uint32_t)r->addend - (t >= SGCC_ELF_R_VAX_PC32 ? P : 0u);
            const uint32_t half = w == 4u ? 0u : 1u << (8u * w - 1u);
            if (half && v + half >= 2u * half) { el_err(L, "vax: relocation to '%s' is out of range", nm); break; }
            for (unsigned k = 0; k < w; k++) mem[P - base + k] = (uint8_t)(v >> (8u * k));
            ok = true;
        }
    uint8_t h[1024] = {0};
    uint32_t hl = 32;
    if (bsd) { // a_magic, a_text, a_data, a_bss, a_syms, a_entry, a_trsize, a_drsize
        const uint32_t f[6] = {omagic ? 0407u : 0413u, etext, edata - etext, end - edata, 0, entry};
        for (unsigned k = 0; k < 6u; k++) wr32le_i386(h + 4u * k, f[k]);
        if (!omagic) hl = 1024;
    } else {
        memcpy(h, "SGVAX", 5);
        h[6] = 1;
        const uint32_t f[5] = {base, entry, file, end - edata, stack};
        for (unsigned k = 0; k < 5u; k++) wr32le_i386(h + 8u + 4u * k, f[k]);
    }
    if (ok) {
        FILE *const fp = fopen(out_path, "wb");
        ok = fp && fwrite(h, 1, hl, fp) == hl && fwrite(mem, 1, file, fp) == file;
        if (fp && fclose(fp) != 0) ok = false;
        if (!ok) el_err(L, "vax: cannot write output file");
    }
    ok = ok && el_write_map(L, L->opts ? L->opts->map_path : NULL, L->target_name, end - base, hl + file, entry) &&
         el_write_linked_disasm(L, L->opts ? L->opts->disasm_out : NULL, L->target_name, FDIS_VAX, mem, base, file, entry);
    free(mem);
    return ok;
}

static bool el_link_dispatch(elink_ctx_t *L, const char *out_path) {
    if (strcmp(L->target_name, "x86-exe") == 0) return el_link_x86_exe(L, out_path);
    if (sgcc_target_is_x86_64(L->tgt)) return el_link_x86_64(L, out_path);
    if (sgcc_name_is_6809(L->target_name)) return el_link_6809(L, out_path);
    if (sgcc_name_is_vax(L->target_name)) return el_link_vax(L, out_path);
    if (strcmp(L->target_name, "z80") == 0) return el_link_z80(L, out_path);
    if (strcmp(L->target_name, "x86") == 0) return el_link_x86(L, out_path);
    if (strcmp(L->target_name, "i386") == 0 || strcmp(L->target_name, "i486") == 0 ||
        strcmp(L->target_name, "i586") == 0 || strcmp(L->target_name, "pentium-mmx") == 0 ||
        strcmp(L->target_name, "i686") == 0 || strcmp(L->target_name, "pentium2") == 0 ||
        strcmp(L->target_name, "pentium3") == 0 || strcmp(L->target_name, "k6-2") == 0 ||
        strcmp(L->target_name, "k6-2+") == 0 || strcmp(L->target_name, "k6-3") == 0 ||
        strcmp(L->target_name, "ct386") == 0 || strcmp(L->target_name, "ibm386slc") == 0 ||
        strcmp(L->target_name, "ibm486slc2") == 0 || strcmp(L->target_name, "cyrix-mii") == 0 ||
        strcmp(L->target_name, "via-c3") == 0 || strcmp(L->target_name, "via-c7") == 0 ||
        strcmp(L->target_name, "via-nano") == 0 || strcmp(L->target_name, "kaixian") == 0 ||
        strcmp(L->target_name, "athlon") == 0 || strcmp(L->target_name, "athlon-xp") == 0 ||
        strcmp(L->target_name, "pentium4") == 0 || strcmp(L->target_name, "prescott") == 0)
        return el_link_i386(L, out_path);
    if (strcmp(L->target_name, "m33-sgx") == 0) return el_link_m33(L, out_path);
    if (strncmp(L->target_name, "68000", 5) == 0)
        return el_link_68000(L, out_path);
    if (strcmp(L->target_name, "hitac10") == 0)
        return el_link_hitac10(L, out_path);
    el_err(L, "%s: ELF object linking is not implemented yet", L->target_name);
    return false;
}

bool sgcc_elf_link_objects(sgcc_elf_obj_t *const *objs, int nobjs,
                           const sgcc_target_t *tgt, const sgcc_opts_t *opts,
                           const char *out_path, sgcc_diag_t *diag) {
    if (!objs || nobjs <= 0 || !tgt) {
        if (diag) sgcc_error(diag, NULL, 0, "link: no input objects");
        return false;
    }
    // 機械・形式の一致を確かめる
    uint16_t mach = objs[0]->machine;
    uint32_t flags = objs[0]->flags;
    for (int i = 1; i < nobjs; i++) {
        if (!objs[i]) continue;
        if (objs[i]->machine != mach) {
            if (diag) sgcc_error(diag, NULL, 0, "%s: input objects have different ELF machines",
                                 tgt->name ? tgt->name : "?");
            return false;
        }
        if (objs[i]->flags != flags) {
            if (diag) sgcc_error(diag, NULL, 0,
                                 "%s: CPU/format flags mismatch between input objects",
                                 tgt->name ? tgt->name : "?");
            return false;
        }
    }
    // i386: synthesize startup + needed runtime object before layout
    sgcc_elf_obj_t *cpu_rt = NULL;
    sgcc_elf_obj_t **all_objs = NULL;
    sgcc_elf_obj_t *const *use_objs = objs;
    int use_nobjs = nobjs;
    if (tgt->name && (strcmp(tgt->name, "i386") == 0 || strcmp(tgt->name, "i486") == 0 ||
                      strcmp(tgt->name, "i586") == 0 || strcmp(tgt->name, "pentium-mmx") == 0 ||
                      strcmp(tgt->name, "i686") == 0 || strcmp(tgt->name, "pentium2") == 0 ||
                      strcmp(tgt->name, "pentium3") == 0 || strcmp(tgt->name, "k6-2") == 0 ||
                      strcmp(tgt->name, "k6-2+") == 0 || strcmp(tgt->name, "k6-3") == 0 ||
                      strcmp(tgt->name, "ct386") == 0 || strcmp(tgt->name, "ibm386slc") == 0 ||
                      strcmp(tgt->name, "ibm486slc2") == 0 || strcmp(tgt->name, "cyrix-mii") == 0 ||
                      strcmp(tgt->name, "via-c3") == 0 || strcmp(tgt->name, "via-c7") == 0 ||
                      strcmp(tgt->name, "via-nano") == 0 || strcmp(tgt->name, "kaixian") == 0 ||
                      strcmp(tgt->name, "athlon") == 0 || strcmp(tgt->name, "athlon-xp") == 0 ||
                      strcmp(tgt->name, "pentium4") == 0 || strcmp(tgt->name, "prescott") == 0) &&
        g_i386_rt_hook && !sgcc_elf_defines(objs, nobjs, "_start")) {
        char **und = NULL;
        int nund = 0;
        if (!sgcc_elf_collect_undefined(objs, nobjs, &und, &nund)) {
            if (diag) sgcc_error(diag, NULL, 0, "out of memory");
            return false;
        }
        bool has_fpu = ((flags >> 8) & 0xFFu) != 0;
        bool flat_m = (opts && opts->fmt_name && strcmp(opts->fmt_name, "flat") == 0);
        uint8_t *rt_b = NULL;
        uint32_t rt_l = 0;
        bool rok = g_i386_rt_hook(has_fpu, flat_m, (const char *const *)und, nund,
                                  &rt_b, &rt_l, diag);
        sgcc_elf_free_names(und, nund);
        if (!rok) { free(rt_b); return false; }
        cpu_rt = sgcc_elf_parse_memory(rt_b, rt_l, "<i386-rt>", diag);
        free(rt_b);
        if (!cpu_rt) return false;
        all_objs = (sgcc_elf_obj_t **)malloc((size_t)(nobjs + 1) * sizeof(*all_objs));
        all_objs[0] = cpu_rt; // put _start first!
        for (int i = 0; i < nobjs; i++) all_objs[i + 1] = objs[i];
        use_objs = all_objs;
        use_nobjs = nobjs + 1;
    }
    const bool is_09 = sgcc_name_is_6809(tgt->name) && g_m6809_rt_hook;
    const bool is_vax = sgcc_name_is_vax(tgt->name) && g_vax_rt_hook;
    if (((sgcc_target_is_x86_64(tgt) && g_x86_64_rt_hook) || is_09 || is_vax) && !sgcc_elf_defines(objs, nobjs, "_start")) {
        char **und = NULL;
        int nund = 0;
        if (!sgcc_elf_collect_undefined(objs, nobjs, &und, &nund)) {
            if (diag) sgcc_error(diag, NULL, 0, "out of memory");
            return false;
        }
        // ほかのオブジェクトが定義している名前は、実行時から足さない
        int n = 0;
        for (int i = 0; i < nund; i++) {
            if (sgcc_elf_defines(objs, nobjs, und[i])) free(und[i]);
            else und[n++] = und[i];
        }
        uint8_t *rt_b = NULL;
        uint32_t rt_l = 0;
        const bool rok = is_09 ? g_m6809_rt_hook((flags & SGCC_ELF_M09_OS9) != 0u, sgcc_elf_defines(objs, nobjs, "__sgcc_start_main"),
                                                 (const char *const *)und, n, &rt_b, &rt_l, diag)
                         : is_vax ? g_vax_rt_hook((const char *const *)und, n, &rt_b, &rt_l, diag)
                               : g_x86_64_rt_hook((const char *const *)und, n, &rt_b, &rt_l, diag);
        sgcc_elf_free_names(und, n);
        if (rok) cpu_rt = sgcc_elf_parse_memory(rt_b, rt_l, is_09 ? "<6809-rt>" : is_vax ? "<vax-rt>" : "<x86-64-rt>", diag);
        free(rt_b);
        if (!cpu_rt) return false;
        all_objs = (sgcc_elf_obj_t **)malloc((size_t)(nobjs + 1) * sizeof(*all_objs));
        all_objs[0] = cpu_rt;
        for (int i = 0; i < nobjs; i++) all_objs[i + 1] = objs[i];
        use_objs = all_objs;
        use_nobjs = nobjs + 1;
    }

    elink_ctx_t L;
    if (!el_ctx_init(&L, use_objs, use_nobjs, tgt, opts, diag)) {
        sgcc_elf_obj_free(cpu_rt);
        free(all_objs);
        return false;
    }
    bool ok = el_link_dispatch(&L, out_path);
    el_ctx_free(&L);
    sgcc_elf_obj_free(cpu_rt);
    free(all_objs);
    return ok;
}


// ---- 逆アセンブリ（fdisasm の各 CPU を使う） ----
static const char *el_reloc_name(uint16_t machine, uint32_t type) {
    static char tmp[32];
    if (machine == SGCC_ELF_MACHINE_M33) {
        if (type == 2) return "R_ARM_ABS32";
        if (type == 10) return "R_ARM_THM_CALL";
        if (type == 30) return "R_ARM_THM_JUMP24";
        if (type == 51) return "R_ARM_THM_JUMP19";
    } else if (machine == SGCC_ELF_MACHINE_X86) {
        if (type == 1) return "R_386_32";
        if (type == 2) return "R_386_PC32";
        if (type == 20) return "R_386_16";
        if (type == 21) return "R_386_PC16";
        if (type == SGCC_ELF_R_X86_SEG16) return "R_SGCC_SEG16";
        if (type == SGCC_ELF_R_X86_FAR32) return "R_SGCC_FAR32";
        if (type == SGCC_ELF_R_X86_LDFAR) return "R_SGCC_LDFAR";
    } else if (machine == SGCC_ELF_MACHINE_X86_64) {
        if (type == 1) return "R_X86_64_64";
        if (type == 2) return "R_X86_64_PC32";
        if (type == 4) return "R_X86_64_PLT32";
        if (type == 9) return "R_X86_64_GOTPCREL";
        if (type == 10) return "R_X86_64_32";
        if (type == 11) return "R_X86_64_32S";
        if (type == 41) return "R_X86_64_GOTPCRELX";
        if (type == 42) return "R_X86_64_REX_GOTPCRELX";
    } else if (machine == SGCC_ELF_MACHINE_Z80) {
        if (type == 1) return "R_Z80_8";
        if (type == 2) return "R_Z80_16";
        if (type == 0x80) return "R_Z80_ABS_HI";
        if (type == 0x81) return "R_Z80_BR8";
    } else if (machine == SGCC_ELF_MACHINE_68000) {
        if (type == 1) return "R_68K_32";
        if (type == 5) return "R_68K_PC16";
        if (type == SGCC_ELF_R68K_A6D16) return "R_68K_A6D16";
    } else if (machine == SGCC_ELF_MACHINE_6809) {
        if (type == SGCC_ELF_R_M09_16) return "R_M09_16";
        if (type == SGCC_ELF_R_M09_PC16) return "R_M09_PC16";
        if (type == SGCC_ELF_R_M09_OSREF) return "R_M09_OSREF";
    } else if (machine == SGCC_ELF_MACHINE_VAX) {
        static const char *const k[] = {"R_VAX_32", "R_VAX_16", "R_VAX_8", "R_VAX_PC32", "R_VAX_PC16", "R_VAX_PC8"};
        if (type >= 1u && type <= 6u) return k[type - 1u];
    } else if (machine == SGCC_ELF_MACHINE_HITAC10) {
        if (type == SGCC_ELF_R_H10_WORD16) return "R_H10_WORD16";
        if (type == SGCC_ELF_R_H10_BYTE16) return "R_H10_BYTE16";
        if (type == SGCC_ELF_R_H10_AUTO16) return "R_H10_AUTO16";
    }
    snprintf(tmp, sizeof tmp, "R_%u", (unsigned)type);
    return tmp;
}

static bool el_cpu_for_machine(uint16_t machine, uint32_t flags, fdis_cpu_t *cpu) {
    if (machine == SGCC_ELF_MACHINE_M33) { *cpu = FDIS_M33; return true; }
    if (machine == SGCC_ELF_MACHINE_X86) {
        *cpu = (flags & SGCC_ELF_I386_32BIT) ? el_i386_fdis_cpu(SGCC_ELF_I386_CPU(flags)) : FDIS_X86;
        return true;
    }
    if (machine == SGCC_ELF_MACHINE_X86_64) { *cpu = FDIS_X86_64; return true; }
    if (machine == SGCC_ELF_MACHINE_Z80) { *cpu = FDIS_Z80; return true; }
    if (machine == SGCC_ELF_MACHINE_68000) { *cpu = FDIS_68000; return true; }
    if (machine == SGCC_ELF_MACHINE_6809) { *cpu = FDIS_6809; return true; }
    if (machine == SGCC_ELF_MACHINE_VAX) { *cpu = FDIS_VAX; return true; }
    return false;
}

static void el_print_insn(FILE *out, fdis_cpu_t cpu, uint32_t addr,
                          const uint8_t *p, uint32_t avail) {
    fdis_insn_t in;
    memset(&in, 0, sizeof in);
    if (!fdis_decode(cpu, p, avail, addr, &in) || in.len == 0) {
        in.len = 1;
        snprintf(in.text, sizeof in.text, ".byte $%02X", p[0]);
    }
    uint32_t len = in.len;
    if (cpu == FDIS_X86 || cpu == FDIS_Z80 || cpu == FDIS_6809)
        fprintf(out, "  %04X: ", (unsigned)(addr & 0xFFFFu));
    else
        fprintf(out, "  %08X: ", (unsigned)addr);
    for (uint32_t k = 0; k < len; k++) fprintf(out, "%02X ", p[k]);
    fprintf(out, " %s\n", in.text);
}

static bool el_disasm_obj_other(const sgcc_elf_obj_t *o, fdis_cpu_t cpu,
                                FILE *out, sgcc_diag_t *diag) {
    const char *label = fdis_cpu_label(cpu);
    fprintf(out, "; sgcc %s object disassembly: %s\n", label,
            sgcc_elf_obj_name(o));
    for (int si = 0; si < o->nsec; si++) {
        const __typeof__(o->secs[si]) *s = &o->secs[si];
        if (!(s->flags & 4u) || s->type != 1 || s->size == 0 || !s->data) continue;
        fprintf(out, "\nDisassembly of section %s (%u bytes):\n",
                s->name, (unsigned)s->size);
        const uint8_t *p = s->data;
        for (uint32_t i = 0; i < s->size;) {
            bool mask = false;
            for (int y = 0; y < o->nsym; y++) {
                if (o->syms[y].shndx != (uint16_t)si || !o->syms[y].name ||
                    !*o->syms[y].name) continue;
                uint32_t v = o->syms[y].value;
                if (cpu == FDIS_M33) v &= ~1u;
                if (v == i) fprintf(out, "%s:\n", o->syms[y].name);
                if (v == i && cpu == FDIS_VAX && o->syms[y].type == SGCC_ELFT_FUNC) mask = true;
            }
            if (mask && s->size - i >= 2u) { // VAX の関数の先頭は入口マスク
                fprintf(out, "  %08X: %02X %02X  .word 0x%x\n", (unsigned)i, p[i], p[i + 1u], (unsigned)(p[i] | (p[i + 1u] << 8)));
                i += 2u;
                continue;
            }
            fdis_insn_t in;
            memset(&in, 0, sizeof in);
            if (!fdis_decode(cpu, p + i, s->size - i, i, &in) || in.len == 0) {
                in.len = 1;
                snprintf(in.text, sizeof in.text, ".byte $%02X", p[i]);
            }
            uint32_t len = in.len;
            if (cpu == FDIS_M33 && (len & 1u)) len++;
            if (i + len > s->size) len = s->size - i;
            if (cpu == FDIS_X86 || cpu == FDIS_Z80 || cpu == FDIS_6809)
                fprintf(out, "  %04X: ", (unsigned)i);
            else
                fprintf(out, "  %08X: ", (unsigned)i);
            for (uint32_t k = 0; k < len; k++) fprintf(out, "%02X ", p[i + k]);
            fprintf(out, " %s", in.text);
            for (int r = 0; r < o->nrel; r++) {
                if (o->rels[r].sec != si || o->rels[r].off < i ||
                    o->rels[r].off >= i + len) continue;
                uint32_t sy = o->rels[r].sym;
                const char *nm = (sy < (uint32_t)o->nsym && o->syms[sy].name)
                                     ? o->syms[sy].name : "?";
                if (o->rels[r].addend)
                    fprintf(out, "  ; %s %s%+d",
                            el_reloc_name(o->machine, o->rels[r].type), nm,
                            (int)o->rels[r].addend);
                else
                    fprintf(out, "  ; %s %s",
                            el_reloc_name(o->machine, o->rels[r].type), nm);
            }
            fprintf(out, "\n");
            i += len ? len : 1;
            if (cpu == FDIS_M33 && (i & 1u)) i++;
        }
    }
    (void)diag;
    return true;
}

static bool el_write_linked_disasm(elink_ctx_t *L, const char *path,
                                   const char *label, fdis_cpu_t cpu,
                                   const uint8_t *mem, uint32_t mem_base,
                                   uint32_t mem_len, uint32_t entry) {
    if (!path) return true;
    FILE *fp = fopen(path, "wb");
    if (!fp) {
        el_err(L, "%s: cannot open disassembly '%s' for writing",
               L->target_name, path);
        return false;
    }
    fprintf(fp, "; sgcc %s linked disassembly\n", label);
    fprintf(fp, "; image 0x%X bytes, entry 0x%08X\n",
            (unsigned)mem_len, (unsigned)entry);
    int *idx = (int *)malloc((size_t)(L->nsec > 0 ? L->nsec : 1) * sizeof(int));
    if (!idx) { fclose(fp); el_err(L, "out of memory"); return false; }
    int ni = 0;
    for (int i = 0; i < L->nsec; i++)
        if (L->chunks[i].placed && L->secs[i].is_exec && L->secs[i].size > 0)
            idx[ni++] = i;
    for (int i = 1; i < ni; i++) {
        int v = idx[i], j = i - 1;
        while (j >= 0 && L->secs[idx[j]].vma > L->secs[v].vma) {
            idx[j + 1] = idx[j]; j--;
        }
        idx[j + 1] = v;
    }
    for (int k = 0; k < ni; k++) {
        elink_sec_t *s = &L->secs[idx[k]];
        if (s->vma < mem_base || (uint64_t)(s->vma - mem_base) + s->size > mem_len)
            continue;
        const uint8_t *p = mem + (s->vma - mem_base);
        fprintf(fp, "\n; --- %s (0x%X, %u bytes) ---\n",
                s->owner ? s->owner : s->orig_name, (unsigned)s->vma, (unsigned)s->size);
        for (uint32_t i = 0; i < s->size;) {
            uint32_t a = s->vma + i;
            for (int g = 0; g < L->ngsyms; g++) {
                if (!L->gsyms[g].defined || !L->gsyms[g].is_code) continue;
                uint32_t v = L->gsyms[g].value;
                if (cpu == FDIS_M33) v &= ~1u;
                if (v == a) fprintf(fp, "%s:\n", L->gsyms[g].name);
            }
            if (cpu == FDIS_VAX) { // 関数の先頭は入口マスク。static の関数は名前もここで出す
                bool mask = false;
                for (int oi = 0; oi < L->nobjs; oi++)
                    for (int y = 0; L->objs[oi] && y < L->objs[oi]->nsym; y++) {
                        const __typeof__(L->objs[oi]->syms[0]) *const sy = &L->objs[oi]->syms[y];
                        if (sy->type != SGCC_ELFT_FUNC || sy->value != i || sy->shndx >= L->objs[oi]->nsec || L->secmap[oi][sy->shndx] != idx[k]) continue;
                        mask = true;
                        if (sy->bind == SGCC_ELFB_LOCAL && sy->name) fprintf(fp, "%s:\n", sy->name);
                    }
                if (mask && s->size - i >= 2u) {
                    fprintf(fp, "  %08X: %02X %02X  .word 0x%x\n", (unsigned)a, p[i], p[i + 1u], (unsigned)(p[i] | (p[i + 1u] << 8)));
                    i += 2u;
                    continue;
                }
            }
            fdis_insn_t in;
            memset(&in, 0, sizeof in);
            if (!fdis_decode(cpu, p + i, s->size - i, a, &in) || in.len == 0) {
                in.len = 1;
                snprintf(in.text, sizeof in.text, ".byte $%02X", p[i]);
            }
            uint32_t len = in.len;
            if (cpu == FDIS_M33 && (len & 1u)) len++;
            if (i + len > s->size) len = s->size - i;
            if (cpu == FDIS_X86 || cpu == FDIS_Z80 || cpu == FDIS_6809)
                fprintf(fp, "  %04X: ", (unsigned)(a & 0xFFFFu));
            else
                fprintf(fp, "  %08X: ", (unsigned)a);
            for (uint32_t q = 0; q < len; q++) fprintf(fp, "%02X ", p[i + q]);
            fprintf(fp, " %s\n", in.text);
            i += len ? len : 1;
            if (cpu == FDIS_M33 && (i & 1u)) i++;
        }
    }
    free(idx);
    if (ferror(fp)) {
        fclose(fp);
        el_err(L, "%s: cannot write disassembly '%s'", L->target_name, path);
        return false;
    }
    fclose(fp);
    return true;
}


static bool el_disasm_obj_hitac10(const sgcc_elf_obj_t *o, FILE *out) {
    fprintf(out, "; sgcc hitac10 object disassembly: %s (--cpu=%s)\n",
            sgcc_elf_obj_name(o),
            (o->flags & SGCC_ELF_H10_CPU_BASIC) ? "basic" : "ext");
    for (int si = 0; si < o->nsec; si++) {
        if (!(o->secs[si].flags & 4u) || o->secs[si].type != 1u ||
            o->secs[si].size == 0u || !o->secs[si].data) continue;
        uint32_t len = o->secs[si].size;
        const uint8_t *p = o->secs[si].data;
        fprintf(out, "\nDisassembly of section %s (%u bytes / %u words):\n",
                o->secs[si].name, (unsigned)len, (unsigned)(len >> 1));
        for (uint32_t i = 0; i + 1u < len; i += 2u) {
            for (int y = 0; y < o->nsym; y++) {
                if (o->syms[y].shndx == (uint16_t)si &&
                    o->syms[y].value == i && o->syms[y].name && *o->syms[y].name) {
                    fprintf(out, "%s:\n", o->syms[y].name);
                }
            }
            uint16_t w = (uint16_t)(((uint16_t)p[i] << 8) | p[i + 1u]);
            char txt[64];
            el_h10_disasm_w((uint16_t)(i >> 1), w, txt, sizeof txt);
            fprintf(out, "  %04X: %04X  %-24s", (unsigned)(i >> 1), (unsigned)w, txt);
            for (int r = 0; r < o->nrel; r++) {
                if (o->rels[r].sec != si || o->rels[r].off != i) continue;
                uint32_t sy = o->rels[r].sym;
                const char *nm = (sy < (uint32_t)o->nsym && o->syms[sy].name)
                                     ? o->syms[sy].name : "?";
                if (o->rels[r].addend)
                    fprintf(out, "  ; %s %s%+d",
                            el_reloc_name(o->machine, o->rels[r].type), nm, (int)o->rels[r].addend);
                else
                    fprintf(out, "  ; %s %s",
                            el_reloc_name(o->machine, o->rels[r].type), nm);
            }
            fprintf(out, "\n");
        }
    }
    return true;
}

static bool el_disasm_linked_other(const char *path, const uint8_t *img,
                                   uint32_t len, fdis_cpu_t i386, FILE *out, sgcc_diag_t *diag) {
    if (len >= 10 && img[0] == 'H' && img[1] == '1' && img[2] == '0' && img[3] == 1u) {
        uint16_t entry_w = (uint16_t)(((uint16_t)img[6] << 8) | img[7]);
        uint16_t cnt_w   = (uint16_t)(((uint16_t)img[8] << 8) | img[9]);
        if (10u + (uint32_t)cnt_w * 2u <= len) {
            fprintf(out, "; sgcc hitac10 linked H10X disassembly: %s (entry=0x%04X, %u words)\n",
                    path, (unsigned)entry_w, (unsigned)cnt_w);
            char txt[64];
            for (uint32_t a = 0; a < cnt_w; a++) {
                uint16_t w = (uint16_t)(((uint16_t)img[10u + a * 2u] << 8) | img[10u + a * 2u + 1u]);
                el_h10_disasm_w((uint16_t)a, w, txt, sizeof txt);
                fprintf(out, "  %04X: %04X  %s\n", (unsigned)a, (unsigned)w, txt);
            }
            return true;
        }
    }
    if (len >= 84 && img[0] == 'S' && img[1] == 'G' && img[2] == 'X' && img[3] == '1') {
        uint32_t image_size = (uint32_t)img[16] | ((uint32_t)img[17] << 8) |
                              ((uint32_t)img[18] << 16) | ((uint32_t)img[19] << 24);
        uint32_t end = image_size <= len ? image_size : len;
        fprintf(out, "; sgcc M33 linked .sgx disassembly: %s\n", path);
        for (uint32_t i = 84; i < end;) {
            uint32_t addr = i;
            el_print_insn(out, FDIS_M33, addr, img + i, end - i);
            fdis_insn_t in;
            fdis_decode(FDIS_M33, img + i, end - i, addr, &in);
            uint32_t n = in.len ? in.len : 1;
            if (n & 1u) n++;
            if (i + n < i) break;
            i += n;
            if (i & 1u) i++;
        }
        return true;
    }
    // VAX: sgcc の素の像と、4.3BSD の a.out
    {
        const uint32_t w0 = len >= 32u ? rd32le(img) : 0u;
        const bool flat = len > 32u && memcmp(img, "SGVAX", 6) == 0;
        const bool aout = (w0 == 0407u || w0 == 0410u || w0 == 0413u) && !(rd32le(img + 4) & 3u) &&
                          rd32le(img + 20) < rd32le(img + 4) && (uint64_t)rd32le(img + 4) + rd32le(img + 8) + 32u <= len;
        if (flat || aout) {
            const uint32_t at = aout && w0 == 0413u ? 1024u : 32u, base = flat ? rd32le(img + 8) : 0u;
            const uint32_t n = flat ? rd32le(img + 16) : rd32le(img + 4), entry = rd32le(img + (flat ? 12 : 20));
            fprintf(out, "; sgcc VAX %s disassembly: %s\n; entry 0x%08X\n", flat ? "flat image" : "a.out", path, (unsigned)entry);
            for (uint32_t i = 0; i < n && at + i < len;) {
                if (base + i == entry && n - i >= 2u) { // 入口マスク
                    fprintf(out, "  %08X: %02X %02X  .word 0x%x\n", (unsigned)(base + i), img[at + i], img[at + i + 1u],
                            (unsigned)(img[at + i] | (img[at + i + 1u] << 8)));
                    i += 2u;
                    continue;
                }
                fdis_insn_t in;
                const uint32_t left = (n - i < len - at - i) ? n - i : len - at - i;
                el_print_insn(out, FDIS_VAX, base + i, img + at + i, left);
                fdis_decode(FDIS_VAX, img + at + i, left, base + i, &in);
                i += in.len ? in.len : 1u;
            }
            return true;
        }
    }
    // 6809: OS-9 のモジュール（87CD）と sgcc のフラットイメージ
    if ((len >= 16u && img[0] == 0x87u && img[1] == 0xCDu) || (len > 16u && memcmp(img + 3, "SG6809", 6) == 0)) {
        const bool os9 = img[0] == 0x87u;
        uint32_t i = 16u, end = len;
        if (os9) { // 名前（最後の字は最上位ビット）のあとから、CRC の手前まで
            const uint32_t sz = ((uint32_t)img[2] << 8) | img[3];
            if (sz >= 16u && sz <= len) end = sz - 3u;
            i = ((uint32_t)img[4] << 8) | img[5];
            while (i < end && !(img[i] & 0x80u)) i++;
            i++;
        }
        fprintf(out, "; sgcc 6809 %s disassembly: %s\n", os9 ? "OS-9 module" : "flat", path);
        if (os9) fprintf(out, "; entry $%02X%02X, data area $%02X%02X bytes\n", img[9], img[10], img[11], img[12]);
        while (i < end) {
            fdis_insn_t in;
            el_print_insn(out, FDIS_6809, i, img + i, end - i);
            fdis_decode(FDIS_6809, img + i, end - i, i, &in);
            i += in.len ? in.len : 1u;
        }
        return true;
    }
    // Cray-1 バイナリ（.cry）・Apollo AGC バイナリ（.agc）は先頭語が 68000 系マジックと偶然一致し得るため先に判定する
    {
        const char *dot = path ? strrchr(path, '.') : NULL;
        if (dot && (dot[1] == 'c' || dot[1] == 'C') &&
            (dot[2] == 'r' || dot[2] == 'R') &&
            (dot[3] == 'y' || dot[3] == 'Y') && dot[4] == '\0') {
            fprintf(out, "; sgcc Cray-1 .cry disassembly: %s\n", path);
            for (uint32_t i = 0; i < len;) {
                el_print_insn(out, FDIS_CRAY1, i, img + i, len - i);
                fdis_insn_t in;
                fdis_decode(FDIS_CRAY1, img + i, len - i, i, &in);
                uint32_t n = in.len ? in.len : 2u;
                if (i + n < i) break;
                i += n;
            }
            return true;
        }
        if (dot && (dot[1] == 'a' || dot[1] == 'A') &&
            (dot[2] == 'g' || dot[2] == 'G') &&
            (dot[3] == 'c' || dot[3] == 'C') && dot[4] == '\0') {
            uint32_t start = 0;
            if (len >= 16u && img[0] == 0x89u && img[1] == 'A' && img[2] == 'G' && img[3] == 'X') {
                fprintf(out, "; sgcc Apollo AGC-64K .agc disassembly: %s (v%u, %u ROM banks)\n",
                        path, (unsigned)img[4], (unsigned)img[5]);
                start = 16u;
            } else {
                fprintf(out, "; sgcc Apollo AGC Block II .agc disassembly: %s\n", path);
            }
            for (uint32_t i = start; i < len;) {
                el_print_insn(out, FDIS_AGC, i, img + i, len - i);
                fdis_insn_t in;
                fdis_decode(FDIS_AGC, img + i, len - i, i, &in);
                uint32_t n = in.len ? in.len : 2u;
                if (i + n < i) break;
                i += n;
            }
            return true;
        }
        if (dot &&
            ((dot[1] == '3' && dot[2] == '7' && dot[3] == '0' && dot[4] == '\0') ||
             ((dot[1] == 'i' || dot[1] == 'I') && (dot[2] == 'p' || dot[2] == 'P') &&
              (dot[3] == 'l' || dot[3] == 'L') && dot[4] == '\0'))) {
            uint32_t start = fdis_entry_off(FDIS_S370, img, len);
            fprintf(out, "; sgcc IBM System/370 disassembly: %s (entry=0x%06X)\n",
                    path, (unsigned)start);
            for (uint32_t i = start; i < len;) {
                el_print_insn(out, FDIS_S370, i, img + i, len - i);
                fdis_insn_t in;
                fdis_decode(FDIS_S370, img + i, len - i, i, &in);
                uint32_t n = in.len ? in.len : 2u;
                if (i + n < i) break;
                i += n;
            }
            return true;
        }
    }
    if (len >= 28 && img[0] == 'M' && img[1] == 'Z') {
        uint16_t e_lfarlc = (uint16_t)(img[24] | ((uint16_t)img[25] << 8));
        if (len >= 64 && e_lfarlc >= 0x40u) {
            uint32_t lfanew = se_rd32(img + 60);
            // Windows 32-bit PE32 (.EXE / .DLL)
            if (lfanew <= len && len - lfanew >= 24u + 96u &&
                img[lfanew] == 'P' && img[lfanew + 1] == 'E' &&
                img[lfanew + 2] == 0 && img[lfanew + 3] == 0) {
                const uint8_t *cf = img + lfanew + 4u;
                uint16_t mach = se_rd16(cf + 0);
                uint16_t nsec = se_rd16(cf + 2);
                uint16_t optsz = se_rd16(cf + 16);
                uint16_t chars = se_rd16(cf + 18);
                bool is_dll = (chars & 0x2000u) != 0;
                const uint8_t *oh = cf + 20u;
                if (mach == 0x8664u) i386 = FDIS_X86_64; // PE32+。番地は下の 32 ビットだけを出す
                const bool pe64 = (mach == 0x8664u);
                uint32_t entry_rva = (optsz >= 20u) ? se_rd32(oh + 16) : 0u;
                uint32_t img_base  = (optsz >= 32u) ? se_rd32(oh + (pe64 ? 24 : 28)) : 0x00400000u;
                uint16_t subsys    = (optsz >= 70u) ? se_rd16(oh + 68) : 0u;
                fprintf(out, "; sgcc %s %s disassembly: %s\n", pe64 ? "x86-64 Win64 PE32+" : "i386 Win32 PE32",
                        is_dll ? ".DLL" : ".EXE", path);
                if (pe64 && optsz >= 32u)
                    fprintf(out, ";   64-bit ImageBase=0x%X%08X (the listing shows the low 32 bits)\n",
                            (unsigned)se_rd32(oh + 28), (unsigned)img_base);
                fprintf(out, ";   Machine=0x%04X  ImageBase=0x%08X  EntryPoint=0x%08X  Subsystem=%u  Sections=%u\n",
                        (unsigned)mach, (unsigned)img_base, (unsigned)(img_base + entry_rva),
                        (unsigned)subsys, (unsigned)nsec);
                uint32_t sh_off = lfanew + 24u + (uint32_t)optsz;
                for (uint16_t s = 0; s < nsec; s++) {
                    uint32_t sp = sh_off + (uint32_t)s * 40u;
                    if (sp + 40u > len) break;
                    char sname[9];
                    memcpy(sname, img + sp, 8);
                    sname[8] = 0;
                    uint32_t vsize = se_rd32(img + sp + 8);
                    uint32_t rva   = se_rd32(img + sp + 12);
                    uint32_t rsz   = se_rd32(img + sp + 16);
                    uint32_t rptr  = se_rd32(img + sp + 20);
                    uint32_t sch   = se_rd32(img + sp + 36);
                    fprintf(out, "\n; Section %-8s VMA=0x%08X vsize=%u raw=%u file=0x%X chars=0x%08X\n",
                            sname, (unsigned)(img_base + rva), (unsigned)vsize,
                            (unsigned)rsz, (unsigned)rptr, (unsigned)sch);
                    if ((sch & 0x20000000u) && rsz > 0 && rptr < len) {
                        uint32_t code_len = (vsize > 0 && vsize < rsz) ? vsize : rsz;
                        uint32_t end = (rptr + code_len <= len) ? (rptr + code_len) : len;
                        for (uint32_t i = rptr; i < end;) {
                            uint32_t addr = img_base + rva + (i - rptr);
                            el_print_insn(out, i386, addr, img + i, end - i);
                            fdis_insn_t in;
                            fdis_decode(i386, img + i, end - i, addr, &in);
                            uint32_t n = in.len ? in.len : 1u;
                            if (i + n < i) break;
                            i += n;
                        }
                    }
                }
                return true;
            }
            // DOS32 Linear Executable (LE .EXE for DOS/4GW & DOS/32A)
            if (lfanew <= len && len - lfanew >= 0xC4u &&
                img[lfanew] == 'L' && img[lfanew + 1] == 'E') {
                const uint8_t *lh = img + lfanew;
                uint16_t cpu_t   = se_rd16(lh + 0x08);
                uint32_t npages  = se_rd32(lh + 0x14);
                uint32_t eip_obj = se_rd32(lh + 0x18);
                uint32_t eip_off = se_rd32(lh + 0x1C);
                uint32_t esp_obj = se_rd32(lh + 0x20);
                uint32_t esp_off = se_rd32(lh + 0x24);
                uint32_t pg_sz   = se_rd32(lh + 0x28);
                uint32_t obj_off = se_rd32(lh + 0x40);
                uint32_t obj_cnt = se_rd32(lh + 0x44);
                uint32_t dp_off  = se_rd32(lh + 0x80);
                fprintf(out, "; sgcc %s DOS32 LE .EXE disassembly: %s\n",
                        cpu_t == 5 ? "i686" : (cpu_t == 4 ? "i586" : (cpu_t == 3 ? "i486" : "i386")), path);
                fprintf(out, ";   CPU=%s(%u)  Pages=%u (page=%uB)  EIP=%u:%08X  ESP=%u:%08X  Objects=%u  DataPages=0x%X\n",
                        cpu_t == 5 ? "P6/686" : (cpu_t == 4 ? "Pentium" : (cpu_t == 3 ? "80486" : (cpu_t == 2 ? "80386" : "?"))),
                        (unsigned)cpu_t, (unsigned)npages, (unsigned)pg_sz,
                        (unsigned)eip_obj, (unsigned)eip_off,
                        (unsigned)esp_obj, (unsigned)esp_off,
                        (unsigned)obj_cnt, (unsigned)dp_off);
                for (uint32_t o = 0; o < obj_cnt; o++) {
                    uint32_t op = lfanew + obj_off + o * 24u;
                    if (op + 24u > len) break;
                    uint32_t ovsz  = se_rd32(img + op + 0);
                    uint32_t obase = se_rd32(img + op + 4);
                    uint32_t oflg  = se_rd32(img + op + 8);
                    uint32_t opidx = se_rd32(img + op + 12);
                    uint32_t opcnt = se_rd32(img + op + 16);
                    fprintf(out, "\n; Object %u: base=0x%08X vsize=%u flags=0x%08X pages=%u..%u\n",
                            (unsigned)(o + 1u), (unsigned)obase, (unsigned)ovsz, (unsigned)oflg,
                            (unsigned)opidx, (unsigned)(opidx + opcnt - 1u));
                    if ((oflg & 0x04u) && pg_sz > 0 && opidx >= 1u && dp_off < len) {
                        uint32_t fstart = dp_off + (opidx - 1u) * pg_sz;
                        uint32_t clen = ovsz;
                        if (fstart < len) {
                            uint32_t end = (fstart + clen <= len) ? (fstart + clen) : len;
                            for (uint32_t i = fstart; i < end;) {
                                uint32_t addr = obase + (i - fstart);
                                el_print_insn(out, i386, addr, img + i, end - i);
                                fdis_insn_t in;
                                fdis_decode(i386, img + i, end - i, addr, &in);
                                uint32_t n = in.len ? in.len : 1u;
                                if (i + n < i) break;
                                i += n;
                            }
                        }
                    }
                }
                return true;
            }
            if (lfanew <= len && len - lfanew >= 64u &&
                img[lfanew] == 'N' && img[lfanew + 1] == 'E') {
                const uint8_t *nh = img + lfanew;
                uint16_t ne_enttab   = se_rd16(nh + 0x04);
                uint16_t ne_cbenttab = se_rd16(nh + 0x06);
                uint16_t ne_flags    = se_rd16(nh + 0x0C);
                uint16_t ne_autodata = se_rd16(nh + 0x0E);
                uint16_t ne_heap     = se_rd16(nh + 0x10);
                uint16_t ne_stack    = se_rd16(nh + 0x12);
                uint16_t ne_ip       = se_rd16(nh + 0x14);
                uint16_t ne_cs       = se_rd16(nh + 0x16);
                uint16_t ne_sp       = se_rd16(nh + 0x18);
                uint16_t ne_ss       = se_rd16(nh + 0x1A);
                uint16_t ne_cseg     = se_rd16(nh + 0x1C);
                uint16_t ne_cmod     = se_rd16(nh + 0x1E);
                uint16_t ne_segtab   = se_rd16(nh + 0x22);
                uint16_t ne_restab   = se_rd16(nh + 0x26);
                uint16_t ne_modtab   = se_rd16(nh + 0x28);
                uint16_t ne_imptab   = se_rd16(nh + 0x2A);
                uint16_t ne_align    = se_rd16(nh + 0x32);
                uint8_t  ne_exetyp   = nh[0x36];
                uint16_t ne_expver   = se_rd16(nh + 0x3E);
                uint32_t shift = (ne_align == 0 || ne_align > 16u) ? 9u : (uint32_t)ne_align;
                bool is_dll = (ne_flags & 0x8000u) != 0;

                char modname[128];
                modname[0] = '\0';
                if (lfanew + ne_restab < len) {
                    uint8_t nlen = img[lfanew + ne_restab];
                    if (nlen > 0 && lfanew + ne_restab + 1u + nlen <= len) {
                        uint8_t cp = nlen < sizeof(modname) - 1 ? nlen : (uint8_t)(sizeof(modname) - 1);
                        memcpy(modname, img + lfanew + ne_restab + 1u, cp);
                        modname[cp] = '\0';
                    }
                }
                fprintf(out, "; sgcc 8086 Win16 NE %s disassembly: %s (module=%s)\n",
                        is_dll ? ".DLL" : ".EXE", path, modname[0] ? modname : "?");
                fprintf(out, ";   CS:IP=%04X:%04X  SS:SP=%04X:%04X  autodata=%u  heap=%u  stack=%u  segs=%u  mods=%u  os=%u  win=%u.%02u\n",
                        (unsigned)ne_cs, (unsigned)ne_ip, (unsigned)ne_ss, (unsigned)ne_sp,
                        (unsigned)ne_autodata, (unsigned)ne_heap, (unsigned)ne_stack,
                        (unsigned)ne_cseg, (unsigned)ne_cmod, (unsigned)ne_exetyp,
                        (unsigned)(ne_expver >> 8), (unsigned)(ne_expver & 0xFFu));

                if (ne_cmod > 0 && lfanew + ne_modtab + (uint32_t)ne_cmod * 2u <= len) {
                    fprintf(out, ";   imports:");
                    for (uint16_t m = 0; m < ne_cmod; m++) {
                        uint16_t ioff = se_rd16(img + lfanew + ne_modtab + (uint32_t)m * 2u);
                        uint32_t p = lfanew + ne_imptab + ioff;
                        if (p < len) {
                            uint8_t ml = img[p];
                            if (p + 1u + ml <= len)
                                fprintf(out, " [%u]=%.*s", (unsigned)(m + 1u), (int)ml, (const char *)(img + p + 1u));
                        }
                    }
                    fprintf(out, "\n");
                }

                // Print Resident Name Table exports (skip first entry = module name)
                if (lfanew + ne_restab < len) {
                    uint32_t rp = lfanew + ne_restab;
                    int idx = 0;
                    while (rp < len && img[rp] != 0) {
                        uint8_t nl = img[rp];
                        if (rp + 1u + nl + 2u > len) break;
                        uint16_t ord = se_rd16(img + rp + 1u + nl);
                        if (idx > 0) {
                            fprintf(out, ";   export @%u: %.*s\n", (unsigned)ord, (int)nl, (const char *)(img + rp + 1u));
                        }
                        rp += 1u + nl + 2u;
                        idx++;
                    }
                }
                (void)ne_enttab;
                (void)ne_cbenttab;

                // Segment table + disassemble CODE segments
                for (uint16_t s = 0; s < ne_cseg; s++) {
                    uint32_t sp = lfanew + ne_segtab + (uint32_t)s * 8u;
                    if (sp + 8u > len) break;
                    uint16_t s_sec   = se_rd16(img + sp);
                    uint16_t s_len   = se_rd16(img + sp + 2u);
                    uint16_t s_flags = se_rd16(img + sp + 4u);
                    uint16_t s_alloc = se_rd16(img + sp + 6u);
                    bool s_data = (s_flags & 0x0001u) != 0;
                    bool s_rel  = (s_flags & 0x0100u) != 0;
                    uint32_t foff = (uint32_t)s_sec << shift;
                    uint32_t flen = (s_sec == 0) ? 0u : (s_len == 0 ? 0x10000u : (uint32_t)s_len);
                    uint32_t alen = (s_alloc == 0 && (s_sec != 0 || s_len != 0)) ? 0x10000u : (uint32_t)s_alloc;
                    uint32_t nrel = 0;
                    uint32_t rel_off = foff + flen;
                    if (s_rel && flen > 0 && rel_off + 2u <= len) {
                        nrel = se_rd16(img + rel_off);
                    }
                    fprintf(out, "\n; Segment %u (%s%s): file=0x%lX len=%lu alloc=%lu flags=0x%04X relocs=%lu\n",
                            (unsigned)(s + 1u), s_data ? "DATA" : "CODE",
                            ((s + 1u) == ne_autodata) ? ",DGROUP" : "",
                            (unsigned long)foff, (unsigned long)flen, (unsigned long)alen,
                            (unsigned)s_flags, (unsigned long)nrel);
                    if (!s_data && flen > 0 && foff < len) {
                        uint32_t end = (foff + flen <= len) ? (foff + flen) : len;
                        for (uint32_t i = foff; i < end;) {
                            uint32_t addr = i - foff;
                            el_print_insn(out, FDIS_X86, addr, img + i, end - i);
                            fdis_insn_t in;
                            fdis_decode(FDIS_X86, img + i, end - i, addr, &in);
                            uint32_t n = in.len ? in.len : 1u;
                            if (i + n < i) break;
                            i += n;
                        }
                    }
                }
                return true;
            }
        }
        uint16_t e_cblp = (uint16_t)(img[2] | ((uint16_t)img[3] << 8));
        uint16_t e_cp = (uint16_t)(img[4] | ((uint16_t)img[5] << 8));
        uint16_t e_crlc = (uint16_t)(img[6] | ((uint16_t)img[7] << 8));
        uint16_t e_cparhdr = (uint16_t)(img[8] | ((uint16_t)img[9] << 8));
        uint16_t e_ss = (uint16_t)(img[14] | ((uint16_t)img[15] << 8));
        uint16_t e_sp = (uint16_t)(img[16] | ((uint16_t)img[17] << 8));
        uint16_t e_ip = (uint16_t)(img[20] | ((uint16_t)img[21] << 8));
        uint16_t e_cs = (uint16_t)(img[22] | ((uint16_t)img[23] << 8));
        uint32_t hdr_bytes = (uint32_t)e_cparhdr * 16u;
        uint32_t file_end = e_cp ? ((uint32_t)e_cp * 512u - (e_cblp ? (512u - e_cblp) : 0u)) : len;
        if (file_end > len) file_end = len;
        fprintf(out, "; sgcc 8086 DOS MZ .EXE disassembly: %s\n", path);
        fprintf(out, ";   CS:IP=%04X:%04X  SS:SP=%04X:%04X  hdr=%luB  relocs=%u  image=%luB\n",
                (unsigned)e_cs, (unsigned)e_ip, (unsigned)e_ss, (unsigned)e_sp,
                (unsigned long)hdr_bytes, (unsigned)e_crlc,
                (unsigned long)(file_end > hdr_bytes ? file_end - hdr_bytes : 0u));
        uint32_t start = hdr_bytes + (((uint32_t)e_cs * 16u + e_ip) & 0xFFFFFu);
        if (start < file_end) {
            for (uint32_t i = start; i < file_end;) {
                uint32_t addr = i - hdr_bytes;
                el_print_insn(out, FDIS_X86, addr, img + i, file_end - i);
                fdis_insn_t in;
                fdis_decode(FDIS_X86, img + i, file_end - i, addr, &in);
                uint32_t n = in.len ? in.len : 1u;
                if (i + n < i) break;
                i += n;
            }
        }
        return true;
    }
    if (len >= 0x40 && img[0] == 0x48u && img[1] == 0x55u) {
        uint32_t text_len = ((uint32_t)img[0x0C] << 24) | ((uint32_t)img[0x0D] << 16) |
                            ((uint32_t)img[0x0E] << 8) | img[0x0F];
        uint64_t end64 = 0x40u + text_len;
        uint32_t end = end64 <= len ? (uint32_t)end64 : len;
        fprintf(out, "; sgcc 68000 linked Human68k .X disassembly: %s\n", path);
        for (uint32_t i = 0x40u; i < end;) {
            uint32_t addr = i - 0x40u;
            el_print_insn(out, FDIS_68000, addr, img + i, end - i);
            fdis_insn_t in;
            fdis_decode(FDIS_68000, img + i, end - i, addr, &in);
            uint32_t n = in.len ? in.len : 1;
            if (i + n < i) break;
            i += n;
        }
        return true;
    }
    if (len >= 28 && img[0] == 0x60u && img[1] == 0x1Au) {
        uint32_t text_len = ((uint32_t)img[2] << 24) | ((uint32_t)img[3] << 16) |
                            ((uint32_t)img[4] << 8) | img[5];
        uint64_t end64 = 28u + text_len;
        uint32_t end = end64 <= len ? (uint32_t)end64 : len;
        fprintf(out, "; sgcc 68000 linked CP/M-68K .68K disassembly: %s\n", path);
        for (uint32_t i = 28u; i < end;) {
            uint32_t addr = i - 28u;
            el_print_insn(out, FDIS_68000, addr, img + i, end - i);
            fdis_insn_t in;
            fdis_decode(FDIS_68000, img + i, end - i, addr, &in);
            uint32_t n = in.len ? in.len : 1;
            if (i + n < i) break;
            i += n;
        }
        return true;
    }
    if (len >= 0x48 && img[0] == 0x4Au && img[1] == 0xFCu) {
        size_t nl = 0;
        while (0x48u + nl < len && img[0x48u + nl] != 0) nl++;
        if (0x48u + nl >= len) {
            if (diag) sgcc_error(diag, NULL, 0, "disasm: bad OS-9 module name");
            return false;
        }
        uint32_t code_file_off = 0x48u + (uint32_t)nl + 1u;
        code_file_off = (code_file_off + 1u) & ~1u;
        uint32_t midata = ((uint32_t)img[0x40] << 24) | ((uint32_t)img[0x41] << 16) |
                          ((uint32_t)img[0x42] << 8) | img[0x43];
        uint32_t end = (midata > code_file_off && midata <= len) ? midata : len;
        if (code_file_off > end) {
            if (diag) sgcc_error(diag, NULL, 0, "disasm: bad OS-9 module");
            return false;
        }
        fprintf(out, "; sgcc 68000 linked OS-9 module disassembly: %s\n", path);
        for (uint32_t i = code_file_off; i < end;) {
            uint32_t addr = i - code_file_off;
            el_print_insn(out, FDIS_68000, addr, img + i, end - i);
            fdis_insn_t in;
            fdis_decode(FDIS_68000, img + i, end - i, addr, &in);
            uint32_t n = in.len ? in.len : 1;
            if (i + n < i) break;
            i += n;
        }
        return true;
    }
    // 68000 フラットイメージ（ベクタ 4 の PC が画像内）
    if (len >= 0x100u) {
        uint32_t pc = ((uint32_t)img[4] << 24) | ((uint32_t)img[5] << 16) |
                      ((uint32_t)img[6] << 8) | img[7];
        if (pc >= 0x100u && pc < len) {
            fprintf(out, "; sgcc 68000 linked flat disassembly: %s\n", path);
            for (uint32_t i = pc; i < len;) {
                el_print_insn(out, FDIS_68000, i, img + i, len - i);
                fdis_insn_t in;
                fdis_decode(FDIS_68000, img + i, len - i, i, &in);
                uint32_t n = in.len ? in.len : 1;
                if (i + n < i) break;
                i += n;
            }
            return true;
        }
    }
    if (len >= 3 && img[0] == 0xC3u) {
        uint32_t target = (uint32_t)img[1] | ((uint32_t)img[2] << 8);
        if (target >= 0x0100u && target < 0x0100u + len) {
            fprintf(out, "; sgcc Z80 linked .COM disassembly: %s\n", path);
            for (uint32_t i = 0; i < len;) {
                uint32_t addr = 0x0100u + i;
                el_print_insn(out, FDIS_Z80, addr, img + i, len - i);
                fdis_insn_t in;
                fdis_decode(FDIS_Z80, img + i, len - i, addr, &in);
                uint32_t n = in.len ? in.len : 1;
                if (i + n < i) break;
                i += n;
            }
            return true;
        }
    }
    if (len >= 1) {
        fprintf(out, "; sgcc x86 linked .COM disassembly: %s\n", path);
        for (uint32_t i = 0; i < len;) {
            uint32_t addr = 0x0100u + i;
            el_print_insn(out, FDIS_X86, addr, img + i, len - i);
            fdis_insn_t in;
            fdis_decode(FDIS_X86, img + i, len - i, addr, &in);
            uint32_t n = in.len ? in.len : 1;
            if (i + n < i) break;
            i += n;
        }
        return true;
    }
    if (diag) sgcc_error(diag, NULL, 0, "disasm: '%s' has an unknown format", path);
    return false;
}

bool sgcc_elf_disasm_file(const char *path, uint32_t i386_cpu, FILE *out, sgcc_diag_t *diag) {
    if (!path || !out) return false;
    const fdis_cpu_t i386 = el_i386_fdis_cpu(i386_cpu);
    if (sgcc_elf_is_elf_file(path)) {
        // Check if this is an ELF32 ET_EXEC executable (e.g. Linux i386) before ET_REL parse
        FILE *efp = fopen(path, "rb");
        if (efp) {
            uint8_t eh[52];
            size_t egot = fread(eh, 1, sizeof eh, efp);
            const bool e64 = (egot == sizeof eh && eh[4] == 2 && se_rd16(eh + 18) == SGCC_ELF_MACHINE_X86_64);
            const fdis_cpu_t xcpu = (e64 ? FDIS_X86_64 : i386);
            if (egot == sizeof eh && (eh[4] == 1 || e64) && eh[5] == 1 &&
                (se_rd16(eh + 16) == 2u || (e64 && se_rd16(eh + 16) == 3u)) &&
                (e64 || se_rd16(eh + 18) == 3u)) {
                fseek(efp, 0, SEEK_END);
                long esz = ftell(efp);
                rewind(efp);
                if (esz >= 52 && esz <= 0x1000000L) {
                    uint8_t *eb = (uint8_t *)malloc((size_t)esz);
                    if (eb && fread(eb, 1, (size_t)esz, efp) == (size_t)esz) {
                        uint32_t e_entry = se_rd32(eb + 24);
                        uint32_t e_phoff = se_rd32(eb + (e64 ? 32 : 28));
                        uint16_t e_phent = se_rd16(eb + (e64 ? 54 : 42));
                        uint16_t e_phnum = se_rd16(eb + (e64 ? 56 : 44));
                        fprintf(out, "; sgcc %s executable disassembly: %s\n",
                                e64 ? "x86-64 Linux ELF64" : "i386 Linux ELF32", path);
                        fprintf(out, ";   Entry=0x%08X  ProgramHeaders=%u\n",
                                (unsigned)e_entry, (unsigned)e_phnum);
                        for (uint16_t pi = 0; pi < e_phnum; pi++) {
                            uint32_t po = e_phoff + (uint32_t)pi * (uint32_t)e_phent;
                            if (po + (e64 ? 56u : 32u) > (uint32_t)esz) break;
                            uint32_t p_type  = se_rd32(eb + po + 0);
                            uint32_t p_off   = se_rd32(eb + po + (e64 ? 8 : 4));
                            uint32_t p_vaddr = se_rd32(eb + po + (e64 ? 16 : 8));
                            uint32_t p_fsz   = se_rd32(eb + po + (e64 ? 32 : 16));
                            uint32_t p_msz   = se_rd32(eb + po + (e64 ? 40 : 20));
                            uint32_t p_flg   = se_rd32(eb + po + (e64 ? 4 : 24));
                            if (p_type != 1u) continue;
                            fprintf(out, "\n; PT_LOAD[%u] VMA=0x%08X off=0x%X filesz=%u memsz=%u flags=%c%c%c\n",
                                    (unsigned)pi, (unsigned)p_vaddr, (unsigned)p_off,
                                    (unsigned)p_fsz, (unsigned)p_msz,
                                    (p_flg & 4u) ? 'R' : '-', (p_flg & 2u) ? 'W' : '-', (p_flg & 1u) ? 'X' : '-');
                            if ((p_flg & 1u) && p_fsz > 0) {
                                uint32_t fstart = p_off;
                                if (e_entry >= p_vaddr && e_entry < p_vaddr + p_fsz) {
                                    fstart = p_off + (e_entry - p_vaddr);
                                }
                                uint32_t fend = (p_off + p_fsz <= (uint32_t)esz) ? (p_off + p_fsz) : (uint32_t)esz;
                                for (uint32_t i = fstart; i < fend;) {
                                    uint32_t addr = p_vaddr + (i - p_off);
                                    el_print_insn(out, xcpu, addr, eb + i, fend - i);
                                    fdis_insn_t in;
                                    fdis_decode(xcpu, eb + i, fend - i, addr, &in);
                                    uint32_t n = in.len ? in.len : 1u;
                                    if (i + n < i) break;
                                    i += n;
                                }
                            }
                        }
                        free(eb);
                        fclose(efp);
                        return true;
                    }
                    free(eb);
                }
            }
            fclose(efp);
        }
        sgcc_elf_obj_t *o = sgcc_elf_parse_file(path, diag);
        if (!o) return false;
        if (o->machine == SGCC_ELF_MACHINE_HITAC10) {
            bool ok = el_disasm_obj_hitac10(o, out);
            sgcc_elf_obj_free(o);
            return ok;
        }
        if (o->machine != SGCC_ELF_MACHINE_6502) {
            fdis_cpu_t cpu;
            if (!el_cpu_for_machine(o->machine, o->flags, &cpu)) {
                if (diag) sgcc_error(diag, NULL, 0,
                                     "disasm: unsupported ELF machine 0x%x",
                                     (unsigned)o->machine);
                sgcc_elf_obj_free(o);
                return false;
            }
            if (cpu == FDIS_I386) cpu = i386; // e_flags に独自命令の種別がなければ、指定に従う
            bool ok = el_disasm_obj_other(o, cpu, out, diag);
            sgcc_elf_obj_free(o);
            return ok;
        }
        fprintf(out, "; sgcc 6502 object disassembly: %s\n", sgcc_elf_obj_name(o));
        for (int si = 0; si < o->nsec; si++) {
            if (!(o->secs[si].flags & 4u) || o->secs[si].type != 1) continue;
            uint32_t len = o->secs[si].size;
            const uint8_t *p = o->secs[si].data;
            if (!p || len == 0) continue;
            fprintf(out, "\nDisassembly of section %s (%u bytes):\n",
                    o->secs[si].name, (unsigned)len);
            for (uint32_t i = 0; i < len;) {
                // その位置のローカル/グローバルラベル
                for (int y = 0; y < o->nsym; y++) {
                    if (o->syms[y].shndx == (uint16_t)si &&
                        o->syms[y].value == i && o->syms[y].name && *o->syms[y].name) {
                        fprintf(out, "%s:\n", o->syms[y].name);
                    }
                }
                se_insn_t in;
                memset(&in, 0, sizeof in);
                if (!se_dec6502(p + i, len - i, i, &in) || in.len == 0) {
                    in.len = 1;
                    snprintf(in.text, sizeof in.text, ".byte $%02X", p[i]);
                }
                fprintf(out, "  %04X: ", (unsigned)i);
                for (uint32_t k = 0; k < in.len; k++) fprintf(out, "%02X ", p[i + k]);
                for (uint32_t k = in.len; k < 4; k++) fprintf(out, "   ");
                fprintf(out, " %s", in.text);
                // この命令内の再配置
                for (int r = 0; r < o->nrel; r++) {
                    if (o->rels[r].sec != si) continue;
                    if (o->rels[r].off < i || o->rels[r].off >= i + in.len) continue;
                    uint32_t t = o->rels[r].type;
                    if (t == 5) continue; // ZP は機械語に値が入っている
                    uint32_t sy = o->rels[r].sym;
                    const char *nm = (sy > 0 && sy < (uint32_t)o->nsym) ? o->syms[sy].name : "?";
                    if (o->rels[r].addend)
                        fprintf(out, "  ; %s %s%+d", se_rel_name(t), nm, (int)o->rels[r].addend);
                    else
                        fprintf(out, "  ; %s %s", se_rel_name(t), nm);
                }
                fprintf(out, "\n");
                i += in.len;
            }
        }
        sgcc_elf_obj_free(o);
        return true;
    }
    // リンク済みの実行ファイルをその場で読む（CP/M-65 の .COM は従来の出力）
    FILE *fp = fopen(path, "rb");
    if (!fp) { if (diag) sgcc_error(diag, NULL, 0, "cannot open '%s'", path); return false; }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    rewind(fp);
    if (sz < 1 || sz > 0x1000000L) {
        fclose(fp);
        if (diag) sgcc_error(diag, NULL, 0, "disasm: '%s' has an unsupported size", path);
        return false;
    }
    uint8_t *img = (uint8_t *)malloc((size_t)sz);
    if (!img) { fclose(fp); if (diag) sgcc_error(diag, NULL, 0, "out of memory"); return false; }
    size_t got = fread(img, 1, (size_t)sz, fp);
    fclose(fp);
    if (got != (size_t)sz) {
        free(img);
        if (diag) sgcc_error(diag, NULL, 0, "cannot read '%s'", path);
        return false;
    }
    uint32_t rel = (uint32_t)sz >= 8 ? se_rd16(img + 2) : 0;
    bool is6502 = (sz <= 0x10000L && sz >= 8 && img[4] == 0x4C &&
                   img[5] == 0 && img[6] == 0 && rel >= 8u && rel <= (uint32_t)sz &&
                   img[0] > 0 && img[0] <= 64);
    if (is6502) {
        uint32_t end = (rel >= 8u && rel <= (uint32_t)sz) ? rel : (uint32_t)sz;
        fprintf(out, "; sgcc 6502 linked .COM disassembly: %s\n", path);
        fprintf(out, "; code image 0x0007..0x%04X (ZP usage %u, pages %u)\n",
                (unsigned)end, (unsigned)img[0], (unsigned)img[1]);
        uint32_t i = 7;
        while (i < end) {
            se_insn_t in;
            memset(&in, 0, sizeof in);
            if (!se_dec6502(img + i, end - i, i, &in) || in.len == 0) {
                in.len = 1;
                snprintf(in.text, sizeof in.text, ".byte $%02X", img[i]);
            }
            fprintf(out, "  %04X: ", (unsigned)i);
            for (uint32_t k = 0; k < in.len; k++) fprintf(out, "%02X ", img[i + k]);
            for (uint32_t k = in.len; k < 4; k++) fprintf(out, "   ");
            fprintf(out, " %s\n", in.text);
            i += in.len;
        }
        free(img);
        return true;
    }
    bool ok = el_disasm_linked_other(path, img, (uint32_t)sz, i386, out, diag);
    free(img);
    return ok;
}
