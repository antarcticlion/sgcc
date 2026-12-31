// target_i386_fmt.inc — Binary format writers for i386 (ELF32, flat, Win32 PE32, DOS32 LE, ELF32 .o)
// Included by target_i386.c (MIT License)

#if !defined(_WIN32) && !defined(SGCC_BUILD_SGX)
#include <sys/stat.h>
#endif

static uint32_t i386_align_up(uint32_t v, uint32_t a) {
    return (a <= 1u) ? v : ((v + a - 1u) & ~(a - 1u));
}

static void w16le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void w32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static bool i386_write_all(const char *path, const uint8_t *data, size_t len,
                           bool make_exec, sgcc_diag_t *diag) {
    FILE *fp = fopen(path, "wb");
    if (!fp) {
        sgcc_error(diag, NULL, 0, "cannot open '%s' for writing", path);
        return false;
    }
    bool ok = (len == 0 || fwrite(data, 1, len, fp) == len);
    fclose(fp);
    if (!ok) {
        sgcc_error(diag, NULL, 0, "cannot write '%s'", path);
        return false;
    }
#if !defined(_WIN32) && !defined(SGCC_BUILD_SGX)
    if (make_exec) (void)chmod(path, 0755);
#else
    (void)make_exec;
#endif
    return true;
}

// Resolve a symbol's VMA given section base VMAs (text_vma, ro_vma, data_vma, bss_vma)
static bool i386_sym_vma(const i386_ctx_t *c, const char *name,
                         uint32_t text_vma, uint32_t ro_vma,
                         uint32_t data_vma, uint32_t bss_vma,
                         uint32_t *out_vma, int *out_sec, uint32_t *out_off) {
    int si = i386_find_sym(c, name);
    if (si < 0) return false;
    const i386_sym_t *s = &c->syms[si];
    uint32_t base = text_vma;
    if (s->sec == I386_SEC_RODATA) base = ro_vma;
    else if (s->sec == I386_SEC_DATA) base = data_vma;
    else if (s->sec == I386_SEC_BSS) base = bss_vma;
    if (out_vma) *out_vma = base + s->off;
    if (out_sec) *out_sec = s->sec;
    if (out_off) *out_off = s->off;
    return true;
}

// =========================================================================
// 1. Linux i386 static ELF32 ET_EXEC
// =========================================================================
static bool i386_write_elf32(i386_ctx_t *c, const char *out_path, sgcc_diag_t *diag) {
    const uint32_t base_vma = 0x08048000u;
    const uint32_t hdr_size = 52u + 2u * 32u; // Ehdr + 2 Phdrs = 116
    const uint32_t text_off = i386_align_up(hdr_size, 16u); // 0x80
    const uint32_t text_vma = base_vma + text_off;
    const uint32_t ro_off = i386_align_up(text_off + c->code.len, 16u);
    const uint32_t ro_vma = base_vma + ro_off;
    const uint32_t rx_filesz = ro_off + c->rodata.len;

    const uint32_t data_file_off = i386_align_up(rx_filesz, 0x1000u);
    const uint32_t data_vma = base_vma + data_file_off;
    const uint32_t bss_off = i386_align_up(c->data.len, 16u);
    const uint32_t bss_vma = data_vma + bss_off;
    const uint32_t rw_filesz = c->data.len;
    const uint32_t rw_memsz = bss_off + c->bss_len;

    // Patch code fixups
    for (int i = 0; i < c->nfix; i++) {
        const i386_fix_t *f = &c->fix[i];
        uint32_t tv = 0;
        if (!i386_sym_vma(c, f->sym, text_vma, ro_vma, data_vma, bss_vma, &tv, NULL, NULL)) {
            sgcc_error(diag, NULL, 0, "i386: undefined symbol '%s'", f->sym);
            return false;
        }
        uint32_t val = tv + (uint32_t)f->addend;
        if (f->kind == I386_FX_REL32) {
            uint32_t pc = text_vma + f->off + 4u;
            val = val - pc;
        }
        w32le(c->code.data + f->off, val);
    }
    // Patch global data/rodata relocations
    for (int i = 0; i < c->ngrel; i++) {
        const i386_grel_t *r = &c->grel[i];
        uint32_t tv = 0;
        if (!i386_sym_vma(c, r->sym, text_vma, ro_vma, data_vma, bss_vma, &tv, NULL, NULL)) {
            sgcc_error(diag, NULL, 0, "i386: undefined global reloc symbol '%s'", r->sym);
            return false;
        }
        uint8_t *dst = (r->sec == I386_SEC_RODATA) ? c->rodata.data : c->data.data;
        w32le(dst + r->off, tv + (uint32_t)r->addend);
    }

    uint32_t entry_vma = text_vma;
    (void)i386_sym_vma(c, "_start", text_vma, ro_vma, data_vma, bss_vma, &entry_vma, NULL, NULL);

    uint32_t total_file = (rw_filesz > 0 || rw_memsz > 0) ? (data_file_off + rw_filesz) : rx_filesz;
    uint8_t *img = (uint8_t *)calloc(1, total_file);
    if (!img) { sgcc_error(diag, NULL, 0, "out of memory"); return false; }

    // ELF32 Header (52 bytes)
    img[0] = 0x7F; img[1] = 'E'; img[2] = 'L'; img[3] = 'F';
    img[4] = 1; // ELFCLASS32
    img[5] = 1; // ELFDATA2LSB
    img[6] = 1; // EV_CURRENT
    img[7] = 0; // ELFOSABI_NONE (SYSV)
    w16le(img + 16, 2);        // ET_EXEC
    w16le(img + 18, 3);        // EM_386
    w32le(img + 20, 1);        // EV_CURRENT
    w32le(img + 24, entry_vma);// e_entry
    w32le(img + 28, 52);       // e_phoff
    w32le(img + 32, 0);        // e_shoff
    w32le(img + 36, 0);        // e_flags
    w16le(img + 40, 52);       // e_ehsize
    w16le(img + 42, 32);       // e_phentsize
    w16le(img + 44, (rw_memsz > 0 || rw_filesz > 0) ? 2 : 1); // e_phnum
    w16le(img + 46, 40);       // e_shentsize
    w16le(img + 48, 0);        // e_shnum
    w16le(img + 50, 0);        // e_shstrndx

    // Phdr 0: PT_LOAD (RX)
    uint8_t *ph0 = img + 52;
    w32le(ph0 + 0, 1);         // PT_LOAD
    w32le(ph0 + 4, 0);         // p_offset
    w32le(ph0 + 8, base_vma);  // p_vaddr
    w32le(ph0 + 12, base_vma); // p_paddr
    w32le(ph0 + 16, rx_filesz);// p_filesz
    w32le(ph0 + 20, rx_filesz);// p_memsz
    w32le(ph0 + 24, 5);        // PF_R | PF_X
    w32le(ph0 + 28, 0x1000u);  // p_align

    // Phdr 1: PT_LOAD (RW)
    if (rw_memsz > 0 || rw_filesz > 0) {
        uint8_t *ph1 = img + 84;
        w32le(ph1 + 0, 1);            // PT_LOAD
        w32le(ph1 + 4, data_file_off);// p_offset
        w32le(ph1 + 8, data_vma);     // p_vaddr
        w32le(ph1 + 12, data_vma);    // p_paddr
        w32le(ph1 + 16, rw_filesz);   // p_filesz
        w32le(ph1 + 20, rw_memsz);    // p_memsz
        w32le(ph1 + 24, 6);           // PF_R | PF_W
        w32le(ph1 + 28, 0x1000u);     // p_align
    }

    if (c->code.len > 0) memcpy(img + text_off, c->code.data, c->code.len);
    if (c->rodata.len > 0) memcpy(img + ro_off, c->rodata.data, c->rodata.len);
    if (c->data.len > 0) memcpy(img + data_file_off, c->data.data, c->data.len);

    bool ok = i386_write_all(out_path, img, total_file, true, diag);
    free(img);
    return ok;
}

// =========================================================================
// 2. Flat 32-bit binary (--fmt=flat)
// =========================================================================
static bool i386_write_flat(i386_ctx_t *c, const char *out_path, sgcc_diag_t *diag) {
    const uint32_t text_vma = 0u;
    const uint32_t ro_vma = i386_align_up(c->code.len, 16u);
    const uint32_t data_vma = i386_align_up(ro_vma + c->rodata.len, 16u);
    const uint32_t bss_vma = i386_align_up(data_vma + c->data.len, 16u);
    const uint32_t total = data_vma + c->data.len;

    for (int i = 0; i < c->nfix; i++) {
        const i386_fix_t *f = &c->fix[i];
        uint32_t tv = 0;
        if (!i386_sym_vma(c, f->sym, text_vma, ro_vma, data_vma, bss_vma, &tv, NULL, NULL)) {
            sgcc_error(diag, NULL, 0, "i386: undefined symbol '%s'", f->sym);
            return false;
        }
        uint32_t val = tv + (uint32_t)f->addend;
        if (f->kind == I386_FX_REL32) val -= (text_vma + f->off + 4u);
        w32le(c->code.data + f->off, val);
    }
    for (int i = 0; i < c->ngrel; i++) {
        const i386_grel_t *r = &c->grel[i];
        uint32_t tv = 0;
        if (!i386_sym_vma(c, r->sym, text_vma, ro_vma, data_vma, bss_vma, &tv, NULL, NULL)) {
            sgcc_error(diag, NULL, 0, "i386: undefined global reloc symbol '%s'", r->sym);
            return false;
        }
        uint8_t *dst = (r->sec == I386_SEC_RODATA) ? c->rodata.data : c->data.data;
        w32le(dst + r->off, tv + (uint32_t)r->addend);
    }
    uint8_t *img = (uint8_t *)calloc(1, total > 0 ? total : 1);
    if (!img) { sgcc_error(diag, NULL, 0, "out of memory"); return false; }
    if (c->code.len > 0) memcpy(img + text_vma, c->code.data, c->code.len);
    if (c->rodata.len > 0) memcpy(img + ro_vma, c->rodata.data, c->rodata.len);
    if (c->data.len > 0) memcpy(img + data_vma, c->data.data, c->data.len);
    bool ok = i386_write_all(out_path, img, total, false, diag);
    free(img);
    return ok;
}

// =========================================================================
// 3. Windows 32-bit PE32 (.EXE / .DLL)
// =========================================================================
static const uint8_t k_dos_stub_128[128] = {
    // Minimal 16-bit DOS MZ header + "This program cannot be run in DOS mode." stub
    0x4D, 0x5A, 0x80, 0x00, 0x01, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00,
    0xB8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00,
    // DOS stub code at 0x40: PUSH CS; POP DS; MOV DX, 0x0E; MOV AH, 9; INT 21h; MOV AX, 4C01h; INT 21h
    0x0E, 0x1F, 0xBA, 0x0E, 0x00, 0xB4, 0x09, 0xCD, 0x21, 0xB8, 0x01, 0x4C, 0xCD, 0x21,
    'T','h','i','s',' ','p','r','o','g','r','a','m',' ','c','a','n','n','o','t',' ',
    'b','e',' ','r','u','n',' ','i','n',' ','D','O','S',' ','m','o','d','e','.','\r','\n','$',
    0, 0, 0, 0, 0, 0, 0, 0
};

static int cmp_u32(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x < y) ? -1 : (x > y ? 1 : 0);
}

typedef struct {
    const char *name;
    uint32_t rva;
} pe_exp_t;

static int cmp_pe_exp(const void *a, const void *b) {
    return strcmp(((const pe_exp_t *)a)->name, ((const pe_exp_t *)b)->name);
}

static bool i386_write_pe32(i386_ctx_t *c, const char *out_path,
                            bool is_dll, bool is_gui, const char *mod_name,
                            sgcc_diag_t *diag) {
    const uint32_t image_base = is_dll ? 0x10000000u : 0x00400000u;
    const uint32_t sec_align = 0x1000u;
    const uint32_t file_align = 0x200u;
    const uint32_t hdr_size = 0x400u; // Fits DOS stub + PE hdr + up to 15 sections

    // Section 1: .text
    const uint32_t text_rva = 0x1000u;
    const uint32_t text_vsize = c->code.len > 0 ? c->code.len : 1u;
    const uint32_t text_raw = i386_align_up(c->code.len, file_align);
    const uint32_t text_vma = image_base + text_rva;

    // Collect exports (sorted alphabetically)
    pe_exp_t *exps = NULL;
    int nexps = 0;
    if (c->nexp > 0) {
        exps = (pe_exp_t *)calloc((size_t)c->nexp, sizeof(*exps));
        for (int i = 0; i < c->nexp; i++) {
            uint32_t tv = 0;
            if (i386_sym_vma(c, c->exps[i], text_rva, 0, 0, 0, &tv, NULL, NULL)) {
                exps[nexps].name = c->exps[i];
                exps[nexps].rva = tv;
                nexps++;
            }
        }
        if (nexps > 1) qsort(exps, (size_t)nexps, sizeof(*exps), cmp_pe_exp);
    }

    // Section 2: .rdata (rodata + optional Export Directory)
    const uint32_t rdata_rva = text_rva + i386_align_up(text_vsize, sec_align);
    const uint32_t rdata_vma = image_base + rdata_rva;
    i386_buf_t rdata_buf = {0};
    if (c->rodata.len > 0) b_bytes(&rdata_buf, c->rodata.data, c->rodata.len);
    uint32_t edata_rva = 0, edata_size = 0;
    if (nexps > 0) {
        while (rdata_buf.len & 3u) b_u8(&rdata_buf, 0);
        uint32_t ed_start = rdata_buf.len;
        edata_rva = rdata_rva + ed_start;
        // 40-byte IMAGE_EXPORT_DIRECTORY
        uint32_t eat_off = ed_start + 40u;
        uint32_t npt_off = eat_off + (uint32_t)nexps * 4u;
        uint32_t ord_off = npt_off + (uint32_t)nexps * 4u;
        uint32_t str_off = ord_off + (uint32_t)nexps * 2u;
        const char *mname = (mod_name && *mod_name) ? mod_name : "sgcc.dll";
        uint32_t mname_rva = rdata_rva + str_off;
        uint32_t cur_str = str_off + (uint32_t)strlen(mname) + 1u;

        b_u32(&rdata_buf, 0);                      // Characteristics
        b_u32(&rdata_buf, 0);                      // TimeDateStamp
        b_u16(&rdata_buf, 0); b_u16(&rdata_buf, 0);// Major/MinorVersion
        b_u32(&rdata_buf, mname_rva);              // Name RVA
        b_u32(&rdata_buf, 1);                      // Ordinal Base
        b_u32(&rdata_buf, (uint32_t)nexps);        // NumberOfFunctions
        b_u32(&rdata_buf, (uint32_t)nexps);        // NumberOfNames
        b_u32(&rdata_buf, rdata_rva + eat_off);    // AddressOfFunctions
        b_u32(&rdata_buf, rdata_rva + npt_off);    // AddressOfNames
        b_u32(&rdata_buf, rdata_rva + ord_off);    // AddressOfNameOrdinals
        for (int i = 0; i < nexps; i++) b_u32(&rdata_buf, exps[i].rva);
        for (int i = 0; i < nexps; i++) {
            b_u32(&rdata_buf, rdata_rva + cur_str);
            cur_str += (uint32_t)strlen(exps[i].name) + 1u;
        }
        for (int i = 0; i < nexps; i++) b_u16(&rdata_buf, (uint16_t)i);
        b_bytes(&rdata_buf, mname, (uint32_t)strlen(mname) + 1u);
        for (int i = 0; i < nexps; i++) {
            b_bytes(&rdata_buf, exps[i].name, (uint32_t)strlen(exps[i].name) + 1u);
        }
        edata_size = rdata_buf.len - ed_start;
    }
    free(exps);
    const bool has_rdata = (rdata_buf.len > 0);
    const uint32_t rdata_vsize = rdata_buf.len;
    const uint32_t rdata_raw = has_rdata ? i386_align_up(rdata_buf.len, file_align) : 0u;

    // Section 3: .data (+ BSS)
    uint32_t cur_rva = has_rdata ? (rdata_rva + i386_align_up(rdata_vsize, sec_align))
                                 : (text_rva + i386_align_up(text_vsize, sec_align));
    const uint32_t data_rva = cur_rva;
    const uint32_t data_vma = image_base + data_rva;
    const uint32_t bss_off = i386_align_up(c->data.len, 16u);
    const uint32_t bss_vma = data_vma + bss_off;
    const uint32_t data_vsize = bss_off + c->bss_len;
    const bool has_data = (data_vsize > 0);
    const uint32_t data_raw = (c->data.len > 0) ? i386_align_up(c->data.len, file_align) : 0u;
    if (has_data) cur_rva = data_rva + i386_align_up(data_vsize, sec_align);

    // Section 4: .idata (grouped by DLL)
    const uint32_t idata_rva = cur_rva;
    i386_buf_t idata_buf = {0};
    uint32_t iat_dir_rva = 0, iat_dir_size = 0;
    if (c->nimp > 0) {
        // Group distinct DLLs in order of appearance
        const char *dlls[64];
        int ndlls = 0;
        for (int i = 0; i < c->nimp; i++) {
            bool seen = false;
            for (int d = 0; d < ndlls; d++) {
                if (strcmp(dlls[d], c->imps[i].dll) == 0) { seen = true; break; }
            }
            if (!seen && ndlls < 64) dlls[ndlls++] = c->imps[i].dll;
        }
        int dll_counts[64];
        int total_slots = 0;
        for (int d = 0; d < ndlls; d++) {
            dll_counts[d] = 0;
            for (int i = 0; i < c->nimp; i++)
                if (strcmp(c->imps[i].dll, dlls[d]) == 0) dll_counts[d]++;
            total_slots += dll_counts[d] + 1;
        }
        uint32_t idt_size = (uint32_t)(ndlls + 1) * 20u;
        uint32_t ilt_off = idt_size;
        uint32_t iat_off = ilt_off + (uint32_t)total_slots * 4u;
        uint32_t names_off = iat_off + (uint32_t)total_slots * 4u;
        iat_dir_rva = idata_rva + iat_off;
        iat_dir_size = (uint32_t)total_slots * 4u;

        // Pre-allocate IDT + ILT + IAT
        for (uint32_t k = 0; k < names_off; k++) b_u8(&idata_buf, 0);

        uint32_t ilt_cur = ilt_off;
        uint32_t iat_cur = iat_off;
        for (int d = 0; d < ndlls; d++) {
            uint32_t dll_name_rva = idata_rva + idata_buf.len;
            b_bytes(&idata_buf, dlls[d], (uint32_t)strlen(dlls[d]) + 1u);
            if (idata_buf.len & 1u) b_u8(&idata_buf, 0);

            uint8_t *idt = idata_buf.data + (uint32_t)d * 20u;
            w32le(idt + 0, idata_rva + ilt_cur); // OriginalFirstThunk (ILT)
            w32le(idt + 4, 0);                   // TimeDateStamp
            w32le(idt + 8, 0);                   // ForwarderChain
            w32le(idt + 12, dll_name_rva);       // Name RVA
            w32le(idt + 16, idata_rva + iat_cur);// FirstThunk (IAT)

            for (int i = 0; i < c->nimp; i++) {
                if (strcmp(c->imps[i].dll, dlls[d]) != 0) continue;
                uint32_t hn_rva = idata_rva + idata_buf.len;
                b_u16(&idata_buf, 0); // Hint = 0
                b_bytes(&idata_buf, c->imps[i].sym, (uint32_t)strlen(c->imps[i].sym) + 1u);
                if (idata_buf.len & 1u) b_u8(&idata_buf, 0);

                w32le(idata_buf.data + ilt_cur, hn_rva);
                w32le(idata_buf.data + iat_cur, hn_rva);
                c->imps[i].iat_rva = idata_rva + iat_cur;
                ilt_cur += 4u;
                iat_cur += 4u;
            }
            ilt_cur += 4u; // NULL terminator
            iat_cur += 4u;
        }
    }
    const bool has_idata = (idata_buf.len > 0);
    const uint32_t idata_vsize = idata_buf.len;
    const uint32_t idata_raw = has_idata ? i386_align_up(idata_buf.len, file_align) : 0u;
    if (has_idata) cur_rva = idata_rva + i386_align_up(idata_vsize, sec_align);

    // Patch code fixups and collect base relocation RVAs
    uint32_t *rel_rvas = NULL;
    int n_rel = 0, cap_rel = 0;
    for (int i = 0; i < c->nfix; i++) {
        const i386_fix_t *f = &c->fix[i];
        if (f->kind == I386_FX_IAT32) {
            int ii = i386_find_import(c, f->sym);
            if (ii < 0) {
                sgcc_error(diag, NULL, 0, "i386-pe: missing import '%s'", f->sym);
                free(rdata_buf.data); free(idata_buf.data); free(rel_rvas);
                return false;
            }
            w32le(c->code.data + f->off, image_base + c->imps[ii].iat_rva);
            if (n_rel >= cap_rel) {
                cap_rel = cap_rel ? cap_rel * 2 : 64;
                rel_rvas = (uint32_t *)realloc(rel_rvas, (size_t)cap_rel * sizeof(uint32_t));
            }
            rel_rvas[n_rel++] = text_rva + f->off;
            continue;
        }
        uint32_t tv = 0;
        if (!i386_sym_vma(c, f->sym, text_vma, rdata_vma, data_vma, bss_vma, &tv, NULL, NULL)) {
            sgcc_error(diag, NULL, 0, "i386-pe: undefined symbol '%s'", f->sym);
            free(rdata_buf.data); free(idata_buf.data); free(rel_rvas);
            return false;
        }
        uint32_t val = tv + (uint32_t)f->addend;
        if (f->kind == I386_FX_REL32) {
            val -= (text_vma + f->off + 4u);
        } else {
            if (n_rel >= cap_rel) {
                cap_rel = cap_rel ? cap_rel * 2 : 64;
                rel_rvas = (uint32_t *)realloc(rel_rvas, (size_t)cap_rel * sizeof(uint32_t));
            }
            rel_rvas[n_rel++] = text_rva + f->off;
        }
        w32le(c->code.data + f->off, val);
    }
    for (int i = 0; i < c->ngrel; i++) {
        const i386_grel_t *r = &c->grel[i];
        uint32_t tv = 0;
        if (!i386_sym_vma(c, r->sym, text_vma, rdata_vma, data_vma, bss_vma, &tv, NULL, NULL)) {
            sgcc_error(diag, NULL, 0, "i386-pe: undefined global reloc symbol '%s'", r->sym);
            free(rdata_buf.data); free(idata_buf.data); free(rel_rvas);
            return false;
        }
        uint8_t *dst = (r->sec == I386_SEC_RODATA) ? rdata_buf.data : c->data.data;
        w32le(dst + r->off, tv + (uint32_t)r->addend);
        if (n_rel >= cap_rel) {
            cap_rel = cap_rel ? cap_rel * 2 : 64;
            rel_rvas = (uint32_t *)realloc(rel_rvas, (size_t)cap_rel * sizeof(uint32_t));
        }
        rel_rvas[n_rel++] = ((r->sec == I386_SEC_RODATA) ? rdata_rva : data_rva) + r->off;
    }

    // Section 5: .reloc
    const uint32_t reloc_rva = cur_rva;
    i386_buf_t reloc_buf = {0};
    if (n_rel > 0) {
        qsort(rel_rvas, (size_t)n_rel, sizeof(uint32_t), cmp_u32);
        int i = 0;
        while (i < n_rel) {
            uint32_t page = rel_rvas[i] & ~0xFFFu;
            int j = i;
            while (j < n_rel && (rel_rvas[j] & ~0xFFFu) == page) j++;
            int cnt = j - i;
            int padded = (cnt + 1) & ~1; // align block to 4 bytes
            uint32_t blk_sz = 8u + (uint32_t)padded * 2u;
            b_u32(&reloc_buf, page);
            b_u32(&reloc_buf, blk_sz);
            for (int k = i; k < j; k++) {
                b_u16(&reloc_buf, (uint16_t)(0x3000u | (rel_rvas[k] & 0xFFFu)));
            }
            if (padded > cnt) b_u16(&reloc_buf, 0); // IMAGE_REL_BASED_ABSOLUTE pad
            i = j;
        }
    }
    free(rel_rvas);
    const bool has_reloc = (reloc_buf.len > 0);
    const uint32_t reloc_vsize = reloc_buf.len;
    const uint32_t reloc_raw = has_reloc ? i386_align_up(reloc_buf.len, file_align) : 0u;
    if (has_reloc) cur_rva = reloc_rva + i386_align_up(reloc_vsize, sec_align);
    const uint32_t size_of_image = cur_rva;

    // Build section table
    typedef struct {
        const char *name;
        uint32_t vsize, rva, raw_sz, raw_ptr, chars;
        const uint8_t *src;
        uint32_t src_len;
    } pe_sec_t;
    pe_sec_t secs[5];
    int nsec = 0;
    uint32_t fpos = hdr_size;
    secs[nsec++] = (pe_sec_t){".text", text_vsize, text_rva, text_raw, fpos, 0x60000020u,
                              c->code.data, c->code.len};
    fpos += text_raw;
    if (has_rdata) {
        secs[nsec++] = (pe_sec_t){".rdata", rdata_vsize, rdata_rva, rdata_raw, fpos, 0x40000040u,
                                  rdata_buf.data, rdata_buf.len};
        fpos += rdata_raw;
    }
    if (has_data) {
        secs[nsec++] = (pe_sec_t){".data", data_vsize, data_rva, data_raw,
                                  data_raw ? fpos : 0u,
                                  data_raw ? 0xC0000040u : 0xC0000080u,
                                  c->data.data, c->data.len};
        fpos += data_raw;
    }
    if (has_idata) {
        secs[nsec++] = (pe_sec_t){".idata", idata_vsize, idata_rva, idata_raw, fpos, 0xC0000040u,
                                  idata_buf.data, idata_buf.len};
        fpos += idata_raw;
    }
    if (has_reloc) {
        secs[nsec++] = (pe_sec_t){".reloc", reloc_vsize, reloc_rva, reloc_raw, fpos, 0x42000040u,
                                  reloc_buf.data, reloc_buf.len};
        fpos += reloc_raw;
    }

    uint32_t entry_vma = text_vma;
    (void)i386_sym_vma(c, "_start", text_vma, rdata_vma, data_vma, bss_vma, &entry_vma, NULL, NULL);
    uint32_t entry_rva = entry_vma - image_base;

    uint8_t *img = (uint8_t *)calloc(1, fpos);
    if (!img) {
        free(rdata_buf.data); free(idata_buf.data); free(reloc_buf.data);
        sgcc_error(diag, NULL, 0, "out of memory");
        return false;
    }
    memcpy(img, k_dos_stub_128, sizeof k_dos_stub_128);
    // PE Signature at 0x80
    img[0x80] = 'P'; img[0x81] = 'E'; img[0x82] = 0; img[0x83] = 0;
    // COFF File Header at 0x84 (20 bytes)
    uint8_t *cf = img + 0x84;
    w16le(cf + 0, 0x014Cu); // IMAGE_FILE_MACHINE_I386
    w16le(cf + 2, (uint16_t)nsec);
    w32le(cf + 4, 0);
    w32le(cf + 8, 0);
    w32le(cf + 12, 0);
    w16le(cf + 16, 0x00E0u); // SizeOfOptionalHeader = 224
    w16le(cf + 18, is_dll ? 0x2102u : 0x0102u); // DLL|32BIT|EXEC or 32BIT|EXEC

    // Optional Header PE32 at 0x98 (224 bytes)
    uint8_t *oh = img + 0x98;
    w16le(oh + 0, 0x010Bu); // PE32 magic
    oh[2] = 1; oh[3] = 0;   // Linker version
    w32le(oh + 4, text_raw);
    w32le(oh + 8, rdata_raw + data_raw + idata_raw + reloc_raw);
    w32le(oh + 12, c->bss_len);
    w32le(oh + 16, entry_rva);
    w32le(oh + 20, text_rva);
    w32le(oh + 24, has_rdata ? rdata_rva : data_rva);
    w32le(oh + 28, image_base);
    w32le(oh + 32, sec_align);
    w32le(oh + 36, file_align);
    w16le(oh + 40, 4); w16le(oh + 42, 0); // OS version 4.0
    w16le(oh + 44, 0); w16le(oh + 46, 0); // Image version
    w16le(oh + 48, 4); w16le(oh + 50, 0); // Subsystem version 4.0
    w32le(oh + 52, 0);
    w32le(oh + 56, size_of_image);
    w32le(oh + 60, hdr_size);
    w32le(oh + 64, 0); // CheckSum
    w16le(oh + 68, is_gui ? 2u : 3u); // GUI=2, CUI=3
    w16le(oh + 70, 0); // DllCharacteristics
    w32le(oh + 72, 0x00100000u); // SizeOfStackReserve
    w32le(oh + 76, 0x00010000u); // SizeOfStackCommit
    w32le(oh + 80, 0x00100000u); // SizeOfHeapReserve
    w32le(oh + 84, 0x00010000u); // SizeOfHeapCommit
    w32le(oh + 88, 0);
    w32le(oh + 92, 16u); // NumberOfRvaAndSizes
    // Data Directories at oh + 96
    uint8_t *dd = oh + 96;
    if (edata_size > 0) { w32le(dd + 0 * 8, edata_rva); w32le(dd + 0 * 8 + 4, edata_size); }
    if (has_idata)      { w32le(dd + 1 * 8, idata_rva); w32le(dd + 1 * 8 + 4, idata_vsize); }
    if (has_reloc)      { w32le(dd + 5 * 8, reloc_rva); w32le(dd + 5 * 8 + 4, reloc_vsize); }
    if (iat_dir_size)   { w32le(dd + 12 * 8, iat_dir_rva); w32le(dd + 12 * 8 + 4, iat_dir_size); }

    // Section Headers at 0x178 (40 bytes each)
    for (int i = 0; i < nsec; i++) {
        uint8_t *sh = img + 0x178 + (uint32_t)i * 40u;
        size_t nl = strlen(secs[i].name);
        if (nl > 8) nl = 8;
        memcpy(sh, secs[i].name, nl);
        w32le(sh + 8, secs[i].vsize);
        w32le(sh + 12, secs[i].rva);
        w32le(sh + 16, secs[i].raw_sz);
        w32le(sh + 20, secs[i].raw_ptr);
        w32le(sh + 36, secs[i].chars);
        if (secs[i].raw_ptr && secs[i].src && secs[i].src_len) {
            memcpy(img + secs[i].raw_ptr, secs[i].src, secs[i].src_len);
        }
    }

    bool ok = i386_write_all(out_path, img, fpos, false, diag);
    free(img);
    free(rdata_buf.data);
    free(idata_buf.data);
    free(reloc_buf.data);
    return ok;
}

// =========================================================================
// 4. DOS32 Linear Executable (LE .EXE for DOS/4GW & DOS/32A)
// =========================================================================
typedef struct {
    uint32_t page;     // 0-based page index across all objects
    int16_t src_off;   // signed 16-bit offset within page
    uint8_t target_obj;// 1 = CODE+RODATA, 2 = DATA+BSS
    uint32_t target_off;
} le_fix_t;

static int cmp_le_fix(const void *a, const void *b) {
    const le_fix_t *x = (const le_fix_t *)a, *y = (const le_fix_t *)b;
    if (x->page != y->page) return (x->page < y->page) ? -1 : 1;
    return (x->src_off < y->src_off) ? -1 : (x->src_off > y->src_off ? 1 : 0);
}

static void le_add_fix(le_fix_t **arr, int *n, int *cap, uint32_t obj_page_base,
                       uint32_t site_off, uint8_t tgt_obj, uint32_t tgt_off) {
    uint32_t pg = site_off / 4096u;
    uint32_t in_pg = site_off % 4096u;
    // Emit record on primary page (and next page with negative src_off if crossing 4KB boundary)
    int passes = (in_pg > 4092u) ? 2 : 1;
    for (int p = 0; p < passes; p++) {
        if (*n >= *cap) {
            *cap = *cap ? (*cap * 2) : 64;
            *arr = (le_fix_t *)realloc(*arr, (size_t)(*cap) * sizeof(le_fix_t));
        }
        (*arr)[*n].page = obj_page_base + pg + (uint32_t)p;
        (*arr)[*n].src_off = (p == 0) ? (int16_t)in_pg : (int16_t)((int)in_pg - 4096);
        (*arr)[*n].target_obj = tgt_obj;
        (*arr)[*n].target_off = tgt_off;
        (*n)++;
    }
}

static bool i386_write_dos32_le(i386_ctx_t *c, const char *out_path, const char *mod_name,
                                sgcc_diag_t *diag) {
    const uint32_t page_sz = 4096u;
    const uint32_t ro_off = i386_align_up(c->code.len, 16u);
    const uint32_t obj1_len = ro_off + c->rodata.len;
    const uint32_t obj1_pages = (obj1_len + page_sz - 1u) / page_sz;
    const uint32_t n_obj1_pages = obj1_pages > 0 ? obj1_pages : 1u;

    const uint32_t bss_off = i386_align_up(c->data.len, 16u);
    const uint32_t stack_size = 0x10000u; // 64 KB stack
    const uint32_t obj2_vsize = i386_align_up(bss_off + c->bss_len + stack_size, 16u);
    const uint32_t obj2_init = c->data.len > 0 ? c->data.len : 4u;
    const uint32_t n_obj2_pages = (obj2_init + page_sz - 1u) / page_sz;
    const uint32_t total_pages = n_obj1_pages + n_obj2_pages;

    const uint32_t obj1_base = 0x00010000u;
    const uint32_t obj2_base = obj1_base + i386_align_up(n_obj1_pages * page_sz, 0x10000u);

    // Build flat Object 1 & Object 2 data buffers (zero-padded to full pages)
    uint8_t *obj1_buf = (uint8_t *)calloc(1, n_obj1_pages * page_sz);
    uint8_t *obj2_buf = (uint8_t *)calloc(1, n_obj2_pages * page_sz);
    if (!obj1_buf || !obj2_buf) {
        free(obj1_buf); free(obj2_buf);
        sgcc_error(diag, NULL, 0, "out of memory");
        return false;
    }
    if (c->code.len > 0) memcpy(obj1_buf, c->code.data, c->code.len);
    if (c->rodata.len > 0) memcpy(obj1_buf + ro_off, c->rodata.data, c->rodata.len);
    if (c->data.len > 0) memcpy(obj2_buf, c->data.data, c->data.len);

    le_fix_t *lfix = NULL;
    int nlfix = 0, cap_lfix = 0;

    // Resolve code fixups
    for (int i = 0; i < c->nfix; i++) {
        const i386_fix_t *f = &c->fix[i];
        uint32_t tv = 0, toff = 0;
        int tsec = 0;
        if (!i386_sym_vma(c, f->sym, obj1_base, obj1_base + ro_off,
                          obj2_base, obj2_base + bss_off, &tv, &tsec, &toff)) {
            sgcc_error(diag, NULL, 0, "i386-dos32: undefined symbol '%s'", f->sym);
            free(obj1_buf); free(obj2_buf); free(lfix);
            return false;
        }
        uint32_t val = tv + (uint32_t)f->addend;
        if (f->kind == I386_FX_REL32) {
            w32le(obj1_buf + f->off, val - (obj1_base + f->off + 4u));
        } else {
            w32le(obj1_buf + f->off, val);
            uint8_t tobj = (tsec == I386_SEC_TEXT || tsec == I386_SEC_RODATA) ? 1u : 2u;
            uint32_t obj_toff = (tsec == I386_SEC_RODATA ? ro_off :
                                 (tsec == I386_SEC_BSS ? bss_off : 0u)) + toff + (uint32_t)f->addend;
            le_add_fix(&lfix, &nlfix, &cap_lfix, 0, f->off, tobj, obj_toff);
        }
    }
    // Resolve global relocs
    for (int i = 0; i < c->ngrel; i++) {
        const i386_grel_t *r = &c->grel[i];
        uint32_t tv = 0, toff = 0;
        int tsec = 0;
        if (!i386_sym_vma(c, r->sym, obj1_base, obj1_base + ro_off,
                          obj2_base, obj2_base + bss_off, &tv, &tsec, &toff)) {
            sgcc_error(diag, NULL, 0, "i386-dos32: undefined global reloc symbol '%s'", r->sym);
            free(obj1_buf); free(obj2_buf); free(lfix);
            return false;
        }
        uint32_t val = tv + (uint32_t)r->addend;
        uint8_t tobj = (tsec == I386_SEC_TEXT || tsec == I386_SEC_RODATA) ? 1u : 2u;
        uint32_t obj_toff = (tsec == I386_SEC_RODATA ? ro_off :
                             (tsec == I386_SEC_BSS ? bss_off : 0u)) + toff + (uint32_t)r->addend;
        if (r->sec == I386_SEC_RODATA) {
            w32le(obj1_buf + ro_off + r->off, val);
            le_add_fix(&lfix, &nlfix, &cap_lfix, 0, ro_off + r->off, tobj, obj_toff);
        } else {
            w32le(obj2_buf + r->off, val);
            le_add_fix(&lfix, &nlfix, &cap_lfix, n_obj1_pages, r->off, tobj, obj_toff);
        }
    }

    if (nlfix > 1) qsort(lfix, (size_t)nlfix, sizeof(le_fix_t), cmp_le_fix);

    // Build LE Fixup Page Table + Fixup Record Table
    i386_buf_t fpt = {0}, frt = {0};
    int fi = 0;
    for (uint32_t pg = 0; pg < total_pages; pg++) {
        b_u32(&fpt, frt.len);
        while (fi < nlfix && lfix[fi].page == pg) {
            bool big_off = (lfix[fi].target_off >= 0x10000u);
            b_u8(&frt, 0x07); // 32-bit offset fixup
            b_u8(&frt, big_off ? 0x10 : 0x00); // internal ref, 32-bit or 16-bit target offset
            b_u16(&frt, (uint16_t)lfix[fi].src_off);
            b_u8(&frt, lfix[fi].target_obj);
            if (big_off) b_u32(&frt, lfix[fi].target_off);
            else         b_u16(&frt, (uint16_t)lfix[fi].target_off);
            fi++;
        }
    }
    b_u32(&fpt, frt.len);
    free(lfix);

    // Build LE tables relative to LE header (at file offset 0x80)
    const uint32_t le_hdr_off = 0x80u;
    const uint32_t le_hdr_len = 0xC4u; // 196 bytes

    // Resident Name Table: [len, name..., u16 ord=0, 0]
    const char *mname = (mod_name && *mod_name) ? mod_name : "SGCC32";
    char mup[32];
    size_t ml = 0;
    for (; mname[ml] && mname[ml] != '.' && ml + 1 < sizeof mup; ml++) {
        char ch = mname[ml];
        if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
        mup[ml] = ch;
    }
    if (ml == 0) { mup[0] = 'A'; ml = 1; }
    mup[ml] = 0;

    i386_buf_t le = {0};
    // Reserve 196-byte LE header
    for (uint32_t k = 0; k < le_hdr_len; k++) b_u8(&le, 0);

    // Object Table (2 * 24 = 48 bytes)
    uint32_t obj_tab_off = le.len;
    // Object 1: CODE+RODATA
    b_u32(&le, i386_align_up(obj1_len > 0 ? obj1_len : 1u, 4u)); // virtual_size
    b_u32(&le, obj1_base);   // reloc_base_addr
    b_u32(&le, 0x00002005u); // READ|EXEC|BIG_32BIT
    b_u32(&le, 1u);          // page_table_index (1-based)
    b_u32(&le, n_obj1_pages);// page_table_entries
    b_u32(&le, 0u);
    // Object 2: DATA+BSS+STACK
    b_u32(&le, obj2_vsize);  // virtual_size
    b_u32(&le, obj2_base);   // reloc_base_addr
    b_u32(&le, 0x00002003u); // READ|WRITE|BIG_32BIT
    b_u32(&le, n_obj1_pages + 1u);
    b_u32(&le, n_obj2_pages);
    b_u32(&le, 0u);

    // Object Page Table (4 bytes per LE page: [0, hi, lo, 0])
    uint32_t page_tab_off = le.len;
    for (uint32_t p = 1; p <= total_pages; p++) {
        b_u8(&le, 0);
        b_u8(&le, (uint8_t)((p >> 8) & 0xFFu));
        b_u8(&le, (uint8_t)(p & 0xFFu));
        b_u8(&le, 0);
    }

    // Resource Table (empty)
    uint32_t res_tab_off = le.len;
    // Resident Name Table
    uint32_t res_name_off = le.len;
    b_u8(&le, (uint8_t)ml);
    b_bytes(&le, mup, (uint32_t)ml);
    b_u16(&le, 0);
    b_u8(&le, 0);
    // Entry Table (empty: single 0 byte)
    uint32_t entry_tab_off = le.len;
    b_u8(&le, 0);
    uint32_t loader_sec_sz = le.len - obj_tab_off;

    // Fixup Page Table
    uint32_t fpt_off = le.len;
    b_bytes(&le, fpt.data, fpt.len);
    // Fixup Record Table
    uint32_t frt_off = le.len;
    if (frt.len > 0) b_bytes(&le, frt.data, frt.len);
    // Import Module Table (empty) & Import Procedure Name Table (single 0 byte)
    uint32_t imp_mod_off = le.len;
    uint32_t imp_proc_off = le.len;
    b_u8(&le, 0);
    uint32_t fixup_sec_sz = le.len - fpt_off;

    free(fpt.data);
    free(frt.data);

    // Data Pages start aligned to 16 bytes in file
    uint32_t data_pages_off = i386_align_up(le_hdr_off + le.len, 16u);
    uint32_t last_pg_sz = obj2_init % page_sz;
    if (last_pg_sz == 0) last_pg_sz = page_sz;

    uint32_t entry_off = 0;
    (void)i386_sym_vma(c, "_start", 0, ro_off, 0, 0, &entry_off, NULL, NULL);

    // Fill 196-byte LE Header
    uint8_t *lh = le.data;
    lh[0] = 'L'; lh[1] = 'E';
    lh[2] = 0; lh[3] = 0;                 // little-endian byte & word order
    w32le(lh + 0x04, 0);                  // format_level
    w16le(lh + 0x08, (uint16_t)(c->cpu_level >= 5 ? 4 : (c->cpu_level == 4 ? 3 : 2))); // 2=386, 3=486, 4=Pentium
    w16le(lh + 0x0A, 1);                  // os_type = OS/2 (DOS/4GW convention)
    w32le(lh + 0x0C, 0);                  // module_version
    w32le(lh + 0x10, 0x00000200u);        // module_flags
    w32le(lh + 0x14, total_pages);        // module_num_pages
    w32le(lh + 0x18, 1);                  // eip_object
    w32le(lh + 0x1C, entry_off);          // eip
    w32le(lh + 0x20, 2);                  // esp_object
    w32le(lh + 0x24, obj2_vsize);         // esp
    w32le(lh + 0x28, page_sz);            // page_size = 4096
    w32le(lh + 0x2C, last_pg_sz);         // last_page_size
    w32le(lh + 0x30, fixup_sec_sz);       // fixup_section_size
    w32le(lh + 0x34, 0);
    w32le(lh + 0x38, loader_sec_sz);      // loader_section_size
    w32le(lh + 0x3C, 0);
    w32le(lh + 0x40, obj_tab_off);
    w32le(lh + 0x44, 2);                  // object_count
    w32le(lh + 0x48, page_tab_off);
    w32le(lh + 0x4C, 0);
    w32le(lh + 0x50, res_tab_off);
    w32le(lh + 0x54, 0);
    w32le(lh + 0x58, res_name_off);
    w32le(lh + 0x5C, entry_tab_off);
    w32le(lh + 0x60, 0);
    w32le(lh + 0x64, 0);
    w32le(lh + 0x68, fpt_off);
    w32le(lh + 0x6C, frt_off);
    w32le(lh + 0x70, imp_mod_off);
    w32le(lh + 0x74, 0);
    w32le(lh + 0x78, imp_proc_off);
    w32le(lh + 0x7C, 0);
    w32le(lh + 0x80, data_pages_off);     // FILE offset from start of file!
    w32le(lh + 0x94, 2);                  // auto_ds_object = 2

    // Assemble final LE .EXE file
    uint32_t pages_bytes = (total_pages - 1u) * page_sz + last_pg_sz;
    uint32_t total_file = data_pages_off + pages_bytes;
    uint8_t *img = (uint8_t *)calloc(1, total_file);
    if (!img) {
        free(le.data); free(obj1_buf); free(obj2_buf);
        sgcc_error(diag, NULL, 0, "out of memory");
        return false;
    }
    memcpy(img, k_dos_stub_128, sizeof k_dos_stub_128);
    memcpy(img + le_hdr_off, le.data, le.len);
    memcpy(img + data_pages_off, obj1_buf, n_obj1_pages * page_sz);
    uint32_t obj2_file_bytes = (n_obj2_pages - 1u) * page_sz + last_pg_sz;
    memcpy(img + data_pages_off + n_obj1_pages * page_sz, obj2_buf, obj2_file_bytes);

    bool ok = i386_write_all(out_path, img, total_file, false, diag);
    free(img);
    free(le.data);
    free(obj1_buf);
    free(obj2_buf);
    return ok;
}

// =========================================================================
// 5. ELF32 Relocatable Object (.o) builder (-c)
// =========================================================================
static bool i386_build_elf_obj(i386_ctx_t *c, const sgcc_unit_t *unit,
                               uint8_t **out, uint32_t *out_len, sgcc_diag_t *diag) {
    uint32_t cpu_code = c->has_mmx ? 6u : (c->cpu_level >= 5 ? 5u : (c->cpu_level == 4 ? 4u : 0u));
    uint32_t fpu_code = c->has_fpu ? (c->cpu_level >= 5 ? 5u : (c->cpu_level == 4 ? 4u : 3u)) : 0u;
    uint32_t eflags = SGCC_ELF_I386_32BIT | cpu_code | (fpu_code << 8);
    sgcc_elf_module_t *m = sgcc_elf_module_new(SGCC_ELF_MACHINE_X86, eflags, false, diag);
    if (!m) return false;

    int s_text = sgcc_elf_module_add_section(m, ".text", 4, false, diag);
    int s_ro   = sgcc_elf_module_add_section(m, ".rodata", 8, false, diag);
    int s_data = sgcc_elf_module_add_section(m, ".data", 4, false, diag);
    int s_bss  = sgcc_elf_module_add_section(m, ".bss", 4, true, diag);
    if (s_text < 0 || s_ro < 0 || s_data < 0 || s_bss < 0) {
        sgcc_elf_module_free(m);
        return false;
    }

    if (c->code.len > 0) (void)sgcc_elf_module_reserve(m, s_text, c->code.len, 1, c->code.data, diag);
    if (c->rodata.len > 0) (void)sgcc_elf_module_reserve(m, s_ro, c->rodata.len, 1, c->rodata.data, diag);
    if (c->data.len > 0) (void)sgcc_elf_module_reserve(m, s_data, c->data.len, 1, c->data.data, diag);
    if (c->bss_len > 0) (void)sgcc_elf_module_reserve(m, s_bss, c->bss_len, 1, NULL, diag);

    for (int i = 0; i < c->nsym; i++) {
        const i386_sym_t *s = &c->syms[i];
        int si = (s->sec == I386_SEC_TEXT) ? s_text :
                 (s->sec == I386_SEC_RODATA) ? s_ro :
                 (s->sec == I386_SEC_DATA) ? s_data : s_bss;
        int bind = s->is_global ? SGCC_ELFB_GLOBAL : SGCC_ELFB_LOCAL;
        int type = (s->sec == I386_SEC_TEXT) ? SGCC_ELFT_FUNC : SGCC_ELFT_OBJECT;
        if (!sgcc_elf_module_add_symbol(m, s->name, si, s->off, 0, bind, type, diag)) {
            sgcc_elf_module_free(m);
            return false;
        }
    }

    // Standard i386 relocations: R_386_32 = 1, R_386_PC32 = 2
    for (int i = 0; i < c->nfix; i++) {
        const i386_fix_t *f = &c->fix[i];
        const char *sname = f->sym;
        if (unit && i386_find_sym(c, sname) < 0) {
            const char *lref = sgcc_libc_ref(unit, sname);
            if (lref) sname = lref;
        }
        uint32_t rtype = (f->kind == I386_FX_REL32) ? 2u : 1u;
        int32_t addend = (f->kind == I386_FX_REL32) ? (f->addend - 4) : f->addend;
        if (!sgcc_elf_module_add_reloc(m, s_text, f->off, rtype, sname, addend, diag)) {
            sgcc_elf_module_free(m);
            return false;
        }
    }
    for (int i = 0; i < c->ngrel; i++) {
        const i386_grel_t *r = &c->grel[i];
        const char *sname = r->sym;
        if (unit && i386_find_sym(c, sname) < 0) {
            const char *lref = sgcc_libc_ref(unit, sname);
            if (lref) sname = lref;
        }
        int si = (r->sec == I386_SEC_RODATA) ? s_ro : s_data;
        if (!sgcc_elf_module_add_reloc(m, si, r->off, 1u, sname, r->addend, diag)) {
            sgcc_elf_module_free(m);
            return false;
        }
    }

    bool ok = sgcc_elf_module_write(m, out, out_len, diag);
    sgcc_elf_module_free(m);
    return ok;
}
