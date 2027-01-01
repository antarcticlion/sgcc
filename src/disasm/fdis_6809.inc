// fdis_6809.inc — MC6809 の逆アセンブラ（fdisasm.c から取り込む） (MIT License)
// 正式な命令だけを読む。定義のない命令・添字・レジスタの組は「FCB $xx」1 バイト。
enum { M9_NONE, M9_I8, M9_I16, M9_DIR, M9_IDX, M9_EXT, M9_R8, M9_R16, M9_TFR, M9_PS, M9_PU };

// 添字のポストバイト（p[0]）から。使ったバイト数を返す。0 = 定義なし
static uint32_t m9_index(const uint8_t *p, uint32_t n, uint32_t at, char *t, size_t cap) {
    static const char *const k_pre[7] = {",", ",", ",-", ",--", ",", "B,", "A,"};
    static const char *const k_post[7] = {"+", "++", "", "", "", "", ""};
    if (n < 1u) return 0;
    const unsigned b = p[0], m = b & 15u;
    const char r = "XYUS"[(b >> 5) & 3u];
    if (!(b & 0x80u)) {
        snprintf(t, cap, "%d,%c", (int)((b & 31u) ^ 16u) - 16, r);
        return 1;
    }
    const bool ind = (b & 0x10u) != 0;
    const char *const lb = ind ? "[" : "", *const rb = ind ? "]" : "";
    if (ind && (m == 0u || m == 2u)) return 0; // [,X+] は無い
    if (m <= 6u) { snprintf(t, cap, "%s%s%c%s%s", lb, k_pre[m], r, k_post[m], rb); return 1; }
    if (m == 11u) { snprintf(t, cap, "%sD,%c%s", lb, r, rb); return 1; }
    const uint32_t len = (m == 8u || m == 12u) ? 2u : (m == 9u || m == 13u || (m == 15u && b == 0x9Fu)) ? 3u : 0u;
    if (len == 0u || n < len) return 0;
    const unsigned w = (len == 2u) ? (unsigned)(int)(int8_t)p[1] : (((unsigned)p[1] << 8) | p[2]);
    if (m == 8u) snprintf(t, cap, "%s%d,%c%s", lb, (int)(int8_t)p[1], r, rb);
    else if (m == 9u) snprintf(t, cap, "%s$%04X,%c%s", lb, w & 0xFFFFu, r, rb);
    else if (m == 15u) snprintf(t, cap, "[$%04X]", w & 0xFFFFu);
    else snprintf(t, cap, "%s$%04X,PCR%s", lb, (unsigned)((at + len + w) & 0xFFFFu), rb);
    return len;
}
static bool dec6809(const uint8_t *p, uint32_t n, uint32_t addr, fdis_insn_t *out) {
    static const char k_bcc[] = "RARNHILSCCCSNEEQVCVSPLMIGELTGTLE";
    static const char *const k_un[16] = {"NEG", "", "", "COM", "LSR", "", "ROR", "ASR", "ASL", "ROL", "DEC", "", "INC", "TST", "JMP", "CLR"};
    static const char *const k_alu[2][16] = {
        {"SUBA", "CMPA", "SBCA", "SUBD", "ANDA", "BITA", "LDA", "STA", "EORA", "ADCA", "ORA", "ADDA", "CMPX", "JSR", "LDX", "STX"},
        {"SUBB", "CMPB", "SBCB", "ADDD", "ANDB", "BITB", "LDB", "STB", "EORB", "ADCB", "ORB", "ADDB", "LDD", "STD", "LDU", "STU"}};
    static const struct { uint8_t op, opr; const char *nm; } k_misc[] = {
        {0x12, M9_NONE, "NOP"}, {0x13, M9_NONE, "SYNC"}, {0x16, M9_R16, "LBRA"}, {0x17, M9_R16, "LBSR"},
        {0x19, M9_NONE, "DAA"}, {0x1A, M9_I8, "ORCC"}, {0x1C, M9_I8, "ANDCC"}, {0x1D, M9_NONE, "SEX"},
        {0x1E, M9_TFR, "EXG"}, {0x1F, M9_TFR, "TFR"}, {0x30, M9_IDX, "LEAX"}, {0x31, M9_IDX, "LEAY"},
        {0x32, M9_IDX, "LEAS"}, {0x33, M9_IDX, "LEAU"}, {0x34, M9_PS, "PSHS"}, {0x35, M9_PS, "PULS"},
        {0x36, M9_PU, "PSHU"}, {0x37, M9_PU, "PULU"}, {0x39, M9_NONE, "RTS"}, {0x3A, M9_NONE, "ABX"},
        {0x3B, M9_NONE, "RTI"}, {0x3C, M9_I8, "CWAI"}, {0x3D, M9_NONE, "MUL"}, {0x3F, M9_NONE, "SWI"}};
    static const uint8_t k_w[4] = {M9_I16, M9_DIR, M9_IDX, M9_EXT};
    char nm[8] = "", t[40] = "";
    int opr = M9_NONE;
    uint32_t i = 1;
    unsigned op = p[0];
    const unsigned pre = (op == 0x10u || op == 0x11u) ? op : 0u;
    if (pre) {
        if (n < 2u) goto bad;
        op = p[i++];
        const unsigned md = (op >> 4) & 3u, k = op & 0xCFu;
        const char *s = NULL;
        if (op == 0x3Fu) s = (pre == 0x10u) ? "SWI2" : "SWI3";
        else if (pre == 0x10u && op > 0x20u && op <= 0x2Fu) {
            snprintf(nm, sizeof nm, "LB%.2s", k_bcc + (op & 15u) * 2u);
            opr = M9_R16;
        } else if (op >= 0x80u) {
            opr = k_w[md];
            if (pre == 0x11u) s = (k == 0x83u) ? "CMPU" : (k == 0x8Cu) ? "CMPS" : NULL;
            else s = (k == 0x83u) ? "CMPD" : (k == 0x8Cu) ? "CMPY" : (k == 0x8Eu) ? "LDY" : (k == 0xCEu) ? "LDS"
                     : (k == 0x8Fu && md) ? "STY" : (k == 0xCFu && md) ? "STS" : NULL;
        }
        if (s) snprintf(nm, sizeof nm, "%s", s);
    } else if (op >= 0x80u) {
        const unsigned md = (op >> 4) & 3u, lo = op & 15u, hi = (op >> 6) & 1u;
        if (op == 0x8Du) { snprintf(nm, sizeof nm, "BSR"); opr = M9_R8; }
        else if (md || (lo != 7u && lo != 13u && lo != 15u)) {
            snprintf(nm, sizeof nm, "%s", k_alu[hi][lo]);
            opr = (md == 0u && lo != 3u && lo < 12u) ? M9_I8 : k_w[md];
        }
    } else if ((op >> 4) == 2u) {
        snprintf(nm, sizeof nm, "B%.2s", k_bcc + (op & 15u) * 2u);
        opr = M9_R8;
    } else if (op < 0x10u || op >= 0x40u) {
        const char *const b = k_un[op & 15u];
        if (op < 0x10u || op >= 0x60u) { snprintf(nm, sizeof nm, "%s", b); opr = op < 0x10u ? M9_DIR : op < 0x70u ? M9_IDX : M9_EXT; }
        else if (*b && (op & 15u) != 14u) snprintf(nm, sizeof nm, "%s%c", b, op < 0x50u ? 'A' : 'B');
    } else {
        for (size_t k = 0; k < sizeof k_misc / sizeof k_misc[0]; k++)
            if (k_misc[k].op == op) { snprintf(nm, sizeof nm, "%s", k_misc[k].nm); opr = k_misc[k].opr; }
    }
    if (nm[0] == '\0') goto bad;
    const uint32_t need = (opr == M9_NONE) ? 0u : (opr == M9_I16 || opr == M9_EXT || opr == M9_R16) ? 2u : 1u;
    if (i + need > n) goto bad;
    const unsigned v8 = need ? p[i] : 0u, v16 = (need == 2u) ? ((v8 << 8) | p[i + 1u]) : 0u;
    i += need;
    switch (opr) {
    case M9_I8: snprintf(t, sizeof t, "#$%02X", v8); break;
    case M9_I16: snprintf(t, sizeof t, "#$%04X", v16); break;
    case M9_DIR: snprintf(t, sizeof t, "<$%02X", v8); break;
    case M9_EXT: snprintf(t, sizeof t, "$%04X", v16); break;
    case M9_R8: snprintf(t, sizeof t, "$%04X", (unsigned)((addr + i + (unsigned)(int)(int8_t)v8) & 0xFFFFu)); break;
    case M9_R16: snprintf(t, sizeof t, "$%04X", (unsigned)((addr + i + v16) & 0xFFFFu)); break;
    case M9_IDX: {
        const uint32_t k = m9_index(p + i - 1u, n - i + 1u, addr + i - 1u, t, sizeof t);
        if (k == 0) goto bad;
        i += k - 1u;
        break;
    }
    case M9_TFR: {
        static const char *const k_r[16] = {"D", "X", "Y", "U", "S", "PC", "", "", "A", "B", "CC", "DP", "", "", "", ""};
        const unsigned a = v8 >> 4, b = v8 & 15u;
        if (!*k_r[a] || !*k_r[b] || ((a ^ b) & 8u)) goto bad;
        snprintf(t, sizeof t, "%s,%s", k_r[a], k_r[b]);
        break;
    }
    case M9_PS: case M9_PU: {
        static const char *const k_r[8] = {"CC", "A", "B", "DP", "X", "Y", "U", "PC"};
        size_t k = 0;
        for (unsigned b = 0; b < 8u; b++)
            if (v8 & (1u << b))
                k += (size_t)snprintf(t + k, sizeof t - k, "%s%s", k ? "," : "", (b == 6u && opr == M9_PU) ? "S" : k_r[b]);
        break;
    }
    default: break;
    }
    out->len = (uint8_t)i;
    snprintf(out->text, sizeof out->text, t[0] ? "%s %s" : "%s%s", nm, t);
    return true;
bad:
    out->len = 1;
    snprintf(out->text, sizeof out->text, "FCB $%02X", p[0]);
    return true;
}
