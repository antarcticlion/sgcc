// target_x86_64_fmt.inc — x86-64 の出力: ELF64 の実行形式・オブジェクトと PE32+ (MIT License)
#if !defined(_WIN32) && !defined(SGCC_BUILD_SGX)
#include <sys/stat.h>
#endif

static uint32_t x64_up(uint32_t v, uint32_t a) { return (v + a - 1u) & ~(a - 1u); }
static bool x64_write_all(const char *path, const uint8_t *data, size_t len, bool exec, sgcc_diag_t *d) {
    FILE *fp = fopen(path, "wb");
    if (!fp) { sgcc_error(d, NULL, 0, "cannot open '%s' for writing", path); return false; }
    const bool ok = (len == 0 || fwrite(data, 1, len, fp) == len);
    if (fclose(fp) != 0 || !ok) { sgcc_error(d, NULL, 0, "cannot write '%s'", path); return false; }
#if !defined(_WIN32) && !defined(SGCC_BUILD_SGX)
    if (exec) (void)chmod(path, 0755);
#else
    (void)exec;
#endif
    return true;
}
static bool x64_addr(x64_ctx_t *c, const char *name, const uint64_t base[4], uint64_t *out) {
    const int i = x64_find_sym(c, name);
    if (i < 0 || c->syms[i].sec < 0) {
        sgcc_error(c->diag, NULL, 0, "x86-64: undefined symbol '%s'", name);
        return false;
    }
    *out = base[c->syms[i].sec] + c->syms[i].off;
    return true;
}
// 命令の中の相対番地を埋める。IAT は PE だけ（iat_base は番地の始まり）
static bool x64_apply_fix(x64_ctx_t *c, const uint64_t base[4], uint64_t image) {
    for (int i = 0; i < c->nfix; i++) {
        const x64_fix_t *f = &c->fix[i];
        uint64_t v = 0;
        if (f->kind == X64_FX_IAT) {
            for (int k = 0; k < c->nimp; k++)
                if (strcmp(c->imps[k].key, f->sym) == 0) v = image + c->imps[k].iat_rva;
        } else if (!x64_addr(c, f->sym, base, &v)) {
            return false;
        }
        const int64_t d = (int64_t)(v + (uint64_t)(int64_t)f->addend - (base[X64_SEC_TEXT] + f->off + 4u));
        if (d < INT32_MIN || d > INT32_MAX) {
            sgcc_error(c->diag, NULL, 0, "x86-64: '%s' is out of the +/-2GB range", f->sym);
            return false;
        }
        w32(c->code.data + f->off, (uint32_t)d);
    }
    return true;
}

// ---- ELF64 の実行形式 ----
static bool x64_write_elf(x64_ctx_t *c, const char *out_path) {
    const uint64_t vma = 0x400000u;
    const uint32_t text = x64_up(64u + 3u * 56u, 16u);
    const uint32_t ro = x64_up(text + c->code.len, 16u);
    const uint32_t rx = ro + c->rodata.len;
    const uint32_t data = x64_up(rx, 0x1000u);
    const uint32_t bss = x64_up(c->data.len, 16u);
    const uint64_t base[4] = {vma + text, vma + ro, vma + data, vma + data + bss};
    if (!x64_apply_fix(c, base, 0)) return false;
    for (int i = 0; i < c->ngrel; i++) {
        const x64_grel_t *r = &c->grel[i];
        uint64_t v = 0;
        if (!x64_addr(c, r->sym, base, &v)) return false;
        w64(((r->sec == X64_SEC_RODATA) ? c->rodata.data : c->data.data) + r->off, v + (uint64_t)r->addend);
    }
    uint64_t entry = 0;
    if (!x64_addr(c, "_start", base, &entry)) return false;
    const bool rw = (c->data.len > 0 || c->bss_len > 0);
    const uint32_t total = c->data.len ? (data + c->data.len) : rx;
    uint8_t *img = (uint8_t *)calloc(1, total);
    static const uint8_t ident[8] = {0x7F, 'E', 'L', 'F', 2, 1, 1, 0};
    memcpy(img, ident, 8);
    w16(img + 16, 2);  // ET_EXEC
    w16(img + 18, 62); // EM_X86_64
    w32(img + 20, 1);
    w64(img + 24, entry);
    w64(img + 32, 64); // e_phoff
    w16(img + 52, 64);
    w16(img + 54, 56);
    w16(img + 56, 3);
    w16(img + 58, 64);
    const struct { uint32_t type, flags, off, align; uint64_t va, fsz, msz; } ph[3] = {
        {1, 5, 0, 0x1000, vma, rx, rx},
        {0x6474E551u, 6, 0, 16, 0, 0, 0}, // PT_GNU_STACK: スタックは実行できない
        {1, 6, c->data.len ? data : 0, 0x1000, c->data.len ? vma + data : vma + data, c->data.len,
         (uint64_t)bss + c->bss_len},
    };
    for (int i = 0; i < 3; i++) {
        uint8_t *p = img + 64 + i * 56;
        if (i == 2 && !rw) { w16(img + 56, 2); break; }
        w32(p, ph[i].type);
        w32(p + 4, ph[i].flags);
        w64(p + 8, ph[i].off);
        w64(p + 16, ph[i].va);
        w64(p + 24, ph[i].va);
        w64(p + 32, ph[i].fsz);
        w64(p + 40, ph[i].msz);
        w64(p + 48, ph[i].align);
    }
    memcpy(img + text, c->code.data, c->code.len);
    if (c->rodata.len) memcpy(img + ro, c->rodata.data, c->rodata.len);
    if (c->data.len) memcpy(img + data, c->data.data, c->data.len);
    const bool ok = x64_write_all(out_path, img, total, true, c->diag);
    free(img);
    return ok;
}

// ---- ELF64 のオブジェクト（gcc / GNU ld と相互にリンクできる）----
static bool x64_write_obj(x64_ctx_t *c, const sgcc_unit_t *unit, uint8_t **out, uint32_t *out_len) {
    sgcc_diag_t *d = c->diag;
    sgcc_elf_module_t *m = sgcc_elf_module_new(SGCC_ELF_MACHINE_X86_64, 0, false, d);
    if (!m) return false;
    int sec[4];
    sec[X64_SEC_TEXT] = sgcc_elf_module_add_section(m, ".text", 16, false, d);
    sec[X64_SEC_RODATA] = sgcc_elf_module_add_section(m, ".rodata", 16, false, d);
    sec[X64_SEC_DATA] = sgcc_elf_module_add_section(m, ".data", 16, false, d);
    sec[X64_SEC_BSS] = sgcc_elf_module_add_section(m, ".bss", 16, true, d);
    (void)sgcc_elf_module_add_section(m, ".note.GNU-stack", 1, false, d);
    const x64_buf_t *b[3] = {&c->code, &c->rodata, &c->data};
    for (int i = 0; i < 3; i++)
        if (b[i]->len) (void)sgcc_elf_module_reserve(m, sec[i], b[i]->len, 1, b[i]->data, d);
    if (c->bss_len) (void)sgcc_elf_module_reserve(m, sec[X64_SEC_BSS], c->bss_len, 1, NULL, d);
    bool ok = !d->has_error;
    for (int i = 0; ok && i < c->nsym; i++) {
        const x64_sym_t *s = &c->syms[i];
        if (s->sec < 0) continue;
        uint32_t size = 0;
        for (int k = 0; s->sec == X64_SEC_TEXT && k < c->fstart.n; k++)
            if (c->fstart.p[k] == s->off) size = c->fend.p[k] - s->off;
        ok = sgcc_elf_module_add_symbol(m, s->name, sec[s->sec], s->off, size,
                                        s->is_global ? SGCC_ELFB_GLOBAL : SGCC_ELFB_LOCAL,
                                        (s->sec == X64_SEC_TEXT) ? SGCC_ELFT_FUNC : SGCC_ELFT_OBJECT, d);
    }
    for (int i = 0; ok && i < c->nfix; i++) {
        const x64_fix_t *f = &c->fix[i];
        const char *ref = (unit && x64_find_sym(c, f->sym) < 0) ? sgcc_libc_ref(unit, f->sym) : NULL;
        ok = sgcc_elf_module_add_reloc(m, sec[X64_SEC_TEXT], f->off, (f->kind == X64_FX_CALL) ? 4u : 2u,
                                       ref ? ref : f->sym, f->addend - 4, d); // PLT32 / PC32
    }
    for (int i = 0; ok && i < c->ngrel; i++) {
        const x64_grel_t *r = &c->grel[i];
        const char *ref = (unit && x64_find_sym(c, r->sym) < 0) ? sgcc_libc_ref(unit, r->sym) : NULL;
        ok = sgcc_elf_module_add_reloc(m, sec[r->sec], r->off, 1u, ref ? ref : r->sym, (int32_t)r->addend, d);
    }
    ok = ok && sgcc_elf_module_write(m, out, out_len, d);
    sgcc_elf_module_free(m);
    return ok;
}

// ---- PE32+ ----
static int x64_cmp_u32(const void *a, const void *b) {
    const uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}
static int x64_cmp_name(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}
static void b4(x64_buf_t *b, uint32_t v) { uint8_t t[4]; w32(t, v); bn(b, t, 4); }
static void bstr(x64_buf_t *b, const char *s) { bn(b, s, (uint32_t)strlen(s) + 1u); }
static void balign(x64_buf_t *b, uint32_t a) { while (b->len & (a - 1u)) bn(b, NULL, 1); }

static bool x64_write_pe(x64_ctx_t *c, const char *out_path, bool dll, bool gui, const char *mod) {
    static const uint8_t stub[128] = {
        0x4D, 0x5A, 0x80, 0, 1, 0, 0, 0, 4, 0, 0, 0, 0xFF, 0xFF, 0, 0, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0x40,
        [0x3C] = 0x80, [0x40] = 0x0E, 0x1F, 0xBA, 0x0E, 0x00, 0xB4, 0x09, 0xCD, 0x21, 0xB8, 0x01,
        0x4C, 0xCD, 0x21, 'T', 'h', 'i', 's', ' ', 'p', 'r', 'o', 'g', 'r', 'a', 'm', ' ', 'c', 'a',
        'n', 'n', 'o', 't', ' ', 'b', 'e', ' ', 'r', 'u', 'n', ' ', 'i', 'n', ' ', 'D', 'O', 'S', ' ',
        'm', 'o', 'd', 'e', '.', '\r', '\n', '$'};
    const uint64_t image = dll ? 0x180000000ull : 0x140000000ull;
    const uint32_t text = 0x1000u;
    x64_buf_t rd = {0}, pd = {0}, id = {0}, rel = {0};
    uint32_t dir[16][2];
    memset(dir, 0, sizeof dir);
    uint32_t *rva = NULL;
    uint8_t *img = NULL;
    bool ok = false;

    // .rdata: 定数・巻き戻しの情報・輸出の表
    const uint32_t rdata = text + x64_up(c->code.len, 0x1000u);
    if (c->rodata.len) bn(&rd, c->rodata.data, c->rodata.len);
    balign(&rd, 4);
    // 関数の入口はどれも PUSH RBP; MOV RBP, RSP なので、巻き戻しの情報は 1 つでよい
    const uint32_t unwind = rdata + rd.len;
    static const uint8_t info[8] = {1, 4, 2, 5, 4, 0x03, 1, 0x50}; // SET_FPREG、PUSH_NONVOL RBP
    bn(&rd, info, 8);
    if (c->nexp > 0) {
        qsort(c->exps, (size_t)c->nexp, sizeof(char *), x64_cmp_name);
        const uint32_t n = (uint32_t)c->nexp, ed = rd.len;
        const uint32_t eat = rdata + ed + 40u, npt = eat + n * 4u, ord = npt + n * 4u;
        uint32_t str = ord + n * 2u;
        const uint32_t head[10] = {0, 0, 0, str, 1, n, n, eat, npt, ord};
        for (int i = 0; i < 10; i++) b4(&rd, head[i]);
        str += (uint32_t)strlen(mod) + 1u;
        for (uint32_t i = 0; i < n; i++) {
            const int s = x64_find_sym(c, c->exps[i]);
            b4(&rd, (s >= 0) ? text + c->syms[s].off : 0u);
        }
        for (uint32_t i = 0; i < n; i++) { b4(&rd, str); str += (uint32_t)strlen(c->exps[i]) + 1u; }
        for (uint32_t i = 0; i < n; i++) { uint8_t t[2]; w16(t, i); bn(&rd, t, 2); }
        bstr(&rd, mod);
        for (uint32_t i = 0; i < n; i++) bstr(&rd, c->exps[i]);
        dir[0][0] = rdata + ed;
        dir[0][1] = rd.len - ed;
    }
    // .data と .bss
    const uint32_t data = rdata + x64_up(rd.len, 0x1000u);
    const uint32_t bss = x64_up(c->data.len, 16u), dsize = bss + c->bss_len;
    const uint32_t pdata = data + x64_up(dsize, 0x1000u);
    // .pdata: 関数の範囲（番地の順に並んでいる）
    for (int i = 0; i < c->fstart.n; i++) {
        b4(&pd, text + c->fstart.p[i]);
        b4(&pd, text + c->fend.p[i]);
        b4(&pd, unwind);
    }
    dir[3][0] = pdata;
    dir[3][1] = pd.len;
    // .idata: DLL ごとに、名前の表（ILT）と番地の表（IAT）
    const uint32_t idata = pdata + x64_up(pd.len, 0x1000u);
    if (c->nimp > 0) {
        const char **dlls = (const char **)malloc((size_t)c->nimp * sizeof(char *));
        uint32_t nd = 0;
        for (int i = 0; i < c->nimp; i++) {
            uint32_t k = 0;
            while (k < nd && strcmp(dlls[k], c->imps[i].dll) != 0) k++;
            if (k == nd) dlls[nd++] = c->imps[i].dll;
        }
        const uint32_t slots = (uint32_t)c->nimp + nd, ilt0 = x64_up((nd + 1u) * 20u, 8u), iat0 = ilt0 + slots * 8u;
        bn(&id, NULL, iat0 + slots * 8u);
        uint32_t ilt = ilt0, iat = iat0;
        for (uint32_t k = 0; k < nd; k++) {
            uint8_t *t = id.data + k * 20u;
            w32(t, idata + ilt);
            w32(t + 12, idata + id.len);
            w32(t + 16, idata + iat);
            bstr(&id, dlls[k]);
            balign(&id, 2);
            for (int i = 0; i < c->nimp; i++) {
                if (strcmp(c->imps[i].dll, dlls[k]) != 0) continue;
                w32(id.data + ilt, idata + id.len);
                w32(id.data + iat, idata + id.len);
                c->imps[i].iat_rva = idata + iat;
                bn(&id, NULL, 2);
                bstr(&id, c->imps[i].sym);
                balign(&id, 2);
                ilt += 8u;
                iat += 8u;
            }
            ilt += 8u;
            iat += 8u;
        }
        free((void *)dlls);
        dir[1][0] = idata;
        dir[1][1] = id.len;
        dir[12][0] = idata + iat0;
        dir[12][1] = slots * 8u;
    }
    // 番地を埋める。命令は RIP 相対なので、再配置がいるのはデータの中の番地だけ
    const uint64_t base[4] = {image + text, image + rdata, image + data, image + data + bss};
    if (!x64_apply_fix(c, base, image)) goto done;
    rva = (uint32_t *)malloc(((size_t)c->ngrel + 1) * sizeof *rva);
    for (int i = 0; i < c->ngrel; i++) {
        const x64_grel_t *r = &c->grel[i];
        uint64_t v = 0;
        if (!x64_addr(c, r->sym, base, &v)) goto done;
        const bool ro = (r->sec == X64_SEC_RODATA);
        w64((ro ? rd.data : c->data.data) + r->off, v + (uint64_t)r->addend);
        rva[i] = (ro ? rdata : data) + r->off;
    }
    const uint32_t reloc = idata + x64_up(id.len, 0x1000u);
    qsort(rva, (size_t)c->ngrel, sizeof *rva, x64_cmp_u32);
    for (int i = 0; i < c->ngrel;) {
        int j = i;
        while (j < c->ngrel && (rva[j] >> 12) == (rva[i] >> 12)) j++;
        const uint32_t n = (uint32_t)(j - i);
        b4(&rel, rva[i] & ~0xFFFu);
        b4(&rel, 8u + ((n + 1u) & ~1u) * 2u);
        for (; i < j; i++) { uint8_t t[2]; w16(t, 0xA000u | (rva[i] & 0xFFFu)); bn(&rel, t, 2); } // DIR64
        balign(&rel, 4);
    }
    // 番地の入っていない PE も好きな番地に置ける。表が空だと置けないとみなされるので、空の組を置く
    if (rel.len == 0) { b4(&rel, text); b4(&rel, 12u); b4(&rel, 0u); }
    dir[5][0] = reloc;
    dir[5][1] = rel.len;

    const struct { const char *name; uint32_t rva, vsize, chars; const x64_buf_t *b; } secs[6] = {
        {".text", text, c->code.len, 0x60000020u, &c->code},
        {".rdata", rdata, rd.len, 0x40000040u, &rd},
        {".data", data, dsize, c->data.len ? 0xC0000040u : 0xC0000080u, &c->data},
        {".pdata", pdata, pd.len, 0x40000040u, &pd},
        {".idata", idata, id.len, 0xC0000040u, &id},
        {".reloc", reloc, rel.len, 0x42000040u, &rel},
    };
    uint32_t total = 0x400u, nsec = 0, initd = 0;
    for (int i = 0; i < 6; i++) {
        if (secs[i].vsize == 0) continue;
        nsec++;
        total += x64_up(secs[i].b->len, 0x200u);
        if (i > 0) initd += x64_up(secs[i].b->len, 0x200u);
    }
    img = (uint8_t *)calloc(1, total);
    memcpy(img, stub, sizeof stub);
    memcpy(img + 0x80, "PE\0", 4);
    uint8_t *h = img + 0x84;
    w16(h, 0x8664u);
    w16(h + 2, nsec);
    w16(h + 16, 240);
    w16(h + 18, dll ? 0x2022u : 0x0022u); // EXECUTABLE | LARGE_ADDRESS_AWARE（| DLL）
    uint8_t *o = img + 0x98;
    w16(o, 0x20Bu);
    o[2] = 1;
    w32(o + 4, x64_up(c->code.len, 0x200u));
    w32(o + 8, initd);
    w32(o + 12, c->bss_len);
    uint64_t entry = 0;
    if (!x64_addr(c, "_start", base, &entry)) goto done;
    w32(o + 16, (uint32_t)(entry - image));
    w32(o + 20, text);
    w64(o + 24, image);
    w32(o + 32, 0x1000u);
    w32(o + 36, 0x200u);
    w16(o + 40, 5); w16(o + 42, 2);  // Windows XP x64 / Server 2003（5.2）
    w16(o + 48, 5); w16(o + 50, 2);
    w32(o + 56, reloc + x64_up(rel.len, 0x1000u));
    w32(o + 60, 0x400u);
    w16(o + 68, gui ? 2 : 3);
    w16(o + 70, 0x0140u); // DYNAMIC_BASE | NX_COMPAT
    w64(o + 72, 0x100000u);
    w64(o + 80, 0x10000u);
    w64(o + 88, 0x100000u);
    w64(o + 96, 0x10000u);
    w32(o + 108, 16);
    for (int i = 0; i < 16; i++) {
        if (dir[i][1] == 0) continue;
        w32(o + 112 + i * 8, dir[i][0]);
        w32(o + 116 + i * 8, dir[i][1]);
    }
    uint32_t at = 0x400u;
    uint8_t *s = img + 0x188;
    for (int i = 0; i < 6; i++) {
        if (secs[i].vsize == 0) continue;
        const uint32_t raw = x64_up(secs[i].b->len, 0x200u);
        memcpy(s, secs[i].name, strlen(secs[i].name));
        w32(s + 8, secs[i].vsize);
        w32(s + 12, secs[i].rva);
        w32(s + 16, raw);
        w32(s + 20, raw ? at : 0u);
        w32(s + 36, secs[i].chars);
        if (secs[i].b->len) memcpy(img + at, secs[i].b->data, secs[i].b->len);
        at += raw;
        s += 40;
    }
    ok = x64_write_all(out_path, img, total, false, c->diag);
done:
    free(img);
    free(rva);
    free(rd.data); free(pd.data); free(id.data); free(rel.data);
    return ok;
}
