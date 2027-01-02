// sgcc_mod.h — sgnano 版（sgcc.sgx）で、要る部品だけを sgcc.ovl から読み込む口 (MIT License)
// 2027-01-02
//   バックエンド・逆アセンブラ・内蔵ヘッダ・実行時のソースは常駐の像に入れず、sgcc.ovl に分ける。
//   分けるのは結合のあとの道具（tools/sgx_modules.py）で、ソースは 1 つのプログラムとして書く。
//   常駐側が部品を指すのは「ポインタの入った変数」だけ。読み込む前の値は部品の番号（印つき）で、
//   sgcc_mod_need がそれを見て読み込み、変数を本物の番地に直す。
//   Linux・Windows 版はすべて像の中にあるので、どの口も何もしない
#ifndef SGCC_MOD_H
#define SGCC_MOD_H

#if defined(SGCC_SGX_MODULES)
// slot: 部品の中を指す変数の番地。入っていなければ読み込む。読めなければ知らせて終わる
void sgcc_mod_need(const void *slot);
// sgcc_mod_need と対。だれも使わなくなれば場所を返す
void sgcc_mod_release(const void *slot);
// 値は読み込みで変わるので、毎回メモリから読む
#define SGCC_MOD_PTR(type, lv) (*(type const volatile *)&(lv))
#else
#define sgcc_mod_need(slot) ((void)(slot))
#define sgcc_mod_release(slot) ((void)(slot))
#define SGCC_MOD_PTR(type, lv) (lv)
#endif

#endif
