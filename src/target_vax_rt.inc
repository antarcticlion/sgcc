// target_vax_rt.inc — VAX の実行時: 起動・システムコール・文字列・64 ビット整数・D_floating の補助 (MIT License)
// 1 かたまりは「名前:」で始まるアセンブラのソース。要る名前から辿って、足りないものだけを入れる。
// システムコールは 4.3BSD の番号（CHMK。引数は 4(ap) から、失敗は C = 1 で r0 = errno）。素の像も同じ。
// 名前が __vax_ で始まるもののうち putb・flush・udiv は JSB で呼び、r0・r1 のほかは壊さない。
static const char *const k_vax_rt[] = {
// ---- 始まりと終わり。(sp) = argc、そのあとに argv[]・0・envp[]・0 ----
"_start:\n .word 0\n movl (sp),r0\n movab 4(sp),r1\n pushal 4(r1)[r0]\n pushl r1\n pushl r0\n calls $3,main\n"
" pushl r0\n calls $1,exit\n",
"exit:\n_exit:\n .word 0\n jsb __vax_flush\n chmk $1\n",
"abort:\n .word 0\n pushl $134\n calls $1,exit\n",
// ---- 端末。行の終わりか、いっぱいになるまで溜める ----
"__vax_putb:\n movl __vax_on,r1\n movb r0,__vax_obuf[r1]\n incl __vax_on\n cmpb r0,$10\n jeql 1f\n cmpl __vax_on,$512\n"
" jlss 2f\n"
"1:\n__vax_flush:\n tstl __vax_on\n jeql 2f\n pushl __vax_on\n pushab __vax_obuf\n pushl $1\n calls $3,__sgcc_f_write\n"
" clrl __vax_on\n2: rsb\n",
"putchar:\n .word 0\n movzbl 4(ap),r0\n jsb __vax_putb\n movzbl 4(ap),r0\n ret\n",
"puts:\n .word 4\n movl 4(ap),r2\n1: movzbl (r2)+,r0\n jeql 2f\n jsb __vax_putb\n jbr 1b\n2: movl $10,r0\n jsb __vax_putb\n"
" clrl r0\n ret\n",
"putint:\n .word 4\n movl 4(ap),r2\n jgeq 1f\n movl $'-',r0\n jsb __vax_putb\n mnegl r2,r2\n1: pushl $0\n"
"2: movl r2,r0\n clrl r1\n ediv $10,r0,r2,r0\n pushab 48(r0)\n tstl r2\n jneq 2b\n"
"3: movl (sp)+,r0\n jeql 4f\n jsb __vax_putb\n jbr 3b\n4: ret\n",
// int __vax_errc(int c)。標準エラーへ 1 文字（溜めているものを先に出す）
"__vax_errc:\n .word 0\n jsb __vax_flush\n pushl $1\n pushab 4(ap)\n pushl $2\n calls $3,__sgcc_f_write\n"
" movzbl 4(ap),r0\n ret\n",
"getchar:\n__vax_getc:\n .word 0\n jsb __vax_flush\n subl2 $4,sp\n pushl $1\n pushab -4(fp)\n pushl $0\n calls $3,__sgcc_f_read\n"
" movl r0,r1\n mnegl $1,r0\n cmpl r1,$1\n jneq 1f\n movzbl -4(fp),r0\n1: ret\n",
// ---- ファイル・時刻・メモリ ----
"__vax_cerr:\n movl r0,errno\n mnegl $1,r0\n ret\n",
"__sgcc_f_read:\n .word 0\n chmk $3\n jcs 1f\n ret\n1: jmp __vax_cerr\n",
"__sgcc_f_write:\n .word 0\n chmk $4\n jcs 1f\n ret\n1: jmp __vax_cerr\n",
// int __sgcc_f_open(const char *path, int create)
"__sgcc_f_open:\n .word 0\n tstl 8(ap)\n jneq 2f\n clrl 8(ap)\n chmk $5\n jcs 1f\n ret\n1: jmp __vax_cerr\n"
"2: movzwl $0666,8(ap)\n chmk $8\n jcs 1b\n ret\n",
"__sgcc_f_close:\n .word 0\n chmk $6\n jcs 1f\n ret\n1: jmp __vax_cerr\n",
"__sgcc_f_remove:\n .word 0\n chmk $10\n jcs 1f\n ret\n1: jmp __vax_cerr\n",
"__sgcc_f_rename:\n .word 0\n chmk $128\n jcs 1f\n ret\n1: jmp __vax_cerr\n",
"__sgx_ms:\n .word 0\n subl2 $8,sp\n pushl $0\n pushal -8(fp)\n calls $2,1f\n mull3 $1000,-8(fp),r0\n divl3 $1000,-4(fp),r1\n"
" addl2 r1,r0\n ret\n1: .word 0\n chmk $116\n ret\n",
// データ領域を n バイト伸ばして、伸ばした分の先頭を返す（4 の倍数にそろえる。失敗は 0）
"__sgcc_f_mem:\n .word 4\n movl __vax_brk,r2\n jneq 1f\n movab __bss_end+3,r2\n bicl2 $3,r2\n1: addl3 4(ap),r2,-(sp)\n"
" calls $1,3f\n tstl r0\n jlss 2f\n addl3 4(ap),r2,__vax_brk\n movl r2,r0\n ret\n2: clrl r0\n ret\n"
"3: .word 0\n chmk $17\n jcs 4f\n clrl r0\n ret\n4: jmp __vax_cerr\n",
// ---- メモリと文字列。movc3 / movc5 は 1 回に 65535 バイトまで ----
"memcpy:\n .word 0x7c\n movl 12(ap),r6\n movl 8(ap),r1\n movl 4(ap),r3\n1: movzwl $65535,r2\n cmpl r6,r2\n jgequ 2f\n"
" movl r6,r2\n2: subl2 r2,r6\n movc3 r2,(r1),(r3)\n tstl r6\n jneq 1b\n movl 4(ap),r0\n ret\n",
// movc3 は重なっていても正しく写す。65535 バイトを超えて後ろへずらすときだけ、後ろのかたまりから
"memmove:\n .word 0x7c\n movl 12(ap),r6\n cmpl r6,$65535\n jgtru 1f\n movc3 r6,*8(ap),*4(ap)\n movl 4(ap),r0\n ret\n"
"1: subl3 8(ap),4(ap),r0\n cmpl r0,r6\n jlssu 2f\n pushl r6\n pushl 8(ap)\n pushl 4(ap)\n calls $3,memcpy\n ret\n"
"2: movzwl $65535,r2\n cmpl r6,r2\n jgequ 3f\n movl r6,r2\n3: subl2 r2,r6\n addl3 r6,8(ap),r1\n addl3 r6,4(ap),r3\n"
" movc3 r2,(r1),(r3)\n tstl r6\n jneq 2b\n movl 4(ap),r0\n ret\n",
"memset:\n .word 0x7c\n movl 12(ap),r6\n movl 4(ap),r3\n1: movzwl $65535,r2\n cmpl r6,r2\n jgequ 2f\n movl r6,r2\n"
"2: subl2 r2,r6\n movc5 $0,(r3),8(ap),r2,(r3)\n tstl r6\n jneq 1b\n movl 4(ap),r0\n ret\n",
"memcmp:\n .word 0\n movq 4(ap),r0\n1: decl 12(ap)\n jlss 2f\n cmpb (r0)+,(r1)+\n jeql 1b\n movzbl -(r0),r0\n movzbl -(r1),r1\n"
" subl2 r1,r0\n ret\n2: clrl r0\n ret\n",
"strlen:\n .word 0\n movl 4(ap),r0\n movl r0,r1\n1: tstb (r1)+\n jneq 1b\n subl3 r0,r1,r0\n decl r0\n ret\n",
"strcmp:\n .word 0\n movq 4(ap),r0\n1: cmpb (r0)+,(r1)+\n jneq 2f\n tstb -1(r0)\n jneq 1b\n clrl r0\n ret\n"
"2: movzbl -(r0),r0\n movzbl -(r1),r1\n subl2 r1,r0\n ret\n",
"strcpy:\n .word 0\n movq 4(ap),r0\n1: movb (r1)+,(r0)+\n jneq 1b\n movl 4(ap),r0\n ret\n",
"strncpy:\n .word 0\n movq 4(ap),r0\n1: decl 12(ap)\n jlss 3f\n movb (r1)+,(r0)+\n jneq 1b\n2: decl 12(ap)\n jlss 3f\n"
" clrb (r0)+\n jbr 2b\n3: movl 4(ap),r0\n ret\n",
// ---- setjmp: r2〜r11・ap・fp・戻り番地・sp ----
"setjmp:\n_setjmp:\n .word 0\n movl 4(ap),r0\n movq r2,(r0)+\n movq r4,(r0)+\n movq r6,(r0)+\n movq r8,(r0)+\n movq r10,(r0)+\n"
" movq 8(fp),(r0)+\n movl 16(fp),(r0)+\n movab 8(ap),(r0)\n clrl r0\n ret\n",
"longjmp:\n .word 0\n movl 8(ap),r0\n jneq 1f\n movl $1,r0\n1: movl 4(ap),r1\n movq (r1)+,r2\n movq (r1)+,r4\n movq (r1)+,r6\n"
" movq (r1)+,r8\n movq (r1)+,r10\n movq (r1)+,ap\n movl 4(r1),sp\n jmp *0(r1)\n",
// ---- 符号なしの割り算。r0 / r1 -> 商 r0、余り r1 ----
// ediv は符号つきなので、割る数が 2^31 以上か 1 のときは別にする（0 なら divl が例外を起こす）
"__vax_udiv:\n cmpl r1,$1\n jlequ 3f\n tstl r1\n jlss 1f\n pushl r1\n clrl r1\n ediv (sp)+,r0,r0,r1\n rsb\n"
"1: cmpl r0,r1\n jlssu 2f\n subl3 r1,r0,r1\n movl $1,r0\n rsb\n2: movl r0,r1\n clrl r0\n rsb\n"
"3: jeql 4f\n divl2 r1,r0\n4: clrl r1\n rsb\n",
// ---- 64 ビットの整数（番地渡し。out, a, b）----
"__sgcc_ll_not:\n .word 0\n movq *8(ap),r0\n mcoml r0,r0\n mcoml r1,r1\n movq r0,*4(ap)\n ret\n",
"__sgcc_ll_neg:\n .word 0\n movq *8(ap),r0\n mcoml r1,r1\n mnegl r0,r0\n jneq 1f\n incl r1\n1: movq r0,*4(ap)\n ret\n",
"__sgcc_ll_add:\n .word 4\n movq *8(ap),r0\n movl 12(ap),r2\n addl2 (r2)+,r0\n adwc (r2),r1\n movq r0,*4(ap)\n ret\n",
"__sgcc_ll_sub:\n .word 4\n movq *8(ap),r0\n movl 12(ap),r2\n subl2 (r2)+,r0\n sbwc (r2),r1\n movq r0,*4(ap)\n ret\n",
"__sgcc_ll_and:\n .word 0xc\n movq *8(ap),r0\n movq *12(ap),r2\n mcoml r2,r2\n mcoml r3,r3\n bicl2 r2,r0\n bicl2 r3,r1\n"
" movq r0,*4(ap)\n ret\n",
"__sgcc_ll_or:\n .word 4\n movq *8(ap),r0\n movl 12(ap),r2\n bisl2 (r2)+,r0\n bisl2 (r2),r1\n movq r0,*4(ap)\n ret\n",
"__sgcc_ll_xor:\n .word 4\n movq *8(ap),r0\n movl 12(ap),r2\n xorl2 (r2)+,r0\n xorl2 (r2),r1\n movq r0,*4(ap)\n ret\n",
// emul は符号つきなので、負に見える側の分を上位へ足し戻す
"__sgcc_ll_mul:\n .word 0x3c\n movq *8(ap),r2\n movq *12(ap),r4\n emul r2,r4,$0,r0\n tstl r2\n jgeq 1f\n addl2 r4,r1\n"
"1: tstl r4\n jgeq 2f\n addl2 r2,r1\n2: mull2 r2,r5\n addl2 r5,r1\n mull2 r4,r3\n addl2 r3,r1\n movq r0,*4(ap)\n ret\n",
"__sgcc_ll_shl:\n .word 0\n ashq 12(ap),*8(ap),*4(ap)\n ret\n",
"__sgcc_ll_sar:\n .word 0\n mnegl 12(ap),r0\n ashq r0,*8(ap),*4(ap)\n ret\n",
"__sgcc_ll_shr:\n .word 0xc\n movl 12(ap),r2\n movq *8(ap),r0\n bitl $63,r2\n jeql 2f\n mnegl r2,r3\n ashq r3,r0,r0\n"
" subl3 r2,$32,r3\n jleq 1f\n insv $0,r3,r2,r1\n jbr 2f\n1: clrl r1\n addl2 $32,r3\n mnegl r3,r2\n addl2 $32,r2\n"
" insv $0,r3,r2,r0\n2: movq r0,*4(ap)\n ret\n",
"__sgcc_ll_eq:\n .word 0xc\n movq *4(ap),r0\n movq *8(ap),r2\n xorl2 r2,r0\n xorl2 r3,r1\n bisl2 r0,r1\n jeql 1f\n clrl r0\n ret\n"
"1: movl $1,r0\n ret\n",
"__sgcc_ll_ne:\n .word 0xc\n movq *4(ap),r0\n movq *8(ap),r2\n xorl2 r2,r0\n xorl2 r3,r1\n bisl2 r1,r0\n jeql 1f\n movl $1,r0\n"
"1: ret\n",
"__sgcc_ll_ne0:\n .word 0\n movq *4(ap),r0\n bisl2 r1,r0\n jeql 1f\n movl $1,r0\n1: ret\n",
#define VX_RT_LLCMP(nm, lt, gt, last)                                                         \
    nm ":\n .word 0xc\n movq *4(ap),r0\n movq *8(ap),r2\n cmpl r1,r3\n " lt " 1f\n " gt " 2f\n cmpl r0,r2\n " last " 1f\n" \
    "2: clrl r0\n ret\n1: movl $1,r0\n ret\n"
VX_RT_LLCMP("__sgcc_ll_ltu", "jlssu", "jgtru", "jlssu"),
VX_RT_LLCMP("__sgcc_ll_leu", "jlssu", "jgtru", "jlequ"),
VX_RT_LLCMP("__sgcc_ll_lts", "jlss", "jgtr", "jlssu"),
VX_RT_LLCMP("__sgcc_ll_les", "jlss", "jgtr", "jlequ"),
"__sgcc_ll_from_s32:\n .word 0\n movl 8(ap),r0\n ashl $-31,r0,r1\n movq r0,*4(ap)\n ret\n",
"__sgcc_ll_from_u32:\n .word 0\n movl 8(ap),r0\n clrl r1\n movq r0,*4(ap)\n ret\n",
"__sgcc_ll_to_s32:\n__sgcc_ll_to_u32:\n .word 0\n movl *4(ap),r0\n ret\n",
// ---- D_floating ----
// 上位と下位を別々に変換して足す（丸めは最後の足し算の 1 回だけ）
#define VX_RT_LL2D(nm, hi)                                                                    \
    nm "\n .word 0xc\n movl 8(ap),r0\n cvtld 4(r0),r2\n" hi " muld2 $0d4294967296.0,r2\n cvtld (r0),r0\n jgeq 2f\n" \
    " addd2 $0d4294967296.0,r0\n2: addd2 r2,r0\n movq r0,*4(ap)\n ret\n"
VX_RT_LL2D("__sgcc_f64_from_s64:\n__sgcc_s64_to_f64:", ""),
VX_RT_LL2D("__sgcc_f64_from_u64:\n__sgcc_u64_to_f64:", " jgeq 1f\n addd2 $0d4294967296.0,r2\n1:"),
// 上位は 2^32 で割った整数部、下位は残り。cvtdl は、はみ出しても下位 32 ビットが正しい
"__sgcc_f64_to_u64:\n .word 0\n tstd *8(ap)\n jgtr 1f\n clrq *4(ap)\n ret\n1: movq 4(ap),-(sp)\n calls $2,__sgcc_f64_to_s64\n ret\n",
"__sgcc_f64_to_s64:\n .word 0x7c\n movd *8(ap),r2\n jgeq 1f\n mnegd r2,r2\n1: muld3 $0d2.3283064365386962890625e-10,r2,r0\n"
" cvtdl r0,r6\n cvtld r6,r0\n jgeq 2f\n addd2 $0d4294967296.0,r0\n2: muld2 $0d4294967296.0,r0\n subd2 r0,r2\n cvtdl r2,r0\n"
" movl r6,r1\n tstd *8(ap)\n jgeq 3f\n mcoml r1,r1\n mnegl r0,r0\n jneq 3f\n incl r1\n3: movq r0,*4(ap)\n ret\n",
// 平方根: 指数と仮数の上位を半分にした値から、ニュートン法を F で 2 回、D で 2 回
"__sgcc_f64_sqrt:\n .word 0x3c\n movd *8(ap),r2\n jgtr 1f\n clrq *4(ap)\n ret\n1: movzwl r2,r0\n ashl $-1,r0,r0\n addl2 $0x203b,r0\n"
" cvtdf r2,r4\n divf3 r0,r4,r1\n addf2 r1,r0\n mulf2 $0f0.5,r0\n divf3 r0,r4,r1\n addf2 r1,r0\n mulf2 $0f0.5,r0\n cvtfd r0,r0\n"
" divd3 r0,r2,r4\n addd2 r4,r0\n muld2 $0d0.5,r0\n divd3 r0,r2,r4\n addd2 r4,r0\n muld2 $0d0.5,r0\n movd r0,*4(ap)\n ret\n",
"__sgcc_f32_sqrt:\n .word 0\n subl2 $16,sp\n cvtfd *8(ap),-8(fp)\n pushab -8(fp)\n pushab -16(fp)\n calls $2,__sgcc_f64_sqrt\n"
" cvtdf -16(fp),*4(ap)\n ret\n",
// ---- 無いものの代わり（main から届かないコードだけが指すとき）----
"malloc:\ncalloc:\nrealloc:\nfree:\n .word 0\n clrl r0\n ret\n",
"__sgx_read_file:\n__sgx_write_file:\nremove:\nrename:\n .word 0\n mnegl $1,r0\n ret\n",
"__vax_exp:\n .word 0\n extzv $7,$8,4(ap),r0\n ret\n", // 指数の欄（0.1f の形で、下駄は 128）
"__vax_trunc:\n .word 4\n emodd $0d1.0,$0,4(ap),r2,r0\n subd3 r0,4(ap),r0\n ret\n",
// double __vax_ldexp(double x, int n)。小さすぎれば 0、大きすぎれば端の値
"__vax_ldexp:\n .word 4\n movd 4(ap),r0\n jeql 2f\n extzv $7,$8,r0,r2\n addl2 12(ap),r2\n jvs 3f\n jleq 1f\n cmpl r2,$255\n jgtr 4f\n"
" insv r2,$7,$8,r0\n ret\n1: clrq r0\n2: ret\n3: tstl 12(ap)\n jlss 1b\n4: bisl2 $0xffff7fff,r0\n mnegl $1,r1\n ret\n",
};
enum { VX_NRT = (int)(sizeof k_vax_rt / sizeof k_vax_rt[0]) };

static bool rt_has(const char *t, const char *name) { // t が「name:」を定義するか
    const size_t n = strlen(name);
    for (const char *p = t; (p = strstr(p, name)) != NULL; p++)
        if (p[n] == ':' && (p == t || p[-1] == '\n')) return true;
    return false;
}
static bool rt_listed(const char *const *need, int n, const char *s) {
    for (int i = 0; i < n; i++) if (strcmp(need[i], s) == 0) return true;
    return false;
}
static void vx_runtime(vctx_t *c, const char *const *need, int n_need) {
    bool done[VX_NRT] = {false};
    c->cur_sec = vx_section(c, ".text", true, false);
    (void)vx_sym(c, "_start");
    for (int i = 0; i < n_need; i++) (void)vx_sym(c, need[i]);
    for (int k = 0; k < c->nsym && !c->diag->has_error; k++) { // 足りない名前を辿る（入れるたびに後ろへ増える）
        if (c->syms[k].sec >= 0) continue;
        for (int i = 0; i < VX_NRT; i++) {
            if (done[i] || !rt_has(k_vax_rt[i], c->syms[k].name)) continue;
            done[i] = true;
            vx_assemble(c, k_vax_rt[i], 0, true);
            vx_flush(c);
            vx_free_labels(c);
            break;
        }
    }
    // 要ると言われていない名前（利用者が自分で定義しているかもしれない）は外に見せない
    for (int k = 0; k < c->nsym; k++)
        if (c->syms[k].sec >= 0 && strcmp(c->syms[k].name, "_start") != 0 && !rt_listed(need, n_need, c->syms[k].name))
            c->syms[k].global = false;
    static const struct { const char *n; uint32_t size; } k_bss[] = {
        {"errno", 4}, {"_sgcc_sig_tbl", 64}, {"__vax_on", 4}, {"__vax_brk", 4}, {"__vax_obuf", 512}};
    for (size_t i = 0; i < sizeof k_bss / sizeof k_bss[0]; i++) {
        const int k = vx_find(c, k_bss[i].n);
        if (k < 0 || c->syms[k].sec >= 0) continue;
        const int s = vx_section(c, ".bss", false, true);
        vx_def(c, k, s, c->secs[s].bss, k_bss[i].size, rt_listed(need, n_need, k_bss[i].n), false);
        c->secs[s].bss += k_bss[i].size;
    }
}
