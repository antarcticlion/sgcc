#ifndef CRAY1_DEFS_H
#define CRAY1_DEFS_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifndef CRAY1_MEM_WORDS
#define CRAY1_MEM_WORDS (262144u) /* 256K words = 2 MiB */
#endif

#define CRAY1_VEC_LEN 64
#define CRAY1_NUM_A   8
#define CRAY1_NUM_B   64
#define CRAY1_NUM_S   8
#define CRAY1_NUM_T   64
#define CRAY1_NUM_V   8
#define CRAY1_MAX_FDS 16

#define CRAY1_MASK24  0x00FFFFFFu

enum {
    CRAY1_SYS_EXIT    = 0,
    CRAY1_SYS_READ    = 1,
    CRAY1_SYS_WRITE   = 2,
    CRAY1_SYS_OPEN    = 3,
    CRAY1_SYS_CLOSE   = 4,
    CRAY1_SYS_LSEEK   = 5,
    CRAY1_SYS_REMOVE  = 6,
    CRAY1_SYS_RENAME  = 7,
    CRAY1_SYS_TIME    = 8,
    CRAY1_SYS_CLOCK   = 9,
    CRAY1_SYS_GETMEM  = 10,
    CRAY1_SYS_GETARGS = 11,
    CRAY1_SYS_FLUSH   = 12
};

#define CRAY1_O_RDONLY  0x01
#define CRAY1_O_WRONLY  0x02
#define CRAY1_O_RDWR    0x03
#define CRAY1_O_CREAT   0x04
#define CRAY1_O_TRUNC   0x08
#define CRAY1_O_APPEND  0x10

typedef enum {
    CRAY1_IO_STDIO = 0,
    CRAY1_IO_CONSOLE = 1
} Cray1IOMode;

typedef struct {
    int  (*getc_fn)(void *ctx);
    void (*putc_fn)(void *ctx, int ch);
    void (*flush_fn)(void *ctx);

    int  (*stdio_getc_fn)(void *ctx);
    void (*stdio_putc_fn)(void *ctx, int ch);
    void (*stdio_err_putc_fn)(void *ctx, int ch);

    bool (*stop_requested_fn)(void *ctx);

    void *(*mem_alloc_fn)(void *ctx, size_t bytes);
    void  (*mem_free_fn)(void *ctx, void *ptr);

    int     (*vfs_open_fn)(void *ctx, const char *path, int flags);
    int     (*vfs_close_fn)(void *ctx, int fd);
    int64_t (*vfs_read_fn)(void *ctx, int fd, uint8_t *buf, size_t count);
    int64_t (*vfs_write_fn)(void *ctx, int fd, const uint8_t *buf, size_t count);
    int64_t (*vfs_lseek_fn)(void *ctx, int fd, int64_t offset, int whence);
    int     (*vfs_remove_fn)(void *ctx, const char *path);
    int     (*vfs_rename_fn)(void *ctx, const char *old_path, const char *new_path);
    int64_t (*time_sec_fn)(void *ctx);
    int64_t (*clock_us_fn)(void *ctx);

    void *ctx;
} Cray1ConsoleCallbacks;

typedef struct {
    uint32_t A[CRAY1_NUM_A];
    uint32_t B[CRAY1_NUM_B];
    uint64_t S[CRAY1_NUM_S];
    uint64_t T[CRAY1_NUM_T];
    uint64_t V[CRAY1_NUM_V][CRAY1_VEC_LEN];

    uint32_t P;
    uint8_t  VL;
    uint64_t VM;
    uint64_t RTC;

    bool     halted;
    int      exit_code;
    uint64_t cycles;

    uint64_t *mem;
    uint32_t mem_words;

    int      guest_argc;
    char   **guest_argv;

    void    *host_fds[CRAY1_MAX_FDS];

    Cray1IOMode io_mode;
    Cray1ConsoleCallbacks console;
} Cray1CPU;

int  cray1_init(Cray1CPU *cpu, uint32_t mem_words);
int  cray1_init_ex(Cray1CPU *cpu, uint32_t mem_words, const Cray1ConsoleCallbacks *cb);
void cray1_free(Cray1CPU *cpu);
void cray1_reset(Cray1CPU *cpu);
void cray1_set_args(Cray1CPU *cpu, int argc, char **argv);

int  cray1_load_binary(Cray1CPU *cpu, const char *path, uint32_t load_word_addr);
int  cray1_load_buffer(Cray1CPU *cpu, const uint8_t *data, size_t size, uint32_t load_word_addr);

uint16_t cray1_fetch_parcel(const Cray1CPU *cpu, uint32_t parcel_addr);
void     cray1_write_parcel(Cray1CPU *cpu, uint32_t parcel_addr, uint16_t val);
uint8_t  cray1_read_byte(const Cray1CPU *cpu, uint64_t byte_addr);
void     cray1_write_byte(Cray1CPU *cpu, uint64_t byte_addr, uint8_t val);

int  cray1_step(Cray1CPU *cpu);
int  cray1_run(Cray1CPU *cpu, uint64_t max_steps);

double   cray1_fp_to_double(uint64_t x);
uint64_t double_to_cray1_fp(double d);

void cray1_set_io_mode(Cray1CPU *cpu, Cray1IOMode mode);
void cray1_set_console_callbacks(Cray1CPU *cpu, const Cray1ConsoleCallbacks *cb);

// ソースを断片のまま渡す（行は断片をまたいでよい）。連続した大きな領域が取れない環境のため
typedef struct {
    const char *p;
    size_t n;
    char *own; // 呼び出し側が解放する領域（アセンブラは見ない）
} cray1_span_t;
int cray1_assemble_spans(const cray1_span_t *spans, int nspans, uint8_t **out_buf, size_t *out_size,
                         char *err_buf, size_t err_size);
int cray1_assemble_buffer(const char *src, uint8_t **out_buf, size_t *out_size,
                          char *err_buf, size_t err_size);
int cray1_assemble_file(const char *in_path, const char *out_path,
                        char *err_buf, size_t err_size);

int cray1_disassemble_buffer(const uint8_t *data, size_t size, uint32_t base_word_addr,
                             void (*emit_line)(void *ctx, const char *line), void *ctx);
int cray1_disassemble_file(const char *in_path, const char *out_path, uint32_t base_word_addr);
int cray1_disassemble_instr(const uint16_t *parcels, int avail, uint32_t parcel_addr,
                            char *out, size_t out_size);

void cray1_format_regs(const Cray1CPU *cpu, char *buf, size_t buf_size);
void cray1_dump_regs(const Cray1CPU *cpu);

#endif /* CRAY1_DEFS_H */
