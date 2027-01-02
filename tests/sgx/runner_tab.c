// runner_tab.c — API の double_funcs の表（名前の並びは SDK の *.inc） (MIT License)
#define SGX_DF(n) extern void n(void);
#define SGX_DFR(n) SGX_DF(n)
#include "sgx_dfuncs.inc"
#include "sgx_cfuncs.inc"
#undef SGX_DF
#define SGX_DF(n) (const void *)n,
extern const void *const dtab[];
extern const unsigned dtab_n;
const void *const dtab[] = {
#include "sgx_dfuncs.inc"
#include "sgx_cfuncs.inc"
};
const unsigned dtab_n = sizeof dtab / sizeof dtab[0];
