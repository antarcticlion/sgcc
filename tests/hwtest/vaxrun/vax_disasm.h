/*
 * vax_disasm.h - MicroVAX II Instruction Disassembler
 */
#ifndef VAX_DISASM_H
#define VAX_DISASM_H

#include "vax_cpu.h"

/* Disassemble one VAX instruction at virtual (or physical if use_phys=true) address.
 * Returns number of bytes consumed (1..32). */
uint32_t vax_disasm_one(vax_cpu_t *cpu, uint32_t addr, bool use_phys,
                        char *out_buf, size_t out_size);

#endif /* VAX_DISASM_H */
