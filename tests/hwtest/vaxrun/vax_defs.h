/*
 * vax_defs.h - MicroVAX II (KA630 / DC333 78032 + 78132) Architectural Definitions
 *
 * Target: sgnano (RP2350B SGX ABI 5.47) & POSIX Host CLI
 */
#ifndef VAX_DEFS_H
#define VAX_DEFS_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* =========================================================================
 * General Purpose Registers
 * ========================================================================= */
#define VAX_R0   0
#define VAX_R1   1
#define VAX_R2   2
#define VAX_R3   3
#define VAX_R4   4
#define VAX_R5   5
#define VAX_R6   6
#define VAX_R7   7
#define VAX_R8   8
#define VAX_R9   9
#define VAX_R10  10
#define VAX_R11  11
#define VAX_AP   12
#define VAX_FP   13
#define VAX_SP   14
#define VAX_PC   15

/* Access Modes */
#define VAX_MODE_K  0   /* Kernel */
#define VAX_MODE_E  1   /* Executive */
#define VAX_MODE_S  2   /* Supervisor */
#define VAX_MODE_U  3   /* User */

/* Stack pointer indices in cpu->stk[5] */
#define VAX_STK_KSP 0
#define VAX_STK_ESP 1
#define VAX_STK_SSP 2
#define VAX_STK_USP 3
#define VAX_STK_ISP 4

/* =========================================================================
 * Processor Status Longword (PSL)
 * ========================================================================= */
#define PSL_C        (1u << 0)   /* Carry / Borrow */
#define PSL_V        (1u << 1)   /* Overflow */
#define PSL_Z        (1u << 2)   /* Zero */
#define PSL_N        (1u << 3)   /* Negative */
#define PSL_CC_MASK  0x0000000Fu
#define PSL_T        (1u << 4)   /* Trace Enable */
#define PSL_IV       (1u << 5)   /* Integer Overflow Trap Enable */
#define PSL_FU       (1u << 6)   /* Floating Underflow Fault Enable */
#define PSL_DV       (1u << 7)   /* Decimal Overflow Trap Enable */
#define PSL_PSW_MASK 0x000000FFu
#define PSL_IPL_SHIFT 16
#define PSL_IPL_MASK (0x1Fu << PSL_IPL_SHIFT)
#define PSL_PRV_SHIFT 22
#define PSL_PRV_MASK (0x03u << PSL_PRV_SHIFT)
#define PSL_CUR_SHIFT 24
#define PSL_CUR_MASK (0x03u << PSL_CUR_SHIFT)
#define PSL_IS       (1u << 26)  /* Interrupt Stack */
#define PSL_FPD      (1u << 27)  /* First Part Done */
#define PSL_TP       (1u << 30)  /* Trace Pending */
#define PSL_CM       (1u << 31)  /* Compatibility Mode (MBZ on MicroVAX II) */

/* Bits that must be zero in PSL on MicroVAX II (including CM) */
#define PSL_MBZ      0xB020FF00u

#define PSL_GET_IPL(p) (((p) >> PSL_IPL_SHIFT) & 0x1Fu)
#define PSL_GET_PRV(p) (((p) >> PSL_PRV_SHIFT) & 0x03u)
#define PSL_GET_CUR(p) (((p) >> PSL_CUR_SHIFT) & 0x03u)

/* =========================================================================
 * Internal Processor Registers (IPRs) - MicroVAX II (KA630 / 78032)
 * ========================================================================= */
#define IPR_KSP      0
#define IPR_ESP      1
#define IPR_SSP      2
#define IPR_USP      3
#define IPR_ISP      4
#define IPR_P0BR     8
#define IPR_P0LR     9
#define IPR_P1BR     10
#define IPR_P1LR     11
#define IPR_SBR      12
#define IPR_SLR      13
#define IPR_PCBB     16
#define IPR_SCBB     17
#define IPR_IPL      18
#define IPR_ASTLVL   19
#define IPR_SIRR     20
#define IPR_SISR     21
#define IPR_ICCS     24
#define IPR_NICR     25  /* Not implemented on uVAX II (returns 0 / ignored) */
#define IPR_ICR      26  /* Not implemented on uVAX II */
#define IPR_TODR     27  /* KA630 uses MC146818 NVRAM watch chip, stubbed */
#define IPR_RXCS     32  /* Console Receiver Control/Status */
#define IPR_RXDB     33  /* Console Receiver Data Buffer */
#define IPR_TXCS     34  /* Console Transmitter Control/Status */
#define IPR_TXDB     35  /* Console Transmitter Data Buffer */
#define IPR_MSER     39  /* Memory System Error Register (CVAX/uVAX compat) */
#define IPR_SAVISP   41  /* Console Saved ISP */
#define IPR_SAVPC    42  /* Console Saved PC */
#define IPR_SAVPSL   43  /* Console Saved PSL */
#define IPR_IORESET  55  /* Q-bus I/O Reset */
#define IPR_MAPEN    56  /* Memory Management Enable (bit 0) */
#define IPR_TBIA     57  /* Translation Buffer Invalidate All */
#define IPR_TBIS     58  /* Translation Buffer Invalidate Single */
#define IPR_PME      61  /* Performance Monitor Enable */
#define IPR_SID      62  /* System Identification Register */
#define IPR_TBCHK    63  /* Translation Buffer Check */

/* MicroVAX II (78032) System ID: Type = 8 (MicroVAX II), ucode rev = 1 */
#define UVAX2_SID    0x08000001u

/* Console CSR bits */
#define CON_CSR_IE   0x00000040u  /* Interrupt Enable */
#define CON_CSR_DONE 0x00000080u  /* RX Done / TX Ready */

/* ICCS bits on MicroVAX II (only bit 6 IE is writable) */
#define ICCS_IE      0x00000040u

/* =========================================================================
 * System Control Block (SCB) Vectors (byte offsets from SCBB)
 * ========================================================================= */
#define SCB_MCHK     0x04  /* Machine Check */
#define SCB_KSNV     0x08  /* Kernel Stack Not Valid */
#define SCB_PWRFL    0x0C  /* Power Fail */
#define SCB_RESOP    0x10  /* Reserved / Privileged Instruction Fault */
#define SCB_XFC      0x14  /* Customer Reserved Instruction (XFC) */
#define SCB_RESOPND  0x18  /* Reserved Operand Fault */
#define SCB_RESADDR  0x1C  /* Reserved Addressing Mode Fault */
#define SCB_ACV      0x20  /* Access Control Violation */
#define SCB_TNV      0x24  /* Translation Not Valid */
#define SCB_TP       0x28  /* Trace Pending */
#define SCB_BPT      0x2C  /* Breakpoint Fault */
#define SCB_COMPAT   0x30  /* Compatibility Mode (unused on uVAX II) */
#define SCB_ARITH    0x34  /* Arithmetic Trap / Fault */
#define SCB_CHMK     0x40  /* Change Mode to Kernel */
#define SCB_CHME     0x44  /* Change Mode to Executive */
#define SCB_CHMS     0x48  /* Change Mode to Supervisor */
#define SCB_CHMU     0x4C  /* Change Mode to User */
#define SCB_SW_BASE  0x80  /* Software Interrupts: 0x80 + IPL*4 (IPL 1..15) */
#define SCB_CLOCK    0xC0  /* Interval Clock Interrupt (IPL 24) */
#define SCB_EMULATE  0xC8  /* MicroVAX II Emulated Instruction */
#define SCB_EMULFPD  0xCC  /* MicroVAX II Emulated Instruction with FPD */
#define SCB_CON_RX   0xF8  /* Console Terminal Receive (IPL 20) */
#define SCB_CON_TX   0xFC  /* Console Terminal Transmit (IPL 20) */

/* Arithmetic Trap/Fault Codes (pushed on SCB_ARITH) */
#define ARITH_INTOVF 1     /* Integer Overflow Trap */
#define ARITH_INTDIV 2     /* Integer Divide by Zero Trap */
#define ARITH_FLTOVF 3     /* Floating Overflow Trap */
#define ARITH_FLTDIV 4     /* Floating Divide by Zero Trap */
#define ARITH_FLTUND 5     /* Floating Underflow Trap */
#define ARITH_DECOVF 6     /* Decimal Overflow Trap */
#define ARITH_SUBRNG 7     /* Subscript Range Trap */
#define ARITH_FLTOVF_F 8   /* Floating Overflow Fault (78132) */
#define ARITH_FLTDIV_F 9   /* Floating Divide by Zero Fault (78132) */
#define ARITH_FLTUND_F 10  /* Floating Underflow Fault (78132) */

/* =========================================================================
 * MMU / Page Table Entry (PTE) Constants
 * ========================================================================= */
#define VAX_PAGE_SHIFT  9
#define VAX_PAGE_SIZE   (1u << VAX_PAGE_SHIFT)   /* 512 bytes */
#define VAX_PAGE_MASK   (VAX_PAGE_SIZE - 1u)     /* 0x1FF */

#define PTE_V           (1u << 31)               /* Valid */
#define PTE_PROT_SHIFT  27
#define PTE_PROT_MASK   (0x0Fu << PTE_PROT_SHIFT)
#define PTE_M           (1u << 26)               /* Modified */
#define PTE_PFN_MASK    0x001FFFFFu              /* 21-bit PFN */

/* MMU Fault Parameter Bits */
#define MMU_P_LENGTH    (1u << 0)  /* Length violation */
#define MMU_P_PTEREF    (1u << 1)  /* Fault during PTE fetch in S0 */
#define MMU_P_WRITE     (1u << 2)  /* Write / Modify intent */

/* Memory Access Intent */
#define VAX_ACC_READ    0
#define VAX_ACC_WRITE   1

/* =========================================================================
 * MicroVAX II (KA630) Physical Memory Map
 * ========================================================================= */
#define KA630_RAM_BASE     0x00000000u
#define KA630_QBUS_IO_BASE 0x20000000u
#define KA630_QBUS_IO_SIZE 0x00002000u  /* 8 KB Q-bus I/O page */
#define KA630_IPCR_ADDR    0x20001F40u  /* Interprocessor Comm Reg */
#define KA630_ROM_BASE     0x20040000u
#define KA630_ROM_SIZE     0x00010000u  /* 64 KB KA630 Boot ROM */
#define KA630_ROM_WINDOWS  0x00020000u /* The same ROM again at 0x20050000 (run-mode window) */
#define KA630_REG_BASE     0x20080000u
#define KA630_REG_BDR      0x20080000u  /* Boot & Diagnostic Register */
#define KA630_REG_MSER     0x20080004u  /* Memory System Error Register */
#define KA630_REG_CEAR     0x20080008u  /* CPU Error Address Register */
#define KA630_REG_DEAR     0x2008000Cu  /* DMA Error Address Register */
#define KA630_QMAP_BASE    0x20088000u  /* Q-bus Map Registers (8192 x 4B) */
#define KA630_QMAP_SIZE    0x00008000u
#define KA630_NVRAM_BASE   0x200B8000u  /* MC146818 Watch Chip + 64B NVRAM */
#define KA630_NVRAM_SIZE   0x00000080u
#define KA630_QMEM_BASE    0x30000000u  /* Q-bus 4 MB Memory Space */
#define KA630_QMEM_SIZE    0x00400000u

/* KA630 BDR (0x20080000) bits */
#define BDR_LED_MASK       0x0000000Fu  /* Diagnostic LEDs (ROM F..3 countdown) */
#define BDR_HLTENB         0x00004000u  /* Halt switch disabled (1) */
#define BDR_DCOK           0x00008000u  /* Q-bus DC Power OK (1) */

/* KA630 IPCR (0x20001F40) bits */
#define IPCR_LMEAE         0x0020u      /* Local Memory External Access Enable */
#define IPCR_DBIIE         0x0040u      /* Doorbell Interrupt Enable */
#define IPCR_RW_MASK       (IPCR_LMEAE | IPCR_DBIIE)

/* KA630 MSER (0x20080004) bits */
#define MSER_PEN           0x00000001u  /* Parity Enable */
#define MSER_WWP           0x00000002u  /* Write Wrong Parity */
#define MSER_FORCE         0x00000004u  /* Force Error */
#define MSER_LEB           0x00000008u  /* Lost Error Bit (W1C) */
#define MSER_DQPE          0x00000010u  /* DMA Q-bus Parity Error (W1C) */
#define MSER_CQPE          0x00000020u  /* CPU Q-bus Parity Error (W1C) */
#define MSER_NXM           0x00000080u  /* CPU Non-Existent Memory (W1C) */
#define MSER_QBNXM         0x00000100u  /* Q-bus Non-Existent Memory (W1C) */
#define MSER_LPE           0x00000040u  /* CPU Local Parity Error (W1C) */
#define MSER_W1C_MASK      0x000001F8u

/* KA630 Q-bus Map Entry Mask (Valid bit 31 + 15-bit PFN for up to 16 MB) */
#define QMAP_ENTRY_MASK    0x80007FFFu

/* Default guest RAM sizes */
#define UVAX2_DEFAULT_RAM_SGX   (2u * 1024u * 1024u)  /* 2 MB in sgnano PSRAM */
#define UVAX2_DEFAULT_RAM_HOST  (4u * 1024u * 1024u)  /* 4 MB on PC host */
#define UVAX2_MAX_RAM           (16u * 1024u * 1024u) /* 16 MB KA630 max */

/* CPU Stop / Halt reasons */
typedef enum {
    VAX_STOP_NONE = 0,
    VAX_STOP_HALT,          /* HALT instruction */
    VAX_STOP_BREAK,         /* Console break (Ctrl-P / ESC) or stop_requested */
    VAX_STOP_KSNV,          /* Kernel stack not valid double fault */
    VAX_STOP_WCS_SCB,       /* Invalid SCB vector bits <1:0> */
    VAX_STOP_CHM_IS,        /* CHMx executed on interrupt stack */
    VAX_STOP_STEP_LIMIT,    /* Requested step count reached */
    VAX_STOP_BREAKPOINT,    /* Execution breakpoint hit */
    VAX_STOP_WATCHPOINT,    /* Memory watchpoint hit */
    VAX_STOP_UNIMPL,        /* Unimplemented opcode fatal stop (optional) */
    VAX_STOP_DBL_ERR        /* Bus error while a machine check was being delivered */
} vax_stop_reason_t;

#endif /* VAX_DEFS_H */
