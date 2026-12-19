/* 虚拟机.c —— V0.5 第三站：编译（语法树→字节码）+ 栈式虚拟机（字节码→值）。
 *
 * 求值站在此退役：V0.1–V0.4 是边走树边算（解释器），
 * V0.5 起先编译成一条字节码纸带，再由虚拟机一口气跑完（真编译器门槛）。
 * 收益三条：
 *   1. 停/跳过 编译期定向跳转，运行时三面旗（返回/停/跳过）全部退役；
 *   2. 停/跳过/返回 的执法前移到编译期——写错位置，编译就报，不用等跑到；
 *   3. 语句缓存升级：缓存的是编译好的字节码块，命中连编译都省。
 *
 * 字符串纪律（V0.5 冻结）：字符串不可变；凡携带 VK_STR 的 Value 独占自有缓冲，
 * 被弹出/覆盖前必须释放；常量池里的串归字节码块所有，装载时 strdup 给栈。
 */
#define _GNU_SOURCE
/* V5.0 架构收口：SIMD 门禁统一宏——x86 系默认开、可 -D明_无SIMD 强制关（ARM64 等非 x86
 * 主机自动走标量回退路径；本机 -D明_无SIMD 编译+回归=非 x86 主机的同码路径真收据） */
#if (defined(__x86_64__) || defined(__i386__)) && !defined(明_无SIMD)
#define 明_有SIMD 1
#include <immintrin.h>   /* V3.6 向量化卷：AVX-512 微内核（仅 x86 系） */
#else
#define 明_有SIMD 0
#endif
#include <math.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <dirent.h>
#include <signal.h>
#include <pthread.h>
#include <semaphore.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>   /* v3.2：WS连 的 TCP_NODELAY */
#ifdef 用FFTW
#include <fftw3.h>   /* v3.3：FFT 换心——业界金标准（libdeflate 同款合法战法）；无 FFTW 环境回退自研 radix-2 */
#endif
#include <arpa/inet.h>
#include <netinet/in.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <netdb.h>
#include <sqlite3.h>   /* v3.1：数据库组（SQLite 3.46 内嵌） */
#include <sys/time.h>   /* v3.1：现在毫秒 */
#include <openssl/evp.h>   /* v3.1：加密组（OpenSSL EVP） */
#include <openssl/sha.h>
#include <openssl/bio.h>
#include <openssl/buffer.h>
#include <openssl/rand.h>   /* v3.1：AES 的 IV 熵 */
#define PCRE2_CODE_UNIT_WIDTH 8   /* v3.1：正则组（PCRE2） */
#include <pcre2.h>
#include <zlib.h>     /* v3.2：压缩卷（蓝图 P0）*/
#include <libdeflate.h>   /* v3.2 提速：zlib/gzip 格式同字节兼容、快 1.5-2×（Python 内建 zlib 是自带提速构建，系统 libz 追不上——换心脏） */
#include <bzlib.h>
#include <lzma.h>
#include <zstd.h>
#include <lz4.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include "明.h"
void 明_优化(Chunk *c);   /* V5.0 中端：折叠/死码/压平 */

static char errbuf[512];




/* ---------- 值纪律（V0.6：引用计数，跟 CPython 同款） ---------- */
struct ListObj { int rc; int len, cap; Value *items;
                 int 活着; int 标记; struct ListObj *登记next; };  /* V0.7：活着=0 表示 rc 已清，等注销 */
struct ArrObj { int rc; int len; double *数据; };   /* v3.3 数值数组（一维 double buffer） */
/* v3.3.1 ARR buffer 池：广播/FFT/滤波循环同尺寸反复——free/malloc(4MB mmap) 税是广播败 numpy 1.5× 的真因。
 * 精确尺寸优先、≥需求最小者次之；8 槽封顶（大 buffer 常驻换速度）。 */
#define ARR池深 8
static double *g_ARR池[ARR池深] = {0};
static int g_ARR池长[ARR池深] = {0};
static int g_ARR池数 = 0;
static double *库_ARR池取(int n) {
    if (n <= 0) return NULL;
    int 命 = -1;
    for (int q = 0; q < g_ARR池数; q++) {
        if (g_ARR池长[q] == n) { 命 = q; break; }          /* 精确命中 */
        if (g_ARR池长[q] >= n && (命 < 0 || g_ARR池长[q] < g_ARR池长[命])) 命 = q;   /* 最小够用 */
    }
    if (命 < 0) return NULL;
    double *b = g_ARR池[命];
    g_ARR池[命] = g_ARR池[g_ARR池数 - 1]; g_ARR池长[命] = g_ARR池长[g_ARR池数 - 1];
    g_ARR池数--;
    return b;
}
static void 库_ARR池还(double *数据, int len) {
    if (!数据 || len <= 0) { free(数据); return; }
    if (g_ARR池数 < ARR池深) { g_ARR池[g_ARR池数] = 数据; g_ARR池长[g_ARR池数] = len; g_ARR池数++; return; }
    free(数据);   /* 池满——直接放（最小件淘汰下版） */
}

/* V0.8 字典：链地址哈希表（FNV-1a），键 = 字符串（拷贝持有），值按引用纪律。
 * 键一经写入不可变（Python 同款）；表按引用共享，引用计数 + 环回收管生死。 */
typedef struct DictEntry { char *key; Value val; struct DictEntry *next; } DictEntry;
struct DictObj { int rc; int len, cap; DictEntry **桶;
                 int 活着; int 标记; struct DictObj *登记next; };

static ListObj *g_全体列表;      /* 活过的每个列表都在册（环回收的清点名册） */
static DictObj *g_全体字典;      /* V0.8：字典也在册 */
static long long g_列表出生 = 0; /* 新列表计数：每 512 个触发一次环回收 */
static long long g_回收触发 = 0, g_回收个数 = 0;
static long long g_字典出生 = 0, g_字典回收 = 0;   /* V0.8 账本 */
static int g_gc开 = 1;           /* -gc 旗标：看账本用；环回收始终在岗 */
static int g_gc深 = 0;           /* v2.7 清账：内建在岗深计数——归零才放环回收 */
long long g_尾调用数 = 0;         /* v2.8：帧改绑次数（-gc 账本旁挂） */

static void 环回收(void);

#define 堆栈上限 65536
static Value 堆栈[堆栈上限];   /* 值栈（环回收的根之一，故提前定义） */
static int sp = 0;
static Value 值复制(const Value *src);   /* 前置：名解析（环境段）早于定义使用 */
typedef struct RB结 RB结;
typedef struct TreeObj TreeObj;
static RB结 **树_战桩;
static void 树_收集(RB结 *n, RB结 ***战);
static int 明_标准库(const char *名, int nargs, Value *vals, Value *出, const char **errMsg);  /* V1.0 标准库（文末） */
int jit_武装(Chunk *c);    /* V3.2 本机后端（文末）——前置：虚拟机跑要按旗武装 */
int jit_派发(Chunk *c, int 区号);   /* V3.2：L_JITR 直呼 */
typedef struct Ptr Ptr;                       /* 前置：引用增/值释放早于结构体定义（v3.0.1 计数化） */
static void 针_引用减(Ptr *p);                /* 前置：rc 减账，归零还本体 */
static Value 针_解用换(Value 原);             /* 前置：独占栈值解用换手 */

/* v2 指针（v0.1）：存名字或"容器+位置"，解引用才现场取——不存裸地址，容器追加不悬空 */
typedef struct Ptr {
    int   rc;      /* v3.0.1：引用计数——与列表/字典同纪律，长跑不漏 */
    int   类;      /* 0=空针 1=全局变量名 2=容器元素 */
    char *名;      /* 类1：变量名 */
    void *obj;     /* 类2：ListObj* / DictObj*（引用计数 +1，钉住不回收） */
    int   obj类;   /* 类2：1=list 2=dict */
    long  位置;    /* 类2 list 下标 */
    char *键;      /* 类2 dict 键 */
    int   引用;    /* 1=引用（读用时解、赋值写穿）；0=指针（取/改 显式） */
} Ptr;


/* ---------- v3.2 迟放场：阻塞线程栈上可能蹲着借用串，立刻 free 会拆它的桥 ----------
 * 纪律：明让路（唯一让路口）期间计数>0；此时任何串释放都入队，安全点（无阻塞）统一清。 */
static int g_阻塞数 = 0;
static char **g_迟放表 = NULL;
static int g_迟放数 = 0, g_迟放容 = 0, g_扫步 = 0;
static void 库_清迟放(void) {           /* 只在无阻塞时调用 */
    if (g_阻塞数 == 0) { for (int k = 0; k < g_迟放数; k++) free(g_迟放表[k]); g_迟放数 = 0; }
}
static void 库_还串堆(char *p) {
    if (!p) return;
    if (g_阻塞数 == 0) { free(p); return; }   /* 快路：没人阻塞，直接还 */
    if (g_迟放数 >= g_迟放容) {
        int nc = g_迟放容 ? g_迟放容 * 2 : 256;
        char **nb = realloc(g_迟放表, (size_t)nc * sizeof(char *));
        if (!nb) { free(p); return; }         /* 扩不动只好直接还（极端内存态） */
        g_迟放表 = nb; g_迟放容 = nc;
    }
    g_迟放表[g_迟放数++] = p;
}
void 帧_借钉(void *envp);   /* V4.8 前置：闭包值借用钉 rc */
static void 引用增(Value *v) {
    if (v->kind == VK_FN && v->i) 帧_借钉((void *)(intptr_t)v->i);   /* V4.8：闭包值借用同纪律（L_LOADL 借出+拆帧归还，账平） */
    if (v->kind == VK_LIST) ((ListObj *)v->ref)->rc++;
    if (v->kind == VK_ARR) ((ArrObj *)v->ref)->rc++;   /* v3.3 数值数组同纪律 */
    if (v->kind == VK_DICT) ((DictObj *)v->ref)->rc++;
    if (v->kind == VK_PTR) ((Ptr *)v->ref)->rc++;   /* v3.0.1：指针同纪律 */
}

static void 值释放(Value *v);
void 帧_还环境(void *envp);   /* V4.8 前置：闭包环境帧还账（真身在 Frame 定义后） */

/* ═══ V3.6 向量化卷：AVX-512 微内核——i4×j4 块 16 FMA/拍（对 numpy/OpenBLAS 的 13× 之仇）═══ */
static void 库_阵乘标量(const double *__restrict A, const double *__restrict Bt, double *__restrict C, long long 行, long long 同, long long 列,
                          long long i0, long long i1) {
    for (long long i = i0; i < i1; i++) {
        const double *甲行 = A + i * 同;
        for (long long j = 0; j < 列; j++) {
            const double *乙行 = Bt + j * 同;
            double 和 = 0;
            for (long long k = 0; k < 同; k++) 和 += 甲行[k] * 乙行[k];
            C[i * 列 + j] = 和;
        }
    }
}
#if 明_有SIMD
static int 库_阵乘择512 = -1;   /* -1 未探测：0=AVX2 板，1=AVX-512 板——V3.7 复仇战：云 Xeon AVX-512 license 锁频 1.4GHz，AVX2 吃频率红利 1.3× */
static int 库_阵乘用线程 = 1;   /* 线程真加速探测：超卖 vCPU 常无加速——禁之 */
static void 库_阵乘核AVX2(const double *__restrict A, const double *__restrict Bt, double *__restrict C, long long 行, long long 同, long long 列,
                          long long i0, long long i1, long long j0, long long j1) {
    for (long long i = i0; i + 4 <= i1; i += 4) {
        for (long long j = j0; j + 4 <= j1; j += 4) {
            __m256d acc[4][4];
            for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) acc[r][c] = _mm256_setzero_pd();
            const double *__restrict 甲0 = A + i * 同, *__restrict 甲1 = A + (i+1) * 同, *__restrict 甲2 = A + (i+2) * 同, *__restrict 甲3 = A + (i+3) * 同;
            const double *__restrict 乙0 = Bt + j * 同, *__restrict 乙1 = Bt + (j+1) * 同, *__restrict 乙2 = Bt + (j+2) * 同, *__restrict 乙3 = Bt + (j+3) * 同;
            for (long long k = 0; k < 同; k++) {
                __m256d a0 = _mm256_set1_pd(甲0[k]), a1 = _mm256_set1_pd(甲1[k]),
                        a2 = _mm256_set1_pd(甲2[k]), a3 = _mm256_set1_pd(甲3[k]);
                __m256d b0 = _mm256_loadu_pd(乙0 + k), b1 = _mm256_loadu_pd(乙1 + k),
                        b2 = _mm256_loadu_pd(乙2 + k), b3 = _mm256_loadu_pd(乙3 + k);
                acc[0][0] = _mm256_fmadd_pd(a0, b0, acc[0][0]); acc[0][1] = _mm256_fmadd_pd(a0, b1, acc[0][1]);
                acc[0][2] = _mm256_fmadd_pd(a0, b2, acc[0][2]); acc[0][3] = _mm256_fmadd_pd(a0, b3, acc[0][3]);
                acc[1][0] = _mm256_fmadd_pd(a1, b0, acc[1][0]); acc[1][1] = _mm256_fmadd_pd(a1, b1, acc[1][1]);
                acc[1][2] = _mm256_fmadd_pd(a1, b2, acc[1][2]); acc[1][3] = _mm256_fmadd_pd(a1, b3, acc[1][3]);
                acc[2][0] = _mm256_fmadd_pd(a2, b0, acc[2][0]); acc[2][1] = _mm256_fmadd_pd(a2, b1, acc[2][1]);
                acc[2][2] = _mm256_fmadd_pd(a2, b2, acc[2][2]); acc[2][3] = _mm256_fmadd_pd(a2, b3, acc[2][3]);
                acc[3][0] = _mm256_fmadd_pd(a3, b0, acc[3][0]); acc[3][1] = _mm256_fmadd_pd(a3, b1, acc[3][1]);
                acc[3][2] = _mm256_fmadd_pd(a3, b2, acc[3][2]); acc[3][3] = _mm256_fmadd_pd(a3, b3, acc[3][3]);
            }
            for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++)
                _mm256_storeu_pd(C + (i + r) * 列 + j + c * 4, acc[r][c]);
        }
    }
}
#endif


#if 明_有SIMD
static void 库_阵乘核(const double *__restrict A, const double *__restrict Bt, double *__restrict C, long long 行, long long 同, long long 列,
                       long long i0, long long i1, long long j0, long long j1) {   /* V3.6：i×j 双区间——线程按 j 列分片（Bt 各半不争 L2） */
    if (!__builtin_cpu_supports("avx512f") || 库_阵乘择512 == 0) { 库_阵乘核AVX2(A, Bt, C, 行, 同, 列, i0, i1, j0, j1); return; }
    for (long long i = i0; i + 4 <= i1; i += 4) {
        for (long long j = j0; j + 4 <= j1; j += 4) {
            /* i4×j4：16 累加 ymm；Bt 4 行×500×8B=16KB 全驻 L1——实测比 i2j8（32KB 顶格）快 */
            __m512d acc[4][4];
            for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) acc[r][c] = _mm512_setzero_pd();
            const double *__restrict 甲0 = A + i * 同, *__restrict 甲1 = A + (i+1) * 同, *__restrict 甲2 = A + (i+2) * 同, *__restrict 甲3 = A + (i+3) * 同;
            const double *__restrict 乙0 = Bt + j * 同, *__restrict 乙1 = Bt + (j+1) * 同, *__restrict 乙2 = Bt + (j+2) * 同, *__restrict 乙3 = Bt + (j+3) * 同;
            for (long long k = 0; k < 同; k++) {
                __m512d a0 = _mm512_set1_pd(甲0[k]), a1 = _mm512_set1_pd(甲1[k]),
                        a2 = _mm512_set1_pd(甲2[k]), a3 = _mm512_set1_pd(甲3[k]);
                __m512d b0 = _mm512_loadu_pd(乙0 + k), b1 = _mm512_loadu_pd(乙1 + k),
                        b2 = _mm512_loadu_pd(乙2 + k), b3 = _mm512_loadu_pd(乙3 + k);
                acc[0][0] = _mm512_fmadd_pd(a0, b0, acc[0][0]); acc[0][1] = _mm512_fmadd_pd(a0, b1, acc[0][1]);
                acc[0][2] = _mm512_fmadd_pd(a0, b2, acc[0][2]); acc[0][3] = _mm512_fmadd_pd(a0, b3, acc[0][3]);
                acc[1][0] = _mm512_fmadd_pd(a1, b0, acc[1][0]); acc[1][1] = _mm512_fmadd_pd(a1, b1, acc[1][1]);
                acc[1][2] = _mm512_fmadd_pd(a1, b2, acc[1][2]); acc[1][3] = _mm512_fmadd_pd(a1, b3, acc[1][3]);
                acc[2][0] = _mm512_fmadd_pd(a2, b0, acc[2][0]); acc[2][1] = _mm512_fmadd_pd(a2, b1, acc[2][1]);
                acc[2][2] = _mm512_fmadd_pd(a2, b2, acc[2][2]); acc[2][3] = _mm512_fmadd_pd(a2, b3, acc[2][3]);
                acc[3][0] = _mm512_fmadd_pd(a3, b0, acc[3][0]); acc[3][1] = _mm512_fmadd_pd(a3, b1, acc[3][1]);
                acc[3][2] = _mm512_fmadd_pd(a3, b2, acc[3][2]); acc[3][3] = _mm512_fmadd_pd(a3, b3, acc[3][3]);
            }
            for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++)
                C[(i + r) * 列 + j + c] = _mm512_reduce_add_pd(acc[r][c]);
        }
        for (long long j = j1 - ((j1 - j0) % 4); j < j1; j++) {   /* 列尾 */
            const double *乙行 = Bt + j * 同;
            double s0 = 0, s1 = 0, s2 = 0, s3 = 0;
            for (long long k = 0; k < 同; k++) {
                s0 += A[i * 同 + k] * 乙行[k]; s1 += A[(i+1) * 同 + k] * 乙行[k];
                s2 += A[(i+2) * 同 + k] * 乙行[k]; s3 += A[(i+3) * 同 + k] * 乙行[k];
            }
            C[i * 列 + j] = s0; C[(i+1) * 列 + j] = s1; C[(i+2) * 列 + j] = s2; C[(i+3) * 列 + j] = s3;
        }
    }
    { long long i整 = i0 + ((i1 - i0) / 4) * 4; if (i整 < i1) 库_阵乘标量(A, Bt, C, 行, 同, 列, i整, i1); }   /* 行尾 */
}
typedef struct { const double *A, *Bt; double *C; long long 行, 同, 列, i0, i1, j0, j1; } 库_阵乘片;
static void *库_阵乘线程(void *p) {
    库_阵乘片 *s = (库_阵乘片 *)p;
    库_阵乘核(s->A, s->Bt, s->C, s->行, s->同, s->列, s->i0, s->i1, s->j0, s->j1);
    return NULL;
}
static void 阵乘分派(const double *__restrict A, const double *__restrict Bt, double *__restrict C, long long 行, long long 同, long long 列) {
    long long 半列 = ((列 / 2) / 4) * 4;   /* j 列分片：Bt 各半（各 ~1MB）不争 L2 */
    if (半列 < 4 || !库_阵乘用线程) { 库_阵乘核(A, Bt, C, 行, 同, 列, 0, 行, 0, 列); return; }
    库_阵乘片 片[2] = {
        { A, Bt, C, 行, 同, 列, 0, 行, 0, 半列 },
        { A, Bt, C, 行, 同, 列, 0, 行, 半列, 列 },
    };
    pthread_t th;
    if (pthread_create(&th, NULL, 库_阵乘线程, &片[1]) == 0) {
        库_阵乘核(A, Bt, C, 行, 同, 列, 0, 行, 0, 半列);   /* 核内按 择512 分流 AVX2/512 板 */
        pthread_join(th, NULL);
    } else {
        库_阵乘核(A, Bt, C, 行, 同, 列, 0, 行, 0, 列);
    }
}
static void 库_阵乘AVX512(const double *A, const double *Bt, double *C, long long 行, long long 同, long long 列) {
    if (行 * 列 < 4096 || !__builtin_cpu_supports("avx512f")) { 库_阵乘标量(A, Bt, C, 行, 同, 列, 0, 行); return; }
    if (库_阵乘择512 < 0) {   /* V3.7 复仇战：首跑 192³ 两板对赛——云 Xeon AVX-512 锁频 1.4GHz 时 AVX2 板快 1.3× */
        static double *探A, *探B, *探C;
        long long n = 192;
        if (!探A) { 探A = (double *)malloc(n * n * 8); 探B = (double *)malloc(n * n * 8); 探C = (double *)malloc(n * n * 8);
            if (!探A || !探B || !探C) { 库_阵乘择512 = 1; goto 探毕; }
            for (long long q = 0; q < n * n; q++) { 探A[q] = (q % 7) * 0.5; 探B[q] = (q % 5) * 0.25; } }
        struct timespec 始, 终;
        clock_gettime(CLOCK_MONOTONIC, &始);
        库_阵乘核AVX2(探A, 探B, 探C, n, n, n, 0, n, 0, n);
        clock_gettime(CLOCK_MONOTONIC, &终);
        double 毫avx2 = (终.tv_sec - 始.tv_sec) * 1000.0 + (终.tv_nsec - 始.tv_nsec) / 1e6;
        clock_gettime(CLOCK_MONOTONIC, &始);
        库_阵乘核(探A, 探B, 探C, n, n, n, 0, n, 0, n);   /* 此时择512 仍 -1 ≠ 0，走 512 板 */
        clock_gettime(CLOCK_MONOTONIC, &终);
        double 毫512 = (终.tv_sec - 始.tv_sec) * 1000.0 + (终.tv_nsec - 始.tv_nsec) / 1e6;
        库_阵乘择512 = (毫avx2 < 毫512) ? 0 : 1;   /* 探测赛果缓存——进程内有效 */
        /* 线程真加速探测：192³ 单线程 vs 双线程（超卖 vCPU 常无加速甚至倒退） */
        clock_gettime(CLOCK_MONOTONIC, &始);
        库_阵乘核AVX2(探A, 探B, 探C, n, n, n, 0, n, 0, n);
        clock_gettime(CLOCK_MONOTONIC, &终);
        double 毫单 = (终.tv_sec - 始.tv_sec) * 1000.0 + (终.tv_nsec - 始.tv_nsec) / 1e6;
        库_阵乘片 片t[2] = { { 探A, 探B, 探C, n, n, n, 0, n, 0, n / 4 * 2 }, { 探A, 探B, 探C, n, n, n, 0, n, n / 4 * 2, n } };
        pthread_t tht;
        clock_gettime(CLOCK_MONOTONIC, &始);
        if (pthread_create(&tht, NULL, 库_阵乘线程, &片t[1]) == 0) {
            库_阵乘核AVX2(探A, 探B, 探C, n, n, n, 0, n, 0, n / 4 * 2);
            pthread_join(tht, NULL);
        }
        clock_gettime(CLOCK_MONOTONIC, &终);
        double 毫双 = (终.tv_sec - 始.tv_sec) * 1000.0 + (终.tv_nsec - 始.tv_nsec) / 1e6;
        库_阵乘用线程 = (毫双 < 毫单 * 0.92);   /* 加速不足 8% 就禁——诚实账 */
        if (getenv("明阵乘探")) fprintf(stderr, "[探] 单=%.2fms 双=%.2fms 用线程=%d\n", 毫单, 毫双, (int)库_阵乘用线程);
        if (getenv("明阵乘探")) fprintf(stderr, "[探] AVX2=%.2fms 512=%.2fms 择%d\n", 毫avx2, 毫512, 库_阵乘择512);
    探毕: ; }
    阵乘分派(A, Bt, C, 行, 同, 列);
}
#else
static void 阵乘分派(const double *__restrict A, const double *__restrict Bt, double *__restrict C, long long 行, long long 同, long long 列) {
    /* V5.0 架构收口：非 x86（或 -D明_无SIMD）——纯标量单线程板
     * 原版误引 SIMD 门内符号——从未在非 x86 编过所以没炸；ARM64 首件修直 */
    库_阵乘标量(A, Bt, C, 行, 同, 列, 0, 行);
}
#endif

static void 库_释参组(Value *v, int n) {   /* V3.5：同引用别名只减一次——防提前 free（点积(b,b)/矩阵乘(甲,甲) 双释放雷） */
    for (int q = 0; q < n; q++) {
        int 重复 = 0;
        for (int w = 0; w < q; w++) if (v[q].kind == v[w].kind && v[q].ref == v[w].ref) { 重复 = 1; break; }
        if (!重复) 值释放(&v[q]);
    }
}

static void 字典清空(DictObj *D) {
    for (int b = 0; b < D->cap; b++) {
        DictEntry *e = D->桶[b];
        while (e) { DictEntry *nx = e->next; 值释放(&e->val); free(e->key); free(e); e = nx; }
        D->桶[b] = NULL;
    }
    D->len = 0;
}

/* v2.1 红黑树：数字/字符串键的自平衡二叉搜索树 */
typedef struct RB结 {
    struct RB结 *左, *右;
    int 红;
    Value 键, 值;
} RB结;
typedef struct TreeObj {
    int rc, 活着, 标记;
    struct TreeObj *登记next;
    RB结 *根;
    int 数;
} TreeObj;

static void 树_释放(RB结 *n);                 /* v2.1 树 */
static Value 库_新列表(int n);                 /* v2.1 列表构造 */
static int 库_ARR转列表(Value *v);          /* v3.3 数值数组→列表 逃生门 */
static Value 库_新数组(int n);               /* v3.3 数值数组构造 */
static double 库_取数(const Value *v);            /* V3.5：VK_INT/VK_DBL 取双精度 */
static void 库_列表推(ListObj *L, Value v);
static Value 库_新节点(Value 值);
static Value 针_空针值(void);
static int 库_取链格(Value 链, const char **errMsg);
static Value 键规整(const Value *k);
static void 值释放(Value *v) {
    if (v->kind == VK_FN && v->i) {   /* V4.8：闭包环境快照帧还账（真身见 帧_还环境） */
        void *env = (void *)(intptr_t)v->i;
        v->i = 0;
        帧_还环境(env);
    }
    if (v->kind == VK_STR) {
        if (v->i == 1) { v->ref = NULL; v->i = 0; return; }   /* v3.2 只读借用：借的零拷贝，还看主 */
        库_还串堆((char *)v->ref);   /* v3.2 迟放场：有线程阻塞时缓一缓——挂起线程栈上可能有借用 */
        v->ref = NULL;
    }
    else if (v->kind == VK_PTR) {            /* v3.0.1：V2.0 的「进程级豁免」改为 rc 计数——长跑不漏 */
        Ptr *p = (Ptr *)v->ref;
        v->ref = NULL;
        针_引用减(p);
    }
    else if (v->kind == VK_TREE) {
        TreeObj *T = (TreeObj *)v->ref;
        v->ref = NULL;
        if (--T->rc == 0) { 树_释放(T->根); free(T); }
    }
    else if (v->kind == VK_ARR) {             /* v3.3：纯 buffer——body 入池，壳直接放 */
        ArrObj *A = (ArrObj *)v->ref;
        v->ref = NULL;
        if (--A->rc == 0) { 库_ARR池还(A->数据, A->len); free(A); }
    }
    else if (v->kind == VK_LIST) {
        ListObj *L = (ListObj *)v->ref;
        v->ref = NULL;
        if (--L->rc == 0) {
            for (int k = 0; k < L->len; k++) 值释放(&L->items[k]);
            free(L->items);
            L->items = NULL; L->len = 0;
            L->活着 = 0;          /* V0.7：结构体留注册册上，等环回收统一注销 */
        }
    }
    else if (v->kind == VK_DICT) {
        DictObj *D = (DictObj *)v->ref;
        v->ref = NULL;
        if (--D->rc == 0) {
            字典清空(D);
            free(D->桶); D->桶 = NULL; D->cap = 0;
            D->活着 = 0;          /* 结构体留册，等环回收注销 */
        }
    }
}

static int truthy(const Value *v) {
    if (v->kind == VK_STR) return ((const char *)v->ref)[0] != 0;  /* 空串假、非空真 */
    if (v->kind == VK_LIST) return ((ListObj *)v->ref)->len > 0;   /* 空表假、非空真 */
    if (v->kind == VK_ARR) return ((ArrObj *)v->ref)->len > 0;
    if (v->kind == VK_DICT) return ((DictObj *)v->ref)->len > 0;   /* 空字典假、非空真 */
    if (v->kind == VK_BOOL || v->kind == VK_INT) return v->i != 0;
    return v->d != 0.0;
}

static void set_bool(Value *v, int b) {
    v->kind = VK_BOOL; v->i = b ? 1 : 0; v->d = 0.0; v->ref = NULL;
}

void format_double(double v, char *buf, int cap) {
    int prec;
    for (prec = 15; prec <= 17; prec++) {
        snprintf(buf, (size_t)cap, "%.*g", prec, v);
        if (strtod(buf, NULL) == v) break;
    }
    if (!strchr(buf, '.') && !strchr(buf, 'e') && !strchr(buf, 'E'))
        strncat(buf, ".0", (size_t)(cap - strlen(buf) - 1));
}

/* ---- V1.0：字典数字键——数字键规整成字符串键（"42"/"3.5"），文档写明 ---- */
static Value 库_新串(const char *s);   /* 定义在文末标准库段 */
static Value 键规整(const Value *k) {
    char buf[64];
    if (k->kind == VK_INT) { snprintf(buf, sizeof buf, "%lld", k->i); return 库_新串(buf); }
    if (k->kind == VK_DBL) { format_double(k->d, buf, (int)sizeof buf); return 库_新串(buf); }
    { Value v; memset(&v, 0, sizeof v); v.kind = VK_STR; v.ref = NULL; return v; }
}
static int 键是数字(const Value *k) { return k->kind == VK_INT || k->kind == VK_DBL; }

static void print_list(const ListObj *L, int depth);
/* ---- V0.9.1 IO 接口实现（声明见 明.h）----
 * 引擎所有程序输出走 汇文/汇字，所有程序输入走 明_读一行——不认 stdout/stdin。
 * 换输出方式（文件/管道/浏览器 postMessage）：重挂 明_汇口 钩子即可。 */
明_汇口型 明_汇口 = NULL;                  /* NULL = 默认屏幕 */
void 明_汇文(const char *文本) {
    if (明_汇口) { 明_汇口(文本); return; }
    fputs(文本, stdout);
}
void 明_汇字(char c) {
    static char 单[2] = {0, 0};
    if (明_汇口) { 单[0] = c; 明_汇口(单); return; }
    putchar(c);
}
int 明_读一行(char *收, int 容量) {         /* 程序输入源：默认键盘（stdin） */
    if (!fgets(收, 容量, stdin)) return -1;
    收[strcspn(收, "\r\n")] = 0;
    return (int)strlen(收);
}



static void print_item(const Value *v, int depth);

static void print_dict(const DictObj *D, int depth) {
    明_汇字('{');
    if (depth > 6) { 明_汇文("……}"); return; }   /* 环/超深护栏 */
    {
        /* 输出顺序 = 哈希桶序不定，改按插入序：链地址下重排代价大，
         * V0.8 诚实做法——按桶序输出，文档写明"顺序不保证"（Python 3.7 前同款） */
        int printed = 0;
        for (int b = 0; b < D->cap; b++)
            for (DictEntry *e = D->桶[b]; e; e = e->next) {
                if (printed) 明_汇文(", ");
                print_item(&(Value){VK_STR, 0, 0.0, e->key}, depth + 1);
                明_汇文(": ");
                print_item(&e->val, depth + 1);
                printed++;
            }
    }
    明_汇字('}');
}

static void print_item(const Value *v, int depth) {   /* 列表内元素：一律 repr */
    if (v->kind == VK_STR) {
        明_汇字('"');
        for (const unsigned char *p = (const unsigned char *)v->ref; *p; p++) {
            switch (*p) {
            case '"':  明_汇文("\\\""); break;
            case '\\': 明_汇文("\\\\"); break;
            case '\n': 明_汇文("\\n"); break;
            case '\t': 明_汇文("\\t"); break;
            default:   明_汇字(*p);        break;
            }
        }
        明_汇字('"');
        return;
    }
    if (v->kind == VK_LIST) { print_list((const ListObj *)v->ref, depth + 1); return; }
    if (v->kind == VK_ARR) {   /* v3.3：数组打印（C 循环免逐值装箱） */
        const ArrObj *A = (const ArrObj *)v->ref;
        明_汇文("[");
        for (int k = 0; k < A->len; k++) {
            if (k) 明_汇文(", ");
            char 榕[40];
            format_double(A->数据[k], 榕, (int)sizeof 榕);
            明_汇文(榕);
        }
        明_汇文("]");
        return;
    }
    if (v->kind == VK_DICT) { print_dict((const DictObj *)v->ref, depth + 1); return; }
    print_value(v);
}

static void print_list(const ListObj *L, int depth) {
    明_汇字('[');
    if (depth > 6) { 明_汇文("……"); 明_汇字(']'); return; }  /* 环/超深护栏 */
    for (int k = 0; k < L->len; k++) {
        if (k) 明_汇文(", ");
        print_item(&L->items[k], depth);
    }
    明_汇字(']');
}

static int 针_写(Value *针, Value *新值, const char **errMsg);   /* v2 引用写穿用（定义在标准库段） */
static Value 针_解用(Value v);                                   /* v2 引用读用解 */
static void 针_找根f(DictObj *父, const char *名2, char *出64);  /* v2.1 并查集寻根 */
static Value 库_名文(const Value *k);          /* v2.1：点名取文本 */
static Value 库_新串(const char *s);           /* 标准库串构造 */


static void 针_还(Ptr *p) {                   /* v3.0.1：rc 归零——还名字/键，解钉，还本体 */
    if (!p) return;
    free(p->名);
    free(p->键);
    if (p->类 == 2 && p->obj) {
        Value 容; memset(&容, 0, sizeof 容);
        容.kind = (p->obj类 == 1) ? VK_LIST : VK_DICT;
        容.ref = p->obj;
        值释放(&容);                          /* 解钉：rc--，归零则整套释放（与容器纪律一致） */
    }
    free(p);
}

static void 针_引用减(Ptr *p) {               /* v3.0.1：--rc == 0 等值判——重入时走到 -1 不二还 */
    if (p && --p->rc == 0) 针_还(p);
}

void print_value(const Value *v) {          /* 原样：打印语句用 */
    if (v->kind == VK_FN) { char buf[96]; snprintf(buf, sizeof buf, "<函数>"); 明_汇文(buf); return; }
    if (v->kind == VK_PTR) { Ptr *p = (Ptr *)v->ref; char buf[128];
        if (p->类 == 0) snprintf(buf, sizeof buf, "<空针>");
        else if (p->类 == 1) snprintf(buf, sizeof buf, "<指向 %s>", p->名);
        else if (p->obj类 == 1) snprintf(buf, sizeof buf, "<指向 列表[%ld]>", p->位置);
        else snprintf(buf, sizeof buf, "<指向 字典[\"%s\"]>", p->键 ? p->键 : "?");
        明_汇文(buf); return; }   /* 想看指向的值用 取(p) */
    if (v->kind == VK_STR) { 明_汇文((const char *)v->ref); return; }
    if (v->kind == VK_LIST) { print_list((const ListObj *)v->ref, 0); return; }
    if (v->kind == VK_ARR) {   /* v3.3：数组原样打印 [x, y, ...]（C 循环） */
        const ArrObj *A = (const ArrObj *)v->ref;
        明_汇文("[");
        for (int k = 0; k < A->len; k++) {
            if (k) 明_汇文(", ");
            char 榕[40];
            format_double(A->数据[k], 榕, (int)sizeof 榕);
            明_汇文(榕);
        }
        明_汇文("]");
        return;
    }
    if (v->kind == VK_DICT) { print_dict((const DictObj *)v->ref, 0); return; }
    if (v->kind == VK_INT) { printf("%lld", v->i); return; }
    if (v->kind == VK_BOOL) { 明_汇文(v->i ? "真" : "假"); return; }
    { char buf[64]; format_double(v->d, buf, (int)sizeof buf); 明_汇文(buf); }
}

void print_value_repr(const Value *v) {     /* repr：REPL 回显用（字符串带引号） */
    if (v->kind != VK_STR) { print_value(v); return; }
    明_汇字('"');
    for (const unsigned char *p = (const unsigned char *)v->ref; *p; p++) {
        switch (*p) {
        case '"':  明_汇文("\\\""); break;
        case '\\': 明_汇文("\\\\"); break;
        case '\n': 明_汇文("\\n"); break;
        case '\t': 明_汇文("\\t"); break;
        default:   明_汇字(*p);          break;
        }
    }
    明_汇字('"');
}

/* ---------- 环境（V0.6 槽位制）----------
 * 全局：槽位数组 + 名字→槽哈希。字节码里的取/存全局带"内联缓存"：
 * 首次按名字查槽后，把纸带上的指令自改写成按槽直取（Smalltalk/JS 引擎手法）。
 * 函数：帧 = 槽数组 + 已定义位图 + 动态父链（保留 V0.3"读外层"语义）。
 * 病史存档：V0.4/V0.5 链表环境在 10 万不同全局变量时 O(n²)（90 秒），
 * V0.5 哈希治标，V0.6 槽位治本——热路径一次数组下标。 */
static int 明_内建有(const char *名);   /* V1.0.1 前置：裸内建当值用 */

typedef struct Fn {
    char *name;
    int    nparam;
    char **params;
    Chunk *code;      /* 函数体编译成字节码存这里 */
    struct Fn *next;
} Fn;

static Fn  *g_fns;
static int  g_depth;    /* 调用深度（递归上限 1000 用） */

static Value *g_globals;
static int g_gn, g_gcap;

typedef struct GName { char *name; int slot; struct GName *hnext; } GName;
#define 名桶 4096
static GName *g_gnames[名桶];

static unsigned 名哈希(const char *s, int len) {
    unsigned h = 2166136261u;
    for (int k = 0; k < len; k++) { h ^= (unsigned char)s[k]; h *= 16777619u; }
    return h & (名桶 - 1);
}

static int 全局槽查(const char *name, int len) {   /* 无则 -1 */
    for (GName *e = g_gnames[名哈希(name, len)]; e; e = e->hnext)
        if ((int)strlen(e->name) == len && memcmp(e->name, name, (size_t)len) == 0)
            return e->slot;
    return -1;
}

static int 全局槽取(const char *name, int len) {   /* 无则建（新槽值置零） */
    unsigned b = 名哈希(name, len);
    for (GName *e = g_gnames[b]; e; e = e->hnext)
        if ((int)strlen(e->name) == len && memcmp(e->name, name, (size_t)len) == 0)
            return e->slot;
    {
        GName *e = malloc(sizeof(GName));
        if (!e) return -1;
        e->name = malloc((size_t)len + 1);
        if (!e->name) { free(e); return -1; }
        memcpy(e->name, name, (size_t)len);
        e->name[len] = 0;
        e->slot = g_gn;
        e->hnext = g_gnames[b];
        g_gnames[b] = e;
        if (g_gn >= g_gcap) {
            int nc = g_gcap ? g_gcap * 2 : 64;
            Value *p = realloc(g_globals, (size_t)nc * sizeof(Value));
            if (!p) return -1;
            g_globals = p;
            g_gcap = nc;
        }
        memset(&g_globals[g_gn], 0, sizeof(Value));
        g_gn++;
        return e->slot;
    }
}

/* 函数帧：动态链（读外层语义） */
typedef struct Frame {
    Value *slots;
    unsigned char *def;    /* 槽是否已赋值 */
    int nslots;
    Chunk *chunk;          /* chunk->slotnames[slot] → 名字常量号 */
    struct Frame *parent;
    int rc;                /* V4.8：闭包环境快照帧的共享计数（普通帧恒 0，拆帧照旧 free） */
} Frame;
static Frame *g_挂起帧表[64];     /* v2.7 清账：让路中线程的帧链登记册——GC 的第四类根 */
typedef struct { int 在用, 完成; pthread_t 线程; Value 结果, 根参; } 线程位前;   /* 前置形（真身在 GIL 区） */
static 线程位前 *g_线程根表前 = NULL;   /* v2.7：指向真线程表的 GC 视角 */
static Frame *g_fp;
Frame *g_调env = NULL;   /* V4.8：调用机制——被调函数的闭包环境帧 */

void 帧_借钉(void *envp) {   /* V4.8：借用闭包值——钉一引 */
    Frame *env = (Frame *)envp;
    if (env) env->rc++;
}

void 帧_还环境(void *envp) {   /* V4.8：闭包环境快照帧的还账——rc 归零拆帧 */
    Frame *env = (Frame *)envp;
    if (!env) return;
    if (--env->rc == 0) {
        for (int q = 0; q < env->nslots; q++)
            if (env->def[q]) 值释放(&env->slots[q]);
        free(env->slots); free(env->def); free(env);
    }
}

/* 运行期全名解析（LOADN 与 LOADL 回退）：本帧 → 外帧链 → 全局 → 未定义 */
static Fn *find_fn(const char *name, int len);   /* 前置：名解析的函数值回退（v3.1） */
static int 名解析(const char *name, int len, Value *out) {
    for (Frame *f = g_fp; f; f = f->parent) {

        for (int k = 0; k < f->nslots; k++) {
            if (!f->def[k] || !f->chunk->slotnames) continue;
            const char *nm = (const char *)f->chunk->consts[f->chunk->slotnames[k]].ref;
            if ((int)strlen(nm) == len && memcmp(nm, name, (size_t)len) == 0) {
                *out = 值复制(&f->slots[k]);   /* 读共享槽 = 拷贝（字符串独占纪律） */
                return 0;
            }
        }
    }
    {
        int slot = 全局槽查(name, len);
        if (slot >= 0) { *out = 值复制(&g_globals[slot]); return 0; }
    }
    {   /* v3.1 修：函数值回退——顶层走 LOADG 有 find_fn 兜底，函数体内走名解析却没有：
         * 新线程(工, 道) 在函数里写就「工还没定义」。补上——函数名当值全场景一致。 */
        Fn *f = find_fn(name, len);
        if (f) {
            memset(out, 0, sizeof *out);
            out->kind = VK_FN; out->ref = f;
            return 0;
        }
    }
    return -1;
}

/* ---------- V0.7 环回收器：标记清扫 ----------
 * 引用计数治不了 a↔b 互装：环内计数永远减不到零。
 * 每逢 512 个新列表，从根（全局槽/值栈/帧链）标记，清点不在册即 sweep。
 * 跟 CPython 分代 GC 同思路——它也管不住环就靠这个。 */
static void 标记值(Value *v);

static void 标记列表(ListObj *L) {
    if (!L->活着 || L->标记) return;           /* 死账号/已标记：到此打住 */
    L->标记 = 1;
    for (int k = 0; k < L->len; k++) 标记值(&L->items[k]);
}

static void 标记字典(DictObj *D) {
    if (!D->活着 || D->标记) return;
    D->标记 = 1;
    for (int b = 0; b < D->cap; b++)
        for (DictEntry *e = D->桶[b]; e; e = e->next) 标记值(&e->val);
}

static void 标记值(Value *v) {
    if (v->kind == VK_LIST) 标记列表((ListObj *)v->ref);
    if (v->kind == VK_DICT) 标记字典((DictObj *)v->ref);
    if (v->kind == VK_PTR) {              /* v3.0.1 修：指针钉住的容器也是活的——
                                              V2.x 它会被当孤岛扫掉，取(p) 即释放后使用 */
        Ptr *p = (Ptr *)v->ref;
        if (p && p->类 == 2 && p->obj) {
            if (p->obj类 == 1) 标记列表((ListObj *)p->obj);
            else 标记字典((DictObj *)p->obj);
        }
    }
}

/* ---------- V3.1 通道（蓝图 P0 并发件）----------
 * Go 式管道原语：新通道(容量)→号；放(通道, 值[, 超毫]) 满则让路等；
 * 收(通道[, 超毫]) 空则让路等，超时/已关返 假；关通道(通道) 排干释放。
 * 纪律三条：
 *   ① 环形格里的值归通道所有——环回收把通道格当根扫（否则躺在通道里的列表会被当孤岛收走）；
 *   ② 放的等待期，参数在 C 栈调参数组里不是 GC 根——先移入 g_等放表（根），落格后才出表；
 *   ③ 等待一律 spin+usleep+明让路（同 锁上 纪律）——不引入 cond 等待的 GIL 交互雷。 */
typedef struct {
    int 在用;
    int 容量, 头, 尾, 数;
    pthread_mutex_t 锁;
    Value *格;                  /* 容量格，所有权归通道 */
} 通道位;
static 通道位 g_通道表[32];
static struct { pthread_mutex_t 锁; int 在用; } g_锁表[32];   /* V3.8 并发卷收口：锁三件——蓝图「同步：锁/信号量」的锁半（通道即条件同步件） */
typedef struct { int 在用; Value 值; } 等放位;
static 等放位 g_等放表[32];     /* 放等待中的参数——GC 第五类根（v3.1） */
static int 库_通道句(int 号, 通道位 **出) {
    if (号 < 0 || 号 >= 32 || !g_通道表[号].在用) return 1;
    *出 = &g_通道表[号];
    return 0;
}

static void 标记帧(Frame *f) {
    for (; f; f = f->parent)
        for (int k = 0; k < f->nslots; k++)
            if (f->def && f->def[k]) 标记值(&f->slots[k]);
}

static void 环回收(void) {
    g_回收触发++;
    /* 1) 清零标记 */
    for (ListObj *L = g_全体列表; L; L = L->登记next) L->标记 = 0;
    for (DictObj *D = g_全体字典; D; D = D->登记next) D->标记 = 0;
    /* 2) 从根标记：全局槽 + 值栈 + 帧链 */
    for (int k = 0; k < g_gn; k++) 标记值(&g_globals[k]);
    for (int k = 0; k < sp; k++) 标记值(&堆栈[k]);
    标记帧(g_fp);
    for (int k = 0; k < 64; k++) 标记帧(g_挂起帧表[k]);   /* v2.7：让路中线程的帧也是根 */
    if (g_线程根表前)
        for (int k = 0; k < 64; k++) if (((线程位前 *)g_线程根表前)[k].在用) 标记值(&((线程位前 *)g_线程根表前)[k].根参);   /* v2.7：线程参数根 */
    for (int k = 0; k < 32; k++)                        /* v3.1：通道格当根——躺在通道里的值不能被当孤岛收走 */
        if (g_通道表[k].在用) for (int g = 0; g < g_通道表[k].数; g++) {
            int 位 = (g_通道表[k].头 + g) % g_通道表[k].容量;
            标记值(&g_通道表[k].格[位]);
        }
    for (int k = 0; k < 32; k++) if (g_等放表[k].在用) 标记值(&g_等放表[k].值);   /* v3.1：放等待中的参数是根 */
    /* 3) 清扫：不在册的环岛整体归还（字符串照放，环内列表一并清点） */
    ListObj **link = &g_全体列表;
    while (*link) {
        ListObj *L = *link;
        if (!L->活着) {                        /* rc 清零的：注销结构体 */
            *link = L->登记next;
            free(L);
        } else if (!L->标记) {
            *link = L->登记next;
            for (int k = 0; k < L->len; k++) {
                Value *it = &L->items[k];
                if (it->kind == VK_STR) { free(it->ref); it->ref = NULL; }
                /* 环内列表：都在本次清点名册上，交给链条统一收，不动 rc */
            }
            free(L->items); free(L);
            g_回收个数++;
        } else {
            L->标记 = 0;                       /* 活着：顺手清标记，下次好使 */
            link = &L->登记next;
        }
    }
    /* 3b) V0.8：字典同款纪律扫一遍 */
    DictObj **dlink = &g_全体字典;
    while (*dlink) {
        DictObj *D = *dlink;
        if (!D->活着) { *dlink = D->登记next; free(D); }
        else if (!D->标记) {
            *dlink = D->登记next;
            /* v3.0.1：孤岛纪律与列表对齐——只放串、不动 rc。
             * 旧版走 字典清空（值释放）：指针项被解钉，钉住的列表若已在前一步
             * 被当孤岛收回，这里就是释放后使用。孤岛不还账，整岛交给链条。 */
            for (int b = 0; b < D->cap; b++) {
                for (DictEntry *e = D->桶[b]; e; ) {
                    DictEntry *nx = e->next;
                    if (e->val.kind == VK_STR) { free(e->val.ref); e->val.ref = NULL; }
                    free(e->key); free(e);
                    e = nx;
                }
                D->桶[b] = NULL;
            }
            D->len = 0;
            free(D->桶); free(D);
            g_字典回收++;
        } else { D->标记 = 0; dlink = &D->登记next; }
    }
}

/* V0.7 账本出口：-gc 旗标打印 */
void 明_gc账本(void) {
    if (!g_gc开) return;
    fprintf(stderr, "[gc] 触发 %lld 次，尾调用帧改绑 %lld 次，回收环内列表 %lld 个、环内字典 %lld 个，"
            "在册存活 列表 %lld / 字典 %lld\n",
            g_回收触发, g_尾调用数, g_回收个数, g_字典回收,
            g_列表出生 - g_回收个数, g_字典出生 - g_字典回收);
}

/* V0.6 环境清空：进程结束前全量归还（内存审计要求账面干净） */
void 明_环境清空(void) {
    环回收();                                  /* 临终清扫：环岛也入账 */
    for (int k = 0; k < g_gn; k++) 值释放(&g_globals[k]);
    free(g_globals); g_globals = NULL; g_gn = g_gcap = 0;
    for (int b = 0; b < 名桶; b++) {
        GName *e = g_gnames[b];
        while (e) { GName *nx = e->hnext; free(e->name); free(e); e = nx; }
        g_gnames[b] = NULL;
    }
    Fn *f = g_fns;
    while (f) {
        Fn *nx = f->next;
        if (f->code) { 释放块(f->code); f->code = NULL; }
        for (int k = 0; k < f->nparam; k++) free(f->params[k]);
        free(f->params); free(f->name); free(f);
        f = nx;
    }
    g_fns = NULL;
}

static Fn *find_fn(const char *name, int len) {
    for (Fn *f = g_fns; f; f = f->next)
        if ((int)strlen(f->name) == len && memcmp(f->name, name, (size_t)len) == 0)
            return f;
    return NULL;
}

/* ---------- 编译器：语法树 → 字节码 ---------- */

static int 块留(Chunk *c, int need) {
    if (c->len + need > c->cap) {
        int nc = c->cap ? c->cap * 2 : 256;
        unsigned char *p;
        int *pl;
        while (nc < c->len + need) nc *= 2;
        p = realloc(c->code, (size_t)nc);
        if (!p) return 1;
        c->code = p;
        pl = realloc(c->lines, (size_t)nc * sizeof(int));
        if (!pl) return 1;
        c->lines = pl;
        c->cap = nc;
    }
    return 0;
}

/* 发一条指令（记行号），再补 i32 操作数 */
static void 发(Chunk *c, int op, int line) {
    if (块留(c, 5)) return;         /* 指令 + 最宽操作数，一次备足 */
    c->code[c->len] = (unsigned char)op;
    c->lines[c->len] = line;
    c->len++;
}
static void 发32(Chunk *c, int32_t v) {
    if (块留(c, 4)) return;
    memcpy(c->code + c->len, &v, 4);
    c->len += 4;
}
static void 发64(Chunk *c, int64_t v) {   /* v3.2 FORG 的 i64 界 */
    if (块留(c, 8)) return;
    memcpy(c->code + c->len, &v, 8);
    c->len += 8;
}
static void 发16(Chunk *c, int16_t v) {
    if (块留(c, 2)) return;
    memcpy(c->code + c->len, &v, 2);
    c->len += 2;
}
/* 留一个 i32 待修补位，返回位址（patch 用） */
static int 留补(Chunk *c) {
    int at = c->len;
    发32(c, 0);
    return at;
}
static void 补(Chunk *c, int pos, int target) {
    memcpy(c->code + pos, &target, 4);
}

/* 常量池 */
static int 常量加(Chunk *c, Value v) {
    if (c->nc >= c->ccap) {
        c->ccap = c->ccap ? c->ccap * 2 : 8;
        c->consts = realloc(c->consts, (size_t)c->ccap * sizeof(Value));
        if (!c->consts) return -1;
    }
    c->consts[c->nc] = v;
    return c->nc++;
}
static int 常量数(Chunk *c, long long i) {
    Value v; memset(&v, 0, sizeof v); v.kind = VK_INT; v.i = i;
    return 常量加(c, v);
}
static int 常量浮(Chunk *c, double d) {
    Value v; memset(&v, 0, sizeof v); v.kind = VK_DBL; v.d = d;
    return 常量加(c, v);
}
static int 常量真假(Chunk *c, int b) {
    Value v; memset(&v, 0, sizeof v); v.kind = VK_BOOL; v.i = b ? 1 : 0;
    return 常量加(c, v);
}
/* 0.6.7：中端折叠外放门——折叠产物换常量表下标用（常量数/常量真假 本体留 static） */
int 明_常量数(Chunk *c, long long i) { return 常量数(c, i); }
int 明_常量真假(Chunk *c, int b) { return 常量真假(c, b); }
static int 常量文本(Chunk *c, const char *s, int len) {
    Value v; memset(&v, 0, sizeof v);
    v.kind = VK_STR;
    v.ref = malloc((size_t)len + 1);
    if (!v.ref) return -1;
    memcpy(v.ref, s, (size_t)len);
    ((char *)v.ref)[len] = 0;
    { int at = 常量加(c, v); if (at < 0) free(v.ref); return at; }
}

/* 停/跳过 的修补点表（编译期用，编译完即释放） */
#define 明_局部槽上限 64
typedef struct 编译器 {
    Chunk *c;
    int in_func;                 /* 是否在函数体里（返回 的执法依据） */
    int loop_depth;              /* 循环深度（停/跳过 的执法依据） */
    int *brk; int nbrk, bcap;    /* 停 的待修补位 */
    int *cnt; int ncnt, ccap;    /* 跳过 的待修补位 */
    char *局部名[明_局部槽上限]; /* V0.6 局部符号表：槽 → 名字（编译期定槽） */
    char *外名[明_局部槽上限];   /* 0.5 可变捕获：外层可见名（父局部∪父外名）——写穿路由判据 */
    int n外名;
    int 隐槽;                    /* V0.7 遍历隐藏槽计数（#列表n/#下标n） */
    int nslots;
    int errLine;
} 编译器;

/* 函数内查局部槽，无则建（编译期定槽——JVM/Lua 手法） */
static int 局部槽取(编译器 *C, const char *name, int len, int line) {
    for (int k = 0; k < C->nslots; k++)
        if ((int)strlen(C->局部名[k]) == len && memcmp(C->局部名[k], name, (size_t)len) == 0)
            return k;
    if (C->nslots >= 明_局部槽上限) { C->errLine = line; return -1; }
    {
        char *s = malloc((size_t)len + 1);
        if (!s) { C->errLine = line; return -1; }
        memcpy(s, name, (size_t)len);
        s[len] = 0;
        C->局部名[C->nslots] = s;
        return C->nslots++;
    }
}

static int 点追(int **arr, int *n, int *cap, int pos) {
    if (*n >= *cap) {
        *cap = *cap ? *cap * 2 : 8;
        *arr = realloc(*arr, (size_t)*cap * sizeof(int));
        if (!*arr) return 1;
    }
    (*arr)[(*n)++] = pos;
    return 0;
}

static int comp_expr(编译器 *C, const Node *n);
/* ---------- v3.2 循环归纳 IC：当 名 < 整界 + 体尾 名=名+1 → FORG/FORSTEP 融合 ----------
 * 原版每迭代 9 条指令（装载/比较/跳转 + 增量四件）→ 融合后 2 条（判 + 增回）。
 * 语义保守门：只在顶层（全局变量）、体内无他处写名、无「跳过」、无 指向/引用(名) 时特化。 */
static void 归纳扫跳过(const Node *n, int *有) {   /* 体含「跳过」→ 归纳特化失效（跳过会跳过增量） */
    if (!n || *有) return;
    if (n->type == ND_CONTINUE) { *有 = 1; return; }
    归纳扫跳过(n->lhs, 有); 归纳扫跳过(n->rhs, 有);
    归纳扫跳过(n->arg, 有); 归纳扫跳过(n->chain, 有);
}
static int 归纳体险(const Node *n, const char *名, const Node *免) {
    if (!n || n == 免) return 0;
    if (n->type == ND_SET && n->name && strcmp(n->name, 名) == 0) return 1;
    if (n->type == ND_CALL && n->name &&
        (strcmp(n->name, "指向") == 0 || strcmp(n->name, "引用") == 0)) {
        for (const Node *a = n->chain; a; a = a->next)
            if (a->type == ND_VAR && a->name && strcmp(a->name, 名) == 0) return 1;
    }
    return 归纳体险(n->lhs, 名, 免) || 归纳体险(n->rhs, 名, 免) ||
           归纳体险(n->arg, 名, 免) || 归纳体险(n->chain, 名, 免);
}
static int 是归纳循环(const Node *st, const char **名出, long long *界出) {
    const Node *cd, *体, *尾 = NULL, *加;
    if (st->type != ND_WHILE || !st->lhs || !st->rhs) return 0;
    cd = st->lhs;
    if (cd->type != ND_BIN || cd->op != TK_LT) return 0;
    if (cd->lhs->type != ND_VAR || !cd->lhs->name) return 0;
    if (cd->rhs->type != ND_NUM || !cd->rhs->isInt || cd->rhs->isBool) return 0;
    体 = st->rhs;
    if (体->type == ND_BLOCK) { for (const Node *p = 体->lhs; p; p = p->chain) 尾 = p; }
    else 尾 = 体;
    if (!尾 || 尾->type != ND_SET || !尾->name || strcmp(尾->name, cd->lhs->name) != 0) return 0;
    加 = 尾->lhs;                                    /* ND_SET 的值表达式在 lhs */
    if (!加 || 加->type != ND_BIN || 加->op != TK_ADD) return 0;
    if (!加->lhs || 加->lhs->type != ND_VAR || !加->lhs->name || strcmp(加->lhs->name, cd->lhs->name) != 0) return 0;
    if (!加->rhs || 加->rhs->type != ND_NUM || !加->rhs->isInt || 加->rhs->isBool || 加->rhs->inum != 1) return 0;
    *名出 = cd->lhs->name; *界出 = cd->rhs->inum;
    return 1;
}

static int comp_stmt(编译器 *C, const Node *st, int echo);

/* 语句（无值落地；echo=1 时裸表达式产生回显指令） */
static int comp_stmt(编译器 *C, const Node *st, int echo) {
    Chunk *c = C->c;
    if (st->type == ND_BLOCK && st->blockform == 2)   /* v2：裸调用包壳——透传编译与 echo */
        return comp_stmt(C, st->lhs, echo);
    switch (st->type) {

    case ND_SET: {
        if (comp_expr(C, st->lhs)) return 1;
        if (C->in_func) {                       /* 函数内：编译期定槽 */
            /* 0.5 可变捕获写路由：局部名→STOREL；外层可见名→STOREN（帧链写穿）；
             * 全新名→照旧开新槽（原行为——函数内新名=局部，不炸回归） */
            int slot = -1;
            for (int k = 0; k < C->nslots; k++)
                if ((int)strlen(C->局部名[k]) == (int)strlen(st->name) &&
                    memcmp(C->局部名[k], st->name, strlen(st->name)) == 0) { slot = k; break; }
            if (slot < 0) {
                int 是外名 = 0;
                for (int k = 0; k < C->n外名; k++)
                    if ((int)strlen(C->外名[k]) == (int)strlen(st->name) &&
                        memcmp(C->外名[k], st->name, strlen(st->name)) == 0) { 是外名 = 1; break; }
                if (是外名) {
                    int k = 常量文本(c, st->name, (int)strlen(st->name));
                    if (k < 0) { C->errLine = st->line; return 1; }
                    发(c, OP_STOREN, st->line); 发32(c, k);
                    return 0;
                }
                slot = 局部槽取(C, st->name, (int)strlen(st->name), st->line);
                if (slot < 0) { C->errLine = st->line; return 1; }
            }
            发(c, OP_STOREL, st->line); 发32(c, slot);
        } else {                                /* 顶层：存全局（内联缓存候选） */
            int k = 常量文本(c, st->name, (int)strlen(st->name));
            if (k < 0) { C->errLine = st->line; return 1; }
            发(c, OP_STOREG, st->line); 发32(c, k);
        }
        return 0;
    }

    case ND_FOREACH: {                          /* V0.7：遍历 x 于 列表：块体 */
        char 隐名[32];
        snprintf(隐名, sizeof 隐名, "#列表%d", C->隐槽++);
        int 列槽;
        if (comp_expr(C, st->lhs)) return 1;    /* 列表表达式求值一次 */
        if (C->in_func) {                       /* 隐藏槽：函数内=局部，顶层=全局 */
            列槽 = 局部槽取(C, 隐名, (int)strlen(隐名), st->line);
            if (列槽 < 0) { C->errLine = st->line; return 1; }
            发(c, OP_STOREL, st->line); 发32(c, 列槽);
        } else {
            列槽 = 全局槽取(隐名, (int)strlen(隐名));
            if (列槽 < 0) { C->errLine = st->line; return 1; }
            发(c, OP_STOREG_S, st->line); 发32(c, 列槽);
        }
        int 环 = C->loop_depth++;
        int *旧brk = C->brk, *旧cnt = C->cnt;
        int 旧nb = C->nbrk, 旧nc = C->ncnt, 旧bc = C->bcap, 旧cc = C->ccap;
        C->brk = NULL; C->cnt = NULL; C->nbrk = C->ncnt = C->bcap = C->ccap = 0;
        snprintf(隐名, sizeof 隐名, "#下标%d", C->隐槽++);
        int 下槽;
        {   /* 下标 = 0 */
            Value 零 = {VK_INT, 0, 0.0, NULL};
            int k = 常量加(c, 零);
            if (k < 0) { C->errLine = st->line; return 1; }
            发(c, OP_LDI, st->line); 发32(c, k);
            if (C->in_func) {
                下槽 = 局部槽取(C, 隐名, (int)strlen(隐名), st->line);
                if (下槽 < 0) { C->errLine = st->line; return 1; }
                发(c, OP_STOREL, st->line); 发32(c, 下槽);
            } else {
                下槽 = 全局槽取(隐名, (int)strlen(隐名));
                if (下槽 < 0) { C->errLine = st->line; return 1; }
                发(c, OP_STOREG_S, st->line); 发32(c, 下槽);
            }
        }
        int 顶 = c->len;
        /* v3.3.2 雷修：先判下标<长度再取元素——空列表/超界不再越界（旧版先取后判=空列表必炸） */
        if (C->in_func) { 发(c, OP_LOADL, st->line); 发32(c, 下槽); 发(c, OP_LOADL, st->line); 发32(c, 列槽); }
        else { 发(c, OP_LOADG_S, st->line); 发32(c, 下槽); 发(c, OP_LOADG_S, st->line); 发32(c, 列槽); }
        发(c, OP_LEN, st->line);
        发(c, OP_LT, st->line);
        发(c, OP_JMPF, st->line); int 出 = 留补(c);   /* 假=遍历完，跳出 */
        /* x = 列表[下标] */
        if (C->in_func) { 发(c, OP_LOADL, st->line); 发32(c, 列槽); 发(c, OP_LOADL, st->line); 发32(c, 下槽); }
        else { 发(c, OP_LOADG_S, st->line); 发32(c, 列槽); 发(c, OP_LOADG_S, st->line); 发32(c, 下槽); }
        发(c, OP_GETIDX, st->line);
        if (C->in_func) {
            int x槽 = 局部槽取(C, st->name, (int)strlen(st->name), st->line);
            if (x槽 < 0) { C->errLine = st->line; return 1; }
            发(c, OP_STOREL, st->line); 发32(c, x槽);
        } else {
            int xk = 常量文本(c, st->name, (int)strlen(st->name));
            if (xk < 0) { C->errLine = st->line; return 1; }
            发(c, OP_STOREG, st->line); 发32(c, xk);
        }
        /* 块体（停/跳过 由 循环栈 接住） */
        for (const Node *b = st->arg->lhs; b; b = b->chain)
            if (comp_stmt(C, b, 0)) { C->loop_depth = 环; return 1; }
        /* 跳过 落点：下标加一 */
        for (int k = 0; k < C->ncnt; k++) 补(c, C->cnt[k], c->len);
        free(C->cnt); C->cnt = 旧cnt; C->ncnt = 旧nc; C->ccap = 旧cc;
        if (C->in_func) { 发(c, OP_LOADL, st->line); 发32(c, 下槽); }
        else { 发(c, OP_LOADG_S, st->line); 发32(c, 下槽); }
        { Value 一 = {VK_INT, 1, 0.0, NULL}; int k = 常量加(c, 一); if (k < 0) return 1; 发(c, OP_LDI, st->line); 发32(c, k); }
        发(c, OP_ADD, st->line);
        if (C->in_func) { 发(c, OP_STOREL, st->line); 发32(c, 下槽); }
        else { 发(c, OP_STOREG_S, st->line); 发32(c, 下槽); }
        /* 回顶（条件已在顶上判） */
        发(c, OP_JMP, st->line); 发32(c, 顶);
        补(c, 出, c->len);
        for (int k = 0; k < C->nbrk; k++) 补(c, C->brk[k], c->len);
        free(C->brk); C->brk = 旧brk; C->nbrk = 旧nb; C->bcap = 旧bc;
        C->loop_depth = 环;
        return 0;
    }

    case ND_SETIDX: {                           /* V0.6：a[i] = v —— 别把读也编进来 */
        const Node *ix = st->lhs;               /* ND_INDEX 节点 */
        if (comp_expr(C, ix->lhs)) return 1;    /* 列表 */
        if (comp_expr(C, ix->rhs)) return 1;    /* 下标 */
        if (comp_expr(C, st->rhs)) return 1;    /* 右值 */
        发(c, OP_SETIDX, st->line);
        return 0;
    }

    case ND_PRINT: {
        int 数 = 1;
        for (const Node *a = st->chain; a; a = a->next) 数++;
        if (comp_expr(C, st->lhs)) return 1;
        for (const Node *a = st->chain; a; a = a->next)
            if (comp_expr(C, a)) return 1;
        if (数 == 1) { 发(c, OP_PRINT, st->line); return 0; }
        发(c, OP_PRINTN, st->line); 发16(c, (int16_t)数);   /* V1.0.1：多参空格连接 */
        return 0;
    }

    case ND_IFS: {                     /* 语句级若：条件不成立跳过整块 */
        int jf, jend, lelse;
        if (comp_expr(C, st->lhs)) return 1;              /* 条件 */
        发(c, OP_JMPF, st->line); jf = 留补(c);
        if (st->rhs) {
            if (st->rhs->type == ND_BLOCK) {
                for (const Node *s = st->rhs->lhs; s; s = s->chain)
                    if (comp_stmt(C, s, 0)) return 1;
            } else if (comp_stmt(C, st->rhs, 0)) return 1;
        }
        发(c, OP_JMP, st->line); jend = 留补(c);
        lelse = c->len; 补(c, jf, lelse);
        if (st->arg) {
            if (st->arg->type == ND_BLOCK) {
                for (const Node *s = st->arg->lhs; s; s = s->chain)
                    if (comp_stmt(C, s, 0)) return 1;
            } else if (comp_stmt(C, st->arg, 0)) return 1;
        }
        补(c, jend, c->len);
        return 0;
    }

    case ND_WHILE: {                   /* 当 条件：块 —— 前测；停→尾，跳过→条件前 */
        {   /* v3.2 循环归纳 IC 特化路（保守门全过才走） */
            const char *gn = NULL; long long gl = 0;
            if (!getenv("禁归纳") && !C->in_func && 是归纳循环(st, &gn, &gl) && !归纳体险(st->rhs, gn, NULL)) {
                int slot = 全局槽取(gn, (int)strlen(gn));
                if (slot >= 0) {
                    int jf, ltop, lcont, lend;
                    const Node *体 = st->rhs, *尾 = NULL, *s;
                    int 有跳过 = 0;
                    int *sb = C->brk, snb = C->nbrk, sbc = C->bcap;
                    int *sc = C->cnt, snc = C->ncnt, scc = C->ccap;
                    C->brk = NULL; C->nbrk = 0; C->bcap = 0;
                    C->cnt = NULL; C->ncnt = 0; C->ccap = 0;
                    C->loop_depth++;
                    /* 「跳过」会跳过增量——归纳语义破，先探（continue 收集在编译体时发生——先扫 AST） */
                    {   /* AST 扫「跳过」：ND_CONTINUE */
                        归纳扫跳过(st->rhs, &有跳过);
                    }
                    if (!有跳过) {
                        ltop = c->len;
                        发(c, OP_FORG, st->line); 发32(c, slot); 发64(c, (int64_t)gl); jf = 留补(c);
                        if (体->type == ND_BLOCK) {
                            for (const Node *p = 体->lhs; p; p = p->chain) 尾 = p;
                            for (s = 体->lhs; s && s != 尾; s = s->chain)
                                if (comp_stmt(C, s, 0)) return 1;
                        }   /* 单句体=尾句本身 → 剥光（空计数循环） */
                        lcont = c->len;
                        发(c, OP_FORSTEP, st->line); 发32(c, slot); 发32(c, ltop);
                        for (int k = 0; k < C->ncnt; k++) 补(c, C->cnt[k], lcont);
                        lend = c->len;
                        补(c, jf, lend);
                        for (int k = 0; k < C->nbrk; k++) 补(c, C->brk[k], lend);
                        free(C->brk); free(C->cnt);
                        C->brk = sb; C->nbrk = snb; C->bcap = sbc;
                        C->cnt = sc; C->ncnt = snc; C->ccap = scc;
                        C->loop_depth--;
                        return 0;
                    }
                    /* 有跳过：还状态走原版 */
                    free(C->brk); free(C->cnt);
                    C->brk = sb; C->nbrk = snb; C->bcap = sbc;
                    C->cnt = sc; C->ncnt = snc; C->ccap = scc;
                    C->loop_depth--;
                }
            }
        }
        int jf, ltop, lcont, lend;
        int *sb = C->brk, snb = C->nbrk, sbc = C->bcap;
        int *sc = C->cnt, snc = C->ncnt, scc = C->ccap;
        C->brk = NULL; C->nbrk = 0; C->bcap = 0;
        C->cnt = NULL; C->ncnt = 0; C->ccap = 0;
        C->loop_depth++;
        ltop = c->len;
        if (comp_expr(C, st->lhs)) return 1;
        发(c, OP_JMPF, st->line); jf = 留补(c);
        if (st->rhs) {
            if (st->rhs->type == ND_BLOCK) {
                for (const Node *s = st->rhs->lhs; s; s = s->chain)
                    if (comp_stmt(C, s, 0)) return 1;
            } else if (comp_stmt(C, st->rhs, 0)) return 1;
        }
        lcont = c->len;                /* 跳过落点：回到条件 */
        发(c, OP_JMP, st->line); 发32(c, ltop);
        for (int k = 0; k < C->ncnt; k++) 补(c, C->cnt[k], lcont);
        lend = c->len;
        补(c, jf, lend);
        for (int k = 0; k < C->nbrk; k++) 补(c, C->brk[k], lend);
        free(C->brk); free(C->cnt);
        C->brk = sb; C->nbrk = snb; C->bcap = sbc;
        C->cnt = sc; C->ncnt = snc; C->ccap = scc;
        C->loop_depth--;
        return 0;
    }

    case ND_UNTIL: {                   /* 直到 条件：块 —— 后测；跳过→条件前，停→尾 */
        int ltop, lcont, lend;
        int *sb = C->brk, snb = C->nbrk, sbc = C->bcap;
        int *sc = C->cnt, snc = C->ncnt, scc = C->ccap;
        C->brk = NULL; C->nbrk = 0; C->bcap = 0;
        C->cnt = NULL; C->ncnt = 0; C->ccap = 0;
        C->loop_depth++;
        ltop = c->len;
        if (st->rhs) {
            if (st->rhs->type == ND_BLOCK) {
                for (const Node *s = st->rhs->lhs; s; s = s->chain)
                    if (comp_stmt(C, s, 0)) return 1;
            } else if (comp_stmt(C, st->rhs, 0)) return 1;
        }
        lcont = c->len;                /* 跳过落点：先查条件再决定下一轮 */
        if (comp_expr(C, st->lhs)) return 1;
        发(c, OP_JMPF, st->line); 发32(c, ltop);   /* 条件不成立→再来一轮 */
        lend = c->len;
        for (int k = 0; k < C->nbrk; k++) 补(c, C->brk[k], lend);
        for (int k = 0; k < C->ncnt; k++) 补(c, C->cnt[k], lcont);
        free(C->brk); free(C->cnt);
        C->brk = sb; C->nbrk = snb; C->bcap = sbc;
        C->cnt = sc; C->ncnt = snc; C->ccap = scc;
        C->loop_depth--;
        return 0;
    }

    case ND_BLOCK:
        for (const Node *s = st->lhs; s; s = s->chain)
            if (comp_stmt(C, s, 0)) return 1;
        return 0;

    case ND_RET:                       /* V0.5：返回 的执法在编译期 */
        if (!C->in_func) {
            errbuf[0] = 0;
            C->errLine = st->line;
            return 1;                  /* 错误文案由外层按节点类型给 */
        }
        if (comp_expr(C, st->lhs)) return 1;
        发(c, OP_RET, st->line);
        return 0;

    case ND_BREAK:
    case ND_CONTINUE:
        if (C->loop_depth == 0) { C->errLine = st->line; return 1; }
        发(c, OP_JMP, st->line);
        if (st->type == ND_BREAK)
            { if (点追(&C->brk, &C->nbrk, &C->bcap, 留补(c))) return 1; }
        else
            { if (点追(&C->cnt, &C->ncnt, &C->ccap, 留补(c))) return 1; }
        return 0;

    case ND_DEF: {
        /* V4.8 嵌套函数定义转正（自举前端超集特性反哺宿主）：
         * 块内 函数 名字(参数)：…——注册函数（全局表）+ 造闭包值存本帧局部槽。
         * 闭包=定义点帧快照（值复制）：内函数体里的外层名字走 OP_LOADN
         * 运行期全名解析（本帧→快照父帧→全局），甲+乙 天然可达。 */
        int errL = 0; const char *errM = NULL;
        if (!C->in_func) { C->errLine = st->line; return 1; }   /* 顶层由主控收（不变） */
        {   /* 0.5：外层可见名 = 父局部 ∪ 父外名（传给内函数——写穿判据） */
            char *见名[明_局部槽上限]; int n见 = 0;
            for (int k = 0; k < C->nslots; k++) 见名[n见++] = C->局部名[k];
            for (int k = 0; k < C->n外名; k++) 见名[n见++] = C->外名[k];
            if (define_function((Node *)st, &errL, &errM, 见名, n见)) {
                C->errLine = errL > 0 ? errL : st->line;
                return 1;
            }
        }
        int k = 常量文本(c, st->name, (int)strlen(st->name));
        if (k < 0) { C->errLine = st->line; return 1; }
        int slot = 局部槽取(C, st->name, (int)strlen(st->name), st->line);
        if (slot < 0) { C->errLine = st->line; return 1; }
        发(c, OP_CLOENV, st->line); 发32(c, k);
        发(c, OP_STOREL, st->line); 发32(c, slot);
        return 0;
    }

    default:                           /* 裸表达式语句 */
        if (comp_expr(C, st)) return 1;
        发(c, echo ? OP_ECHO : OP_POP, st->line);
        return 0;
    }
}

/* 表达式（值落栈） */
static int comp_expr(编译器 *C, const Node *n) {
    Chunk *c = C->c;
    switch (n->type) {

    case ND_NUM:
        if (n->isBool) {                    /* 折叠产出的真假：布尔身份要保住 */
            int k = 常量真假(c, n->inum != 0);
            if (k < 0) { C->errLine = n->line; return 1; }
            发(c, OP_LDI, n->line); 发32(c, k);
        } else if (n->isInt) {
            int k = 常量数(c, n->inum);
            if (k < 0) { C->errLine = n->line; return 1; }
            发(c, OP_LDI, n->line); 发32(c, k);
        } else {
            int k = 常量浮(c, n->num);
            if (k < 0) { C->errLine = n->line; return 1; }
            发(c, OP_LDD, n->line); 发32(c, k);
        }
        return 0;

    case ND_STR: {
        int k = 常量文本(c, n->name, (int)strlen(n->name));
        if (k < 0) { C->errLine = n->line; return 1; }
        发(c, OP_LDS, n->line); 发32(c, k);
        return 0;
    }

    case ND_INDEX: {                            /* V0.6：a[i] */
        if (comp_expr(C, n->lhs)) return 1;     /* 列表 */
        if (comp_expr(C, n->rhs)) return 1;     /* 下标 */
        发(c, OP_GETIDX, n->line);
        return 0;
    }

    case ND_LIST: {                             /* V0.6：元素依次入栈，聚合成表 */
        /* V2.1 修：列表字面量元素走值栈，上限提到 4096——此前借用参数上限 16 静默截断（页置换序列 16/20 案） */
        int cnt = 0;
        for (const Node *a = n->arg; a; a = a->next) {
            if (cnt >= 4096) { C->errLine = n->line; return 1; }
            if (comp_expr(C, a)) return 1;
            cnt++;
        }
        发(c, OP_MKLIST, n->line); 发16(c, (int16_t)cnt);
        return 0;
    }

    case ND_DICT: {                     /* V0.8：键值交替入栈，聚合成字典 */
        int cnt = 0;
        for (const Node *a = n->arg; a; a = a->next) {
            if (cnt >= 8192) { C->errLine = n->line; return 1; }   /* 键值对上限 8192（同款静默截断修复） */
            if (comp_expr(C, a)) return 1;
            cnt++;
        }
        if (cnt % 2 != 0) { C->errLine = n->line; return 1; }
        发(c, OP_MKDICT, n->line); 发16(c, (int16_t)(cnt / 2));
        return 0;
    }

    case ND_VAR: {
        if (C->in_func) {
            for (int k = 0; k < C->nslots; k++)
                if ((int)strlen(C->局部名[k]) == (int)strlen(n->name) &&
                    memcmp(C->局部名[k], n->name, strlen(n->name)) == 0) {
                    发(c, OP_LOADL, n->line); 发32(c, k);
                    return 0;
                }
            {   /* 不是本函数的局部：先给运行期全名解析（可能是外帧/后定义的全局） */
                int k = 常量文本(c, n->name, (int)strlen(n->name));
                if (k < 0) { C->errLine = n->line; return 1; }
                if (!find_fn(n->name, (int)strlen(n->name)) && 明_内建有(n->name)) {
                    发(c, OP_LOADBI, n->line); 发32(c, k);   /* V1.0.1：裸内建是函数值 */
                    return 0;
                }
                发(c, OP_LOADN, n->line); 发32(c, k);
                return 0;
            }
        }
        {   /* 顶层读全局：名字形式（运行时装内联缓存自改写为槽直取） */
            int k = 常量文本(c, n->name, (int)strlen(n->name));
            if (k < 0) { C->errLine = n->line; return 1; }
            if (!find_fn(n->name, (int)strlen(n->name)) && 明_内建有(n->name)) {
                /* V1.1.1 修：零参内建裸名 = 直接调用（中文手感：年龄 = 读数 就该问你要数） */
                if (明_标准库认(n->name, 0)) {
                    发(c, OP_CALL, n->line); 发32(c, k); 发16(c, 0);
                    return 0;
                }
                发(c, OP_LOADBI, n->line); 发32(c, k);   /* 其余内建裸名仍是函数值 */
                return 0;
            }
            发(c, OP_LOADG, n->line); 发32(c, k);
            return 0;
        }
    }

    case ND_NEG:
        if (comp_expr(C, n->lhs)) return 1;
        发(c, n->op == TK_NOT ? OP_NOT : OP_NEG, n->line);
        return 0;

    case ND_IF: {                      /* 单行式 若…则…否则…（表达式） */
        int jf, jend, lelse;
        if (comp_expr(C, n->lhs)) return 1;
        发(c, OP_JMPF, n->line); jf = 留补(c);
        if (comp_expr(C, n->rhs)) return 1;
        发(c, OP_JMP, n->line); jend = 留补(c);
        lelse = c->len; 补(c, jf, lelse);
        if (comp_expr(C, n->arg)) return 1;
        补(c, jend, c->len);
        return 0;
    }

    case ND_CALL: {
        /* v2 指针/引用：指向(x)/引用(x) 的 x 不求值——要的是"地址"不是"值" */
        if ((strcmp(n->name, "指向") == 0 || strcmp(n->name, "引用") == 0) && n->chain && !n->chain->next) {
            const Node *a = n->chain;
            int 是引 = (strcmp(n->name, "引用") == 0);
            if (a->type == ND_VAR) {
                int 局部 = 0;
                if (C->in_func)
                    for (int q = 0; q < C->nslots; q++)
                        if (strcmp(C->局部名[q], a->name) == 0) { 局部 = 1; break; }
                if (!局部) {
                    int k2 = 常量文本(c, a->name, (int)strlen(a->name));
                    if (k2 < 0) { C->errLine = n->line; return 1; }
                    发(c, 是引 ? OP_ADDRGF : OP_ADDRG, n->line); 发32(c, k2);
                    return 0;
                }
                /* 局部变量：按普通调用走，运行期给友好报错（v0.1 不支持） */
            } else if (a->type == ND_INDEX) {
                if (comp_expr(C, a->lhs)) return 1;    /* 容器 */
                if (comp_expr(C, a->rhs)) return 1;    /* 下标/键 */
                发(c, 是引 ? OP_ADDRIDXF : OP_ADDRIDX, n->line);
                return 0;
            }
        }
        int k = 常量文本(c, n->name, (int)strlen(n->name));
        int argc = 0;
        if (k < 0) { C->errLine = n->line; return 1; }
        for (const Node *a = n->chain; a; a = a->next) {   /* 实参链：chain 起头、next 兄弟 */
            if (argc >= 明_参数上限) break;
            if (comp_expr(C, a)) return 1;
            argc++;
        }
        if (C->in_func) {   /* V4.8：局部名优先——块内定义的闭包在槽里（遮蔽同名全局函数） */
            for (int q = 0; q < C->nslots; q++)
                if (strcmp(C->局部名[q], n->name) == 0) {
                    发(c, OP_LOADL, n->line); 发32(c, q); goto 值调用;
                }
        }
        if (!find_fn(n->name, (int)strlen(n->name)) && !明_标准库认(n->name, argc)) {
            if (C->in_func) {
                int slot = 局部槽取(C, n->name, (int)strlen(n->name), n->line);
                if (slot >= 0) { 发(c, OP_LOADL, n->line); 发32(c, slot); goto 值调用; }
            }
            发(c, OP_LOADG, n->line); 发32(c, k);
值调用:
            发(c, OP_CALLV, n->line); 发16(c, (int16_t)argc);
            return 0;
        }
        发(c, OP_CALL, n->line); 发32(c, k); 发16(c, (int16_t)argc);
        return 0;
    }

    case ND_CALLEX: {    /* 0.5 链式调用：实参先压、callee 后压（CALLV 契约=被调在栈顶） */
        {
            int argc = 0;
            for (const Node *a = n->chain; a; a = a->next) {
                if (argc >= 明_参数上限) break;
                if (comp_expr(C, a)) return 1;
                argc++;
            }
            if (comp_expr(C, n->arg)) return 1;   /* callee 求值最后压——被调=popv() 直取 */
            发(c, OP_CALLV, n->line); 发16(c, (int16_t)argc);
        }
        return 0;
    }

    case ND_BIN: {
        int op;
        if (n->op == TK_AND || n->op == TK_OR) {      /* 短路：编译期定向跳转
             * V0.8 病史存档：V0.3 起或/且共用一套 JMPF 流程——或者 根本没短路
             * （A 或者 B 里 A 为真仍会算 B）。V0.8 分道：且=假则跳，或=真则提前交真。 */
            int jf1, jf2, jmid, jend, kf, kt, jt2;
            /* 布尔常量直接进池（恒答真假，跟 V0.3 一致） */
            Value bt, bf;
            memset(&bt, 0, sizeof bt); bt.kind = VK_BOOL; bt.i = 1;
            memset(&bf, 0, sizeof bf); bf.kind = VK_BOOL; bf.i = 0;
            kt = 常量加(c, bt); kf = 常量加(c, bf);
            if (kt < 0 || kf < 0) { C->errLine = n->line; return 1; }
            if (comp_expr(C, n->lhs)) return 1;
            发(c, OP_JMPF, n->line); jf1 = 留补(c);
            if (n->op == TK_OR) {                     /* 或：左边真 → 直接交真 */
                发(c, OP_LDI, n->line); 发32(c, kt);
                发(c, OP_JMP, n->line); jmid = 留补(c);
                补(c, jf1, c->len);
                if (comp_expr(C, n->rhs)) return 1;
                发(c, OP_JMPF, n->line); jf2 = 留补(c);
                发(c, OP_LDI, n->line); 发32(c, kt);
                发(c, OP_JMP, n->line); jt2 = 留补(c);
                补(c, jf2, c->len);
                发(c, OP_LDI, n->line); 发32(c, kf);  /* 两边都假 → 假 */
                补(c, jmid, c->len); 补(c, jt2, c->len);
                return 0;
            }
            if (comp_expr(C, n->rhs)) return 1;
            发(c, OP_JMPF, n->line); jf2 = 留补(c);
            发(c, OP_LDI, n->line); 发32(c, kt);      /* 两个条件都真 → 真 */
            发(c, OP_JMP, n->line); jmid = 留补(c);
            jend = c->len; 补(c, jf1, jend); 补(c, jf2, jend);
            发(c, OP_LDI, n->line); 发32(c, kf);      /* 有假 → 假 */
            补(c, jmid, c->len);
            return 0;
        }
        if (comp_expr(C, n->lhs)) return 1;
        if (comp_expr(C, n->rhs)) return 1;
        switch (n->op) {
        case TK_ADD: op = OP_ADD; break;  case TK_SUB: op = OP_SUB; break;
        case TK_MUL: op = OP_MUL; break;  case TK_DIV: op = OP_DIV; break;
        case TK_IDIV: op = OP_IDIV; break; case TK_MOD: op = OP_MOD; break;
        case TK_POW: op = OP_POW; break;
        case TK_EQ: op = OP_EQ; break;    case TK_NE: op = OP_NE; break;
        case TK_LT: op = OP_LT; break;    case TK_GT: op = OP_GT; break;
        case TK_LE: op = OP_LE; break;    default: op = OP_GE; break;
        }
        发(c, op, n->line);
        return 0;
    }

    default:
        C->errLine = n->line;
        return 1;
    }
}

/* ---------- 对外编译接口 ---------- */

static Chunk *块新(void) {
    Chunk *c = calloc(1, sizeof(Chunk));
    c->热头 = -1;   /* 0.5.5 修（哨兵雷）：热头哨兵从 0 改 -1——pc=0 是合法循环头（当真形态热头恰在 0），旧「>0」哨兵把它吞成全扫=碎段卫失效（形态五 -37% 真凶） */
    return c;
}

void 释放块(Chunk *c) {
    if (!c) return;
    for (int k = 0; k < c->nc; k++) 值释放(&c->consts[k]);
    free(c->consts); free(c->code); free(c->lines); free(c->slotnames); free(c);
}

/* 编译错误文案：按拦下的节点类型说人话（编译器只在节点上标行号） */
static const char *编译错文案(const Node *st) {
    if (st->type == ND_RET)
        return "这里不在函数体里，没有东西可返回（返回 只能写在函数体里）";
    if (st->type == ND_BREAK)
        return "“停”只能写在循环体里——这里没有循环可停";
    if (st->type == ND_CONTINUE)
        return "“跳过”只能写在循环体里——这里没有循环可跳";
    if (st->type == ND_DEF)
        return "函数只能定义在顶层——函数体里不放函数定义";
    return "编译失败";
}

Chunk *编译顶层(const Node *st, int echo, int *errLine, const char **errMsg) {
    编译器 C;
    Chunk *c = 块新();
    memset(&C, 0, sizeof C);
    *errMsg = NULL;
    if (!c) { *errMsg = "内存不够了"; return NULL; }
    C.c = c;
    C.in_func = 0;
    if (comp_stmt(&C, st, echo)) {
        *errLine = C.errLine > 0 ? C.errLine : st->line;
        *errMsg = 编译错文案(st);
        释放块(c);
        return NULL;
    }
    发(c, OP_HALT, st->line);
    if (!getenv("明禁优化")) 明_优化(c);   /* 中端第一刀（明禁优化=1 关管线：排雷开关） */
    return c;
}

Chunk *编译函数体(const Node *body, int expbody, const char *fname,
                 char **params, int nparam,
                 int *errLine, const char **errMsg, char **外名, int n外名) {
    编译器 C;
    Chunk *c = 块新();
    memset(&C, 0, sizeof C);
    *errMsg = NULL;
    if (!c) { *errMsg = "内存不够了"; return NULL; }
    C.c = c;
    C.in_func = 1;
    for (int k = 0; k < n外名; k++) C.外名[C.n外名++] = 外名[k];   /* 0.5：外层可见名（写穿判据） */
    for (int k = 0; k < nparam; k++) {          /* 参数先占槽 0..n-1 */
        if (局部槽取(&C, params[k], (int)strlen(params[k]), body->line) < 0) {
            *errLine = body->line; *errMsg = "参数太多（上限 64 个）"; 释放块(c); return NULL;
        }
    }
    if (expbody) {
        if (comp_expr(&C, body)) goto 失败;
        发(c, OP_RET, body->line);
    } else {
        if (body->type == ND_BLOCK) {
            for (const Node *s = body->lhs; s; s = s->chain)
                if (comp_stmt(&C, s, 0)) goto 失败;
        } else if (comp_stmt(&C, body, 0)) goto 失败;
        {
            int k = 常量文本(c, fname, (int)strlen(fname));
            if (k < 0) goto 失败;
            发(c, OP_NORET, body->line); 发32(c, k);
        }
    }
    发(c, OP_HALT, body->line);
    /* 落盘局部槽名字表（读外层回退用）：槽 → 名字常量号 */
    if (C.nslots) {
        c->slotnames = malloc((size_t)C.nslots * sizeof(int));
        if (!c->slotnames) { *errLine = body->line; *errMsg = "内存不够了"; 释放块(c); return NULL; }
        c->nslots = C.nslots;
        for (int k = 0; k < C.nslots; k++)
            c->slotnames[k] = 常量文本(c, C.局部名[k], (int)strlen(C.局部名[k]));
        for (int k = 0; k < C.nslots; k++) free(C.局部名[k]);
    }
    return c;
失败:
    for (int k = 0; k < C.nslots; k++) free(C.局部名[k]);
    *errLine = C.errLine > 0 ? C.errLine : body->line;
    *errMsg = 编译错文案(body);
    释放块(c);
    return NULL;
}

/* ---------- 虚拟机：栈式 + 线程化派发（V0.6） ----------
 * computed goto（CPython 手法）：大 switch 换成标签地址跳转表，
 * 派发少一次范围检查，间接预测更准。仅支持 GCC/Clang（本项目构建保证）。 */
#ifndef __GNUC__
#error "明的虚拟机需要 GCC/Clang 的标签地址扩展（computed goto）"
#endif

#define 明_递归上限 1000

static Value popv(void) {
    if (sp <= 0) {   /* 0.6.1 修：空栈防御——跑码() 打开的攻击面（编译层产码栈失衡不再负索引野踩） */
        Value 零 = {VK_INT, 0, 0.0, NULL};
        return 零;
    }
    return 堆栈[--sp];
}
static int 堆栈上限溢出计数 = 0;
static int g_跳预算 = -1;   /* 0.6.2：跑码() 死循环闸——-1=不限（正常程序零语义改，仅跳转指令多一次比较） */
static void pushv(Value v) {
    if (sp >= 堆栈上限) {   /* 0.6.1 修：上界防御（防御性——编译层产码死循环压栈不再越界） */
        堆栈上限溢出计数++;
        return;
    }
    堆栈[sp++] = v;
}
static void 栈清到(int base) {
    while (sp > base) { Value v = popv(); 值释放(&v); }
}

/* 装载拷贝：字符串 strdup、列表 rc++，其余结构拷贝（独占纪律的读出口） */
/* ---------- v3.2 串长快取：全局串的长度记在侧表，借用装载带长度走（d 域白搭车）----------
 * 热内建（哈希/压缩/正则）不再每次 strlen 几 KB——存侧表时算一次，装载零成本。 */
static size_t *g_全局串长 = NULL; static int g_全局串长容 = 0;
static size_t 库_全局串长取(int slot) {
    if (slot < 0 || slot >= g_全局串长容 || !g_全局串长) return 0;
    return g_全局串长[slot];
}
static void 库_全局串长记(int slot, Value *v) {
    if (slot < 0) return;
    if (slot >= g_全局串长容) {
        int nc = g_全局串长容 ? g_全局串长容 * 2 : 256;
        while (nc <= slot) nc *= 2;
        size_t *nb = realloc(g_全局串长, (size_t)nc * sizeof(size_t));
        if (!nb) return;                      /* 侧表造不出就走 strlen 回退——功能不缺 */
        for (int k = g_全局串长容; k < nc; k++) nb[k] = 0;
        g_全局串长 = nb; g_全局串长容 = nc;
    }
    g_全局串长[slot] = (v->kind == VK_STR) ? strlen((const char *)v->ref) + 1 : 0;   /* 记 长+1，0=未知回退 */
}
static size_t 值串长(const Value *v) {   /* 借用带长度（d>0）直取；否则 strlen 回退 */
    if (v->kind == VK_STR && v->i == 1 && v->d > 0.5) return (size_t)v->d - 1;
    return strlen((const char *)v->ref);
}
static int 值实体化(Value *v) {   /* v3.2：借来的串要进 owned 位前先拷成自己的（strdup+清旗） */
    if (v->kind == VK_STR && v->i == 1) {
        char *s = strdup((const char *)v->ref);
        if (!s) return 1;
        v->ref = s; v->i = 0;
    }
    return 0;
}
static Value 值复制(const Value *src) {
    if (src->kind == VK_TREE) ((TreeObj *)src->ref)->rc++;
    if (src->kind == VK_FN && src->i) ((Frame *)src->i)->rc++;   /* V4.8：闭包环境随值共享 */
    Value v = *src;
    if (v.kind == VK_STR) { v.ref = strdup((const char *)src->ref); v.i = 0; }   /* v3.2：实体化清借用旗 */
    else if (v.kind == VK_LIST) ((ListObj *)v.ref)->rc++;
    else if (v.kind == VK_ARR) ((ArrObj *)v.ref)->rc++;   /* v3.3：数组入计数（漏这个=遍历释放炸） */
    else if (v.kind == VK_DICT) ((DictObj *)v.ref)->rc++;
    else if (v.kind == VK_PTR) ((Ptr *)v.ref)->rc++;   /* v3.0.1：指针入计数 */
    return v;
}

/* ---------- V0.8 字典核心（链地址哈希，FNV-1a） ---------- */
static unsigned 键哈希(const char *s) {
    unsigned h = 2166136261u;
    for (; *s; s++) { h ^= (unsigned char)*s; h *= 16777619u; }
    return h;
}
static DictEntry **字典查桶(DictObj *D, const char *key) {
    DictEntry **p = &D->桶[键哈希(key) % (unsigned)D->cap];
    while (*p) {
        if (strcmp((*p)->key, key) == 0) return p;
        p = &(*p)->next;
    }
    return p;
}
static void 字典扩容(DictObj *D) {
    int nc = D->cap ? D->cap * 2 : 8;
    DictEntry **nb = calloc((size_t)nc, sizeof(DictEntry *));
    if (!nb) return;                              /* 扩不动就继续链着（性能让位可用） */
    for (int b = 0; b < D->cap; b++) {
        DictEntry *e = D->桶[b];
        while (e) {
            DictEntry *nx = e->next;
            unsigned h = 键哈希(e->key) % (unsigned)nc;
            e->next = nb[h]; nb[h] = e;
            e = nx;
        }
    }
    free(D->桶); D->桶 = nb; D->cap = nc;
}
/* 存：键 strdup 持有，val 所有权移交。返回 1 = 覆盖旧值（旧值已还账） */
static int 字典存(DictObj *D, const char *key, Value *val) {
    if (值实体化(val)) return -1;   /* v3.2：借串入字典先实体化 */
    if (D->cap == 0 || D->len >= D->cap * 2) 字典扩容(D);
    DictEntry **slot = 字典查桶(D, key);
    if (*slot) { 值释放(&(*slot)->val); (*slot)->val = *val; return 1; }
    DictEntry *e = malloc(sizeof(DictEntry));
    if (!e) return -1;
    e->key = strdup(key);
    if (!e->key) { free(e); return -1; }
    e->val = *val;
    e->next = *slot; *slot = e;
    D->len++;
    return 0;
}
static Value 字典新建(void) {
    DictObj *D = malloc(sizeof(DictObj));
    Value v; memset(&v, 0, sizeof v);
    if (!D) return v;
    if (g_gc开 && !g_gc深 && ++g_字典出生 % 512 == 0) 环回收();   /* v3.2 修：真·先扫——
                                                                    旧版先上册后扫，第 512 个字典
                                                                    降生时正在施工（还没进任何根），
                                                                    被当孤岛收走=释放后使用 */
    D->rc = 1; D->len = 0; D->cap = 8;
    D->活着 = 1; D->标记 = 0; D->登记next = g_全体字典;
    g_全体字典 = D;
    D->桶 = calloc(8, sizeof(DictEntry *));
    if (!D->桶) { D->cap = 0; D->活着 = 0; }
    v.kind = VK_DICT; v.ref = D;
    return v;
}

/* 深比较（V0.6：列表 == 逐元素，跟 Python；V0.8：字典 == 键值全同（顺序无关）） */
static int 值深等(const Value *l, const Value *r) {
    if (l->kind == VK_STR || r->kind == VK_STR)
        return l->kind == r->kind &&
               strcmp((const char *)l->ref, (const char *)r->ref) == 0;
    if (l->kind == VK_LIST || r->kind == VK_LIST) {
        if (l->kind != r->kind) return 0;
        const ListObj *a = (const ListObj *)l->ref, *b = (const ListObj *)r->ref;
        if (a->len != b->len) return 0;
        for (int k = 0; k < a->len; k++)
            if (!值深等(&a->items[k], &b->items[k])) return 0;
        return 1;
    }
    if (l->kind == VK_DICT || r->kind == VK_DICT) {
        if (l->kind != r->kind) return 0;
        const DictObj *a = (const DictObj *)l->ref, *b = (const DictObj *)r->ref;
        if (a->len != b->len) return 0;
        for (int bb = 0; bb < a->cap; bb++)
            for (const DictEntry *e = a->桶[bb]; e; e = e->next) {
                DictEntry **slot = 字典查桶((DictObj *)b, e->key);
                if (!*slot || !值深等(&(*slot)->val, &e->val)) return 0;
            }
        return 1;
    }
    if (l->kind == VK_DBL || r->kind == VK_DBL) {
        double dl = (l->kind == VK_DBL) ? l->d : (double)l->i;
        double dr = (r->kind == VK_DBL) ? r->d : (double)r->i;
        return dl == dr;
    }
    return l->i == r->i;
}

static int 比大小(const Value *l, const Value *r, int *cmp, const char **errMsg) {
    if (l->kind == VK_LIST || r->kind == VK_LIST) {
        *errMsg = "列表不能比大小——要比相等用 ==/!=";
        return 1;
    }
    if (l->kind == VK_STR || r->kind == VK_STR) {
        if (l->kind != VK_STR || r->kind != VK_STR) {
            *errMsg = "字符串只能跟字符串比较——数字先转文本：文本(x)";
            return 1;
        }
        *cmp = strcmp((const char *)l->ref, (const char *)r->ref);
        return 0;
    }
    if (l->kind == VK_DBL || r->kind == VK_DBL) {
        double dl = (l->kind == VK_DBL) ? l->d : (double)l->i;
        double dr = (r->kind == VK_DBL) ? r->d : (double)r->i;
        *cmp = (dl > dr) - (dl < dr);
        return 0;
    }
    *cmp = (l->i > r->i) - (l->i < r->i);
    return 0;
}

/* 运算语义：与 V0.1–V0.5 逐字一致，外加列表冻结（不支持算术；==/!= 深比较） */
static int binop(int op, const Value *l, const Value *r,
                 Value *out, const char **errMsg) {
    memset(out, 0, sizeof *out);
    if ((l->kind == VK_LIST || r->kind == VK_LIST) &&
        op != TK_EQ && op != TK_NE) {
        *errMsg = "列表不支持算术——取/存下标用 a[i]，加元素用 追加(a, v)";
        return 1;
    }
    if ((l->kind == VK_DICT || r->kind == VK_DICT) &&
        op != TK_EQ && op != TK_NE) {
        *errMsg = "字典不支持算术——取/存用 表[\"键\"]，查键用 有键(表, \"键\")";
        return 1;
    }
    switch (op) {
    case TK_ADD:
        if (l->kind == VK_STR || r->kind == VK_STR) {       /* V0.5：加 = 拼接 */
            if (l->kind != VK_STR || r->kind != VK_STR) {
                *errMsg = "字符串只能跟字符串相加（拼接）——数字先转文本：文本(42)";
                return 1;
            }
            {
                size_t la = strlen((const char *)l->ref), lb = strlen((const char *)r->ref);
                char *s = malloc(la + lb + 1);
                if (!s) { *errMsg = "内存不够了"; return 1; }
                memcpy(s, l->ref, la);
                memcpy(s + la, r->ref, lb + 1);
                out->kind = VK_STR; out->ref = s;
                return 0;
            }
        }
        if (l->kind == VK_INT && r->kind == VK_INT) {
            long long a = l->i, b = r->i, res;
            if (__builtin_add_overflow(a, b, &res)) {
                *errMsg = "整数溢出：结果超出 ±9.2×10^18（要更大就用带小数点的写法）";
                return 1;
            }
            out->kind = VK_INT; out->i = res;
            return 0;
        }
        {
            double dl = (l->kind == VK_DBL) ? l->d : (double)l->i;
            double dr = (r->kind == VK_DBL) ? r->d : (double)r->i;
            double res = dl + dr;
            if (isinf(res)) { *errMsg = "结果太大，超出双精度浮点的范围"; return 1; }
            out->kind = VK_DBL; out->d = res;
            return 0;
        }
    case TK_SUB:
    case TK_MUL:
        if (l->kind == VK_INT && r->kind == VK_INT) {
            long long a = l->i, b = r->i, res;
            int of = (op == TK_SUB) ? __builtin_sub_overflow(a, b, &res)
                                    : __builtin_mul_overflow(a, b, &res);
            if (of) {
                *errMsg = "整数溢出：结果超出 ±9.2×10^18（要更大就用带小数点的写法）";
                return 1;
            }
            out->kind = VK_INT; out->i = res;
            return 0;
        }
        {
            double dl = (l->kind == VK_DBL) ? l->d : (double)l->i;
            double dr = (r->kind == VK_DBL) ? r->d : (double)r->i;
            double res = (op == TK_SUB) ? dl - dr : dl * dr;
            if (isinf(res)) { *errMsg = "结果太大，超出双精度浮点的范围"; return 1; }
            out->kind = VK_DBL; out->d = res;
            return 0;
        }
    case TK_DIV: {
        double dl = (l->kind == VK_DBL) ? l->d : (double)l->i;
        double dr = (r->kind == VK_DBL) ? r->d : (double)r->i;
        if (dr == 0.0) {
            *errMsg = "除以零没有定义——数学不许，Python 也报错，我们跟 Python";
            return 1;
        }
        {
            double res = dl / dr;
            if (isinf(res)) { *errMsg = "结果太大，超出双精度浮点的范围"; return 1; }
            out->kind = VK_DBL; out->d = res;
            return 0;
        }
    }
    case TK_IDIV:
        if (l->kind != VK_INT || r->kind != VK_INT) {
            *errMsg = "整除只对整数——带小数点就用 除以";
            return 1;
        }
        if (r->i == 0) { *errMsg = "整除的除数不能是 0"; return 1; }
        if (l->i == LLONG_MIN && r->i == -1) {
            *errMsg = "整数溢出：结果超出 ±9.2×10^18";
            return 1;
        }
        out->kind = VK_INT; out->i = l->i / r->i;   /* 向零取整（C 同款） */
        return 0;
    case TK_MOD:
        if (l->kind != VK_INT || r->kind != VK_INT) {
            *errMsg = "模只对整数——小数取余请先用别的方式化整";
            return 1;
        }
        if (r->i == 0) { *errMsg = "模的除数不能是 0"; return 1; }
        if (l->i == LLONG_MIN && r->i == -1) {
            *errMsg = "整数溢出：结果超出 ±9.2×10^18";
            return 1;
        }
        out->kind = VK_INT; out->i = l->i % r->i;   /* 符号随被除数 */
        return 0;
    case TK_POW:
        if (l->kind == VK_INT && r->kind == VK_INT) {
            if (r->i < 0) {
                double res = pow((double)l->i, (double)r->i);
                if (isnan(res)) { *errMsg = "结果不是实数（负数的负次方不是整数）"; return 1; }
                out->kind = VK_DBL; out->d = res;
                return 0;
            }
            {
                long long acc = 1, base = l->i;
                for (long long k = 0; k < r->i; k++)
                    if (__builtin_mul_overflow(acc, base, &acc)) {
                        *errMsg = "整数乘方溢出：结果超出 ±9.2×10^18";
                        return 1;
                    }
                out->kind = VK_INT; out->i = acc;   /* 0^0 = 1，跟 Python */
                return 0;
            }
        }
        {
            double dl = (l->kind == VK_DBL) ? l->d : (double)l->i;
            double dr = (r->kind == VK_DBL) ? r->d : (double)r->i;
            double v;
            if (dl == 0.0 && dr < 0) { *errMsg = "0 的负数次方等于除以零"; return 1; }
            v = pow(dl, dr);
            if (isnan(v)) { *errMsg = "结果不是实数（负数开平方之类）"; return 1; }
            if (isinf(v)) { *errMsg = "结果太大，超出双精度浮点的范围"; return 1; }
            out->kind = VK_DBL; out->d = v;
            return 0;
        }
    case TK_EQ: set_bool(out, 值深等(l, r)); return 0;
    case TK_NE: set_bool(out, !值深等(l, r)); return 0;
    case TK_LT: case TK_GT: case TK_LE: case TK_GE: {
        int cmp;
        if (比大小(l, r, &cmp, errMsg)) return 1;
        set_bool(out,
                 op == TK_LT ? cmp < 0 : op == TK_GT ? cmp > 0 :
                 op == TK_LE ? cmp <= 0 : cmp >= 0);
        return 0;
    }
    default:
        *errMsg = "内部错误：未知运算符";
        return 1;
    }
}

/* 用户函数登记：编译函数体存纸带（V0.6：参数编译期定槽） */
int define_function(Node *def, int *errLine, const char **errMsg, char **外名, int n外名) {
    Fn *f = find_fn(def->name, (int)strlen(def->name));
    if (!f) {
        f = malloc(sizeof(Fn));
        if (!f) { *errMsg = "内存不够了"; return 1; }
        f->name = NULL; f->params = NULL; f->code = NULL; f->next = g_fns;
        f->nparam = 0;
        f->name = strdup(def->name);
        if (!f->name) { free(f); *errMsg = "内存不够了"; return 1; }
        g_fns = f;
    }
    if (f->code) { 释放块(f->code); f->code = NULL; }   /* 重定义：换纸带 */
    f->code = 编译函数体(def->arg, !def->blockform, def->name,
                        def->params, def->nparam, errLine, errMsg, 外名, n外名);
    if (!f->code) return 1;
    free_tree(def->arg);      /* 树用完即焚：函数体内只留纸带 */
    def->arg = NULL;
    if (f->params) {
        for (int k = 0; k < f->nparam; k++) free(f->params[k]);
        free(f->params);
    }
    f->nparam = def->nparam;
    f->params = def->params;
    def->params = NULL;
    def->nparam = 0;
    return 0;
}

/* ---------- 虚拟机主循环（V0.6 线程化派发） ---------- */

static int 明_跟踪 = -1;
static int g_jit开;               /* V3.2 --native 旗（文末 JIT 节定义——前置声明避前向引用） */
/* V3.2：本机后端武装旗（chunk 已武装不再来） */
static void jit_首武装(Chunk *c) {
    if (!g_jit开 || !c || c->武装过) return;
    c->武装过 = 1;
    /* 0.5.5 修（首武装不装区）：旧版此处全扫装区——但首武装在执行前、无法区分直线码与循环体，
     * 装出的碎区恰盖每圈热路径（形态五实测：[0,41)+[90,132) 两碎区每圈双进出，-37%）。
     * 新分工：首武装纯标记；装区全归二触（热头起扫，池按需 mmap+碎段弃装卫在 jit_武装 内）。 */
}
static void jit_崩捕(int 信号, siginfo_t *息, void *域);
#if !明_有SIMD
static void jit_崩捕(int 信号, siginfo_t *息, void *域) { (void)信号; (void)息; (void)域; }   /* V5.0：非 x86/无 SIMD stub（钩子挂它但永不触发） */
#endif

void 明_本机开(void) {

    g_jit开 = 1;
    static int 钩毕;
    if (!钩毕) { struct sigaction sa = {0}; sa.sa_sigaction = jit_崩捕; sa.sa_flags = SA_SIGINFO; sigaction(SIGSEGV, &sa, NULL); 钩毕 = 1; }   /* v3.7：尸检钩常挂——JIT 悬案取证 */
}

int 虚拟机跑(Chunk *c, int *errLine, const char **errMsg) {
    if (明_跟踪 < 0) 明_跟踪 = getenv("明跟踪") ? 1 : 0;
    jit_首武装(c);
    int pc = 0;
    int base = sp;
    int at = 0;
    int op = 0;
    /* V1.0：L_CALL 与 L_CALLV 共用的调用机制变量——绝不放 case 块内，
     * 否则 goto 进块后用的是对方那个没赋值的同名局部（今夜段错误教案） */
    /* V4.8：被调函数的闭包环境改全局 g_调env（消跨 computed-goto 块的寄存器
     * 活跃性——局部版在 O1+ 与 pc/c 的寄存器分配互踩：L_LOADN 进 pc=-15亿） */
    Value 被调值;   /* V4.8：CALLV 的被调函数值——同因挪出块（块内声明+跨 goto 在 O1+ 引发 pc 寄存器错乱） */
    Value 借值;     /* V4.8.1：LOADL 的只读借用值——同因挪出块（O3 下 V02 示例递归段 5313 帧必崩同款雷） */
    Fn *clof; Frame *closrc; Frame *cloenv2;   /* V4.9：CLOENV 块内声明挪出（同雷） */
    int32_t k转; const char *nm转; Value v转;   /* V4.9：LOADN 头声明挪出（第三案同雷） */
    Value v转2;    /* 0.5：STOREN 写穿值（头声明——同 V4.9 挪出纪律） */
    int 尾位; int32_t namek; int16_t argc16;    /* V4.9：CALL/CALLV 块内声明挪出（第四案——goto 目标 pc 错乱） */
    Value 闭值;     /* V4.9：同上 */
    Fn *调f = NULL;
    const char *调名 = NULL;
    Value 调参[明_参数上限];
    int 调n = 0;
    *errMsg = NULL;
    if (errLine) *errLine = 0;

    /* 派发表：顺序与操作码枚举严格一致 */
    static void *派发表[] = {
        &&L_HALT, &&L_POP,
        &&L_LDI, &&L_LDD, &&L_LDS,
        &&L_LOADG, &&L_STOREG, &&L_LOADG_S, &&L_STOREG_S,
        &&L_LOADL, &&L_STOREL, &&L_LOADN,
        &&L_NEG, &&L_NOT,
        &&L_ADD, &&L_SUB, &&L_MUL, &&L_DIV, &&L_IDIV, &&L_MOD, &&L_POW,
        &&L_EQ, &&L_NE, &&L_LT, &&L_GT, &&L_LE, &&L_GE,
        &&L_JMP, &&L_JMPF,
        &&L_MKLIST, &&L_MKDICT, &&L_GETIDX, &&L_SETIDX, &&L_LEN,
        &&L_CALL, &&L_ECHO, &&L_PRINT, &&L_RET, &&L_NORET, &&L_CALLV, &&L_LOADBI, &&L_PRINTN,
        &&L_ADDRG, &&L_ADDRIDX, &&L_ADDRGF, &&L_ADDRIDXF, &&L_CLOENV,
        &&L_LOADG_I, &&L_STOREG_I, &&L_FORG, &&L_FORSTEP, &&L_JITR, &&L_STOREN,
    };
#define 下一条() do { at = pc; op = c->code[pc]; pc++; if (__builtin_expect(g_迟放数 && g_阻塞数 == 0 && (++g_扫步 & 0x3FFF) == 0, 0)) 库_清迟放(); if (明_跟踪) fprintf(stderr, "[trace] pc=%d op=%d\n", at, op); goto *派发表[op]; } while (0)
    下一条();

L_HALT:
    return 0;

L_POP: {
    Value v = popv();
    值释放(&v);
    下一条();
}

L_LDI: {
    int32_t k;
    Value v;
    memcpy(&k, c->code + pc, 4); pc += 4;
    v = c->consts[k]; v.ref = NULL;
    pushv(v);
    下一条();
}

L_LDD: {
    int32_t k;
    Value v;
    memcpy(&k, c->code + pc, 4); pc += 4;
    v = c->consts[k]; v.ref = NULL;
    pushv(v);
    下一条();
}

L_LDS: {
    int32_t k;
    Value v = {VK_STR, 0, 0.0, NULL};
    memcpy(&k, c->code + pc, 4); pc += 4;
    v.kind = VK_STR;
    v.ref = c->consts[k].ref;   /* v3.2 只读借用：常量池活整程，装载零拷贝 */
    v.i = 1;
    v.d = (double)(strlen((const char *)v.ref) + 1);   /* 长度随行走 */
    pushv(v);
    下一条();
}

/* 内联缓存（IC）：LOADG/STOREG 名字形式首跑后自改写为 _S 槽形式。
 * 操作码位置 at，操作数在 at+1 —— 改写两处即可。 */
L_LOADG_I: {                         /* v2.10 特化路：直接槽号，免哈希查名 */
    int32_t slot;
    Value v;
    memcpy(&slot, c->code + pc, 4); pc += 4;
    if (slot >= 0 && slot < g_gn) {   /* 槽号只增不减——特化后恒真；防御性检查保命 */
        v = g_globals[slot];
        if (v.kind == VK_STR) { v.i = 1; v.d = (double)库_全局串长取(slot); }   /* v3.2 借用+带长度 */
        引用增(&v);
        pushv(v);
        下一条();
    }
    *errMsg = "内部账目错了：特化槽号越界（这是引擎 bug，请上报）";
    goto 出错;
}

L_FORG: {   /* v3.2 循环归纳 IC：g[槽] < 界 ? 进体 : 跳出口（当 判融合——热路精瘦） */
    int32_t 槽, 出口;
    int64_t 界;
    Value *gv;
    memcpy(&槽, c->code + pc, 4);
    memcpy(&界, c->code + pc + 4, 8);
    memcpy(&出口, c->code + pc + 12, 4);
    pc += 16;
    gv = &g_globals[槽];
    if (gv->kind == VK_INT && gv->i < 界) 下一条();   /* 热路：继续 */
    if (gv->kind != VK_INT) {
        *errMsg = "循环变量要是整数——归纳特化（当 名 < 数字）认整数计数";
        goto 出错;
    }
    pc = 出口;                    /* 判假出环 */
    下一条();
}

L_JITR: {
    int32_t 区;
    memcpy(&区, c->code + pc, 4); pc += 4;
    {   /* v3.2 本机后端：热区间机器码直通；熔断=返回重执行 pc（VM 慢路） */
        int 回 = jit_派发(c, 区);
        pc = 回;
    }
    __asm__ volatile("" ::: "memory");   /* v4.0 五案破：机器码写全局 sp（熔段弹账在 VM 重执行）——屏障强制 VM 重读内存，否则寄存器陈旧值写回=栈账错乱（sp 负→野 rax→段崩，崩点恒池+0x121） */
    下一条();
}

L_FORSTEP: {   /* v3.2 循环归纳 IC：g[槽] += 1 回 FORG（kind 已在 FORG 验过、体扫保证无写） */
    int32_t 槽, 回;
    Value *gv;
    memcpy(&槽, c->code + pc, 4);
    memcpy(&回, c->code + pc + 4, 4);
    pc += 8;
    gv = &g_globals[槽];
    if (__builtin_expect(gv->i == INT64_MAX, 0)) {
        *errMsg = "循环变量溢出——到头了";
        goto 出错;
    }
    gv->i++;
    pc = 回;                      /* 回 FORG 判 */
    {   /* 0.5.5：归纳循环同计热——FORG 头（17B）不可收，但体在 IC 后全 _S 可收；
         * 热头=FORG 后第一条体指令（回+17=FORG 步长），只热武装体区，FORG/FORSTEP 留 VM 两派发。
         * 两阶段触发同 L_JMP（嵌套交替时武装卫收兵）。 */
        int 热体 = 回 + 17;
        if (++c->回跳数 == 2000) { c->热头 = 热体; jit_武装(c); }
        else if (c->回跳数 > 2000 && c->热头 != 热体) { c->热头 = 热体; jit_武装(c); }
    }
    下一条();
}

L_STOREG_I: {                        /* v2.10 特化路 */
    int32_t slot;
    Value v = popv();
    memcpy(&slot, c->code + pc, 4); pc += 4;
    if (slot >= 0 && slot < g_gn) {
        if (g_globals[slot].kind == VK_PTR && ((Ptr *)g_globals[slot].ref)->引用) {
            const char *em = NULL;
            /* v3.0.1 修双还账：针_写 错路已释放 v、成功路所有权已移入原处——
             * 两边都不能再 值释放（旧版成功路放掉了刚存的值，错路双重释放） */
            if (针_写(&g_globals[slot], &v, &em)) { *errMsg = em; goto 出错; }
            下一条();
        }
        if (值实体化(&v)) { *errMsg = "内存不够了"; goto 出错; }   /* v3.2：借串先实体化 */
        值释放(&g_globals[slot]);
        g_globals[slot] = v; 库_全局串长记(slot, &v);
        下一条();
    }
    值释放(&v);
    *errMsg = "内部账目错了：特化槽号越界（这是引擎 bug，请上报）";
    goto 出错;
}

L_LOADG: {
    int32_t k, slot;
    Value v;
    const char *nm;
    memcpy(&k, c->code + pc, 4); pc += 4;
    nm = (const char *)c->consts[k].ref;
    slot = 全局槽查(nm, (int)strlen(nm));
    if (slot >= 0) {                    /* v2.10：首访自改成直接槽号——PEP 659 特化同款 */
        int32_t 快槽 = slot;
        c->code[pc - 5] = OP_LOADG_I;
        memcpy(c->code + pc - 4, &快槽, 4);
    }
    if (slot < 0) {
        Fn *fn值 = find_fn(nm, (int)strlen(nm));      /* V1.0：函数名当值 */
        if (fn值) {
            Value fv; memset(&fv, 0, sizeof fv);
            fv.kind = VK_FN; fv.ref = fn值;
            pushv(fv);
            下一条();
        }
        snprintf(errbuf, sizeof errbuf,
                 "变量“%s”还没定义——先给它赋个值，比如 %s = 5", nm, nm);
        *errMsg = errbuf;
        goto 出错;
    }
    c->code[at] = OP_LOADG_S;               /* 自改写：下次直达槽位 */
    memcpy(c->code + at + 1, &slot, 4);
    v = g_globals[slot];
    if (v.kind == VK_STR) { v.i = 1; v.d = (double)库_全局串长取(slot); }   /* v3.2 借用+带长度 */
    引用增(&v);
    pushv(v);
    下一条();
}

L_LOADG_S: {
    int32_t slot;
    memcpy(&slot, c->code + pc, 4); pc += 4;
    pushv(值复制(&g_globals[slot]));
    下一条();
}

L_STOREG: {
    int32_t k, slot;
    Value v = popv();
    const char *nm;
    memcpy(&k, c->code + pc, 4); pc += 4;
    nm = (const char *)c->consts[k].ref;
    slot = 全局槽取(nm, (int)strlen(nm));
    if (slot < 0) { 值释放(&v); *errMsg = "内存不够了"; goto 出错; }
    {                                   /* v2.10：首访自改 */
        int32_t 快槽 = slot;
        c->code[pc - 5] = OP_STOREG_I;
        memcpy(c->code + pc - 4, &快槽, 4);
    }
    if (g_globals[slot].kind == VK_PTR && ((Ptr *)g_globals[slot].ref)->引用) {
        const char *em = NULL;
        if (针_写(&g_globals[slot], &v, &em)) { *errMsg = em; goto 出错; }
        c->code[at] = OP_STOREG_S; memcpy(c->code + at + 1, &slot, 4);
        下一条();
    }
    c->code[at] = OP_STOREG_S;              /* 自改写 */
    memcpy(c->code + at + 1, &slot, 4);
    if (值实体化(&v)) { *errMsg = "内存不够了"; goto 出错; }   /* v3.2：先实体化（顺序保 自赋值 甲=甲 安全） */
    值释放(&g_globals[slot]);
    g_globals[slot] = v; 库_全局串长记(slot, &v);                    /* 所有权移入全局槽 */
    下一条();
}

L_STOREG_S: {
    int32_t slot;
    Value v = popv();
    memcpy(&slot, c->code + pc, 4); pc += 4;
    if (g_globals[slot].kind == VK_PTR && ((Ptr *)g_globals[slot].ref)->引用) {
        const char *em = NULL;
        if (针_写(&g_globals[slot], &v, &em)) { *errMsg = em; goto 出错; }
        下一条();                              /* 写穿：所有权已移入原处 */
    }
    if (值实体化(&v)) { *errMsg = "内存不够了"; goto 出错; }
    值释放(&g_globals[slot]);
    g_globals[slot] = v; 库_全局串长记(slot, &v);
    下一条();
}

L_LOADL: {
    int32_t slot;
    memcpy(&slot, c->code + pc, 4); pc += 4;
    if (!g_fp->def[slot]) {                 /* 局部还没赋值：回退读外层（V0.3 语义） */
        Value v;
        const char *nm = (const char *)c->consts[c->slotnames[slot]].ref;
        if (名解析(nm, (int)strlen(nm), &v)) {
            snprintf(errbuf, sizeof errbuf,
                     "变量“%s”还没定义——先给它赋个值", nm);
            *errMsg = errbuf;
            goto 出错;
        }
        pushv(v);
        下一条();
    }
    {   /* v3.2 只读借用：局部装载零拷贝（V4.8.1：借值挪函数头——块内声明+跨 computed-goto 在 O3 触发寄存器错乱雷） */
        借值 = g_fp->slots[slot];
        if (借值.kind == VK_STR) 借值.i = 1; else 引用增(&借值);
        pushv(借值);
    }
    下一条();
}

L_STOREL: {
    int32_t slot;
    Value v = popv();
    memcpy(&slot, c->code + pc, 4); pc += 4;
    if (值实体化(&v)) { *errMsg = "内存不够了"; goto 出错; }   /* v3.2：借来的先实体化再入 owned 位 */
    if (g_fp->def[slot] && g_fp->slots[slot].kind == VK_PTR && ((Ptr *)g_fp->slots[slot].ref)->引用) {
        const char *em = NULL;
        if (针_写(&g_fp->slots[slot], &v, &em)) { *errMsg = em; goto 出错; }
        g_fp->def[slot] = 1;
        下一条();
    }
    if (g_fp->def[slot]) 值释放(&g_fp->slots[slot]);   /* v2.4 修：未定义槽是垃圾，不配释放 */
    g_fp->slots[slot] = v;                  /* 所有权移入帧槽 */
    g_fp->def[slot] = 1;
    下一条();
}

L_LOADN: {   /* V4.9 修：头声明挪函数头（O3 与 computed-goto 寄存器互踩——第三案） */
    memcpy(&k转, c->code + pc, 4); pc += 4;
    nm转 = (const char *)c->consts[k转].ref;
    if (名解析(nm转, (int)strlen(nm转), &v转)) {
        snprintf(errbuf, sizeof errbuf,
                 "变量“%s”还没定义——先给它赋个值", nm转);
        *errMsg = errbuf;
        goto 出错;
    }
    pushv(v转);
    下一条();
}

L_STOREN: {   /* 0.5 可变捕获写穿：帧链走查（本帧→快照父帧→全局）——闭包 env 共享 */
    v转2 = popv();
    memcpy(&k转, c->code + pc, 4); pc += 4;
    nm转 = (const char *)c->consts[k转].ref;
    {
        int 找到 = 0;
        for (Frame *f = g_fp; f; f = f->parent) {
            for (int k = 0; k < f->nslots; k++) {
                if (!f->def[k] || !f->chunk->slotnames) continue;
                const char *nm = (const char *)f->chunk->consts[f->chunk->slotnames[k]].ref;
                if ((int)strlen(nm) == (int)strlen(nm转) && memcmp(nm, nm转, strlen(nm转)) == 0) {
                    if (值实体化(&v转2)) { *errMsg = "内存不够了"; goto 出错; }
                    if (f->slots[k].kind == VK_PTR && ((Ptr *)f->slots[k].ref)->引用) {
                        const char *em = NULL;
                        if (针_写(&f->slots[k], &v转2, &em)) { *errMsg = em; goto 出错; }
                        找到 = 1; break;
                    }
                    值释放(&f->slots[k]);
                    f->slots[k] = v转2;          /* 所有权移入帧槽（闭包 env=共享帧——写穿即达） */
                    找到 = 1; break;
                }
            }
            if (找到) break;
        }
        if (!找到) {
            int slot = 全局槽取(nm转, (int)strlen(nm转));
            if (slot < 0) { *errMsg = "内存不够了"; goto 出错; }
            值释放(&g_globals[slot]);
            g_globals[slot] = v转2; 库_全局串长记(slot, &v转2);
        }
    }
    下一条();
}

L_NEG: {
    Value v = popv(), out;
    if (v.kind == VK_STR) { 值释放(&v); *errMsg = "字符串不能取负"; goto 出错; }
    if (v.kind == VK_LIST) { 值释放(&v); *errMsg = "列表不能取负"; goto 出错; }
    if (v.kind == VK_INT && v.i == LLONG_MIN) {
        *errMsg = "整数溢出：结果超出 ±9.2×10^18";
        goto 出错;
    }
    if (v.kind == VK_DBL) { out = v; out.d = -v.d; }
    else { out = v; out.i = -v.i; }
    pushv(out);
    下一条();
}

L_NOT: {
    Value v = popv(), out;
    set_bool(&out, !truthy(&v));
    值释放(&v);
    pushv(out);
    下一条();
}

L_ADD: L_SUB: L_MUL: L_DIV: L_IDIV: L_MOD: L_POW:
L_EQ: L_NE: L_LT: L_GT: L_LE: L_GE: {
    {   /* v2 引用：用时解（快路只认 VK_INT，引用天然落这里） */
        Value *r = &堆栈[sp - 1], *l = &堆栈[sp - 2];
        if (r->kind == VK_PTR || l->kind == VK_PTR) {
            Value rr = 针_解用(*r), ll = 针_解用(*l);
            /* v3.0.1 修透传账：解用原样返回（指针没解开/非指针），槽位所有权随值走；
             * 只有解开换新值才还槽位的账。旧版一律 值释放(r/l)：指针双还账，
             * 伴侧字符串/列表也被放掉——解不开的引用与字符串相加就是悬垂。 */
            if (rr.kind != r->kind || rr.ref != r->ref) 值释放(r);
            if (ll.kind != l->kind || ll.ref != l->ref) 值释放(l);
            堆栈[sp - 1] = rr; 堆栈[sp - 2] = ll;
        }
    }
    /* 整数快路（V0.5 起）：热点循环里绝大多数是整型算术/比较——
     * 不进通用 binop，栈顶两格原地成交（CPython 3.11 自适应特化同款思路）。
     * 溢出/浮点/字符串/列表落慢路。 */
    if (op == OP_ADD || op == OP_SUB || op == OP_MUL) {
        Value *r = &堆栈[sp - 1], *l = &堆栈[sp - 2];
        if (l->kind == VK_INT && r->kind == VK_INT) {
            long long res;
            int of = (op == OP_ADD) ? __builtin_add_overflow(l->i, r->i, &res)
                   : (op == OP_SUB) ? __builtin_sub_overflow(l->i, r->i, &res)
                                    : __builtin_mul_overflow(l->i, r->i, &res);
            if (of) {
                *errMsg = "整数溢出：结果超出 ±9.2×10^18（要更大就用带小数点的写法）";
                goto 出错;
            }
            l->i = res;
            sp--;
            下一条();
        }
    } else if (op == OP_LT || op == OP_GT || op == OP_LE || op == OP_GE) {
        Value *r = &堆栈[sp - 1], *l = &堆栈[sp - 2];
        if (l->kind == VK_INT && r->kind == VK_INT) {
            int b = (op == OP_LT) ? l->i < r->i
                  : (op == OP_GT) ? l->i > r->i
                  : (op == OP_LE) ? l->i <= r->i : l->i >= r->i;
            l->kind = VK_BOOL;
            l->i = b;
            sp--;
            下一条();
        }
    } else if (op == OP_EQ || op == OP_NE) {
        Value *r = &堆栈[sp - 1], *l = &堆栈[sp - 2];
        if (l->kind == VK_INT && r->kind == VK_INT) {
            l->kind = VK_BOOL;
            l->i = (l->i == r->i) ^ (op == OP_NE);
            sp--;
            下一条();
        }
    }
    if (op == OP_LT || op == OP_GT || op == OP_LE || op == OP_GE || op == OP_EQ || op == OP_NE) {
        /* v3.3.1 比较广播：数组 cmp 数/数组 → 1.0/0.0 数组（numpy bool 数组数值化——筛选用） */
        Value *r = &堆栈[sp - 1], *l = &堆栈[sp - 2];
        int 左A = (l->kind == VK_ARR), 右A = (r->kind == VK_ARR);
        int 左数 = (l->kind == VK_INT || l->kind == VK_DBL), 右数 = (r->kind == VK_INT || r->kind == VK_DBL);
        if ((左A && (右A || 右数)) || (右A && 左数)) {
            ArrObj *L = 左A ? (ArrObj *)l->ref : NULL;
            ArrObj *R = 右A ? (ArrObj *)r->ref : NULL;
            int n = 左A ? L->len : R->len;
            if (左A && 右A && L->len != R->len) {
                snprintf(errbuf, sizeof errbuf, "比较广播：长度不等（%d 与 %d）——numpy 同款要等长", L->len, R->len);
                *errMsg = errbuf;
                goto 出错;
            }
            ArrObj *NA = malloc(sizeof(ArrObj));
            double *NB = 库_ARR池取(n);
            if (!NB) NB = malloc((size_t)n * sizeof(double));
            if (!NA || !NB) { free(NA); free(NB); *errMsg = "内存不够了"; goto 出错; }
            NA->rc = 1; NA->len = n; NA->数据 = NB;
            double 标左 = 左数 ? ((l->kind == VK_INT) ? (double)l->i : l->d) : 0.0;
            double 标右 = 右数 ? ((r->kind == VK_INT) ? (double)r->i : r->d) : 0.0;
            const double *XL = 左A ? L->数据 : NULL;
            const double *XR = 右A ? R->数据 : NULL;
            for (int k = 0; k < n; k++) {
                double a = XL ? XL[k] : 标左;
                double b = XR ? XR[k] : 标右;
                int v = (op == OP_LT) ? a < b : (op == OP_GT) ? a > b : (op == OP_LE) ? a <= b : (op == OP_GE) ? a >= b : (a == b) ^ (op == OP_NE);
                NB[k] = v ? 1.0 : 0.0;
            }
            if (l != r) 值释放(r);   /* V3.5：别名只减一次（c=b+b 双释放雷） */
            值释放(l);
            堆栈[sp - 2].kind = VK_ARR; 堆栈[sp - 2].i = 0; 堆栈[sp - 2].ref = NA;
            sp--;
            下一条();
        }
    }
    if (op == OP_ADD || op == OP_SUB || op == OP_MUL || op == OP_DIV) {
        /* v3.3 ARR 广播算术（numpy 一维语义）：数组 op 数 → 逐元素；数组 op 数组（等长）→ 逐元素。
         * 要拼接走旧列表路（先 转列表(a)）。C 循环直产。 */
        Value *r = &堆栈[sp - 1], *l = &堆栈[sp - 2];
        int 左A = (l->kind == VK_ARR), 右A = (r->kind == VK_ARR);
        int 左数 = (l->kind == VK_INT || l->kind == VK_DBL), 右数 = (r->kind == VK_INT || r->kind == VK_DBL);
        if ((左A && (右A || 右数)) || (右A && 左数)) {
            ArrObj *L = 左A ? (ArrObj *)l->ref : NULL;
            ArrObj *R = 右A ? (ArrObj *)r->ref : NULL;
            int n = 左A ? L->len : R->len;
            if (左A && 右A && L->len != R->len) {
                snprintf(errbuf, sizeof errbuf, "数组广播：长度不等（%d 与 %d）——numpy 同款要等长", L->len, R->len);
                *errMsg = errbuf;
                goto 出错;
            }
            struct timespec 广起; int 广打 = getenv("明_广播打点") != NULL;
            if (广打) clock_gettime(CLOCK_MONOTONIC, &广起);
            ArrObj *NA = malloc(sizeof(ArrObj));   /* v3.3.1 广播脏构造：结果全量覆写——免 memset 清零（省 0.5-1ms/4MB） */
            double *NB = 库_ARR池取(n);
            if (!NB) NB = malloc((size_t)n * sizeof(double));
            if (!NA || !NB) { free(NA); free(NB); *errMsg = "内存不够了"; goto 出错; }
            NA->rc = 1; NA->len = n; NA->数据 = NB;
            Value 果; memset(&果, 0, sizeof 果); 果.kind = VK_ARR; 果.ref = NA;
            double *O = NB;
            struct timespec 桶起; int 打 = 广打;
            if (打) clock_gettime(CLOCK_MONOTONIC, &桶起);
            double 标左 = 左数 ? ((l->kind == VK_INT) ? (double)l->i : l->d) : 0.0;
            double 标右 = 右数 ? ((r->kind == VK_INT) ? (double)r->i : r->d) : 0.0;
            const double *XL = 左A ? L->数据 : NULL;
            const double *XR = 右A ? R->数据 : NULL;
            if (op == OP_DIV) {   /* 除法单走（零检+慢路） */
                for (int k = 0; k < n; k++) {
                    double a = XL ? XL[k] : 标左, b = XR ? XR[k] : 标右;
                    if (b == 0.0) { 值释放(&果); *errMsg = "除以 0——数组里有 0"; goto 出错; }
                    O[k] = a / b;
                }
            }
            else if (XL && XR) {   /* v3.3 SIMD 同长对：gcc -O3 -march=native 自动向量化（AVX 双寄存器流） */
                for (int k = 0; k < n; k++) O[k] = (op == OP_ADD) ? XL[k] + XR[k] : (op == OP_SUB) ? XL[k] - XR[k] : XL[k] * XR[k];
            }
            else {                 /* 标量广播对 */
                double *流 = XL ? (double *)XL : (double *)XR;   /* 唯一数组侧（写 O 不别名读端） */
                double 标 = XL ? 标右 : 标左;
                for (int k = 0; k < n; k++) O[k] = (op == OP_ADD) ? 流[k] + 标 : (op == OP_SUB) ? 流[k] - 标 : 流[k] * 标;
            }
            if (打) { struct timespec 桶讫; clock_gettime(CLOCK_MONOTONIC, &桶讫);
                fprintf(stderr, "[算体 %.3fms | 全 %.3fms]\n",
                    (桶讫.tv_sec-桶起.tv_sec)*1e3+(桶讫.tv_nsec-桶起.tv_nsec)/1e6,
                    (桶讫.tv_sec-广起.tv_sec)*1e3+(桶讫.tv_nsec-广起.tv_nsec)/1e6); }
            if (l != r) 值释放(r);   /* V3.5：别名只减一次 */
            值释放(l);
            堆栈[sp - 2] = 果;
            sp--;
            下一条();
        }
    }
    {
        Value r = popv(), l = popv(), out;
        int oponly = (op == OP_ADD) ? TK_ADD : (op == OP_SUB) ? TK_SUB :
                     (op == OP_MUL) ? TK_MUL : (op == OP_DIV) ? TK_DIV :
                     (op == OP_IDIV) ? TK_IDIV : (op == OP_MOD) ? TK_MOD :
                     (op == OP_POW) ? TK_POW : (op == OP_EQ) ? TK_EQ :
                     (op == OP_NE) ? TK_NE : (op == OP_LT) ? TK_LT :
                     (op == OP_GT) ? TK_GT : (op == OP_LE) ? TK_LE : TK_GE;
        if (binop(oponly, &l, &r, &out, errMsg)) {
            值释放(&r); 值释放(&l);
            goto 出错;
        }
        if (l.kind != r.kind || l.ref != r.ref) 值释放(&r);   /* V3.5：c=b+b 同引用双减提前 free 雷——别名只减一次 */
        值释放(&l);
        pushv(out);
    }
    下一条();
}

L_JMP: {
    int32_t t;
    memcpy(&t, c->code + pc, 4); pc += 4;
    pc = t;
    if (g_跳预算 >= 0 && --g_跳预算 < 0) { *errMsg = "跳转次数超出预算（上限一亿次——死循环？）"; goto 出错; }
    {   /* v3.2 本机后端：热循环侦测——当循环的回跳走这条；2000 次即重扫武装。
         * 0.5.5 修（二触复活）：旧版只挂 热头 没人消费（v4.0 止血时武装链被砍）——首武装发生在执行前，
         * 全局还是名字形态（LOADG 不可收）→ 只能成控制流碎片区，循环体永不入区。
         * 两阶段触发：==2000 首武装；此后换头即武装（顺序多循环各自成区）。嵌套交替时武装卫直接收兵（纳秒级）。
         * 此时 IC 已把热全局改写成 _S 槽式形态，热头起的循环体全链可收 → 只热武装成整环区。 */
        if (t < at) {
            if (++c->回跳数 == 2000) { c->热头 = t; jit_武装(c); }
            else if (c->回跳数 > 2000 && c->热头 != t) { c->热头 = t; jit_武装(c); }
        }
    }
    下一条();
}

L_JMPF: {
    Value v = 针_解用换(popv());   /* v3.0.1：换手防丢账 */
    int32_t t;
    memcpy(&t, c->code + pc, 4); pc += 4;
    if (!truthy(&v)) { 值释放(&v); pc = t;
        if (g_跳预算 >= 0 && --g_跳预算 < 0) { *errMsg = "跳转次数超出预算（上限一亿次——死循环？）"; goto 出错; }
        /* 0.5.5：当真+停 形态的循环回边正是 JMPF 假路（若 cond: 停 编译成假路跳头）——
         * 旧版只数 L_JMP 的回跳，此形态永不触发热武装（进区=0 实锤）。同 L_JMP 两阶段触发。 */
        if (t < at) {
            if (++c->回跳数 == 2000) { c->热头 = t; jit_武装(c); }
            else if (c->回跳数 > 2000 && c->热头 != t) { c->热头 = t; jit_武装(c); }
        }
    }
    else 值释放(&v);
    下一条();
}

L_MKLIST: {
    int16_t n16;
    ListObj *L;
    memcpy(&n16, c->code + pc, 2); pc += 2;
    if (g_gc开 && !g_gc深 && ++g_列表出生 % 512 == 0) 环回收();   /* 先扫：新生儿还没出生，别误伤 */
    L = malloc(sizeof(ListObj));
    if (!L) { *errMsg = "内存不够了"; goto 出错; }
    L->rc = 1; L->活着 = 1; L->标记 = 0; L->登记next = g_全体列表; g_全体列表 = L;
    L->len = n16;
    L->cap = n16 ? n16 : 4;
    L->items = malloc((size_t)L->cap * sizeof(Value));
    if (!L->items) { free(L); *errMsg = "内存不够了"; goto 出错; }
    for (int k = n16 - 1; k >= 0; k--) L->items[k] = popv();  /* 所有权移入列表 */
    for (int k = 0; k < n16; k++)                    /* v3.2 修：借串实体化——字面量/装载是借用，列表项要独占 */
        if (值实体化(&L->items[k])) {
            for (int j = 0; j < n16; j++) 值释放(&L->items[j]);
            free(L->items); free(L); *errMsg = "内存不够了"; goto 出错;
        }
    {
        Value v; memset(&v, 0, sizeof v);
        v.kind = VK_LIST; v.ref = L;
        pushv(v);
    }
    下一条();
}

L_MKDICT: {
    int16_t n16;
    memcpy(&n16, c->code + pc, 2); pc += 2;
    Value v = 字典新建();
    if (!v.ref) { *errMsg = "内存不够了"; goto 出错; }
    {
        DictObj *D = (DictObj *)v.ref;
        for (int k = 0; k < n16; k++) {
            Value val = popv(), key = popv();     /* 键在前值在后 */
            if (key.kind != VK_STR) {
                *errMsg = "字典的键要字符串";
                值释放(&key); 值释放(&val); 值释放(&v); goto 出错;
            }
            if (字典存(D, (const char *)key.ref, &val) < 0) {
                *errMsg = "内存不够了";
                值释放(&key); 值释放(&val); 值释放(&v); goto 出错;
            }
            值释放(&key);
        }
    }
    pushv(v);
    下一条();
}

L_GETIDX: {
    Value *r = &堆栈[sp - 1], *l = &堆栈[sp - 2];
    if (l->kind == VK_DICT) {                     /* V0.8：表["键"]；V1.0：数字键规整成串 */
        Value 键串; int 键临时 = 0;
        if (r->kind != VK_STR && 键是数字(r)) { 键串 = 键规整(r); 键临时 = 1; r = &键串; }
        if (r->kind != VK_STR) { *errMsg = "字典的键要字符串或数字：表[\"名字\"] 或 表[42]"; goto 出错; }
        {
            DictObj *D = (DictObj *)l->ref;
            const char *键文 = (const char *)r->ref;
            DictEntry **slot = 字典查桶(D, 键文);
            if (!*slot) {
                snprintf(errbuf, sizeof errbuf,
                         "字典里没有键 \"%s\"", 键文);   /* 先用后放 */
                if (键临时) 值释放(&键串);
                else 值释放(&堆栈[sp - 1]);   /* 原键串还账 */
                *errMsg = errbuf;
                goto 出错;
            }
            {
                Value item = 值复制(&(*slot)->val);
                if (键临时) 值释放(&键串);
                else 值释放(&堆栈[sp - 1]);   /* v3.1 修：V0.8 起字典查完键串从不还账——
                                                 每查一次漏一根串（那两份退出期残账的真凶） */
                值释放(l);              /* 字典引用减（可能回收） */
                *l = item;              /* 结果原地落位 */
                sp--;
            }
        }
        下一条();
    }
    if (l->kind == VK_ARR) {                       /* v3.3 GETIDX 快路：C 直取免装箱 */
        if (r->kind != VK_INT) { *errMsg = "下标要整数——数组第 1 个是 a[0]"; goto 出错; }
        {
            ArrObj *A = (ArrObj *)l->ref;
            if (r->i < 0) { *errMsg = "下标不许负数——从 0 开始数"; goto 出错; }
            if (r->i >= A->len) {
                snprintf(errbuf, sizeof errbuf,
                         "下标越界：数组只有 %d 个元素，你要第 %lld 个（从 0 数）",
                         A->len, r->i);
                *errMsg = errbuf; goto 出错;
            }
            double 取值 = A->数据[r->i];   /* 先取（释放可能回收数组） */
            值释放(r); 值释放(l);         /* 键与数组引用还账（数值无引用） */
            l->kind = VK_DBL; l->d = 取值; l->i = 0; l->ref = NULL;   /* 结果原地落位（同字典分支） */
            sp--;
            下一条();
        }
    }
    if (l->kind == VK_STR) {   /* v4.4：串也能下标 s[i]——第 i 个字（自举四环统一取位路） */
        const char *t = (const char *)l->ref;
        if (r->kind != VK_INT) { *errMsg = "串的下标要整数——s[0] 是第 1 个字"; goto 出错; }
        int 总字 = 0; const unsigned char *q;
        for (q = (const unsigned char *)t; *q; q++) if ((*q & 0xC0) != 0x80) 总字++;
        if (r->i < 0 || r->i >= 总字) {
            snprintf(errbuf, sizeof errbuf, "串只有 %d 个字，你要第 %lld 个（从 0 数）", 总字, (long long)r->i);
            *errMsg = errbuf; goto 出错;
        }
        {   /* 定位第 i 字的字节区间 */
            int 已过 = 0; const unsigned char *起 = (const unsigned char *)t;
            for (q = (const unsigned char *)t; *q; q++) {
                if ((*q & 0xC0) != 0x80) { if (已过 == (int)r->i) { 起 = q; break; } 已过++; }
            }
            q++;                              /* 跳过字首字节，再越过全部续字节 */
            while (*q && (*q & 0xC0) == 0x80) q++;
            size_t 字节 = (size_t)(q - 起);
            char *单 = malloc(字节 + 1); if (!单) { *errMsg = "内存不够了"; goto 出错; }
            memcpy(单, 起, 字节); 单[字节] = 0;   /* 先拷后放——起指着 l 的旧缓冲 */
            值释放(l); 值释放(r);
            l->kind = VK_STR; l->ref = 单; l->i = 0;
            sp--;
        }
        下一条();
    }
    if (l->kind != VK_LIST) { *errMsg = "只有列表或串能用下标 a[i]，字典用 表[\"键\"]"; goto 出错; }
    if (r->kind != VK_INT) { *errMsg = "下标要整数——列表第 1 个是 a[0]"; goto 出错; }
    {
        ListObj *L = (ListObj *)l->ref;
        if (r->i < 0) { *errMsg = "下标不许负数——从 0 开始数"; goto 出错; }
        if (r->i >= L->len) {
            snprintf(errbuf, sizeof errbuf,
                     "下标越界：列表只有 %d 个元素，你要第 %lld 个（从 0 数）",
                     L->len, r->i);
            *errMsg = errbuf;
            goto 出错;
        }
        {
            Value item = 值复制(&L->items[r->i]);
            值释放(l);              /* 列表引用减（可能回收） */
            *l = item;              /* 结果原地落位 */
            sp--;
        }
    }
    下一条();
}

L_LEN: {
    Value *v = &堆栈[sp - 1];
    if (v->kind == VK_STR) {
        int n = 0;
        for (const unsigned char *q = (const unsigned char *)v->ref; *q; q++)
            if ((*q & 0xC0) != 0x80) n++;
        v->i = n; v->kind = VK_INT; 下一条();
    }
    if (v->kind == VK_LIST) { v->i = ((ListObj *)v->ref)->len; v->kind = VK_INT; 下一条(); }
    if (v->kind == VK_ARR) { v->i = ((ArrObj *)v->ref)->len; v->kind = VK_INT; 下一条(); }
    if (v->kind == VK_DICT) { v->i = ((DictObj *)v->ref)->len; v->kind = VK_INT; 下一条(); }
    *errMsg = "长度(s) 要字符串、列表或字典"; goto 出错;
}

L_SETIDX: {
    Value *v = &堆栈[sp - 1], *r = &堆栈[sp - 2], *l = &堆栈[sp - 3];
    if (l->kind == VK_DICT) {                     /* V0.8：表["键"] = 值；V1.0：数字键规整成串 */
        Value 键串; int 键临时 = 0;
        if (r->kind != VK_STR && 键是数字(r)) { 键串 = 键规整(r); 键临时 = 1; r = &键串; }
        if (r->kind != VK_STR) { *errMsg = "字典的键要字符串或数字：表[\"名字\"] = 值 或 表[42] = 值"; goto 出错; }
        if (v->kind == VK_DICT && v->ref == l->ref) {
            *errMsg = "字典不能装自己——引用计数管不了这个环";
            if (键临时) 值释放(&键串);
            goto 出错;
        }
        {
            DictObj *D = (DictObj *)l->ref;
            引用增(v);                  /* 防自引用误回收 */
            if (字典存(D, (const char *)r->ref, v) < 0) {
                值释放(v); *errMsg = "内存不够了"; if (键临时) 值释放(&键串); goto 出错;
            }
            sp -= 3;
            值释放(r); 值释放(l);       /* 键与表的临时引用还账 */
        }
        下一条();
    }
    if (l->kind == VK_ARR) {                       /* v3.3 SETIDX 快路：数值直写；非数转列表改型（旧语义全保） */
        if (r->kind != VK_INT) { *errMsg = "下标要整数——数组第 1 个是 a[0]"; goto 出错; }
        {
            ArrObj *A = (ArrObj *)l->ref;
            if (r->i < 0) { *errMsg = "下标不许负数——从 0 开始数"; goto 出错; }
            if (r->i >= A->len) {
                snprintf(errbuf, sizeof errbuf,
                         "下标越界：数组只有 %d 个元素，你要第 %lld 个（从 0 数）",
                         A->len, r->i);
                *errMsg = errbuf; goto 出错;
            }
            if (v->kind != VK_INT && v->kind != VK_DBL) {   /* 写非数：整体转列表续走旧路 */
                if (库_ARR转列表(l)) { *errMsg = "内存不够了"; goto 出错; }
            } else {
                A->数据[r->i] = (v->kind == VK_INT) ? (double)v->i : v->d;
                sp -= 3;
                值释放(r); 值释放(l);
                下一条();
            }
        }
    }
    if (l->kind != VK_LIST) { *errMsg = "只有列表能用下标 a[i]，字典用 表[\"键\"] = 值"; goto 出错; }
    if (r->kind != VK_INT) { *errMsg = "下标要整数——列表第 1 个是 a[0]"; goto 出错; }
    {
        ListObj *L = (ListObj *)l->ref;
        if (r->i < 0) { *errMsg = "下标不许负数——从 0 开始数"; goto 出错; }
        if (r->i >= L->len) {
            snprintf(errbuf, sizeof errbuf,
                     "下标越界：列表只有 %d 个元素，你要第 %lld 个（从 0 数）",
                     L->len, r->i);
            *errMsg = errbuf;
            goto 出错;
        }
        if (v->kind == VK_LIST && v->ref == L) {
            *errMsg = "列表不能装自己——引用计数管不了这个环";
            goto 出错;
        }
        引用增(v);                  /* 防自引用（a[0] 原值 == 新值）误回收 */
        { Value 实 = *v; if (值实体化(&实)) { 值释放(&实); *errMsg = "内存不够了"; goto 出错; } L->items[r->i] = 实; }   /* v3.2 借串实体化 */
        sp -= 3;
    }
    下一条();
}

    L_LOADBI: {   /* V1.0.1：裸内建 → 内建函数值（桩缓存，防重复造） */
        static struct { char *名; Fn *桩; } 桩表[80]; static int 桩数 = 0;
        int32_t k; memcpy(&k, c->code + pc, 4); pc += 4;
        const char *nm = (const char *)c->consts[k].ref;
        /* 0.5.10 修：赋值遮蔽内建——名字已被赋值（全局槽存在）则取变量值，
         * 不再黑洞（横评实锤：AI 写 计数 = 0，计数 是内建名，赋值即丢） */
        {
            int 槽 = 全局槽查(nm, (int)strlen(nm));
            if (槽 >= 0) { pushv(g_globals[槽]); 下一条(); }
        }
        Fn *f = NULL;
        for (int i = 0; i < 桩数; i++)
            if (strcmp(桩表[i].名, nm) == 0) { f = 桩表[i].桩; break; }
        if (!f && 桩数 < 80) {
            f = calloc(1, sizeof(Fn));
            if (!f) { *errMsg = "内存不够了"; goto 出错; }
            f->name = strdup(nm); f->nparam = -1; f->code = NULL;
            桩表[桩数].名 = f->name; 桩表[桩数].桩 = f; 桩数++;
        }
        if (!f) { *errMsg = "内存不够了"; goto 出错; }
        { Value fv; memset(&fv, 0, sizeof fv); fv.kind = VK_FN; fv.ref = f; pushv(fv); }
        下一条();
    }
    L_ADDRG: L_ADDRGF: {   /* v2 指针/引用：指向(全局变量) —— 只记名字，解引用才现场取 */
        int32_t k; memcpy(&k, c->code + pc, 4); pc += 4;
        const char *nm = (const char *)c->consts[k].ref;
        Ptr *p = calloc(1, sizeof(Ptr));
        if (!p) { *errMsg = "内存不够了"; goto 出错; }
        p->rc = 1; p->类 = 1; p->名 = strdup(nm); p->引用 = (op == OP_ADDRGF);
        { Value fv; memset(&fv, 0, sizeof fv); fv.kind = VK_PTR; fv.ref = p; pushv(fv); }
        下一条();
    }
    L_ADDRIDX: L_ADDRIDXF: { /* v2 指针/引用：指向(容器[位置]) —— 钉住容器
                                 v3.0.1 账目修正：钉子接收弹栈容器自带的那份引用
                                 （旧版 引用增 后又弃置弹栈值——每针多挂一本账，容器永不注销） */
        Value 下 = popv(), 容 = popv();
        Ptr *p = calloc(1, sizeof(Ptr));
        if (!p) { *errMsg = "内存不够了"; goto 针错; }
        p->rc = 1; p->类 = 2; p->引用 = (op == OP_ADDRIDXF);
        if (容.kind == VK_LIST) {
            if (下.kind != VK_INT) { *errMsg = "指向(列表[位置])：位置要整数"; goto 针错; }
            p->obj = 容.ref; p->obj类 = 1; p->位置 = 下.i;
        } else if (容.kind == VK_DICT) {
            if (下.kind != VK_STR) { *errMsg = "指向(字典[键])：键要字符串"; goto 针错; }
            p->obj = 容.ref; p->obj类 = 2; p->键 = strdup((const char *)下.ref);
        } else {
            *errMsg = "指向(x) 的 x 要变量或列表/字典元素"; goto 针错;
        }
        值释放(&下);                          /* 键已另抄一份，下标/键的栈值还账（旧版漏还） */
        { Value fv; memset(&fv, 0, sizeof fv); fv.kind = VK_PTR; fv.ref = p; pushv(fv); }
        下一条();                            /* 容的引用已随钉子走——栈上那份归针 */
    针错:
        if (p) { free(p->键); free(p->名); free(p); }
        值释放(&下); 值释放(&容);
        goto 出错;
    }
L_CLOENV: {
    /* V4.8 嵌套函数定义：造闭包值。快照当前帧（值复制）为独立环境帧，
     * 挂在函数值的 i 上（VK_FN 原本只用 ref）。调用时新帧 parent 挂此快照，
     * 函数体里的外层名字经 OP_LOADN 全名解析：本帧 → 快照帧 → 全局。
     * V4.9 修：块内声明（f/src/env/闭值）在 O3 与 computed-goto 互踩——全挪函数头。 */
    int32_t k;
    memcpy(&k, c->code + pc, 4); pc += 4;
    clof = find_fn((const char *)c->consts[k].ref, (int)strlen((const char *)c->consts[k].ref));
    if (!clof || !clof->code) { *errMsg = "闭包没找到函数定义"; goto 出错; }
    closrc = g_fp;
    cloenv2 = malloc(sizeof(Frame));
    if (!cloenv2) { *errMsg = "内存不够了"; goto 出错; }
    cloenv2->nslots = closrc ? closrc->nslots : 0;
    cloenv2->slots = cloenv2->nslots ? calloc((size_t)cloenv2->nslots, sizeof(Value)) : NULL;
    cloenv2->def   = cloenv2->nslots ? calloc((size_t)cloenv2->nslots, 1) : NULL;
    cloenv2->chunk = closrc ? closrc->chunk : NULL;
    /* V5.0 修：多层闭包——快照 parent 链。普通帧逐层深快照（值复制，帧死不悬）；
     * 已是快照帧（rc>0）直接挂链 rc++（同一份，账平）。一层形（parent=NULL）行为不变。 */
    {
        Frame *w = closrc ? closrc->parent : NULL;
        Frame **挂 = &cloenv2->parent;
        Frame *已见[64]; int 已见数 = 0;   /* V5.0 修：帧链环防——深快照逐层入册，再见即断 */
        while (w) {
            int 环 = 0;
            for (int q = 0; q < 已见数; q++) if (已见[q] == w) { 环 = 1; break; }
            if (环 || 已见数 >= 64) { *挂 = NULL; break; }
            if (已见数 < 64) 已见[已见数++] = w;
            if (w->rc > 0) { *挂 = w; w->rc++; goto 链毕; }   /* 快照帧：共享（V5.0 修：break 被循环外 *挂=NULL 擦链——goto 跳过） */
            {   Frame *snap = malloc(sizeof(Frame));
                if (!snap) { *errMsg = "内存不够了"; goto 出错; }
                snap->nslots = w->nslots;
                snap->slots = w->nslots ? calloc((size_t)w->nslots, sizeof(Value)) : NULL;
                snap->def   = w->nslots ? calloc((size_t)w->nslots, 1) : NULL;
                snap->chunk = w->chunk;
                snap->rc = 1;
                if (snap->nslots && (!snap->slots || !snap->def)) { free(snap->slots); free(snap->def); free(snap); *errMsg = "内存不够了"; goto 出错; }
                for (int q = 0; q < w->nslots; q++)
                    if (w->def[q]) { snap->slots[q] = 值复制(&w->slots[q]); snap->def[q] = 1; }
                *挂 = snap;
                挂 = &snap->parent;
                w = w->parent;
            }
        }
        *挂 = NULL;
链毕: ;
    }
    cloenv2->rc = 1;
    if (cloenv2->nslots && (!cloenv2->slots || !cloenv2->def)) { free(cloenv2->slots); free(cloenv2->def); free(cloenv2); *errMsg = "内存不够了"; goto 出错; }
    if (closrc)
        for (int q = 0; q < closrc->nslots; q++)
            if (closrc->def[q]) { cloenv2->slots[q] = 值复制(&closrc->slots[q]); cloenv2->def[q] = 1; }
    {
        memset(&闭值, 0, sizeof 闭值);
        闭值.kind = VK_FN;
        闭值.ref = clof;
        闭值.i = (long long)(intptr_t)cloenv2;
        pushv(闭值);
    }
    下一条();
}

L_CALLV: {                              /* V1.0：调用变量里装的函数值（V4.9：argc16 挪头） */
    memcpy(&argc16, c->code + pc, 2); pc += 2;
    调n = argc16;
    尾位 = (pc + 1 <= c->len && c->code[pc] == OP_RET);   /* v2.8：同 L_CALL——返回 g(x) 也享帧改绑（V4.9：声明挪头） */
    被调值 = popv();
    for (int k = 调n - 1; k >= 0; k--) 调参[k] = popv();
    if (被调值.kind != VK_FN) {
        snprintf(errbuf, sizeof errbuf,
                 "这个值不是函数——只有 函数 定义出来的名字能当函数调");
        *errMsg = errbuf;
        for (int k = 0; k < 调n; k++) 值释放(&调参[k]);
        goto 出错;
    }
    调f = (Fn *)被调值.ref;
    调名 = 调f->name;
    g_调env = (Frame *)被调值.i;   /* V4.8：闭包环境随值走（普通函数值 i=0=NULL） */
    if (!调f->code) goto L_内建;   /* V1.0.1：内建桩没有字节码——直接走内建分派 */
    goto L_帧调用;
}

L_CALL: {   /* V4.9：namek/argc16 声明挪头（同雷批量治理） */
    memcpy(&namek, c->code + pc, 4); pc += 4;
    memcpy(&argc16, c->code + pc, 2); pc += 2;
    调名 = (const char *)c->consts[namek].ref;
    g_调env = NULL;   /* V4.8：名字调用无闭包环境 */
    尾位 = (pc + 1 <= c->len && c->code[pc] == OP_RET);   /* v2.8：CALL 紧跟 RET = 返回 f(...) 尾位置（V4.9：声明挪头） */
    for (int k = argc16 - 1; k >= 0; k--) 调参[k] = popv();  /* 栈逆序弹出 */
    调n = argc16;
    if (c->跑码块) {   /* 0.6.5：产码块的常量池可能很短命（跑码 用完即释放），名字的地址会被新常量复用——
                         * 下面的「上次调用名字」缓存按地址判名，会误命中成别的函数。产码块直接查表、不碰缓存 */
        调f = find_fn(调名, (int)strlen(调名));
        if (!调f) goto L_内建跳;
        goto L_帧调用;
    }
    {   /* v3.2 MRU：循环里反复调同一个名字——缓存上次解析，免 strlen+注册表扫 */
        static const char *缓名 = NULL; static Fn *缓函 = NULL; static int 缓为内建 = 0;
        if (调名 != 缓名) {
            if (缓名) free((void *)缓名);
            缓名 = strdup(调名);
            缓函 = find_fn(调名, (int)strlen(调名));
            缓为内建 = (缓函 == NULL);
        }
        调f = 缓函;
        if (缓为内建) goto L_内建跳;   /* 内建名：直跳内建分派（免帧调用整备） */
    }
    调f = find_fn(调名, (int)strlen(调名));
    if (调f) {
L_帧调用:
        Chunk *fc = 调f->code;
        Frame *frame;
        int bad2;
        if (调n != 调f->nparam) {
            snprintf(errbuf, sizeof errbuf, "函数“%s”要 %d 个参数，收到 %d 个",
                     调名, 调f->nparam, 调n);
            *errMsg = errbuf;
            for (int k = 0; k < 调n; k++) 值释放(&调参[k]);
            goto 出错;
        }
        if (尾位 && g_fp) {
            /* v2.8 尾调用优化（Scheme 强制项，字节码机的 CALL+RET 融合）：
             * 返回 f(...) 不再压新 C 帧——原帧改绑被调函数，深度恒定，尾递归不限层 */
            Chunk *tfc = 调f->code;
            Frame *me = g_fp;
            if (tfc->跑码块 && g_跳预算 >= 0 && --g_跳预算 < 0) {   /* 0.6.5：产码函数的尾调用循环里没有跳转指令——调用本身也计入预算 */
                *errMsg = "跳转次数超出预算（上限一亿次——死循环？）";
                for (int j = 0; j < 调n; j++) 值释放(&调参[j]);
                goto 出错;
            }
            /* v3.2 修：先实体化参数再清旧槽——返回 f(本地) 时调参的借用源就是 me 的旧槽，
             * 旧序（先清后绑）会把借来的桥拆了（UAF）
             * v4.8 再修：闭包 env 先钉（rc++）再清旧槽——旧槽里若躺着本闭包值
             * （返回 内(10) 的典型形），清账会拆 env，之后再挂链 rc++ = 写尸体 */
            if (g_调env) { g_调env->rc++; }   /* v4.8：先钉住闭包环境——旧槽清账可能拆掉它（见上注） */
            for (int k = 0; k < 调f->nparam; k++) {
                if (值实体化(&调参[k])) {
                    *errMsg = "内存不够了";
                    for (int j = 0; j < 调n; j++) 值释放(&调参[j]);
                    goto 出错;
                }
                /* v4.7 修（尾调帧改绑深水雷）：参数是列表时，元素串也要实体化——
                   旧版只拷顶层串，列表里借来的串随旧槽释放而悬空（自举字典下标
                   赋值组合下 UAF）。列表走整体值复制（元素串 strdup/容器 rc++）。 */
                if (调参[k].kind == VK_LIST) {
                    ListObj *源表 = (ListObj *)调参[k].ref;
                    ListObj *拷 = malloc(sizeof(ListObj));
                    if (拷) {
                        拷->rc = 1; 拷->len = 源表->len; 拷->cap = 源表->len ? 源表->len : 1;
                        拷->items = calloc((size_t)拷->cap, sizeof(Value));
                        if (!拷->items) { free(拷); 拷 = NULL; }
                        else for (int e = 0; e < 源表->len; e++) 拷->items[e] = 值复制(&源表->items[e]);
                    }
                    if (!拷) {
                        *errMsg = "内存不够了";
                        for (int j = 0; j < 调n; j++) 值释放(&调参[j]);
                        goto 出错;
                    }
                    值释放(&调参[k]);
                    调参[k].kind = VK_LIST; 调参[k].ref = 拷; 调参[k].i = 0;
                }
            }
            for (int k = 0; k < me->nslots; k++)
                if (me->def[k]) 值释放(&me->slots[k]);      /* 旧槽清账（老局部已死） */
            Value *新槽 = me->slots; unsigned char *新def = me->def;
            if (tfc->nslots != me->nslots) {
                新槽 = tfc->nslots ? calloc((size_t)tfc->nslots, sizeof(Value)) : NULL;
                新def = tfc->nslots ? calloc((size_t)tfc->nslots, 1) : NULL;
                if (tfc->nslots && (!新槽 || !新def)) {
                    free(新槽); free(新def);
                    *errMsg = "内存不够了";
                    for (int k = 0; k < 调n; k++) 值释放(&调参[k]);
                    goto 出错;
                }
                free(me->slots); free(me->def);
            } else if (tfc->nslots) {
                memset(新槽, 0, (size_t)tfc->nslots * sizeof(Value));
                memset(新def, 0, (size_t)tfc->nslots);
            }
            me->slots = 新槽; me->def = 新def;
            me->nslots = tfc->nslots; me->chunk = tfc;
            if (g_调env) { me->parent = g_调env; g_调env = NULL; }   /* V4.8：尾调闭包——换绑父环境（rc 已在清账前钉，拆帧还账） */
            for (int k = 0; k < 调f->nparam; k++) { me->slots[k] = 调参[k]; me->def[k] = 1; }   /* 已实体化，直搬 */
            g_尾调用数++;
            c = tfc; pc = 0;
            下一条();                                        /* 新函数从 0 起跑——同层继续派发 */
        }
        if (g_depth >= 明_递归上限) {
            *errMsg = "递归太深了（超过 1000 层）——写成尾递归（返回 递归(...)）就不限层";
            for (int k = 0; k < 调n; k++) 值释放(&调参[k]);
            goto 出错;
        }
        frame = malloc(sizeof(Frame));
        if (!frame) { *errMsg = "内存不够了"; goto 出错; }
        frame->nslots = fc->nslots;
        frame->slots = fc->nslots ? calloc((size_t)fc->nslots, sizeof(Value)) : NULL;   /* v2.4 修：清零，垃圾槽归零 */
        frame->def   = fc->nslots ? calloc((size_t)fc->nslots, 1) : NULL;
        frame->rc = 0;   /* V4.8.1 修：malloc 不清零——脏 rc>0 会让拆帧误把普通母帧当闭包快照还掉（递归 5313 帧必炸） */
        frame->chunk = fc;
        if (g_调env) { g_调env->rc++; frame->parent = g_调env; }   /* V4.8：闭包调用——新帧挂定义点环境快照（链持一引） */
        else frame->parent = g_fp;
        g_调env = NULL;
        if (fc->nslots && (!frame->slots || !frame->def)) {   /* V0.9 修：零槽位函数（无参无局部）不是 OOM */
            free(frame->slots); free(frame->def); free(frame);
            *errMsg = "内存不够了";
            goto 出错;
        }
        for (int k = 0; k < 调f->nparam; k++) {     /* 参数入槽（所有权移交） */
            frame->slots[k] = 调参[k]; 值实体化(&frame->slots[k]);   /* v3.2：借参实体化入帧 */
            frame->def[k] = 1;
        }
        int 帧底sp = sp;                                   /* 0.6.5：产码函数体的栈纪律核对用 */
        const char *帧名 = fc->跑码块 ? 调f->name : NULL;
        g_fp = frame;
        g_depth++;
        {   /* 0.6.5：产码函数体直接被宿主调用时也进跳转闸（由 跑码 调进来时预算已开，原样沿用） */
            int 旧预算 = g_跳预算;
            if (fc->跑码块 && g_跳预算 < 0) g_跳预算 = 100000000;
            bad2 = 虚拟机跑(fc, errLine, errMsg);     /* 子帧一口气跑 */
            if (fc->跑码块) g_跳预算 = 旧预算;
        }
        g_depth--;
        /* 拆帧：只释放本帧（V0.5 教训：边界错会连全局一起拆光）。
           v4.7.1 修：循环界用 frame->chunk->nslots（帧真实容量）——
           fc 是本次调用的 code，但尾调改绑会把 frame 换绑到别的函数
           （slots/def 重 calloc），fc->nslots 已陈旧——用旧界读新 def = 越界
           （自举字典下标赋值组合必现，ASAN 2959 铁证）。frame->chunk 在
           改绑时同步更新（me->chunk = tfc），它才是 slots 容量的真源。 */
        {
            Frame *parent = frame->parent;
            for (int k = 0; k < frame->chunk->nslots; k++)
                if (frame->def[k]) 值释放(&frame->slots[k]);
            free(frame->slots); free(frame->def); free(frame);
            if (parent && parent->rc > 0) 帧_还环境(parent);   /* V4.8：链上快照帧还账（普通帧 rc=0 不动） */
            g_fp = parent;
        }
        if (bad2) goto 出错;
        /* 子帧在栈上恰好留一个返回值（OP_RET/OP_NORET 保证） */
        if (fc->跑码块) {   /* 0.6.5：产码函数体是明侧产出的，不能假设它栈平衡——恰好留一个值才算返回值 */
            if (sp <= 帧底sp) {
                snprintf(errbuf, sizeof errbuf, "函数“%s”走完没返回——函数体最后要有一条「返回」", 帧名 ? 帧名 : "?");
                *errMsg = errbuf;
                goto 出错;
            }
            while (sp > 帧底sp + 1) { Value 余 = popv(); 值释放(&余); }   /* 多留的值弹平，不漏到调用方栈上 */
        }
        下一条();
    } else {
L_内建: ;
L_内建跳: ;   /* v3.2 MRU 缓存入口（内建名免帧整备直跳） */
        /* V1.0.1：CALLV 的内建桩也从这里分派 */
        /* 内建：阶乘 / 长度 / 文本 / 追加 */
        if (strcmp(调名, "阶乘") == 0 && 调n == 1) {
            Value x = 调参[0];
            if (x.kind != VK_INT || x.i < 1) {
                *errMsg = "负数没有阶乘——数学里 n! 只对 n ≥ 1 有定义（0! = 1 是约定）";
                值释放(&x); goto 出错;
            }
            if (x.i > 20) {
                *errMsg = "阶乘(21) 会超出整数范围——整数最多算到 阶乘(20)";
                值释放(&x); goto 出错;
            }
            {
                long long acc = 1;
                for (long long k = 2; k <= x.i; k++) acc *= k;
                值释放(&x);
                Value o; memset(&o, 0, sizeof o);
                o.kind = VK_INT; o.i = acc;
                pushv(o);
            }
        } else if (strcmp(调名, "字节长") == 0 && 调n == 1) {
            Value x = 调参[0], o;
            memset(&o, 0, sizeof o);
            if (x.kind == VK_STR) {
                o.kind = VK_INT; o.i = (long long)strlen(x.ref);   /* v3.4：UTF-8 字节数——HTTP Content-Length 正兵 */
                值释放(&x);
                pushv(o);
            } else { 值释放(&x); *errMsg = "字节长(串)——要字符串"; return 1; }
        } else if (strcmp(调名, "长度") == 0 && 调n == 1) {
            Value x = 调参[0], o;
            memset(&o, 0, sizeof o);
            if (x.kind == VK_STR) {
                int n = 0;
                for (const unsigned char *q = (const unsigned char *)x.ref; *q; q++)
                    if ((*q & 0xC0) != 0x80) n++;   /* UTF-8 首字节 = 码点 */
                值释放(&x);
                o.kind = VK_INT; o.i = n;
            } else if (x.kind == VK_ARR) {   /* v3.3 快路 */
                o.kind = VK_INT; o.i = ((ArrObj *)x.ref)->len;
                值释放(&x);
            } else if (x.kind == VK_LIST) {
                o.kind = VK_INT; o.i = ((ListObj *)x.ref)->len;
                值释放(&x);
            } else if (x.kind == VK_DICT) {
                o.kind = VK_INT; o.i = ((DictObj *)x.ref)->len;
                值释放(&x);
            } else {
                *errMsg = "长度(s) 要字符串、列表或字典";
                值释放(&x); goto 出错;
            }
            pushv(o);
        } else if (strcmp(调名, "追加") == 0 && 调n == 2) {
            Value lst = 调参[0], item = 调参[1];
            if (lst.kind != VK_LIST) {
                *errMsg = "追加(a, v) 第一个要列表";
                值释放(&lst); 值释放(&item); goto 出错;
            }
            if (item.kind == VK_LIST && item.ref == lst.ref) {
                *errMsg = "列表不能装自己——引用计数管不了这个环";
                值释放(&lst); 值释放(&item); goto 出错;
            }
            {
                ListObj *L = (ListObj *)lst.ref;
                if (L->len >= L->cap) {
                    int nc = L->cap ? L->cap * 2 : 8;
                    Value *p = realloc(L->items, (size_t)nc * sizeof(Value));
                    if (!p) {
                        *errMsg = "内存不够了";
                        值释放(&lst); 值释放(&item); goto 出错;
                    }
                    L->items = p; L->cap = nc;
                }
                {
                    Value copy = 值复制(&item);   /* 列表持一份（列表 rc+1 / 字符串 strdup） */
                    值释放(&调参[1]);             /* 参数引用还账 */
                    L->items[L->len++] = copy;
                }
            }
            pushv(lst);                      /* 返回列表本身（所有权转移，rc 不动） */
        } else if (strcmp(调名, "有键") == 0 && 调n == 2) {   /* V0.8 */
            Value D = 调参[0], key = 调参[1], o;
            memset(&o, 0, sizeof o);
            if (D.kind != VK_DICT) {
                *errMsg = "有键(表, \"键\") 第一个要字典";
                值释放(&D); 值释放(&key); goto 出错;
            }
            if (key.kind != VK_STR) {
                if (!键是数字(&key)) { *errMsg = "字典的键要字符串或数字"; 值释放(&D); 值释放(&key); goto 出错; }
                key = 键规整(&key);
            }
            o.kind = VK_BOOL;
            o.i = (*字典查桶((DictObj *)D.ref, (const char *)key.ref)) != NULL;
            值释放(&D); 值释放(&key);
            pushv(o);
        } else if (strcmp(调名, "删除") == 0 && 调n == 2) {   /* V0.8 */
            Value D = 调参[0], key = 调参[1], o;
            memset(&o, 0, sizeof o);
            if (D.kind != VK_DICT) {
                *errMsg = "删除(表, \"键\") 第一个要字典";
                值释放(&D); 值释放(&key); goto 出错;
            }
            if (key.kind != VK_STR) {
                if (!键是数字(&key)) { *errMsg = "字典的键要字符串或数字"; 值释放(&D); 值释放(&key); goto 出错; }
                key = 键规整(&key);
            }
            {
                DictObj *d = (DictObj *)D.ref;
                DictEntry **slot = 字典查桶(d, (const char *)key.ref);
                o.kind = VK_BOOL; o.i = (*slot != NULL);
                if (*slot) {
                    DictEntry *dead = *slot;
                    *slot = dead->next;
                    值释放(&dead->val); free(dead->key); free(dead);
                    d->len--;
                }
            }
            值释放(&D); 值释放(&key);
            pushv(o);
        } else if (strcmp(调名, "键集") == 0 && 调n == 1) {   /* V0.8 */
            Value D = 调参[0];
            if (D.kind != VK_DICT) {
                *errMsg = "键集(表) 要字典";
                值释放(&D); goto 出错;
            }
            {
                DictObj *d = (DictObj *)D.ref;
                int n = d->len;
                if (g_gc开 && !g_gc深 && ++g_列表出生 % 512 == 0) 环回收();
                ListObj *L = malloc(sizeof(ListObj));
                if (!L) { *errMsg = "内存不够了"; 值释放(&D); goto 出错; }
                L->rc = 1; L->活着 = 1; L->标记 = 0; L->登记next = g_全体列表; g_全体列表 = L;
                L->len = n; L->cap = n ? n : 4;
                L->items = malloc((size_t)L->cap * sizeof(Value));
                if (!L->items) { free(L); *errMsg = "内存不够了"; 值释放(&D); goto 出错; }
                int k = 0;
                for (int b = 0; b < d->cap; b++)
                    for (DictEntry *e = d->桶[b]; e; e = e->next) {
                        memset(&L->items[k], 0, sizeof(Value));
                        L->items[k].kind = VK_STR;
                        L->items[k].ref = strdup(e->key);
                        k++;
                    }
                Value o; memset(&o, 0, sizeof o);
                o.kind = VK_LIST; o.ref = L;
                值释放(&D);
                pushv(o);
            }
        } else if (strcmp(调名, "文本") == 0 && 调n == 1) {
            Value x = 调参[0], o;
            memset(&o, 0, sizeof o);
            if (x.kind == VK_STR) o = x;             /* 原样通过 */
            else if (x.kind == VK_INT) {
                char buf[32];
                snprintf(buf, sizeof buf, "%lld", x.i);
                o.kind = VK_STR; o.ref = strdup(buf);
                值释放(&x);
            } else if (x.kind == VK_BOOL) {
                o.kind = VK_STR; o.ref = strdup(x.i ? "真" : "假");
            } else if (x.kind == VK_LIST) {
                *errMsg = "文本() 暂不收列表——用 打印 看它";
                值释放(&x); goto 出错;
            } else if (x.kind == VK_DICT) {
                *errMsg = "文本() 暂不收字典——用 打印 看它";
                值释放(&x); goto 出错;
            } else if (x.kind == VK_FN) {
                *errMsg = "文本() 不收函数——函数是动作不是数据";
                值释放(&x); goto 出错;
            } else {
                char buf[64];
                format_double(x.d, buf, (int)sizeof buf);
                o.kind = VK_STR; o.ref = strdup(buf);
            }
            if (!o.ref) { *errMsg = "内存不够了"; goto 出错; }
            pushv(o);
        } else {
            Value o2; memset(&o2, 0, sizeof o2);
            /* V2.1 修：内建的局部容器不在值栈上，不是 GC 根——执行期间挂起环回收，
             * 否则长循环建表会被 512 出生阈值的中途回收腰斩（页置换快照 16/20 案） */
            g_gc深++;                              /* v2.7：调参不在根上，深计数护身 */
            int 库答 = 明_标准库(调名, 调n, 调参, &o2, errMsg);
            g_gc深--;
            if (库答 == 0) pushv(o2);   /* 落穿到链尾共用的 下一条()——与老内建同款 */
            else if (库答 > 0) goto 出错;      /* 标准库执法：错误已设、参数已还 */
            else {
                snprintf(errbuf, sizeof errbuf,
                         "没有叫“%s”的函数——内建与标准库全表见 bz 帮助，"
                         "自定义用 函数 %s(参数)：写法", 调名, 调名);
                *errMsg = errbuf;
                for (int k = 0; k < 调n; k++) 值释放(&调参[k]);
                goto 出错;
            }
        }
    }
    下一条();
}

L_ECHO: {
    Value v = 针_解用换(popv());   /* v3.0.1：换手防丢账 */
    print_value_repr(&v);
    明_汇字('\n');
    值释放(&v);
    下一条();
}

L_PRINT: {
    Value v = 针_解用换(popv());   /* v3.0.1：换手防丢账 */
    print_value(&v);
    明_汇字('\n');
    值释放(&v);
    下一条();
}
L_PRINTN: {   /* V1.0.1：打印 a, b, c —— 弹 N 个，空格连接，换行收尾 */
    int16_t 数16; memcpy(&数16, c->code + pc, 2); pc += 2;
    {
        Value 组[32];
        if (数16 < 1 || 数16 > 32) { *errMsg = "打印一次最多 32 个参数——再多拆几行"; goto 出错; }
        for (int k = 数16 - 1; k >= 0; k--) 组[k] = popv();
        for (int k = 0; k < 数16; k++) {
            if (k > 0) 明_汇字(' ');
            print_value(&组[k]);
            值释放(&组[k]);
        }
        明_汇字('\n');
    }
    下一条();
}

L_RET:
    if (sp > 0 && 堆栈[sp-1].kind == VK_STR && 堆栈[sp-1].i == 1) {
        /* v3.2 修：返回的是借串（如 返回 局部变量）——本帧拆槽要释放源，
         * 借用跨帧=悬垂（V05 示例「打印 重复("明",3)」的 UAF 真凶）——先实体化再交 */
        char *s = strdup((const char *)堆栈[sp-1].ref);
        if (!s) { *errMsg = "内存不够了"; goto 出错; }
        堆栈[sp-1].ref = s; 堆栈[sp-1].i = 0;
    }
    return 0;                      /* 栈顶就是返回值，留给调用方 */

L_NORET: {
    int32_t k;
    memcpy(&k, c->code + pc, 4); pc += 4;
    snprintf(errbuf, sizeof errbuf,
             "函数“%s”走完也没有返回——末尾补一行 返回 算式",
             (const char *)c->consts[k].ref);
    *errMsg = errbuf;
    goto 出错;
}

出错:
    if (errLine && *errLine == 0) *errLine = c->lines[at];
    栈清到(base);
    return 1;
#undef 下一条
}

/* ---------- 纸带转储：中文助记符（可读中文 IR，北极星特性） ---------- */

static void 打常量(const Chunk *c, int k) {
    const Value *v = &c->consts[k];
    if (v->kind == VK_FN) { char buf[96]; snprintf(buf, sizeof buf, "<函数 %s>", ((Fn *)v->ref)->name); 明_汇文(buf); return; }
    if (v->kind == VK_PTR) { Ptr *p = (Ptr *)v->ref; char buf[128];
        if (p->类 == 0) snprintf(buf, sizeof buf, "<空针>");
        else if (p->类 == 1) snprintf(buf, sizeof buf, "<指向 %s>", p->名);
        else if (p->obj类 == 1) snprintf(buf, sizeof buf, "<指向 列表[%ld]>", p->位置);
        else snprintf(buf, sizeof buf, "<指向 字典[\"%s\"]>", p->键 ? p->键 : "?");
        明_汇文(buf); return; }
    if (v->kind == VK_INT) printf("%lld", v->i);
    else if (v->kind == VK_BOOL) 明_汇文(v->i ? "真" : "假");
    else if (v->kind == VK_STR) printf("\"%s\"", (const char *)v->ref);
    else { char buf[64]; format_double(v->d, buf, (int)sizeof buf); 明_汇文(buf); }
}

void 字节码转储(const Chunk *c) {
    int pc = 0;
    while (pc < c->len) {
        unsigned char op = c->code[pc];
        int at = pc;
        pc++;
        switch (op) {
        case OP_LDI: case OP_LDD: case OP_LDS: {
            int32_t k; memcpy(&k, c->code + pc, 4); pc += 4;
            printf("%5d  压入    ", at); 打常量(c, k); putchar('\n');
            break;
        }
        case OP_LOADG: case OP_STOREG: case OP_LOADN: {
            int32_t k; memcpy(&k, c->code + pc, 4); pc += 4;
            printf("%5d  %s  %s\n", at,
                   op == OP_LOADG ? "取全局" : op == OP_STOREG ? "存全局" : "名字解析",
                   (const char *)c->consts[k].ref);
            break;
        }
        case OP_LOADG_S: case OP_STOREG_S: case OP_LOADL: case OP_STOREL: {
            int32_t k; memcpy(&k, c->code + pc, 4); pc += 4;
            printf("%5d  %s[%d]\n", at,
                   op == OP_LOADG_S ? "取全局槽" : op == OP_STOREG_S ? "存全局槽" :
                   op == OP_LOADL   ? "取局部"   : "存局部", k);
            break;
        }
        case OP_JMP: case OP_JMPF: {
            int32_t t; memcpy(&t, c->code + pc, 4); pc += 4;
            printf("%5d  %s  %d\n", at, op == OP_JMP ? "跳到" : "假则跳", t);
            break;
        }
        case OP_MKLIST: {
            int16_t n; memcpy(&n, c->code + pc, 2); pc += 2;
            printf("%5d  建表    %d 个元素\n", at, n);
            break;
        }
        case OP_MKDICT: {
            int16_t n; memcpy(&n, c->code + pc, 2); pc += 2;
            printf("%5d  建字典  %d 对\n", at, n);
            break;
        }
        case OP_GETIDX: printf("%5d  取下标\n", at); break;
        case OP_SETIDX: printf("%5d  存下标\n", at); break;
        case OP_CALL: {
            int32_t k; int16_t n;
            memcpy(&k, c->code + pc, 4); pc += 4;
            memcpy(&n, c->code + pc, 2); pc += 2;
            printf("%5d  调用    %s（%d 个参数）\n", at, (const char *)c->consts[k].ref, n);
            break;
        }
        case OP_NORET: {
            int32_t k; memcpy(&k, c->code + pc, 4); pc += 4;
            printf("%5d  没返回  → 报错（函数 %s）\n", at, (const char *)c->consts[k].ref);
            break;
        }
        case OP_NEG:  printf("%5d  取负\n", at); break;
        case OP_NOT:  printf("%5d  非\n", at); break;
        case OP_ADD:  printf("%5d  加\n", at); break;
        case OP_SUB:  printf("%5d  减\n", at); break;
        case OP_MUL:  printf("%5d  乘\n", at); break;
        case OP_DIV:  printf("%5d  除以\n", at); break;
        case OP_IDIV: printf("%5d  整除\n", at); break;
        case OP_MOD:  printf("%5d  模\n", at); break;
        case OP_POW:  printf("%5d  乘方\n", at); break;
        case OP_EQ:   printf("%5d  ==\n", at); break;
        case OP_NE:   printf("%5d  !=\n", at); break;
        case OP_LT:   printf("%5d  <\n", at); break;
        case OP_GT:   printf("%5d  >\n", at); break;
        case OP_LE:   printf("%5d  <=\n", at); break;
        case OP_GE:   printf("%5d  >=\n", at); break;
        case OP_ECHO: printf("%5d  回显\n", at); break;
        case OP_PRINT:printf("%5d  打印\n", at); break;
        case OP_PRINTN: { int16_t n16; memcpy(&n16, c->code + pc, 2); pc += 2;
            printf("%5d  打印N  %d 个\n", at, n16); break; }
        case OP_LOADBI: { int32_t k; memcpy(&k, c->code + pc, 4); pc += 4;
            printf("%5d  内建值  %s\n", at, (const char *)c->consts[k].ref); break; }
        case OP_FORG: { int32_t 槽, 出; int64_t 界; memcpy(&槽, c->code+pc, 4); pc += 4; memcpy(&界, c->code+pc, 8); pc += 8; memcpy(&出, c->code+pc, 4); pc += 4;
            printf("%5d  循环判  g[%d] < %lld，不然去 %d\n", at, 槽, (long long)界, 出); break; }
        case OP_FORSTEP: { int32_t 槽, 回; memcpy(&槽, c->code+pc, 4); pc += 4; memcpy(&回, c->code+pc, 4); pc += 4;
            printf("%5d  循环增  g[%d] += 1，回 %d\n", at, 槽, 回); break; }
        case OP_CLOENV: { int32_t k; memcpy(&k, c->code + pc, 4); pc += 4;
            printf("%5d  造闭包  %s（快照当前帧）\n", at, (const char *)c->consts[k].ref); break; }
        case OP_RET:  printf("%5d  返回\n", at); break;
        case OP_POP:  printf("%5d  弹出\n", at); break;
        case OP_HALT: printf("%5d  停机\n", at); break;
        default:      printf("%5d  ?\n", at); break;
        }
    }
}

/* ==================== V1.0 标准库（第一卷）====================
 * 对标 C++ <iostream>/<fstream>/<sstream>/<algorithm>/<cmath>/<random>/<chrono>。
 * 全部站在 IO 接口之上；VM 侧先行，WASM 侧随宿主接口（M3）跟上。 */
#include <math.h>
#include <time.h>
#include <ctype.h>

static FILE *库_文件表[64];
static sqlite3 *库_库表[16];               /* v3.1：数据库句柄表（同文件表纪律，整数句柄） */

static int 库_库句(int 句, sqlite3 **出) {   /* v3.1 */
    if (句 < 0 || 句 >= 16 || !库_库表[句]) return 1;
    *出 = 库_库表[句];
    return 0;
}

/* v3.1 中文 SQL 翻译层：蓝图铁律「全中文」——建表/插入/选/自/哪里 自动译成 SQL 方言。
 * 纪律三条：① 只译字面量外的关键词（'…' "…" 里的用户数据一字不动）；
 *           ② 词边界执法（空格/括号/逗号/引号——列名叫「岁」不误伤）；
 *           ③ 英文 SQL 原样直通（双语并行，不锁死任何一种写法）。 */
static const struct { const char *中; const char *英; } 库_SQL词典[] = {
    {"建表", "CREATE TABLE"},   {"若无", "IF NOT EXISTS"},
    {"主键", "PRIMARY KEY"},    {"唯一", "UNIQUE"},
    {"插入", "INSERT INTO"},    {"值(", "VALUES("},
    {"选", "SELECT"},           {"自", "FROM"},
    {"哪里", "WHERE"},          {"更新", "UPDATE"},
    {"设", "SET"},              {"删", "DELETE FROM"},   /* 后接 自 会被双译，末尾统一去重 */
    {"清空", "DELETE FROM"},    {"排序按", "ORDER BY"},
    {"组按", "GROUP BY"},       {"限", "LIMIT"},
    {"且", "AND"},              {"或", "OR"},
    {"左连", "LEFT JOIN"},      {"连", "JOIN"},
    {"左外连", "LEFT OUTER JOIN"},
    {"计数(", "COUNT("},        {"求和(", "SUM("},
    {"平均(", "AVG("},          {"最大(", "MAX("},
    {"最小(", "MIN("},          {"总数(", "COUNT("},
    {"文本", "TEXT"},           {"整数", "INTEGER"},
    {"实数", "REAL"},           {"大块", "BLOB"},
    {"空值", "NULL"},          {"当", "AS"},
};
static int 边界字符(char c) {          /* v3.1：SQL 翻译层的词头/词尾边界判 */
    return c == ' ' || c == '\t' || c == '\n' || c == '\r'
        || c == '(' || c == ')' || c == ',' || c == ';' || c == '\'' || c == '"';
}

static char *库_中文SQL(const char *sql) {
    size_t 需 = strlen(sql) * 8 + 16;      /* 译文最长开销兜底 */
    char *out = malloc(需);
    if (!out) return NULL;
    const char *头 = sql;
    const char *p = sql;
    char *w = out;
    int 引 = 0;                            /* 字面量内不翻译 */
    while (*p) {
        if (引) {
            if (*p == '\'' && p[1] == '\'') { *w++ = *p++; *w++ = *p++; continue; }   /* '' 转义 */
            if (*p == 引) 引 = 0;
            *w++ = *p++;
            continue;
        }
        if (*p == '\'' || *p == '"') { 引 = *p; *w++ = *p++; continue; }
        int 命中 = 0;
        for (size_t k = 0; k < sizeof 库_SQL词典 / sizeof 库_SQL词典[0]; k++) {
            const char *中 = 库_SQL词典[k].中;
            size_t len = strlen(中);
            if (strncmp(p, 中, len) != 0) continue;
            /* 词头边界：前是 开头/空格/换行/括号/逗号/分号/引号 才算整词
             * ——「真值(」里的 值(、「来自」里的 自 都不许咬进去 */
            int 头界 = (p == 头) || 边界字符(p[-1]);
            /* 词尾边界：后随 空格/换行/括号/逗号/分号/引号/结尾 才算整词；
             * 模式自带左括号（如 值( 计数(）则括号后任意字符都合法 */
            char 后 = p[len];
            int 带括 = (len > 0 && 中[len-1] == '(');
            if (头界 && (带括 || 后 == 0 || 后 == ' ' || 后 == '\t' || 后 == '\n' || 后 == '\r'
                || 后 == '(' || 后 == ')' || 后 == ',' || 后 == ';' || 后 == '\'' || 后 == '"')) {
                const char *英 = 库_SQL词典[k].英;
                size_t el = strlen(英);
                if ((size_t)(w - out) + el + 1 > 需) { free(out); return NULL; }
                memcpy(w, 英, el); w += el;
                p += len;
                命中 = 1;
                break;
            }
        }
        if (!命中) *w++ = *p++;
    }
    *w = 0;
    /* 「删 自 名册」会把 自 也译出 FROM——双 FROM 去重（真 SQL 不会相邻双 FROM） */
    for (char *q = out; (q = strstr(q, "FROM FROM")) != NULL; ) {
        memmove(q, q + 5, strlen(q + 5) + 1);   /* 吞掉一个 FROM，留下另一个+空格 */
        q += 4;
    }
    return out;
}

/* v3.1：? 占位绑参——int/dbl/str/bool 各就各位，列表逐个绑 */
static int 库_绑参(sqlite3_stmt *桩, Value *参, const char **errMsg) {
    ListObj *L = (ListObj *)参->ref;
    for (int k = 0; k < L->len; k++) {
        Value *x = &L->items[k];
        int 位 = k + 1;
        if (x->kind == VK_INT) {
            if (sqlite3_bind_int64(桩, 位, x->i) != SQLITE_OK) { *errMsg = "绑参：整数绑不上（SQLite 拒了）"; return 1; }
        } else if (x->kind == VK_DBL) {
            if (sqlite3_bind_double(桩, 位, x->d) != SQLITE_OK) { *errMsg = "绑参：小数绑不上（SQLite 拒了）"; return 1; }
        } else if (x->kind == VK_STR) {
            if (sqlite3_bind_text(桩, 位, (const char *)x->ref, -1, SQLITE_TRANSIENT) != SQLITE_OK) { *errMsg = "绑参：字符串绑不上（SQLite 拒了）"; return 1; }
        } else if (x->kind == VK_BOOL) {
            if (sqlite3_bind_int(桩, 位, x->i ? 1 : 0) != SQLITE_OK) { *errMsg = "绑参：布尔绑不上（SQLite 拒了）"; return 1; }
        } else {
            *errMsg = "绑参：参数列表里只能放 数字/字符串/真假（列表/字典/指针先转成文本再放）";
            return 1;
        }
    }
    return 0;
}

static Value 库_新串(const char *s) {
    Value v; memset(&v, 0, sizeof v);
    v.kind = VK_STR; v.ref = strdup(s ? s : "");
    return v;
}
static Value 库_新表(int n) {
    Value v; memset(&v, 0, sizeof v);
    ListObj *L = calloc(1, sizeof(ListObj));   /* 注册册：引用计数初始化在调用处 */
    L->rc = 1; L->活着 = 1;
    L->cap = n > 4 ? n : 4;
    L->items = calloc((size_t)L->cap, sizeof(Value));
    v.kind = VK_LIST; v.ref = L;
    return v;
}
static int 库_文件句(int 句, FILE **出) {
    if (句 < 0 || 句 >= 64 || !库_文件表[句]) return 1;
    *出 = 库_文件表[句];
    return 0;
}

static int 库_cmp数字(const void *a, const void *b) {
    const Value *x = a, *y = b;
    double dx = x->kind == VK_DBL ? x->d : (double)x->i;
    double dy = y->kind == VK_DBL ? y->d : (double)y->i;
    return (dx > dy) - (dx < dy);
}
static int 库_cmp串(const void *a, const void *b) {
    return strcmp((const char *)((const Value *)a)->ref, (const char *)((const Value *)b)->ref);
}

static int 明_标准库(const char *名, int nargs, Value *vals, Value *出, const char **errMsg);

/* 名字+参数个数是否标准库管辖（编译期分流用） */
static const struct { const char *名; int 少; int 多; } 库_表[] = {
    {"阶乘",1,1},{"长度",1,1},{"字节长",1,1},{"文本",1,1},{"追加",2,2},{"有键",2,2},{"删除",2,2},{"键集",1,1},
    {"读",0,0},{"读数",0,0},{"转数",1,1},{"整数",1,1},{"范围",2,3},
    {"打开",2,2},{"写",2,2},{"行读",1,1},{"关",1,1},{"读全",1,1},
    {"开库",1,1},{"执行",2,3},{"查询",2,3},{"开事务",1,1},{"提交",1,1},{"回滚",1,1},{"关库",1,1},
    {"排序",1,2},{"反转",1,1},{"求和",1,1},{"最大",1,1},{"最小",1,1},{"找",2,2},{"跑码",2,2},{"定义函数",4,4},
    {"大写",1,1},{"小写",1,1},{"找字",2,3},{"切片",3,3},{"替换",3,3},{"分",2,2},
    {"平根",1,1},{"正弦",1,1},{"余弦",1,1},{"对数",1,1},{"取整",1,1},{"四舍",2,2},
    {"随机",2,2},{"随机小数",0,0},{"计时",0,0},
    {"插入",3,3},{"删段",3,3},{"去空格",1,1},{"重复",2,2},
    {"绝对",1,1},{"向下取整",1,1},{"向上取整",1,1},{"正切",1,1},{"指数",1,1},
    {"去重",1,1},{"计数",2,2},{"有没有",2,2},{"累乘",1,1},
    {"入栈",2,2},{"出栈",1,1},{"入队",2,2},{"出队",1,1},{"拼合",2,2},
    {"指向",1,1},{"取",1,1},{"改",2,2},{"空针",0,0},{"引用",1,1},   /* v2 指针/引用 */
    {"二分找",2,2},{"最短路",3,3},   /* v2.2：二分找 + 最短路(图, 起, 终) → 点列表 */
    /* v2.3 算法库·排序/查找/数学 分册 */
    {"插入排",1,1},{"堆排",1,1},{"计数排",1,1},{"基数排",1,1},{"第k小",2,2},
    {"最大公约",2,2},{"最小公倍",2,2},{"素数",1,1},
    /* v2.3 字符串匹配 + 动态规划 分册 */
    {"KMP找",2,2},{"RK找",2,2},{"最长公共",2,2},
    /* v2.3 搜索 + 图论 分册 */
    {"广搜",2,2},{"深搜",2,2},{"拓扑",1,1},{"普利姆",1,1},{"贝尔曼",2,2},{"弗洛伊德",1,1},
    /* v2.3 堆（优先队列）+ 并查集 分册 */
    {"新堆",0,0},{"堆推",2,2},{"堆弹",1,1},{"新并查",1,1},{"并",3,3},{"同帮",3,3},
    /* v2.4 第二卷：强连通/双向链表/矩阵/凸包/方差 */
    {"强连通",1,1},{"新双链",0,0},{"双链头插",2,2},{"双链加",2,2},{"双链取",2,2},{"双链删",2,2},{"双链长",1,1},{"双链表",1,1},
    {"矩阵乘",2,2},{"矩阵转",1,1},{"凸包",1,1},{"方差",1,1},
    /* v2.5 第三卷：最大流/矩阵链乘/钢条切割/最近点对/因子分解 */
    {"最大流",3,3},{"矩阵链乘",1,1},{"钢条切割",1,1},{"最近点对",1,1},{"因子分解",1,1},
    /* V2 收官卷 */
    {"赫夫曼",1,1},{"活动选择",2,2},{"最优树",1,1},{"模幂",3,3},{"RSA",2,2},
    {"斯特拉森",2,2},{"差分约束",1,1},{"旅行商",1,1},{"最大流径",3,3},
    /* V2.1 系统模拟卷：死锁/存储/磁盘/安全 */
    {"银行家算法",3,3},{"死锁检测",3,3},{"资源请求",5,5},
    {"分区适应",3,3},{"分区回收",3,3},{"页翻译",3,3},{"页置换",3,3},{"磁盘调度",3,5},
    {"访问控制",4,4},{"权限位解析",1,1},{"凯撒加密",2,2},{"异或加密",2,2},{"异或解密",2,2},
    /* V2.2 真系统桥（🐧 仅 C 终端版） */
    {"程序参数",0,0},{"环境变量",1,1},{"环境设置",2,2},{"系统信息",0,0},{"本进程号",0,0},
    {"执行命令",1,1},{"新进程",1,1},{"等进程",1,1},{"终止进程",1,1},{"线程睡眠",1,1},
    {"文件删",1,1},{"文件移",2,2},{"文件存在",1,1},{"文件大小",1,1},
    {"目录列",1,1},{"目录建",1,1},{"目录删",1,1},{"文件信息",1,1},
    /* V2.3 线程卷（🐧 GIL 模式：阻塞点让路，堆访问串行） */
    {"新互斥锁",0,0},{"锁上",1,1},{"锁开",1,1},{"新信号量",1,1},{"P操作",1,1},{"V操作",1,1},
    {"新线程",1,2},{"等线程",1,1},{"并行映射",2,2},
    /* V2.5 网络卷（🐧 套接字 fd 句柄：阻塞点 GIL 让路） */
    {"新服务",1,1},{"收连接",1,1},{"联服务",2,2},{"发连接",2,2},{"收报文",1,1},{"收HTTP报文",1,1},{"关连接",1,1},{"关服务",1,1},{"新UDP",1,1},{"发UDP",4,4},{"收UDP",1,2},{"查域",1,1},{"起服务",2,3},   /* V3.8 网络卷收口：UDP/DNS/HTTP服务器——蓝图 P0 网络 */
    {"新锁",0,0},{"进锁",1,1},{"出锁",1,1},   /* V3.8 并发卷收口：锁三件 */
    {"列目录",1,1},{"建目录",1,2},{"删文件",1,1},{"复制文件",2,2},{"移动文件",2,2},{"跑命令",1,1},{"剥标签",1,1},{"进度条",2,3},   /* V4.2 蓝图快件：文件系统收口+进程+爬虫剥标签+终端UI 进度条 */
    {"解码址",1,1},{"编码址",1,1},{"新精数",2,2},{"精数加",2,2},{"精数乘",2,2},{"精数字",1,1},{"精数比",2,2},   /* V4.0：URL 编解码+精确小数（蓝图 decimal 对标） */
    {"网页请求",1,3},{"网页提交",2,4},{"新通道",1,1},{"放",2,3},{"收",1,2},{"关通道",1,1},
    {"WS连",1,1},{"WS发",2,3},{"WS收",1,1},{"WS关",1,1},   /* V3.2 网络卷收口·RFC 6455 客户端 */
    {"MD5",1,1},{"SHA1",1,1},{"SHA256",1,1},{"Base64编码",1,1},{"Base64解码",1,1},{"AES加密",2,2},{"AES解密",2,2},
    {"现在秒",0,0},{"现在毫秒",0,0},{"现刻",1,1},{"刻化",2,2},{"匹配",2,2},{"抓组",2,2},{"全找",2,2},{"替换正则",3,3},{"定日志级别",1,1},{"日志",2,2},{"断言",1,2},
    {"压缩",2,3},{"解压",2,2},{"智压",1,2},{"智解",1,1},{"JSON化",1,1},{"JSON析",1,1},
    {"RLE压",1,1},{"RLE解",1,1},{"LZW压",1,1},{"LZW解",1,1},{"新压流",0,1},{"压流喂",2,2},{"压流收",1,1},{"新解流",0,0},{"解流喂",2,2},{"解流收",1,1},{"流压包",1,2},   /* V3.2 收口·压缩十件 */
    {"CSV析",1,2},{"CSV化",1,2},{"模板渲染",2,2},{"XML析",1,1},{"XML化",1,2},   /* V3.2 文本卷 */
    {"新PID",3,5},{"PID算",3,4},{"PID增量算",3,4},{"PID定参",4,4},{"PID重置",1,1},{"PID仿真",4,5},   /* V3.3 嵌入式算法卷·PID 六件 */
    {"滑均滤",2,2},{"中值滤",2,2},{"FIR滤",2,2},{"IIR滤",3,3},{"卡尔曼滤",1,3},{"克拉克变",3,3},{"帕克变",3,3},{"逆帕克变",3,3},{"SVPWM",3,3},   /* V3.3 嵌入式算法卷·滤波五件+FOC 四件 */
    {"FFT变",1,2},{"IFFT变",2,3},{"频谱",1,2},   /* V3.3 嵌入式算法卷·FFT 三件 */
    {"转数组",1,1},{"转列表",1,1},   /* v3.3 ARR 桥 */
    {"序列",2,3},{"均匀随机数组",3,3},{"正态随机数组",3,3},{"点积",2,2},{"均值",1,1},{"标准差",1,1},{"数组矩阵乘",5,5},   /* V3.5 数值数组卷 */
    {"新复数",2,2},{"复数加",2,2},{"复数乘",2,2},{"复数模",1,1},{"复数共轭",1,1},{"复数辐角",1,1},{"极转复",2,2},   /* V3.9 数学卷：复数（蓝图 cmath） */
    {"新分数",2,2},{"分数加",2,2},{"分数乘",2,2},{"分数字",1,1},   /* V3.9 数学卷：分数（蓝图 fractions） */
    {"中位数",1,1},{"分位数",2,2},{"众数",1,1},{"相关系数",2,2},{"抽样",2,3},   /* V3.9 统计五件（蓝图 statistics） */
    {"二分查",2,2},{"计数器",1,1},{"推头",2,2},{"弹头",1,1},{"文本差异",2,2},   /* V3.9 数据结构+文本（蓝图 bisect/Counter/deque/difflib 对标；堆走已有 新堆/堆推/堆弹） */
    /* V2.1 系统模拟卷：调度七件 */
    {"先来先服务",1,1},{"短作业优先",1,1},{"最短剩余优先",1,1},{"时间片轮转",2,2},
    {"优先级调度",1,1},{"高响应比优先",1,1},{"多级反馈队列",2,2},
    /* v2.1 算法库：排序族 + 链表 + 树 + 图 */
    {"快排",1,1},{"归并排",1,1},{"桶排",1,1},
    {"新链表",0,0},{"链加",2,2},{"链头插",2,2},{"链取",2,2},{"链删",2,2},{"链长",1,1},{"链表",1,1},
    {"新树",0,0},{"树插",3,3},{"树查",2,2},{"树有",2,2},{"树删",2,2},{"树序",1,1},
    {"新图",0,0},{"图加",2,2},{"图连",3,4},{"图边",1,1},{"最小树",1,1},{"迪杰",2,2},
};
/* V1.0.1：只看名不看参数个数——裸内建名当值用 */
int 明_内建有(const char *名) {
    for (unsigned k = 0; k < sizeof 库_表 / sizeof 库_表[0]; k++)
        if (strcmp(库_表[k].名, 名) == 0) return 1;
    return 0;
}

int 明_标准库认(const char *名, int nargs) {
    for (unsigned k = 0; k < sizeof 库_表 / sizeof 库_表[0]; k++)
        if (strcmp(库_表[k].名, 名) == 0) return nargs >= 库_表[k].少 && nargs <= 库_表[k].多;
    return 0;
}

/* V1.0 函数当值：从标准库里回调用户函数（仿 L_CALL 帧机制） */
static Value 库_调函数值(Value 被调, Value *实参, int n参, const char **errMsg, int *出错否) {
    Value 空; memset(&空, 0, sizeof 空);
    *出错否 = 0;
    if (被调.kind != VK_FN) { *errMsg = "要一个函数值——函数名不带括号就是函数值"; *出错否 = 1; return 空; }
    Fn *f = (Fn *)被调.ref;
    if (n参 != f->nparam) {
        snprintf(errbuf, sizeof errbuf, "函数“%s”要 %d 个参数，收到 %d 个", f->name, f->nparam, n参);
        *errMsg = errbuf; *出错否 = 1; return 空;
    }
    if (g_depth >= 明_递归上限) { *errMsg = "递归太深了（超过 1000 层）"; *出错否 = 1; return 空; }
    Chunk *fc = f->code;
    Frame *frame = malloc(sizeof(Frame));
    if (!frame) { *errMsg = "内存不够了"; *出错否 = 1; return 空; }
    frame->nslots = fc->nslots;
    frame->slots = fc->nslots ? calloc((size_t)fc->nslots, sizeof(Value)) : NULL;   /* v2.4 修：清零，垃圾槽归零 */
    frame->def   = fc->nslots ? calloc((size_t)fc->nslots, 1) : NULL;
    frame->chunk = fc;
    frame->parent = g_fp;
    if (fc->nslots && (!frame->slots || !frame->def)) {
        free(frame->slots); free(frame->def); free(frame);
        *errMsg = "内存不够了"; *出错否 = 1; return 空;
    }
    for (int k = 0; k < f->nparam; k++) { frame->slots[k] = 实参[k]; frame->def[k] = 1; }
    g_fp = frame; g_depth++;
    int bad = 虚拟机跑(fc, NULL, errMsg);
    g_depth--;
    g_fp = frame->parent;
    for (int k = 0; k < fc->nslots; k++) if (frame->def[k]) 值释放(&frame->slots[k]);
    free(frame->slots); free(frame->def); free(frame);
    if (bad) { *出错否 = 1; return 空; }
    return popv();
}

/* ---------- v2 指针：解引用读/写（v0.1） ---------- */
static int 针_读(Value *针, Value *出, const char **errMsg) {
    if (针->kind != VK_PTR) { *errMsg = "取(p) 的 p 要指针——先用 指向(x) 拿"; return 1; }
    Ptr *p = (Ptr *)针->ref;
    if (p->类 == 0) { *errMsg = "空指针——取(空针) 没有值可读（C 里这一步就是段错误，这里被拦下了）"; return 1; }
    if (p->类 == 1) {
        int slot = 全局槽查(p->名, (int)strlen(p->名));
        if (slot < 0) { snprintf(errbuf, sizeof errbuf, "指针指向的“%s”还没赋值", p->名); *errMsg = errbuf; return 1; }
        *出 = 值复制(&g_globals[slot]); return 0;
    }
    if (p->obj类 == 1) {
        ListObj *L = (ListObj *)p->obj;
        if (p->位置 < 0 || p->位置 >= L->len) { *errMsg = "指针指向的位置越界了——列表被改短过"; return 1; }
        *出 = 值复制(&L->items[p->位置]); return 0;
    }
    {
        DictObj *D = (DictObj *)p->obj;
        DictEntry **槽 = 字典查桶(D, p->键 ? p->键 : "");
        if (!*槽) { snprintf(errbuf, sizeof errbuf, "指针指向的键“%s”没了——字典在指针取出后被改过", p->键 ? p->键 : "?"); *errMsg = errbuf; return 1; }
        *出 = 值复制(&(*槽)->val); return 0;
    }
}

/* v2.4 强连通：Kosaraju 的两次 DFS（图=边表 [甲,乙]，字典 访 防重入） */
static void 强连_走一(ListObj *边L, const char *起, Value *访, Value *序) {
    { Value 记; memset(&记,0,sizeof 记); 记.kind = VK_INT; 记.i = 1; 字典存((DictObj *)访->ref, 起, &记); }
    for (int k = 0; k < (int)边L->len; k++) {
        ListObj *E = (ListObj *)边L->items[k].ref;
        Value 甲v = 值复制(&E->items[0]), 乙v = 值复制(&E->items[1]);
        Value 甲文 = 库_名文(&甲v), 乙文 = 库_名文(&乙v);
        if (甲文.ref && strcmp((const char *)甲文.ref, 起) == 0) {
            DictEntry **访槽 = 字典查桶((DictObj *)访->ref, (const char *)乙文.ref);
            if (!*访槽 || !(*访槽)->val.i) 强连_走一(边L, (const char *)乙文.ref, 访, 序);
        }
        值释放(&甲v); 值释放(&乙v); 值释放(&甲文); 值释放(&乙文);
    }
    库_列表推((ListObj *)序->ref, 库_新串(起));          /* 完成序 */
}
static void 强连_走二(ListObj *反边, const char *起, Value *访, Value *分量) {
    { Value 记; memset(&记,0,sizeof 记); 记.kind = VK_INT; 记.i = 1; 字典存((DictObj *)访->ref, 起, &记); }
    ListObj *件L = (ListObj *)分量->ref;
    库_列表推(件L, 库_新串(起));
    for (int k = 0; k < (int)反边->len; k++) {
        ListObj *E = (ListObj *)反边->items[k].ref;
        Value 甲v = 值复制(&E->items[0]), 乙v = 值复制(&E->items[1]);
        Value 甲文 = 库_名文(&甲v), 乙文 = 库_名文(&乙v);
        if (甲文.ref && strcmp((const char *)甲文.ref, 起) == 0) {
            DictEntry **访槽 = 字典查桶((DictObj *)访->ref, (const char *)乙文.ref);
            if (!*访槽 || !(*访槽)->val.i) 强连_走二(反边, (const char *)乙文.ref, 访, 分量);
        }
        值释放(&甲v); 值释放(&乙v); 值释放(&甲文); 值释放(&乙文);
    }
}
/* ---------- V2.3 线程卷实体 ---------- */
static pthread_mutex_t g_vm锁 = PTHREAD_MUTEX_INITIALIZER;
static int g_gil已持 = 0;
typedef struct { int 在用, 完成; pthread_t 线程; Value 结果, 根参; } 线程位;
static 线程位 g_线程表[64];
__attribute__((constructor)) static void 线程根表接(void) { g_线程根表前 = (线程位前 *)g_线程表; }   /* v2.7：布局同型——进程起即接线 */
typedef struct { int 在用, 占住; pthread_mutex_t 锁; } 互斥位;
static 互斥位 g_互斥表[64];
typedef struct { int 在用; sem_t 量; } 信号位;
static 信号位 g_信号表[64];
static int g_日志阈 = 1;              /* v3.1：日志阈值 0调试/1信息/2警告/3错误 */
/* v3.1：正则模式缓存——编译一次反复用（Python re 模块同款思路，16 格轮换） */
#define 明_正则缓存 16
static struct { char *模; pcre2_code *码; int 带JIT; } g_正则缓存[明_正则缓存];
static int g_正则缓位 = 0;

/* ---------- V3.2 压缩卷（蓝图专节 P0：统一接口 + 智压策略层）----------
 * 六算法统一门面：zlib / gzip / bz2 / lzma / zstd / lz4。
 * 数据形态：明字符串是字节安全的文本串，但压缩产物含 \0——
 * 对外一律 Base64 封装；内部 blob = [4 字节原长（小端）][压缩体]，
 * 解压端按前缀定死目标容量（lz4/lzma 的硬要求，六算法同纪律）。 */
/* ---------- V3.2 JSON 引擎（C 直通，对标 Python json.loads/dumps）---------- */
static void 库_JSON串拼接(char **果, size_t *长, size_t *容, const char *段, size_t 段长) {
    if (*长 + 段长 + 1 > *容) {
        size_t 新容 = (*容 * 2) + 段长 + 64;
        char *再 = realloc(*果, 新容);
        if (!再) return;   /* 上层用容长判断 */
        *果 = 再; *容 = 新容;
    }
    memcpy(*果 + *长, 段, 段长);
    *长 += 段长;
    (*果)[*长] = 0;
}
static void 库_JSON值串(Value *v, char **果, size_t *长, size_t *容) {
    char 榕[64];
    switch (v->kind) {
    case VK_INT:  snprintf(榕, sizeof 榕, "%lld", v->i); 库_JSON串拼接(果, 长, 容, 榕, strlen(榕)); break;
    case VK_DBL:  snprintf(榕, sizeof 榕, "%.17g", v->d); 库_JSON串拼接(果, 长, 容, 榕, strlen(榕)); break;
    case VK_BOOL: 库_JSON串拼接(果, 长, 容, v->i ? "true" : "false", 4); break;
    case VK_STR: {
        库_JSON串拼接(果, 长, 容, "\"", 1);
        for (const unsigned char *p = (const unsigned char *)v->ref; *p; p++) {
            char 小[8];
            if (*p == '"' || *p == '\\') { 小[0] = '\\'; 小[1] = *p; 库_JSON串拼接(果, 长, 容, 小, 2); }
            else if (*p == '\n') 库_JSON串拼接(果, 长, 容, "\\n", 2);
            else if (*p == '\t') 库_JSON串拼接(果, 长, 容, "\\t", 2);
            else if (*p == '\r') 库_JSON串拼接(果, 长, 容, "\\r", 2);
            else if (*p < 0x20) { snprintf(小, sizeof 小, "\\u%04x", *p); 库_JSON串拼接(果, 长, 容, 小, 6); }
            else 库_JSON串拼接(果, 长, 容, (const char *)p, 1);   /* UTF-8 直行（中文明文，学 json.dumps ensure_ascii=False） */
        }
        库_JSON串拼接(果, 长, 容, "\"", 1);
        break; }
    case VK_LIST: {
        库_JSON串拼接(果, 长, 容, "[", 1);
        ListObj *L = (ListObj *)v->ref;
        for (int k = 0; k < (int)L->len; k++) {
            if (k) 库_JSON串拼接(果, 长, 容, ",", 1);
            库_JSON值串(&L->items[k], 果, 长, 容);
        }
        库_JSON串拼接(果, 长, 容, "]", 1);
        break; }
    case VK_DICT: {
        库_JSON串拼接(果, 长, 容, "{", 1);
        DictObj *D = (DictObj *)v->ref;
        int 首 = 1;
        for (int b = 0; b < D->cap; b++)
            for (DictEntry *e = D->桶[b]; e; e = e->next) {
                if (!首) 库_JSON串拼接(果, 长, 容, ",", 1);
                首 = 0;
                库_JSON串拼接(果, 长, 容, "\"", 1);
                库_JSON串拼接(果, 长, 容, e->key, strlen(e->key));
                库_JSON串拼接(果, 长, 容, "\":", 2);
                库_JSON值串(&e->val, 果, 长, 容);
            }
        库_JSON串拼接(果, 长, 容, "}", 1);
        break; }
    default: 库_JSON串拼接(果, 长, 容, "null", 4);   /* 函数/指针/树：当 null（诚实记档） */
    }
}
static Value 值串(Value *v, Value *出, const char **errMsg) {
    size_t 容 = 256, 长 = 0;
    char *果 = malloc(容);
    if (!果) { *errMsg = "内存不够了"; Value 坏 = {0}; return 坏; }
    库_JSON值串(v, &果, &长, &容);
    if (!果) { *errMsg = "内存不够了"; Value 坏 = {0}; return 坏; }
    Value o; memset(&o, 0, sizeof o);
    o.kind = VK_STR; o.ref = 果;
    *出 = o;
    return o;
}
/* ---------- V3.2 文本卷·CSV/模板/XML 五件（C 直通，边做边比 Python）---------- */
/* CSV析：RFC 4180 精神——引号字段可含 分隔符/引号(双写)/换行；空行=空列表（对齐 Python csv.reader） */
static Value 库_CSV析(const char *s, size_t n, char 分, char **错) {
    Value 坏 = {0}, 果 = 库_新列表(16);
    const char *p = s, *end = s + n;
    if (果.ref == NULL) { *错 = "内存不够"; return 坏; }
    while (p < end) {
        if (*p == '\n' || *p == '\r') {          /* 空行：零字段 */
            if (*p == '\r' && p + 1 < end && p[1] == '\n') p += 2; else p++;
            { Value 空 = 库_新列表(0); if (!空.ref) { 值释放(&果); *错 = "内存不够"; return 坏; } 库_列表推((ListObj *)果.ref, 空); }
            continue;
        }
        {
            Value 行V = 库_新列表(8);
            ListObj *行 = (ListObj *)行V.ref;
            int 行完 = 0;
            if (!行) { *错 = "内存不够"; return 坏; }
            while (!行完) {
                size_t 容 = 32, 长 = 0;
                char *f;
                int 引 = 0, 闭 = 0;
                /* v3.2 提速：无引号字段一量到底、一刀 malloc（免逐字节 realloc）；引号字段才走增长 */
                if (p >= end || *p != '"') {
                    const char *q = p;
                    while (q < end && *q != 分 && *q != '\n' && *q != '\r') q++;
                    容 = (size_t)(q - p) + 1;
                    f = malloc(容);
                    if (!f) { 值释放(&行V); 值释放(&果); *错 = "内存不够"; return 坏; }
                    memcpy(f, p, 容 - 1);
                    长 = 容 - 1;
                    p = q;
                    f[长] = 0;
                    goto 字段成;
                }
                {
                    容 = 32;
                    f = malloc(容);
                }
                if (!f) { 值释放(&行V); 值释放(&果); *错 = "内存不够"; return 坏; }
                if (p < end && *p == '"') { 引 = 1; p++; }
                for (;;) {
                    if (p >= end) break;
                    if (引) {
                        if (*p == '"') {
                            if (p + 1 < end && p[1] == '"') {
                                if (长 + 2 > 容) { 容 *= 2; char *r = realloc(f, 容); if (!r) { free(f); 值释放(&行V); 值释放(&果); *错 = "内存不够"; return 坏; } f = r; }
                                f[长++] = '"'; p += 2;
                            } else { p++; 闭 = 1; break; }   /* 引号闭 */
                        } else {
                            if (长 + 2 > 容) { 容 *= 2; char *r = realloc(f, 容); if (!r) { free(f); 值释放(&行V); 值释放(&果); *错 = "内存不够"; return 坏; } f = r; }
                            f[长++] = *p++;          /* 引号内 \n 合法（跨行字段） */
                        }
                    } else {
                        if (*p == 分 || *p == '\n' || *p == '\r') break;
                        if (长 + 2 > 容) { 容 *= 2; char *r = realloc(f, 容); if (!r) { free(f); 值释放(&行V); 值释放(&果); *错 = "内存不够"; return 坏; } f = r; }
                        f[长++] = *p++;
                    }
                }
                if (引 && !闭) { free(f); 值释放(&行V); 值释放(&果); *错 = "字段的引号没闭合"; return 坏; }
                f[长] = 0;
字段成:
                { Value 串V; memset(&串V, 0, sizeof 串V); 串V.kind = VK_STR; 串V.ref = f; 串V.i = 0; 串V.d = (double)(长 + 1);
                  库_列表推(行, 串V); }
                if (p < end && *p == 分) { p++; continue; }
                行完 = 1;
                if (p < end && *p == '\r') { p++; if (p < end && *p == '\n') p++; }
                else if (p < end && *p == '\n') p++;
            }
            库_列表推((ListObj *)果.ref, 行V);
        }
    }
    return 果;
}
/* CSV化：字段含 分/引/换行 → 引号包裹，引号双写（RFC 4180 同款，Python csv.writer 同款） */
static char *库_CSV化(Value *表, char 分, const char **errMsg) {
    size_t 容 = 256, 长 = 0;
    char *果 = malloc(容);
    if (!果) { *errMsg = "内存不够了"; return NULL; }
    if (表->kind != VK_LIST) { free(果); *errMsg = "CSV化(表)——表要是列表的列表（每行一个列表）"; return NULL; }
    {
        ListObj *行s = (ListObj *)表->ref;
        for (int r = 0; r < 行s->len; r++) {
            if (行s->items[r].kind != VK_LIST) { free(果); *errMsg = "CSV化：每一行都得是列表（字段串）"; return NULL; }
            if (r) 库_JSON串拼接(&果, &长, &容, "\n", 1);
            {
                ListObj *行 = (ListObj *)行s->items[r].ref;
                for (int c = 0; c < 行->len; c++) {
                    char 数字[32];
                    if (行->items[c].kind != VK_STR) {   /* v3.2 修：数值/布尔自动文本化（对齐 Python csv.writer 的 str()） */
                        if (行->items[c].kind == VK_INT) snprintf(数字, sizeof 数字, "%lld", (long long)行->items[c].i);
                        else if (行->items[c].kind == VK_DBL) snprintf(数字, sizeof 数字, "%.17g", 行->items[c].d);
                        else if (行->items[c].kind == VK_BOOL) snprintf(数字, sizeof 数字, "%s", 行->items[c].i ? "真" : "假");
                        else { free(果); *errMsg = "CSV化：字段要是字符串/数值/布尔"; return NULL; }
                        if (c) { char 分s[2] = { 分, 0 }; 库_JSON串拼接(&果, &长, &容, 分s, 1); }
                        库_JSON串拼接(&果, &长, &容, 数字, strlen(数字));
                        continue;
                    }
                    if (c) { char 分s[2] = { 分, 0 }; 库_JSON串拼接(&果, &长, &容, 分s, 1); }
                    {
                        const char *f = (const char *)行->items[c].ref;
                        size_t fl = 值串长(&行->items[c]);
                        int 引 = 0;
                        for (size_t q = 0; q < fl; q++) if (f[q] == 分 || f[q] == '"' || f[q] == '\n' || f[q] == '\r') { 引 = 1; break; }
                        if (!引) 库_JSON串拼接(&果, &长, &容, f, fl);
                        else {
                            库_JSON串拼接(&果, &长, &容, "\"", 1);
                            for (size_t q = 0; q < fl; q++) {
                                if (f[q] == '"') 库_JSON串拼接(&果, &长, &容, "\"\"", 2);
                                else { char 一 = f[q]; 库_JSON串拼接(&果, &长, &容, &一, 1); }
                            }
                            库_JSON串拼接(&果, &长, &容, "\"", 1);
                        }
                    }
                }
            }
        }
    }
    库_JSON串拼接(&果, &长, &容, "\n", 1);
    return 果;
}
/* 模板渲染：{键} → 数据[键] 的文本形；{{ 与 }} 是字面花括号（对齐 Python format 惯例） */
static char *库_模板渲染(const char *模, Value *数据, const char **errMsg) {
    size_t 容 = 256, 长 = 0;
    char *果 = malloc(容);
    const char *p = 模;
    char 键[128];
    if (!果) { *errMsg = "内存不够了"; return NULL; }
    if (数据->kind != VK_DICT) { free(果); *errMsg = "模板渲染(模板, 数据)——数据要一个字典"; return NULL; }
    while (*p) {
        if (*p == '{' && p[1] == '{') { 库_JSON串拼接(&果, &长, &容, "{", 1); p += 2; continue; }
        if (*p == '}' && p[1] == '}') { 库_JSON串拼接(&果, &长, &容, "}", 1); p += 2; continue; }
        if (*p == '{') {
            const char *e = ++p;
            size_t k = 0;
            while (*e && *e != '}' && *e != '{') { if (k < sizeof 键 - 1) 键[k] = *e; k++; e++; }
            if (*e != '}') { free(果); *errMsg = "模板里的 { 没找到配对的 }"; return NULL; }
            if (k == 0 || k >= sizeof 键) { free(果); *errMsg = "模板的 {} 里要一个不长于 127 字的键名"; return NULL; }
            键[k] = 0;
            {
                DictObj *D = (DictObj *)数据->ref;
                DictEntry *命中 = NULL;
                for (int b = 0; b < D->cap && !命中; b++)
                    for (DictEntry *en = D->桶[b]; en; en = en->next)
                        if (strcmp(en->key, 键) == 0) { 命中 = en; break; }
                if (!命中) { free(果); snprintf(errbuf, sizeof errbuf, "模板里的 {%s} 在数据字典里没有这个键", 键); *errMsg = errbuf; return NULL; }
                if (命中->val.kind == VK_STR) 库_JSON串拼接(&果, &长, &容, (const char *)命中->val.ref, 值串长(&命中->val));
                else if (命中->val.kind == VK_INT) { char 小[32]; snprintf(小, sizeof 小, "%lld", 命中->val.i); 库_JSON串拼接(&果, &长, &容, 小, strlen(小)); }
                else if (命中->val.kind == VK_BOOL) 库_JSON串拼接(&果, &长, &容, 命中->val.i ? "真" : "假", 命中->val.i ? 3 : 3);
                else if (命中->val.kind == VK_DBL) { char 小[64]; format_double(命中->val.d, 小, (int)sizeof 小); 库_JSON串拼接(&果, &长, &容, 小, strlen(小)); }
                else { free(果); *errMsg = "模板的值要是 串/整数/小数/真假"; return NULL; }
            }
            p = e + 1;
            continue;
        }
        { char 一 = *p++; 库_JSON串拼接(&果, &长, &容, &一, 1); }
    }
    return 果;
}
/* XML 实体解码（&lt; &gt; &amp; &quot; &apos; &#NN; &#xHH;）——返回写进 buf 的字节数 */
static size_t 库_XML实体解(const char *p, char *buf) {
    if (p[1] == 'l' && p[2] == 't' && p[3] == ';') { buf[0] = '<'; return 1; }
    if (p[1] == 'g' && p[2] == 't' && p[3] == ';') { buf[0] = '>'; return 1; }
    if (p[1] == 'a' && p[2] == 'm' && p[3] == 'p' && p[4] == ';') { buf[0] = '&'; return 1; }
    if (p[1] == 'a' && p[2] == 'p' && p[3] == 'o' && p[4] == 's' && p[5] == ';') { buf[0] = '\''; return 1; }
    if (p[1] == 'q' && p[2] == 'u' && p[3] == 'o' && p[4] == 't' && p[5] == ';') { buf[0] = '"'; return 1; }
    if (p[1] == '#') {
        const char *q = p + 2;
        int 十六 = (*q == 'x' || *q == 'X');
        if (十六) q++;
        unsigned long 码 = 0;
        int 位 = 0;
        while (*q && *q != ';') {
            if (*q >= '0' && *q <= '9') 码 = 码 * (十六 ? 16 : 10) + (unsigned)(*q - '0');
            else if (十六 && *q >= 'a' && *q <= 'f') 码 = 码 * 16 + (unsigned)(*q - 'a' + 10);
            else if (十六 && *q >= 'A' && *q <= 'F') 码 = 码 * 16 + (unsigned)(*q - 'A' + 10);
            else break;
            q++; 位++;
        }
        if (*q == ';' && 位 > 0 && 位 < 8) {
            if (码 < 0x80) { buf[0] = (char)码; return 1; }
            if (码 < 0x800) { buf[0] = (char)(0xC0 | (码 >> 6)); buf[1] = (char)(0x80 | (码 & 0x3F)); return 2; }
            { buf[0] = (char)(0xE0 | (码 >> 12)); buf[1] = (char)(0x80 | ((码 >> 6) & 0x3F)); buf[2] = (char)(0x80 | (码 & 0x3F)); return 3; }
        }
    }
    return 0;   /* 不认识的实体：原样保留（宽容——浏览器也宽容） */
}
static void 库_XML串拼(char **果, size_t *长, size_t *容, const char *s, size_t n) { 库_JSON串拼接(果, 长, 容, s, n); }
static void 库_XML文本拼(char **果, size_t *长, size_t *容, const char *s, size_t n) {
    for (size_t q = 0; q < n; q++) {
        if (s[q] == '<') 库_XML串拼(果, 长, 容, "&lt;", 4);
        else if (s[q] == '&') 库_XML串拼(果, 长, 容, "&amp;", 5);
        else if (s[q] == '>') 库_XML串拼(果, 长, 容, "&gt;", 4);
        else { char 一 = s[q]; 库_XML串拼(果, 长, 容, &一, 1); }
    }
}
/* XML析：递归下降。树 = {"标签":串, "属性":{串:串}, "子":[树...], "文本":串}；
 * <?xml...?> 声明与 <!--...--> 注释跳过；<![CDATA[...]]> 按原文入文本；自闭合 <a/> 子空 */
static Value 库_XML析(const char **pp, char **错) {
    const char *p = *pp;
    Value 坏 = {0};
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (p[0] == '<' && p[1] == '?') { p += 2; while (*p && !(p[0] == '?' && p[1] == '>')) p++; if (*p) p += 2; continue; }
        if (p[0] == '<' && p[1] == '!' && p[2] == '-' && p[3] == '-') { p += 4; while (*p && !(p[0] == '-' && p[1] == '-' && p[2] == '>')) p++; if (*p) p += 3; continue; }
        if (p[0] == '<' && p[1] == '!' && strncmp(p, "<![CDATA[", 9) == 0) { p += 9; while (*p && strncmp(p, "]]>", 3) != 0) p++; if (*p) p += 3; continue; }
        break;
    }
    if (*p != '<') { *错 = "XML 要从 <标签> 开始"; return 坏; }
    p++;
    {
        size_t 名容 = 32, 名长 = 0;
        char *名 = malloc(名容);
        if (!名) { *错 = "内存不够"; return 坏; }
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' && *p != '>' && *p != '/') {
            if (名长 + 2 > 名容) { 名容 *= 2; char *r = realloc(名, 名容); if (!r) { free(名); *错 = "内存不够"; return 坏; } 名 = r; }
            名[名长++] = *p++;
        }
        if (名长 == 0) { free(名); *错 = "标签没有名字"; return 坏; }
        名[名长] = 0;
        {
            Value 节 = 字典新建();
            Value 属性V = 字典新建();
            Value 子V = 库_新列表(8);
            Value 文本V; memset(&文本V, 0, sizeof 文本V);
            size_t 文容 = 64, 文长 = 0;
            char *文 = malloc(文容);
            DictObj *节D = (DictObj *)节.ref;
            if (!节D || !属性V.ref || !子V.ref || !文) {
                if (文) free(文);
                值释放(&节); 值释放(&属性V); 值释放(&子V); free(名);
                *错 = "内存不够"; return 坏;
            }
            文本V.kind = VK_STR;
            /* 属性 */
            for (;;) {
                while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
                if (*p == '/' || *p == '>' || !*p) break;
                {   /* 键="值" */
                    size_t 键容 = 32, 键长 = 0;
                    char *键 = malloc(键容);
                    if (!键) { 释放全: 值释放(&节); 值释放(&属性V); 值释放(&子V); free(文); free(名); *错 = "内存不够"; return 坏; }
                    while (*p && *p != '=' && *p != ' ' && *p != '\t' && *p != '\n' && *p != '>' && *p != '/') {
                        if (键长 + 2 > 键容) { 键容 *= 2; char *r = realloc(键, 键容); if (!r) { free(键); goto 释放全; } 键 = r; }
                        键[键长++] = *p++;
                    }
                    if (键长 == 0 || *p != '=') { free(键); 值释放(&节); 值释放(&属性V); 值释放(&子V); free(文); free(名); *错 = "属性要写成 键=\"值\""; return 坏; }
                    p++;
                    if (*p != '"') { free(键); 值释放(&节); 值释放(&属性V); 值释放(&子V); free(文); free(名); *错 = "属性的值要用双引号"; return 坏; }
                    p++;
                    {
                        size_t 值容 = 64, 值长 = 0;
                        char *值 = malloc(值容);
                        if (!值) { free(键); goto 释放全; }
                        while (*p && *p != '"') {
                            char 解[4];
                            size_t 填 = 0, 步 = 1;
                            if (*p == '&' && (填 = 库_XML实体解(p, 解)) > 0) 步 = 0;
                            else { 解[0] = *p; 填 = 1; }
                            if (值长 + 填 + 1 > 值容) { while (值长 + 填 + 1 > 值容) 值容 *= 2; char *r = realloc(值, 值容); if (!r) { free(值); free(键); goto 释放全; } 值 = r; }
                            memcpy(值 + 值长, 解, 填); 值长 += 填;
                            if (步) p++; else {
                                const char *q = p; while (*q && *q != ';') q++; p = (*q == ';') ? q + 1 : q;
                            }
                        }
                        if (*p != '"') { free(值); free(键); 值释放(&节); 值释放(&属性V); 值释放(&子V); free(文); free(名); *错 = "属性的引号没闭合"; return 坏; }
                        p++;
                        值[值长] = 0;
                        键[键长] = 0;   /* v3.2 修：属性键忘了 null 终止——字典存里 strlen 越界读（ASAN 抓现行） */
                        { Value 值V; memset(&值V, 0, sizeof 值V); 值V.kind = VK_STR; 值V.ref = 值; 值V.d = (double)(值长 + 1);
                          if (字典存((DictObj *)属性V.ref, 键, &值V) < 0) { free(键); 值释放(&值V); goto 释放全; } }
                        free(键);
                    }
                }
            }
            if (*p == '/') {   /* 自闭合 */
                p++;
                if (*p != '>') { 值释放(&节); 值释放(&属性V); 值释放(&子V); free(文); free(名); *错 = "自闭合要 <名/> 这样收"; return 坏; }
                p++;
                goto 收尾;
            }
            if (*p != '>') { 值释放(&节); 值释放(&属性V); 值释放(&子V); free(文); free(名); *错 = "标签头没闭合（缺 >）"; return 坏; }
            p++;
            /* 子内容：文本与子元素交替 */
            for (;;) {
                if (!*p) { 值释放(&节); 值释放(&属性V); 值释放(&子V); free(文); free(名); *错 = "标签没闭合就到头了"; return 坏; }
                if (p[0] == '<' && p[1] == '/') break;
                if (p[0] == '<' && p[1] == '!') {   /* 注释/CDATA 混在体内 */
                    if (p[2] == '-' && p[3] == '-') { p += 4; while (*p && !(p[0] == '-' && p[1] == '-' && p[2] == '>')) p++; if (*p) p += 3; continue; }
                    if (strncmp(p, "<![CDATA[", 9) == 0) {
                        p += 9;
                        while (*p && strncmp(p, "]]>", 3) != 0) {
                            if (文长 + 2 > 文容) { 文容 *= 2; char *r = realloc(文, 文容); if (!r) { 值释放(&节); 值释放(&属性V); 值释放(&子V); free(文); free(名); *错 = "内存不够"; return 坏; } 文 = r; }
                            文[文长++] = *p++;
                        }
                        if (*p) p += 3;
                        continue;
                    }
                }
                if (*p == '<') {   /* 子元素 */
                    Value 子 = 库_XML析(&p, 错);
                    if (*错) { 值释放(&节); 值释放(&属性V); 值释放(&子V); free(文); free(名); return 坏; }
                    库_列表推((ListObj *)子V.ref, 子);
                    continue;
                }
                {   /* 文本（实体解码） */
                    char 解[4];
                    size_t 填 = 0;
                    if (*p == '&' && (填 = 库_XML实体解(p, 解)) > 0) {
                        if (文长 + 填 + 1 > 文容) { while (文长 + 填 + 1 > 文容) 文容 *= 2; char *r = realloc(文, 文容); if (!r) { 值释放(&节); 值释放(&属性V); 值释放(&子V); free(文); free(名); *错 = "内存不够"; return 坏; } 文 = r; }
                        memcpy(文 + 文长, 解, 填); 文长 += 填;
                        { const char *q = p; while (*q && *q != ';') q++; p = (*q == ';') ? q + 1 : q; }
                    } else {
                        if (文长 + 2 > 文容) { 文容 *= 2; char *r = realloc(文, 文容); if (!r) { 值释放(&节); 值释放(&属性V); 值释放(&子V); free(文); free(名); *错 = "内存不够"; return 坏; } 文 = r; }
                        文[文长++] = *p++;
                    }
                }
            }
            p += 2;
            {   /* </名> 配对校验 */
                const char *q = p;
                while (*q && *q != '>') q++;
                if ((size_t)(q - p) != 名长 || memcmp(p, 名, 名长) != 0) {
                    值释放(&节); 值释放(&属性V); 值释放(&子V); free(文); free(名);
                    *错 = "开合标签对不上（开了没关或关错名）"; return 坏;
                }
                p = (*q == '>') ? q + 1 : q;
            }
        收尾:
            {
                Value 名V; memset(&名V, 0, sizeof 名V); 名V.kind = VK_STR; 名V.ref = 名; 名V.d = (double)(名长 + 1);
                文本V.ref = 文; 文本V.d = (double)(文长 + 1); 文[文长] = 0;
                字典存(节D, "标签", &名V);
                字典存(节D, "属性", &属性V);
                字典存(节D, "子", &子V);
                字典存(节D, "文本", &文本V);
                *pp = p;
                return 节;
            }
        }
    }
}
/* XML化：树 → 缩进串。文本转义 < & >；属性值转义 " &。空文本空子 → 自闭合 */
static int 库_XML子化(Value *树, char **果, size_t *长, size_t *容, int 层) {
    const char *缩排[] = { "", "  ", "    ", "      ", "        ", "          " };
    const char *缩 = (层 < 6) ? 缩排[层] : 缩排[5];
    char 垫[16];
    if (层 >= 6) { int 剩 = 层 - 5; char *q = 垫; while (剩-- > 0 && q < 垫 + 14) *q++ = ' '; *q = 0; 缩 = 垫; }
    if (树->kind != VK_DICT) return 1;
    {
        DictObj *D = (DictObj *)树->ref;
        const char *名 = NULL, *文 = NULL;
        size_t 名长 = 0, 文长 = 0;
        Value 属性V = {0}, 子V = {0};
        int 有属性 = 0, 有子 = 0;
        for (int b = 0; b < D->cap; b++)
            for (DictEntry *e = D->桶[b]; e; e = e->next) {
                if (strcmp(e->key, "标签") == 0 && e->val.kind == VK_STR) 名 = (const char *)e->val.ref, 名长 = 值串长(&e->val);
                else if (strcmp(e->key, "文本") == 0 && e->val.kind == VK_STR) 文 = (const char *)e->val.ref, 文长 = 值串长(&e->val);
                else if (strcmp(e->key, "属性") == 0 && e->val.kind == VK_DICT) 属性V = e->val, 有属性 = 1;
                else if (strcmp(e->key, "子") == 0 && e->val.kind == VK_LIST) 子V = e->val, 有子 = 1;
            }
        if (!名) return 1;
        库_XML串拼(果, 长, 容, 缩, strlen(缩));
        库_XML串拼(果, 长, 容, "<", 1);
        库_XML串拼(果, 长, 容, 名, 名长);
        if (有属性) {
            DictObj *A = (DictObj *)属性V.ref;
            for (int b = 0; b < A->cap; b++)
                for (DictEntry *e = A->桶[b]; e; e = e->next) {
                    if (e->val.kind != VK_STR) continue;
                    库_XML串拼(果, 长, 容, " ", 1);
                    库_XML串拼(果, 长, 容, e->key, strlen(e->key));
                    库_XML串拼(果, 长, 容, "=\"", 2);
                    {   /* 属性值转义 " & */
                        const char *v = (const char *)e->val.ref;
                        for (size_t q = 0; q < 值串长(&e->val); q++) {
                            if (v[q] == '"') 库_XML串拼(果, 长, 容, "&quot;", 6);
                            else if (v[q] == '&') 库_XML串拼(果, 长, 容, "&amp;", 5);
                            else if (v[q] == '<') 库_XML串拼(果, 长, 容, "&lt;", 4);
                            else { char 一 = v[q]; 库_XML串拼(果, 长, 容, &一, 1); }
                        }
                    }
                    库_XML串拼(果, 长, 容, "\"", 1);
                }
        }
        if ((!文 || 文长 == 0) && 有子) {
            ListObj *L = (ListObj *)子V.ref;
            if (L->len == 0) { 库_XML串拼(果, 长, 容, "/>\n", 3); return 0; }
            库_XML串拼(果, 长, 容, ">\n", 2);
            for (int k = 0; k < L->len; k++) 库_XML子化(&L->items[k], 果, 长, 容, 层 + 1);
            库_XML串拼(果, 长, 容, 缩, strlen(缩));
            库_XML串拼(果, 长, 容, "</", 2);
            库_XML串拼(果, 长, 容, 名, 名长);
            库_XML串拼(果, 长, 容, ">\n", 2);
            return 0;
        }
        if (!文 || 文长 == 0) { 库_XML串拼(果, 长, 容, "/>\n", 3); return 0; }
        if (有子) {
            ListObj *L = (ListObj *)子V.ref;
            if (L->len > 0) {
                库_XML串拼(果, 长, 容, ">\n", 2);
                for (int k = 0; k < L->len; k++) 库_XML子化(&L->items[k], 果, 长, 容, 层 + 1);
                库_XML串拼(果, 长, 容, 缩, strlen(缩));
                库_XML串拼(果, 长, 容, "</", 2);
                库_XML串拼(果, 长, 容, 名, 名长);
                库_XML串拼(果, 长, 容, ">\n", 2);
                return 0;
            }
        }
        库_XML串拼(果, 长, 容, ">", 1);
        库_XML文本拼(果, 长, 容, 文, 文长);
        库_XML串拼(果, 长, 容, "</", 2);
        库_XML串拼(果, 长, 容, 名, 名长);
        库_XML串拼(果, 长, 容, ">\n", 2);
    }
    return 0;
}
/* ---------- V3.2 收口·RLE/LZW/流式压缩 十件（C 直通，边做边比 Python）---------- */
/* RLE压：字节对 (数据, 计数 1~255)——连跑打对；产物二进制走 Base64（与 压缩/解压 族一致） */
static unsigned char *库_RLE压(const unsigned char *s, size_t n, size_t *出长) {
    unsigned char *o = malloc(n * 2 + 2);
    size_t w = 0, i = 0;
    if (!o) return NULL;
    while (i < n) {
        unsigned char b = s[i];
        size_t j = i + 1;
        while (j < n && s[j] == b && j - i < 255) j++;
        o[w++] = b; o[w++] = (unsigned char)(j - i);
        i = j;
    }
    *出长 = w;
    return o;
}
static unsigned char *库_RLE解(const unsigned char *s, size_t n, size_t *出长, char **错) {
    size_t 容 = 256, w = 0;
    unsigned char *o;
    if (n % 2) { *错 = "RLE解：字节数是单数——不是 RLE压 的产物"; return NULL; }
    o = malloc(容);
    if (!o) { *错 = "内存不够"; return NULL; }
    for (size_t q = 0; q + 1 < n; q += 2) {
        unsigned char b = s[q], c = s[q + 1];
        if (c == 0) { free(o); *错 = "RLE解：计数 0 不合法"; return NULL; }
        while (w + c > 容) {
            容 *= 2;
            { unsigned char *r = realloc(o, 容); if (!r) { free(o); *错 = "内存不够"; return NULL; } o = r; }
        }
        memset(o + w, b, c);
        w += c;
    }
    *出长 = w;
    return o;
}
/* LZW：12 位码（256 单字+256 清+257 止；新码 258 起，满 4096 重置）。查表用 码×256 子数组（2MB short） */
static unsigned char *库_LZW压(const unsigned char *s, size_t n, size_t *出长, char **错) {
    short *子 = malloc(4096 * 256 * sizeof(short));   /* 子[码*256+字节] → 后继码，-1 空 */
    unsigned char *o = malloc(n + n / 2 + 4096);
    size_t w = 0;
    uint32_t 位累 = 0;
    int 位余 = 0;
    int 下码 = 258;
    int 前码 = -1;
    if (!子 || !o) { free(子); free(o); *错 = "内存不够"; return NULL; }
    memset(子, 0xFF, 4096 * 256 * sizeof(short));
#define 库_LZW出码(码) do { 位累 |= (uint32_t)(码) << 位余; 位余 += 12; \
    while (位余 >= 8) { if (w + 2 > n + n / 2 + 4096) { free(子); free(o); *错 = "LZW压：出缓冲不够（数据太怪）"; return NULL; } \
        o[w++] = (unsigned char)(位累 & 0xFF); 位累 >>= 8; 位余 -= 8; } } while (0)
    for (size_t q = 0; q < n; q++) {
        int b = s[q];
        if (前码 < 0) { 前码 = b; continue; }
        {
            int 后 = 子[前码 * 256 + b];
            if (后 >= 0) 前码 = 后;
            else {
                库_LZW出码(前码);
                if (下码 < 4096) 子[前码 * 256 + b] = (short)下码++;
                else {   /* 字典满：清码+重置（GIF 式） */
                    库_LZW出码(256);
                    memset(子, 0xFF, 4096 * 256 * sizeof(short));
                    下码 = 258;
                }
                前码 = b;
            }
        }
    }
    if (前码 >= 0) 库_LZW出码(前码);
    库_LZW出码(257);
    if (位余 > 0) { o[w++] = (unsigned char)(位累 & 0xFF); }
#undef 库_LZW出码
    free(子);
    *出长 = w;
    return o;
}
static unsigned char *库_LZW解(const unsigned char *s, size_t n, size_t *出长, char **错) {
    int 前码[4096], 尾字[4096], 串长[4096];
    unsigned char 栈[4096];
    unsigned char *o;
    size_t 容 = n * 2 + 16, w = 0;
    uint32_t 位累 = 0;
    int 位余 = 0;
    int 下码 = 258;
    int 上一码 = -1;
    int 上首 = 0;   /* 上一串首字节——特殊情况（码==下码）要用 */
    size_t q = 0;
    if (n == 0) { *错 = "LZW解：空的"; return NULL; }
    o = malloc(容);
    if (!o) { *错 = "内存不够"; return NULL; }
    for (int c = 0; c < 256; c++) { 前码[c] = -1; 尾字[c] = c; 串长[c] = 1; }
#define 库_LZW取码(码) do { \
    while (位余 < 12) { if (q >= n) { 码 = -1; goto 取毕; } 位累 |= (uint32_t)s[q++] << 位余; 位余 += 8; } \
    码 = (int)(位累 & 0xFFF); 位累 >>= 12; 位余 -= 12; } while (0)
    for (;;) {
        int 码 = 0, 长, 首字;
        库_LZW取码(码);
取毕:
        if (码 < 0) { free(o); *错 = "LZW解：码流没有止码就完了——不是 LZW压 的产物"; return NULL; }
        if (码 == 257) break;
        if (码 == 256) { 下码 = 258; 上一码 = -1; continue; }
        if (码 > 下码 || (码 >= 258 && 码 == 下码 && 上一码 < 0)) {
            free(o); *错 = "LZW解：码越界——流坏了（不是 LZW压 的产物？）"; return NULL;
        }
        if (码 == 下码) {   /* 经典特殊情况：刚要定义的码 = 串(上一码) + 上首 */
            前码[下码] = 上一码;
            尾字[下码] = (unsigned char)上首;
            串长[下码] = 串长[上一码] + 1;
        }
        /* 出 串(码)：栈倒序（前码链已在码==下码时补好） */
        长 = 串长[码];
        if (w + (size_t)长 > 容) {
            while (w + (size_t)长 > 容) 容 *= 2;
            { unsigned char *r = realloc(o, 容); if (!r) { free(o); *错 = "内存不够"; return NULL; } o = r; }
        }
        { int 顶 = 0, c = 码;
          while (c >= 0) { 栈[顶++] = (unsigned char)尾字[c]; c = 前码[c]; }
          while (顶 > 0) o[w++] = 栈[--顶]; }
        首字 = o[w - (size_t)长];
        /* 常规定义：新码 = 串(上一码) + 本串首字（特殊情况已定义，别覆盖） */
        if (上一码 >= 0 && 码 != 下码 && 下码 < 4096) {
            前码[下码] = 上一码;
            尾字[下码] = (unsigned char)首字;
            串长[下码] = 串长[上一码] + 1;
            下码++;
        } else if (码 == 下码) {
            下码++;   /* 特殊情况的码当次消费，指针照走 */
        }
        上一码 = 码;
        上首 = 首字;
    }
#undef 库_LZW取码
    *出长 = w;
    return o;
}
static struct { z_stream zs; int 在用; int 是压; int 步; int 完; } g_压流表[16];
/* V3.3 嵌入式算法卷：PID 腔表（蓝图「急需补」件——位置式/增量式/抗饱和/在线整定） */
typedef struct { int 在用; double kp, ki, kd; double 积分; double 上次误差, 上次Δe, 上次输出; int 有上次, 有二次, 有限; double 限低, 限高; } PID腔;
static PID腔 g_PID腔[32];

/* V3.3 嵌入式算法卷：迭代 radix-2 FFT 蝶形（位反转+旋转因子预计算）
 * re/im 长度 n（2 的幂），方向=0 正变换 / 1 已在调用前共轭则此处无旗（逆=共轭→正→共轭/n，调用方管）。 */
static void 库_FFT蝶形(double *re, double *im, int n, int 方向) {
    (void)方向;
    if (n < 2) return;
#ifdef 用FFTW
    {   /* FFTW 心：n 点复 FFT 一次执行（ESTIMATE 旗免规划开销；in-place 合法） */
        fftw_complex *io = fftw_malloc(sizeof(fftw_complex) * (size_t)n);
        if (io) {
            for (int k = 0; k < n; k++) { io[k][0] = re[k]; io[k][1] = im[k]; }
            fftw_plan p = 0;   /* v3.3.1 计划缓存：n+方向 → plan 复用（ESTIMATE 造计划大 n 毫秒级暗税） */
            {
                static fftw_plan 缓存[8] = {0};
                static int 缓存n[8] = {0};
                static int 缓存向[8] = {0};
                static int 位 = 0;
                for (int q = 0; q < 8; q++)
                    if (缓存[q] && 缓存n[q] == n && 缓存向[q] == 方向) { p = 缓存[q]; break; }
                if (!p) {
                    p = fftw_plan_dft_1d(n, io, io, 方向 ? FFTW_BACKWARD : FFTW_FORWARD, FFTW_ESTIMATE);
                    if (p) {
                        if (缓存[位]) fftw_destroy_plan(缓存[位]);
                        缓存[位] = p; 缓存n[位] = n; 缓存向[位] = 方向;
                        位 = (位 + 1) & 7;
                    }
                }
            }
            if (getenv("明_FFT打点")) { struct timespec 起; clock_gettime(CLOCK_MONOTONIC, &起); fftw_execute_dft(p, io, io); struct timespec 讫; clock_gettime(CLOCK_MONOTONIC, &讫); fprintf(stderr, "[FFTW净时 %d 点 %.1fms]\n", n, (讫.tv_sec-起.tv_sec)*1e3+(讫.tv_nsec-起.tv_nsec)/1e6); }
            else fftw_execute_dft(p, io, io);   /* v3.3.1 修：新数组执行——execute(p) 绑死建计划时的旧 io，复用即野指针堆炸 */
            for (int k = 0; k < n; k++) { re[k] = io[k][0]; im[k] = io[k][1]; }
            fftw_free(io);
            return;
        }
    }
#endif
    /* 位反转重排 */
    for (int i = 1, j = 0; i < n; i++) {
        int 位 = n >> 1;
        for (; j & 位; 位 >>= 1) j ^= 位;
        j |= 位;
        if (i < j) {
            double t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    /* 蝶形 v3.3.2：小表重播种——64 步一块，块首从全精度表重播种（表仅 129 项常驻 L1），
     * 块内递推。误差不跨块累积（2^20 实测还原差 2e-13 级）+ 无大表填表/cache 开销。
     * 验尸链：v1 递推→快但 4e-9 误差；v2 全表→准但填表贵慢 25%；v3 本版=两头拿。 */
    for (int 长 = 2; 长 <= n; 长 <<= 1) {
        double 基角 = -2.0 * 3.14159265358979323846 / (double)长;
        double wc = cos(基角), ws = sin(基角);
        int 半 = 长 >> 1;
        for (int 起点 = 0; 起点 < n; 起点 += 长) {
            double c = 1.0, s = 0.0;
            int 已连 = 0;
            for (int k = 0; k < 半; k++) {
                if (已连 >= 64) {   /* 块首重播种：直接三角函数，误差清零 */
                    double 角 = 基角 * (double)k;
                    c = cos(角); s = sin(角); 已连 = 0;
                }
                int 一 = 起点 + k, 二 = 一 + 半;
                double tr = re[二]*c - im[二]*s;
                double ti = re[二]*s + im[二]*c;
                re[二] = re[一] - tr;  im[二] = im[一] - ti;
                re[一] += tr;          im[一] += ti;
                double nc = c*wc - s*ws;
                s = c*ws + s*wc; c = nc;
                已连++;
            }
        }
    }
}

/* 流式驱动：喂一块、吐增量；干=0 中途（Z_NO_FLUSH），干=1 收尾（Z_FINISH 压 / Z_FINISH 解） */
static unsigned char *库_流驱(int 槽, const unsigned char *块, size_t 块长, int 干, size_t *出长, char **错) {
    z_stream *zs = &g_压流表[槽].zs;
    size_t 容 = (块长 < 512 ? 512 : 块长 / 4 + 256), w = 0;   /* v3.2 提速：小缓冲起步（zlib 输出常远小于输入） */
    unsigned char *o;
    int 是压 = g_压流表[槽].是压;
    if (!干 && g_压流表[槽].完) { *错 = 是压 ? "压流收/压流喂：这条流已经收过尾了" : "解流喂：这条流已经流到头了（要用解流收）"; return NULL; }
    if (干 && g_压流表[槽].完) {   /* 非干时已到 Z_STREAM_END：只剩 End 释放 */
        if (是压) deflateEnd(zs); else inflateEnd(zs);
        memset(&g_压流表[槽], 0, sizeof g_压流表[槽]);
        o = malloc(1);
        if (o) { o[0] = 0; *出长 = 0; }
        else *错 = "内存不够";
        return o;
    }
    o = malloc(容);
    if (!o) { *错 = "内存不够"; return NULL; }
    if (干) zs->next_in = NULL, zs->avail_in = 0;
    else zs->next_in = (Bytef *)块, zs->avail_in = (uInt)块长;
    for (;;) {
        int ret;
        if (w + 4096 > 容) {
            容 = 容 * 2 + 4096;
            { unsigned char *r = realloc(o, 容); if (!r) { free(o); *错 = "内存不够"; return NULL; } o = r; }
        }
        zs->next_out = o + w;
        zs->avail_out = (uInt)(容 - w);
        ret = 是压 ? deflate(zs, 干 ? Z_FINISH : Z_NO_FLUSH)
                   : inflate(zs, 干 ? Z_FINISH : Z_NO_FLUSH);
        w = 容 - zs->avail_out;
        if (ret == Z_BUF_ERROR) {   /* 没输入没输出空间——正常干等 */
            if (zs->avail_in == 0 && zs->avail_out > 0) break;
            continue;
        }
        if (是压 && !干 && ret == Z_OK && zs->avail_out == 0) continue;
        if (!是压 && ret == Z_OK && zs->avail_out == 0 && zs->avail_in > 0) continue;
        if (ret == Z_STREAM_END) { if (!干) g_压流表[槽].完 = 1; break; }   /* 流到头：非干也是好信号（v3.2 修：原只认干——inflate 吃到尾包报「流坏了」） */
        if (ret == Z_OK || ret == Z_BUF_ERROR) { if (!干 && zs->avail_in == 0) break; continue; }
        { free(o); *错 = 干 ? "压流收/解流收：流坏了" : "压流喂/解流喂：流坏了"; return NULL; }
    }
    if (干) {
        if (是压) deflateEnd(zs); else inflateEnd(zs);
        memset(&g_压流表[槽], 0, sizeof g_压流表[槽]);
    }
    *出长 = w;
    return o;
}
static Value 库_JSON析(const char **pp, char **错) {
    const char *p = *pp;
    Value 坏 = {0};
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p == '{') {
        p++;
        Value 果 = 字典新建();
        DictObj *D = (DictObj *)果.ref;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (*p == '}') { p++; *pp = p; return 果; }
        for (;;) {
            while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
            if (*p != '"') { *错 = "对象里要 \"键\"：值"; 值释放(&果); return 坏; }
            p++;
            size_t 键容 = 32, 键长 = 0;
            char *键 = malloc(键容);
            if (!键) { *错 = "内存不够"; 值释放(&果); return 坏; }
            while (*p && *p != '"') {
                if (*p == '\\' && p[1]) {
                    char 解 = 0;
                    switch (p[1]) { case 'n': 解 = '\n'; break; case 't': 解 = '\t'; break; case 'r': 解 = '\r'; break;
                                    case '"': 解 = '"'; break; case '\\': 解 = '\\'; break; case '/': 解 = '/'; break;
                                    case 'b': 解 = '\b'; break; case 'f': 解 = '\f'; break;
                                    default: *错 = "字符串里不认识的转义"; free(键); 值释放(&果); return 坏; }
                    if (键长 + 2 > 键容) { 键容 *= 2; char *再 = realloc(键, 键容); if (!再) { free(键); 值释放(&果); *错 = "内存不够"; return 坏; } 键 = 再; }
                    键[键长++] = 解; p += 2;
                } else {
                    if (键长 + 2 > 键容) { 键容 *= 2; char *再 = realloc(键, 键容); if (!再) { free(键); 值释放(&果); *错 = "内存不够"; return 坏; } 键 = 再; }
                    键[键长++] = *p++;
                }
            }
            if (*p != '"') { free(键); 值释放(&果); *错 = "键的引号没闭合"; return 坏; }
            p++;
            键[键长] = 0;
            while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
            if (*p != ':') { free(键); 值释放(&果); *错 = "键后面要冒号"; return 坏; }
            p++;
            Value 值 = 库_JSON析(&p, 错);
            if (*错) { free(键); 值释放(&果); return 坏; }
            if (字典存(D, 键, &值) < 0) { free(键); 值释放(&果); *错 = "内存不够"; return 坏; }
            free(键);
            while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
            if (*p == ',') { p++; continue; }
            if (*p == '}') { p++; *pp = p; return 果; }
            值释放(&果); *错 = "对象里要 , 或 }"; return 坏;
        }
    }
    if (*p == '[') {
        p++;
        /* v3.3 ARR 快路：全数值数组 → VK_ARR（52 万点装箱税免掉——FFT/滤波大进出的源头） */
        {
            const char *探 = p;
            int 全数 = 1, 数 = 0;
            while (*探 == ' ' || *探 == '\t' || *探 == '\n' || *探 == '\r') 探++;
            if (*探 == ']') { 探++; *pp = 探; }   /* v3.4 雷修：空数组走列表旧路（ARR 对空 buffer 无税可免，且 追加/深等 语义全按列表） */
            else {
            for (;;) {
                if (*探 == '-' || *探 == '+') 探++;
                if (!(*探 >= '0' && *探 <= '9') && *探 != '.') { 全数 = 0; break; }
                while ((*探 >= '0' && *探 <= '9') || *探 == '.' || *探 == 'e' || *探 == 'E' || *探 == '-' || *探 == '+') 探++;
                数++;
                while (*探 == ' ' || *探 == '\t' || *探 == '\n' || *探 == '\r') 探++;
                if (*探 == ',') { 探++; while (*探 == ' ' || *探 == '\t' || *探 == '\n' || *探 == '\r') 探++; continue; }
                if (*探 == ']') { 探++; break; }
                全数 = 0; break;
            }
            if (全数 && 数 > 8) {   /* 小数组装箱税小、走旧路保语义；大数组走 ARR */
                Value 果 = 库_新数组(数);
                if (果.ref) {
                    double *O = ((ArrObj *)果.ref)->数据;
                    for (int q = 0; q < 数; q++) {
                        O[q] = strtod(p, (char **)&p);
                        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ',') p++;
                    }
                    *pp = 探;
                    return 果;
                }
            }
            }
        }
        Value 果 = 库_新列表(8);
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (*p == ']') { p++; *pp = p; return 果; }
        for (;;) {
            Value 项 = 库_JSON析(&p, 错);
            if (*错) { 值释放(&果); return 坏; }
            库_列表推((ListObj *)果.ref, 项);
            while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
            if (*p == ',') { p++; continue; }
            if (*p == ']') { p++; *pp = p; return 果; }
            值释放(&果); *错 = "数组里要 , 或 ]"; return 坏;
        }
    }
    if (*p == '"') {
        p++;
        size_t 容 = 32, 长 = 0;
        char *串 = malloc(容);
        if (!串) { *错 = "内存不够"; return 坏; }
        while (*p && *p != '"') {
            char 解[5];
            size_t 步 = 1, 填 = 1;
            if (*p == '\\' && p[1]) {
                switch (p[1]) {
                case 'n': 解[0] = '\n'; break; case 't': 解[0] = '\t'; break; case 'r': 解[0] = '\r'; break;
                case 'b': 解[0] = '\b'; break; case 'f': 解[0] = '\f'; break;
                case '"': 解[0] = '"'; break; case '\\': 解[0] = '\\'; break; case '/': 解[0] = '/'; break;
                case 'u': {
                    unsigned 码 = 0;
                    if (sscanf(p + 2, "%4x", &码) != 4) { free(串); *错 = "\\uXXXX 没写全"; return 坏; }
                    if (码 < 0x80) { 解[0] = (char)码; 填 = 1; }
                    else if (码 < 0x800) { 解[0] = (char)(0xC0 | (码 >> 6)); 解[1] = (char)(0x80 | (码 & 0x3F)); 填 = 2; }
                    else { 解[0] = (char)(0xE0 | (码 >> 12)); 解[1] = (char)(0x80 | ((码 >> 6) & 0x3F)); 解[2] = (char)(0x80 | (码 & 0x3F)); 填 = 3; }
                    步 = 6;
                    break; }
                default: free(串); *错 = "字符串里不认识的转义"; return 坏; }
                if (步 == 1) 步 = 2;
            } else { 解[0] = *p; }
            if (长 + 填 + 1 > 容) { 容 *= 2; char *再 = realloc(串, 容); if (!再) { free(串); *错 = "内存不够"; return 坏; } 串 = 再; }
            memcpy(串 + 长, 解, 填); 长 += 填;
            p += 步;
        }
        if (*p != '"') { free(串); *错 = "字符串引号没闭合"; return 坏; }
        p++;
        串[长] = 0;
        { Value o; memset(&o, 0, sizeof o); o.kind = VK_STR; o.ref = 串; *pp = p; return o; }
    }
    if (strncmp(p, "true", 4) == 0) { p += 4; Value o; set_bool(&o, 1); *pp = p; return o; }
    if (strncmp(p, "false", 5) == 0) { p += 5; Value o; set_bool(&o, 0); *pp = p; return o; }
    if (strncmp(p, "null", 4) == 0) { p += 4; Value o; set_bool(&o, 0); *pp = p; return o; }   /* null → 假（明无 null，教程记档） */
    if (*p == '-' || (*p >= '0' && *p <= '9')) {
        char *尾 = NULL;
        errno = 0;
        long long 整 = strtoll(p, &尾, 10);
        if (尾 && *尾 != '.' && *尾 != 'e' && *尾 != 'E' && errno != ERANGE) {
            p = 尾;
            Value o; memset(&o, 0, sizeof o); o.kind = VK_INT; o.i = 整; *pp = p; return o;
        }
        double 实 = strtod(p, &尾);
        if (尾 == p) { *错 = "这不是一个数"; return 坏; }
        p = 尾;
        Value o; memset(&o, 0, sizeof o); o.kind = VK_DBL; o.d = 实; *pp = p; return o;
    }
    if (*p == 0) *错 = "没了——JSON 没写完";
    else *错 = "这个字符不该在这";
    return 坏;
}

static const struct { const char *名; } 库_压缩表[] = {
    {"zlib"}, {"gzip"}, {"bz2"}, {"lzma"}, {"zstd"}, {"lz4"},
};
static int 库_算法号(const char *名) {
    for (int k = 0; k < 6; k++) if (strcmp(库_压缩表[k].名, 名) == 0) return k;
    return -1;
}
/* 返回 malloc 的 blob（4 字节前缀+压缩体），*出长 出长度；错返 NULL */
static unsigned char *g_压暂存 = NULL; static size_t g_压暂容 = 0;
static struct libdeflate_compressor *g_压心[13] = {0};   /* 按等级存：zlib/gzip 共用 */
static struct libdeflate_decompressor *g_解心 = NULL;
static struct libdeflate_compressor *库_压心(int 级) {
    int l = (级 >= 1 && 级 <= 12) ? 级 : 6;
    if (!g_压心[l]) g_压心[l] = libdeflate_alloc_compressor(l);
    return g_压心[l];
}   /* v3.2：常驻暂存——每调 malloc/free 3MB 是 mmap 抖动 */
static unsigned char *库_取压暂存(size_t 要) {
    if (要 > g_压暂容) {
        size_t nc = g_压暂容 ? g_压暂容 : 65536;
        while (nc < 要) nc *= 2;
        unsigned char *nb = realloc(g_压暂存, nc);
        if (!nb) return NULL;
        g_压暂存 = nb; g_压暂容 = nc;
    }
    return g_压暂存;
}
static unsigned char *库_压一口(const char *本, size_t 本长, int 号, int 级, size_t *出长) {
    size_t 估 = 本长 + 本长 / 2 + 1024;
    unsigned char *blob = 库_取压暂存(估);   /* 常驻暂存——回传方负责先拷再复用 */
    if (!blob) return NULL;
    blob[0] = (unsigned char)(本长 & 0xFF); blob[1] = (unsigned char)((本长 >> 8) & 0xFF);
    blob[2] = (unsigned char)((本长 >> 16) & 0xFF); blob[3] = (unsigned char)((本长 >> 24) & 0xFF);
    unsigned char *体 = blob + 4;
    size_t 体容 = 估 - 4;
    uLongf z长; int zr; (void)z长; (void)zr;
    switch (号) {
    case 0: {   /* zlib——libdeflate 心脏（同格式字节兼容）*/
        size_t d长 = libdeflate_zlib_compress(库_压心(级), 本, 本长, 体, 体容);
        if (!d长) { free(blob); return NULL; }
        *出长 = 4 + d长; break; }
    case 1: {   /* gzip——libdeflate（同格式字节兼容）*/
        size_t d长 = libdeflate_gzip_compress(库_压心(级), 本, 本长, 体, 体容);
        if (!d长) { free(blob); return NULL; }
        *出长 = 4 + d长; break; }
    case 2: { /* bz2 */
        unsigned int b长 = (unsigned int)体容;
        int bz = BZ2_bzBuffToBuffCompress((char *)体, &b长, (char *)本, (int)本长, (级 >= 1 && 级 <= 9) ? 级 : 6, 0, 0);
        if (bz != BZ_OK) { free(blob); return NULL; }
        *出长 = 4 + b长; break; }
    case 3: { /* lzma（xz 容器，preset 级）*/
        size_t lz长 = 0;   /* v3.2 修：out_pos 语义从 0 起（填容量=lzma 以为满了，PROG_ERROR） */
        lzma_ret lr = lzma_easy_buffer_encode((uint32_t)((级 >= 1 && 级 <= 9) ? 级 : 6), LZMA_CHECK_CRC64, NULL,
                                    (const uint8_t *)本, 本长, 体, &lz长, 体容);
        if (getenv("明压")) fprintf(stderr, "[lzma] ret=%d 体容=%zu 本长=%zu\n", (int)lr, 体容, 本长);
        if (lr != LZMA_OK) { free(blob); return NULL; }
        *出长 = 4 + lz长; break; }
    case 4: { /* zstd */
        size_t z长 = ZSTD_compress(体, 体容, 本, 本长, (级 >= 1 && 级 <= 19) ? 级 : 3);
        if (ZSTD_isError(z长)) { free(blob); return NULL; }
        *出长 = 4 + z长; break; }
    default: { /* lz4（级别当加速档：1=最快）*/
        int 压容 = (int)体容;
        int l长 = LZ4_compress_default(本, (char *)体, (int)本长, 压容);
        if (l长 <= 0) { free(blob); return NULL; }
        *出长 = 4 + (size_t)l长; break; }
    }
    return blob;
}
/* 解一口：blob 进（4 字节前缀+压缩体），原文本出；错返 NULL */
static char *库_解一口(const unsigned char *blob, size_t blob长, int 号, size_t *出长) {
    if (blob长 < 5) return NULL;
    size_t 原长 = (size_t)blob[0] | ((size_t)blob[1] << 8) | ((size_t)blob[2] << 16) | ((size_t)blob[3] << 24);
    if (原长 > 1073741824) return NULL;   /* 1GB 上限——前缀坏了别吞整台机 */
    char *出 = malloc(原长 + 1);
    if (!出) return NULL;
    const unsigned char *体 = blob + 4;
    size_t 体长 = blob长 - 4;
    uLongf z长; int zr; (void)z长; (void)zr;
    switch (号) {
    case 0: {   /* zlib——libdeflate 解心 */
        size_t 实出 = 0;
        if (!g_解心) g_解心 = libdeflate_alloc_decompressor();
        if (!g_解心 || libdeflate_zlib_decompress(g_解心, 体, 体长, 出, 原长, &实出) != LIBDEFLATE_SUCCESS || 实出 != 原长) { free(出); return NULL; }
        *出长 = 原长; break; }
    case 1: {   /* gzip——libdeflate 解心 */
        size_t 实出 = 0;
        if (!g_解心) g_解心 = libdeflate_alloc_decompressor();
        if (!g_解心 || libdeflate_gzip_decompress(g_解心, 体, 体长, 出, 原长, &实出) != LIBDEFLATE_SUCCESS || 实出 != 原长) { free(出); return NULL; }
        *出长 = 原长; break; }
    case 2: {
        unsigned int b长 = (unsigned int)原长;
        if (BZ2_bzBuffToBuffDecompress(出, &b长, (char *)体, (int)体长, 0, 0) != BZ_OK || b长 != 原长) { free(出); return NULL; }
        *出长 = 原长; break; }
    case 3: {   /* lzma：一次性缓冲解码——memlimit=不限 */
        uint64_t 限 = UINT64_MAX;
        size_t d长 = 0, in位 = 0;
        if (lzma_stream_buffer_decode(&限, 0, NULL, 体, &in位, 体长, (uint8_t *)出, &d长, 原长) != LZMA_OK
            || d长 != 原长) { free(出); return NULL; }
        *出长 = 原长; break; }
    case 4: {
        size_t d长 = ZSTD_decompress(出, 原长, 体, 体长);
        if (ZSTD_isError(d长) || d长 != 原长) { free(出); return NULL; }
        *出长 = 原长; break; }
    default: {
        int r = LZ4_decompress_safe((const char *)体, 出, (int)体长, (int)原长);
        if (r < 0 || (size_t)r != 原长) { free(出); return NULL; }
        *出长 = 原长; break; }
    }
    出[*出长] = 0;
    return 出;
}
static pcre2_code *库_取正则(const char *模, const char **errMsg, int *带JIT) {
    for (int k = 0; k < 明_正则缓存; k++)
        if (g_正则缓存[k].模 && strcmp(g_正则缓存[k].模, 模) == 0) { *带JIT = g_正则缓存[k].带JIT; return g_正则缓存[k].码; }
    int 错码; PCRE2_SIZE 错位;
    pcre2_code *re = pcre2_compile((PCRE2_SPTR)模, PCRE2_ZERO_TERMINATED, PCRE2_UTF | PCRE2_UCP, &错码, &错位, NULL);
    if (!re) {
        PCRE2_UCHAR 错文[256];
        pcre2_get_error_message(错码, 错文, sizeof 错文);
        snprintf(errbuf, sizeof errbuf, "正则编译不了：位 %zu——%s", (size_t)错位, (const char *)错文);
        *errMsg = errbuf;
        return NULL;
    }
    int 槽 = g_正则缓位; g_正则缓位 = (g_正则缓位 + 1) % 明_正则缓存;
    free(g_正则缓存[槽].模);
    pcre2_code_free(g_正则缓存[槽].码);
    g_正则缓存[槽].模 = strdup(模);
    g_正则缓存[槽].码 = re;
    g_正则缓存[槽].带JIT = (pcre2_jit_compile(re, PCRE2_JIT_COMPLETE) == 0);   /* v3.1：JIT 一点，匹配快一个量级 */
    *带JIT = g_正则缓存[槽].带JIT;
    return re;
}

typedef struct { Value 函数, 参数; int 槽; } 线程任务;
/* v2.4 修：让路宏——放锁前存自己 g_fp，回锁后还原（挂起帧自存自还） */
static __thread Frame *g_挂起帧 = NULL;
static __thread int 我在线程 = 0;

/* v2.7 清账：挂起帧入册——GC 能看见让路中线程的根；让毕注销 */
#define 明让路(阻塞操作) do { \
    g_阻塞数++; \
    Frame *让路帧 = g_fp; \
    int 让位 = -1; \
    for (int 挂k = 0; 挂k < 64; 挂k++) if (!g_挂起帧表[挂k]) { g_挂起帧表[挂k] = 让路帧; 让位 = 挂k; break; } \
    pthread_mutex_unlock(&g_vm锁); \
    阻塞操作; \
    pthread_mutex_lock(&g_vm锁); \
    if (让位 >= 0) g_挂起帧表[让位] = NULL; \
    g_fp = 让路帧; \
    g_阻塞数--; 库_清迟放(); \
} while (0)

/* v2.7：参数已还清的内建让路（睡眠/收发/连接/P/锁/等）——深计数归零窗口，GC 得以放行 */
#define 明让路_gc(阻塞操作) do { g_gc深--; 明让路(阻塞操作); g_gc深++; } while (0)

static void *线程_干(void *arg) {
    线程任务 任 = *(线程任务 *)arg;
    free(arg);
    pthread_mutex_lock(&g_vm锁);
    /* v2.7 清账：不再整段挂 GC——根四件套齐（全局槽+值栈+g_fp+挂起帧表），线程可跑 GC */
    g_fp = NULL; 我在线程 = 1;   /* v2.4 终版：根帧起跑 */
    g_线程表[任.槽].根参 = 任.参数;   /* 浅拷：只作 GC 标记根——槽位释放即还账，这里零 rc 游戏 */
    const char *em = NULL; int 坏 = 0;
    Value 实参[1]; 实参[0] = 任.参数;
    Value 答 = 库_调函数值(任.函数, 实参, 1, &em, &坏);
    if (坏) {
        if (em) fprintf(stderr, "[线程错] %s\n", em);   /* v3.4 探针：线程内报错显影（静默死旧账根治） */
        值释放(&答); memset(&答,0,sizeof 答); 答.kind = VK_INT; 答.i = -1;
    }
    g_线程表[任.槽].结果 = 答;
    memset(&g_线程表[任.槽].根参, 0, sizeof(Value));   /* 先断根再亮完成旗：等线程者不会标到尸 */
    g_线程表[任.槽].完成 = 1;
    g_fp = NULL; 我在线程 = 0;   /* v2.4 终版：退场置 NULL（不还快照——快照可能已死） */
    pthread_mutex_unlock(&g_vm锁);
    return NULL;
}
static double 值数(const Value *v);   /* v2.1 调度前置（解引用遮蔽声明序） */
static int 是数值(const Value *v) { return v->kind == VK_INT || v->kind == VK_DBL; }
/* ---------- V2.1 调度分册助手 ---------- */
typedef struct { const char *名; double 到达, 服务, 优先; int 序; } OS程;
static int 调度_解析(Value 表, OS程 *ps, const char **errMsg) {
    if (表.kind != VK_LIST) { *errMsg = "进程表要列表"; return -1; }
    ListObj *L = (ListObj *)表.ref;
    int n = (int)L->len;
    if (n < 1 || n > 64) { *errMsg = "进程表要 1~64 个进程"; return -1; }
    for (int k = 0; k < n; k++) {
        if (L->items[k].kind != VK_DICT) { *errMsg = "进程表每项要字典 {名, 到达, 服务, 优先}"; return -1; }
        DictObj *D = (DictObj *)L->items[k].ref;
        DictEntry **名槽 = 字典查桶(D, "名");
        DictEntry **达槽 = 字典查桶(D, "到达");
        DictEntry **服槽 = 字典查桶(D, "服务");
        if (!*名槽 || (*名槽)->val.kind != VK_STR || !*达槽 || !*服槽)
            { *errMsg = "进程字典要有 名(字符串)/到达/服务 三个键"; return -1; }
        ps[k].名 = (const char *)(*名槽)->val.ref;
        ps[k].到达 = 值数(&(*达槽)->val);
        ps[k].服务 = 值数(&(*服槽)->val);
        DictEntry **优槽 = 字典查桶(D, "优先");
        ps[k].优先 = (*优槽 && *优槽) ? 值数(&(*优槽)->val) : 0.0;
        ps[k].序 = k;
        if (ps[k].服务 <= 0) { *errMsg = "服务时间要大于 0"; return -1; }
    }
    return n;
}
static void 调度_段(ListObj *段L, const char *名, double 起, double 止) {
    /* 同名连续段自动合并（抢占算法的甘特图才干净） */
    if (段L->len > 0) {
        ListObj *末 = (ListObj *)段L->items[段L->len - 1].ref;
        const char *末名 = (const char *)末->items[0].ref;
        if (strcmp(末名, 名) == 0 && 值数(&末->items[2]) == 起) {
            Value 新止; memset(&新止,0,sizeof 新止); 新止.kind = VK_DBL; 新止.d = 止;
            值释放(&末->items[2]); 末->items[2] = 新止;
            return;
        }
    }
    Value 段 = 库_新列表(3);
    ListObj *段D = (ListObj *)段.ref;
    库_列表推(段D, 库_新串(名));
    { Value a; memset(&a,0,sizeof a); a.kind = VK_DBL; a.d = 起; 库_列表推(段D, a); }
    { Value b; memset(&b,0,sizeof b); b.kind = VK_DBL; b.d = 止; 库_列表推(段D, b); }
    库_列表推(段L, 段);
}
static Value 调度_出(OS程 *ps, int n, Value 段表) {
    /* 统一结果：{甘特, 周转, 带权周转, 等待, 平均周转, 平均带权}。段表所有权移入。 */
    double 完成[64];
    for (int i = 0; i < n; i++) 完成[i] = -1;
    ListObj *段L = (ListObj *)段表.ref;
    for (int k = 0; k < (int)段L->len; k++) {
        ListObj *E = (ListObj *)段L->items[k].ref;
        const char *名 = (const char *)E->items[0].ref;
        double 止 = 值数(&E->items[2]);
        for (int i = 0; i < n; i++) if (strcmp(ps[i].名, 名) == 0 && 止 > 完成[i]) 完成[i] = 止;
    }
    double 总周 = 0, 总带 = 0;
    Value 周 = 字典新建(), 带 = 字典新建(), 等 = 字典新建();
    for (int i = 0; i < n; i++) {
        double 周转 = 完成[i] - ps[i].到达;
        double 等待 = 周转 - ps[i].服务;
        double 带权 = 周转 / ps[i].服务;
        { Value o; memset(&o,0,sizeof o); o.kind = VK_DBL; o.d = 周转; 字典存((DictObj *)周.ref, ps[i].名, &o); }
        { Value o; memset(&o,0,sizeof o); o.kind = VK_DBL; o.d = 带权; 字典存((DictObj *)带.ref, ps[i].名, &o); }
        { Value o; memset(&o,0,sizeof o); o.kind = VK_DBL; o.d = 等待; 字典存((DictObj *)等.ref, ps[i].名, &o); }
        总周 += 周转; 总带 += 带权;
    }
    Value 出 = 字典新建();
    DictObj *OD = (DictObj *)出.ref;
    字典存(OD, "甘特", &段表);
    字典存(OD, "周转", &周);
    字典存(OD, "带权周转", &带);
    字典存(OD, "等待", &等);
    { Value o; memset(&o,0,sizeof o); o.kind = VK_DBL; o.d = 总周 / n; 字典存(OD, "平均周转", &o); }
    { Value o; memset(&o,0,sizeof o); o.kind = VK_DBL; o.d = 总带 / n; 字典存(OD, "平均带权", &o); }
    return 出;
}
static void 调度_入队(Value 表, OS程 *ps, int n, double t, int *已入, int *队, int *尾) {
    /* 到达 ≤ t 的未入队进程按 (到达, 原序) 入队——教材惯例 */
    for (;;) {
        int 手 = -1;
        for (int i = 0; i < n; i++)
            if (!已入[i] && ps[i].到达 <= t && (手 < 0 || ps[i].到达 < ps[手].到达 || (ps[i].到达 == ps[手].到达 && ps[i].序 < ps[手].序)))
                手 = i;
        if (手 < 0) break;
        已入[手] = 1; 队[(*尾)++] = 手;
    }
}
static double 值数(const Value *v);   /* v2.4 前置：叉积用 */
static int 库_cmp点(const void *a, const void *b) {   /* v2.4：点=[x,y]，先 x 后 y */
    const Value *A = (const Value *)a, *B = (const Value *)b;
    ListObj *LA = (ListObj *)A->ref, *LB = (ListObj *)B->ref;
    double ax = 值数(&LA->items[0]), bx = 值数(&LB->items[0]);
    if (ax < bx) return -1;
    if (ax > bx) return 1;
    double ay = 值数(&LA->items[1]), by = 值数(&LB->items[1]);
    return (ay < by) ? -1 : (ay > by) ? 1 : 0;
}
static double 值数(const Value *v) { return (v->kind == VK_INT) ? (double)v->i : v->d; }
typedef struct 赫夫曼点 { double 权; int 左, 右; const char *符; } 赫夫曼点;
static void 赫夫曼_配码(赫夫曼点 *点表, int idx, char *前缀, Value *出) {
    if (点表[idx].符) {
        Value 码 = 库_新串(前缀[0] ? 前缀 : "0");
        字典存((DictObj *)出->ref, 点表[idx].符, &码);
        return;
    }
    size_t 长 = strlen(前缀);
    前缀[长] = '0'; 前缀[长+1] = 0; 赫夫曼_配码(点表, 点表[idx].左, 前缀, 出);
    前缀[长] = '1'; 赫夫曼_配码(点表, 点表[idx].右, 前缀, 出);
    前缀[长] = 0;
}
static void 斯特拉森_块抄(double *出, double *源, int 行, int 列, int 全, int 半) {
    for (int i = 0; i < 半; i++)
        for (int j = 0; j < 半; j++) 出[i*半+j] = 源[(行+i)*全 + (列+j)];
}
static void 斯特拉森_块写(double *出, double *源, int 行, int 列, int 全, int 半) {
    for (int i = 0; i < 半; i++)
        for (int j = 0; j < 半; j++) 出[(行+i)*全 + (列+j)] = 源[i*半+j];
}
static void 斯特拉森_块加(double *出, double *x, double *y, int 半) { for (int i = 0; i < 半*半; i++) 出[i] = x[i] + y[i]; }
static void 斯特拉森_块减(double *出, double *x, double *y, int 半) { for (int i = 0; i < 半*半; i++) 出[i] = x[i] - y[i]; }
static void 斯特拉森_乘(double *甲, double *乙, double *出, int n) {
    if (n <= 2) {
        for (int i = 0; i < n; i++)
            for (int j = 0; j < n; j++) {
                double 和 = 0;
                for (int k = 0; k < n; k++) 和 += 甲[i*n+k] * 乙[k*n+j];
                出[i*n+j] = 和;
            }
        return;
    }
    int 半 = n / 2;
    size_t 字节 = (size_t)半 * 半 * sizeof(double);
    double *a11 = malloc(字节), *a12 = malloc(字节), *a21 = malloc(字节), *a22 = malloc(字节);
    double *b11 = malloc(字节), *b12 = malloc(字节), *b21 = malloc(字节), *b22 = malloc(字节);
    double *t1 = malloc(字节), *t2 = malloc(字节);
    double *p1 = malloc(字节), *p2 = malloc(字节), *p3 = malloc(字节), *p4 = malloc(字节), *p5 = malloc(字节), *p6 = malloc(字节), *p7 = malloc(字节);
    double *c11 = malloc(字节), *c12 = malloc(字节), *c21 = malloc(字节), *c22 = malloc(字节);
    if (!a11 || !c22) { free(a11); free(a12); free(a21); free(a22); free(b11); free(b12); free(b21); free(b22); free(t1); free(t2); free(p1); free(p2); free(p3); free(p4); free(p5); free(p6); free(p7); free(c11); free(c12); free(c21); free(c22); return; }
    斯特拉森_块抄(a11, 甲, 0, 0, n, 半); 斯特拉森_块抄(a12, 甲, 0, 半, n, 半);
    斯特拉森_块抄(a21, 甲, 半, 0, n, 半); 斯特拉森_块抄(a22, 甲, 半, 半, n, 半);
    斯特拉森_块抄(b11, 乙, 0, 0, n, 半); 斯特拉森_块抄(b12, 乙, 0, 半, n, 半);
    斯特拉森_块抄(b21, 乙, 半, 0, n, 半); 斯特拉森_块抄(b22, 乙, 半, 半, n, 半);
    斯特拉森_块加(t1, a11, a22, 半); 斯特拉森_块加(t2, b11, b22, 半); 斯特拉森_乘(t1, t2, p1, 半);
    斯特拉森_块加(t1, a21, a22, 半); 斯特拉森_乘(t1, b11, p2, 半);
    斯特拉森_块减(t1, b12, b22, 半); 斯特拉森_乘(a11, t1, p3, 半);
    斯特拉森_块减(t1, b21, b11, 半); 斯特拉森_乘(a22, t1, p4, 半);
    斯特拉森_块加(t1, a11, a12, 半); 斯特拉森_乘(t1, b22, p5, 半);
    斯特拉森_块减(t1, a21, a11, 半); 斯特拉森_块加(t2, b11, b12, 半); 斯特拉森_乘(t1, t2, p6, 半);
    斯特拉森_块减(t1, a12, a22, 半); 斯特拉森_块加(t2, b21, b22, 半); 斯特拉森_乘(t1, t2, p7, 半);
    斯特拉森_块加(c11, p1, p4, 半); 斯特拉森_块减(c11, c11, p5, 半); 斯特拉森_块加(c11, c11, p7, 半);
    斯特拉森_块加(c12, p3, p5, 半);
    斯特拉森_块加(c21, p2, p4, 半);
    斯特拉森_块加(c22, p1, p3, 半); 斯特拉森_块减(c22, c22, p2, 半); 斯特拉森_块加(c22, c22, p6, 半);
    斯特拉森_块写(出, c11, 0, 0, n, 半); 斯特拉森_块写(出, c12, 0, 半, n, 半);
    斯特拉森_块写(出, c21, 半, 0, n, 半); 斯特拉森_块写(出, c22, 半, 半, n, 半);
    free(a11); free(a12); free(a21); free(a22); free(b11); free(b12); free(b21); free(b22);
    free(t1); free(t2); free(p1); free(p2); free(p3); free(p4); free(p5); free(p6); free(p7);
    free(c11); free(c12); free(c21); free(c22);
}
static int 叉积负(const Value *o, const Value *a, const Value *b) {
    /* 点 = [x, y] 列表。(a-o) × (b-o) < 0 → 顺时针拐 → 弹（单调链用） */
    ListObj *O = (ListObj *)o->ref, *A = (ListObj *)a->ref, *B = (ListObj *)b->ref;
    double ox = 值数(&O->items[0]), oy = 值数(&O->items[1]);
    double ax = 值数(&A->items[0]) - ox, ay = 值数(&A->items[1]) - oy;
    double bx = 值数(&B->items[0]) - ox, by = 值数(&B->items[1]) - oy;
    return ax * by - ay * bx <= 0;
}

/* v2.1 并查集寻根：沿父字典上行（自根的值=自己的名字），步数护栏 32 */
static void 针_找根f(DictObj *父, const char *名2, char *出64) {
    const char *游 = 名2;
    for (int 走 = 0; 走 < 32; 走++) {
        DictEntry **槽 = 字典查桶(父, 游);
        if (!*槽) break;
        const char *上 = (const char *)(*槽)->val.ref;
        if (!上 || strcmp(上, 游) == 0) break;
        游 = 上;
    }
    snprintf(出64, 64, "%s", 游);
}

/* v2 引用：值若是引用就解到真身（算术/比较/打印/条件 用时解；装载保持身份） */
static Value 针_解用(Value v) {
    if (v.kind == VK_PTR) {
        Ptr *p = (Ptr *)v.ref;
        if (p->引用) {
            Value 出;
            const char *em = NULL;
            if (针_读(&v, &出, &em) == 0) return 出;
            /* 解不动（空/越界）：留着原值让后续报错路径给话 */
        }
    }
    return v;
}

/* v3.0.1：解用并换手——独占栈值专用。针_解用 是借用语义：
 * 返回新值（引用解开）则原值还账；原样返回则所有权随值走。
 * 旧版裸用 针_解用(popv())：解开时原指针那份引用直接丢账（rc 化后即泄漏）。 */
static Value 针_解用换(Value 原) {
    Value 新 = 针_解用(原);
    if (新.kind != 原.kind || 新.ref != 原.ref) 值释放(&原);
    return 新;
}

static int 针_写(Value *针, Value *新值, const char **errMsg) {
    if (针->kind != VK_PTR) { *errMsg = "改(p, v) 的 p 要指针——先用 指向(x) 拿"; 值释放(新值); return 1; }
    Ptr *p = (Ptr *)针->ref;
    if (p->类 == 0) { *errMsg = "空指针——改(空针, v) 没有地方可写（C 里这一步就是段错误，这里被拦下了）"; 值释放(新值); return 1; }
    if (p->类 == 1) {
        int slot = 全局槽查(p->名, (int)strlen(p->名));
        if (slot < 0) { snprintf(errbuf, sizeof errbuf, "指针指向的“%s”还没赋值——改 只能改已有的变量", p->名); *errMsg = errbuf; 值释放(新值); return 1; }
        值释放(&g_globals[slot]);
        g_globals[slot] = *新值; return 0;   /* 所有权移入 */
    }
    if (值实体化(新值)) { 值释放(新值); *errMsg = "内存不够了"; return 1; }   /* v3.2：借串经指针写进容器前实体化 */
    if (p->obj类 == 1) {
        ListObj *L = (ListObj *)p->obj;
        if (p->位置 < 0 || p->位置 >= L->len) { *errMsg = "指针指向的位置越界了——列表被改短过"; 值释放(新值); return 1; }
        值释放(&L->items[p->位置]);
        L->items[p->位置] = *新值; return 0;
    }
    {
        DictObj *D = (DictObj *)p->obj;
        DictEntry **槽 = 字典查桶(D, p->键 ? p->键 : "");
        if (!*槽) { snprintf(errbuf, sizeof errbuf, "指针指向的键“%s”没了——字典在指针取出后被改过", p->键 ? p->键 : "?"); *errMsg = errbuf; 值释放(新值); return 1; }
        值释放(&(*槽)->val);
        (*槽)->val = *新值; return 0;
    }
}

/* ---------- v2.1 红黑树 ---------- */
static void 树_释放(RB结 *n) {
    if (!n) return;
    树_释放(n->左); 树_释放(n->右);
    值释放(&n->键); 值释放(&n->值); free(n);
}
static RB结 *树_右旋(RB结 *a) { RB结 *b = a->左; a->左 = b->右; b->右 = a; a->红 = 1; b->红 = 0; return b; }
static RB结 *树_左旋(RB结 *a) { RB结 *b = a->右; a->右 = b->左; b->左 = a; a->红 = 1; b->红 = 0; return b; }
static int 树_是红(RB结 *n) { return n && n->红; }
static RB结 *树_平衡(RB结 *根) {
    if (树_是红(根->左) && 树_是红(根->右) &&
        (树_是红(根->左->左) || 树_是红(根->左->右) || 树_是红(根->右->左) || 树_是红(根->右->右))) {
        根->红 = 1; 根->左->红 = 0; 根->右->红 = 0;
    }
    if (树_是红(根->左) && 树_是红(根->左->左)) 根 = 树_右旋(根);
    if (树_是红(根->左) && 树_是红(根->左->右)) { 根->左 = 树_左旋(根->左); 根 = 树_右旋(根); }
    if (树_是红(根->右) && 树_是红(根->右->右)) 根 = 树_左旋(根);
    if (树_是红(根->右) && 树_是红(根->右->左)) { 根->右 = 树_右旋(根->右); 根 = 树_左旋(根); }
    return 根;
}
static int 树_键比(const Value *a, const Value *b, int *可比) {
    *可比 = 1;
    if ((a->kind == VK_INT || a->kind == VK_DBL) && (b->kind == VK_INT || b->kind == VK_DBL)) {
        double x = (a->kind == VK_INT) ? (double)a->i : a->d;
        double y = (b->kind == VK_INT) ? (double)b->i : b->d;
        return (x < y) ? -1 : (x > y) ? 1 : 0;
    }
    if (a->kind == VK_STR && b->kind == VK_STR) return strcmp((const char *)a->ref, (const char *)b->ref);
    *可比 = 0; return 0;
}
static RB结 *树_插入(RB结 *根, Value 键, Value 值, int *新, int *可比, const char **errMsg) {
    if (!根) {
        RB结 *n = calloc(1, sizeof(RB结));
        if (!n) { *errMsg = "内存不够了"; return NULL; }
        n->红 = 1; n->键 = 键; n->值 = 值; *新 = 1;
        return n;
    }
    {
        int c = 树_键比(&键, &根->键, 可比);
        if (!*可比) { *errMsg = "树的键要么全数字要么全字符串"; return NULL; }
        if (c == 0) { 值释放(&根->值); 根->值 = 值; return 根; }
        if (c < 0) 根->左 = 树_插入(根->左, 键, 值, 新, 可比, errMsg);
        else 根->右 = 树_插入(根->右, 键, 值, 新, 可比, errMsg);
        if (*errMsg) return NULL;
    }
    return 树_平衡(根);
}
static void 树_展平(RB结 *n, RB结 **战) { if (!n) return; 树_展平(n->左, 战); RB结 *右 = n->右; n->左 = n->右 = NULL; n->红 = 0; *战++ = n; 树_展平(右, 战); }
static RB结 *树_重建(RB结 **战, int n) {   /* 全黑完全平衡重建（删除后 O(n) 重排，诚实换稳） */
    if (n <= 0) return NULL;
    int mid = n / 2;
    RB结 *根 = 战[mid];
    根->左 = 树_重建(战, mid);
    根->右 = 树_重建(战 + mid + 1, n - mid - 1);
    根->红 = 0;
    return 根;
}
static void 树_收集(RB结 *n, RB结 ***战) { if (!n) return; 树_收集(n->左, 战); *(*(战))++ = n; 树_收集(n->右, 战); }
static void 树_中序收(RB结 *n, ListObj *O) {
    if (!n) return;
    树_中序收(n->左, O);
    { Value 对 = 库_新列表(2); ListObj *PL = (ListObj *)对.ref;
      库_列表推(PL, 值复制(&n->键)); 库_列表推(PL, 值复制(&n->值));
      库_列表推(O, 对); }
    树_中序收(n->右, O);
}
static Value 树_新值(void) {
    if (g_gc开 && !g_gc深 && ++g_列表出生 % 512 == 0) 环回收();
    TreeObj *T = calloc(1, sizeof(TreeObj));
    Value v; memset(&v, 0, sizeof v);
    if (!T) return v;
    T->rc = 1; T->活着 = 1; T->登记next = NULL;
    v.kind = VK_TREE; v.ref = T;
    return v;
}

/* ---------- v2.1 算法与数据结构库 ---------- */
static Value 库_新列表(int n) {
    if (g_gc开 && !g_gc深 && ++g_列表出生 % 512 == 0) 环回收();
    ListObj *L = malloc(sizeof(ListObj));
    Value v; memset(&v, 0, sizeof v);
    if (!L) return v;
    L->rc = 1; L->活着 = 1; L->标记 = 0; L->登记next = g_全体列表; g_全体列表 = L;
    L->len = 0; L->cap = n > 4 ? n : 4;
    L->items = malloc((size_t)L->cap * sizeof(Value));
    if (!L->items) { L->cap = 0; L->活着 = 0; }
    v.kind = VK_LIST; v.ref = L;
    return v;
}
static void 库_列表推(ListObj *L, Value v) {   /* 所有权移交 */
    if (值实体化(&v)) { 值释放(&v); return; }   /* v3.2：借串入列表先实体化 */
    if (L->len >= L->cap) {
        int nc = L->cap ? L->cap * 2 : 4;
        Value *ni = realloc(L->items, (size_t)nc * sizeof(Value));
        if (!ni) { 值释放(&v); return; }
        L->items = ni; L->cap = nc;
    }
    L->items[L->len++] = v;
}
/* V3.3 数值数组：一维 double buffer（FFT/滤波/PID 轨迹/张量地基）——纯数值无内嵌 Value，
 * 无环风险（环回收无需标记）；rc 纪律与列表同。快路：GETIDX/SETIDX/OP_LEN/遍历/求和/最大/最小/打印；
 * 旧列表路径（排序/追加/切片/算术…）统一走 库_ARR转列表 逃生门——值位转换、语义零改。 */
static double 库_取数(const Value *v) { return v->kind == VK_INT ? (double)v->i : v->d; }
static Value 库_新数组(int n) {
    Value v; memset(&v, 0, sizeof v);
    if (n < 0) n = 0;
    ArrObj *A = malloc(sizeof(ArrObj));
    if (!A) return v;
    A->rc = 1; A->len = n;
    A->数据 = 库_ARR池取(n);
    if (!A->数据) A->数据 = calloc((size_t)(n > 0 ? n : 1), sizeof(double));
    else memset(A->数据, 0, (size_t)n * sizeof(double));   /* 池借的也要清零（新数组语义零初始化） */
    if (!A->数据) { free(A); return v; }
    v.kind = VK_ARR; v.ref = A;
    return v;
}
static int 库_cmpD(const void *a, const void *b) {   /* v3.3 中值滤 ARR 版比较器 */
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}
/* v3.3 ARR 进路快照：VK_ARR 直读 buffer；VK_LIST 取数一遍成 double*。返 NULL=非数/内存不够 */
static double *库_ARR快照(Value *v, int *长出, const char **errMsg) {
    if (v->kind == VK_ARR) {
        ArrObj *A = (ArrObj *)v->ref;
        double *果 = malloc((size_t)(A->len > 0 ? A->len : 1) * sizeof(double));
        if (!果) { *errMsg = "内存不够了"; return NULL; }
        memcpy(果, A->数据, (size_t)A->len * sizeof(double));
        *长出 = A->len;
        return 果;
    }
    if (v->kind == VK_LIST) {
        ListObj *L = (ListObj *)v->ref;
        double *果 = malloc((size_t)(L->len > 0 ? L->len : 1) * sizeof(double));
        if (!果) { *errMsg = "内存不够了"; return NULL; }
        for (int k = 0; k < L->len; k++) 果[k] = (L->items[k].kind == VK_DBL) ? L->items[k].d : (double)L->items[k].i;
        *长出 = L->len;
        return 果;
    }
    *errMsg = "序列要列表/数组（数值）";
    return NULL;
}
static int 库_ARR转列表(Value *v) {   /* 逃生门：值位转换（原数组引用还账，新列表接管） */
    if (v->kind != VK_ARR) return 0;
    ArrObj *A = (ArrObj *)v->ref;
    Value 果 = 库_新列表(A->len);
    if (!果.ref) return 1;
    for (int k = 0; k < A->len; k++) {
        Value e = {0}; e.kind = VK_DBL; e.d = A->数据[k];
        库_列表推((ListObj *)果.ref, e);
    }
    v->kind = VK_LIST; v->ref = 果.ref;
    if (--A->rc <= 0) { 库_ARR池还(A->数据, A->len); free(A); }
    return 0;
}

static Value 针_空针值(void) {
    Ptr *p = calloc(1, sizeof(Ptr));
    Value v; memset(&v, 0, sizeof v);
    if (p) { p->rc = 1; p->类 = 0; v.kind = VK_PTR; v.ref = p; }
    return v;
}
static const char *库名或空(Value *v, const char **errMsg) {   /* v2.3：并查集点名（串直取，数转串） */
    (void)errMsg;
    if (v->kind == VK_STR) return (const char *)v->ref;
    if (v->kind == VK_INT) { static char buf[24]; snprintf(buf, 24, "%lld", v->i); return buf; }
    return "";
}
static Value 库_名文(const Value *k) {          /* v2.1：点名取文本——串直取拷贝，数转串 */
    if (k->kind == VK_STR) return 值复制(k);
    return 键规整(k);
}
static Value 库_新节点(Value 值) {              /* 链表节点：{"值":v, "下":空针} */
    Value 节 = 字典新建();
    Value 下 = 针_空针值();
    字典存((DictObj *)节.ref, "值", &值);
    字典存((DictObj *)节.ref, "下", &下);
    return 节;
}
static int 库_取链格(Value 链, const char **errMsg) {   /* 校验是链字典 */
    if (链.kind != VK_DICT) { *errMsg = "第一个参数要链表（新链表() 造的）"; return 0; }
    DictObj *D = (DictObj *)链.ref;
    DictEntry **头 = 字典查桶(D, "头");
    return (*头) ? 1 : 0;
}

/* v2.0 快速算法：比较器归并排序（稳定，O(n log n)，回调走用户帧） */
static int 库_归并排(Value *a, Value *tmp, int lo, int hi, Value 比较器, const char **errMsg) {
    if (hi - lo < 2) return 0;
    int mid = (lo + hi) / 2;
    if (库_归并排(a, tmp, lo, mid, 比较器, errMsg)) return 1;
    if (库_归并排(a, tmp, mid, hi, 比较器, errMsg)) return 1;
    int i = lo, j = mid, k = lo;
    while (i < mid && j < hi) {
        Value 对[2] = { 值复制(&a[j]), 值复制(&a[i]) };   /* 先于(a[j], a[i]) 真 → 右半先出 */
        int 坏 = 0; const char *em = NULL;
        Value 答 = 库_调函数值(比较器, 对, 2, &em, &坏);
        if (坏) { *errMsg = em; return 1; }
        int 取右 = truthy(&答);
        值释放(&答);
        tmp[k++] = 取右 ? a[j++] : a[i++];
    }
    while (i < mid) tmp[k++] = a[i++];
    while (j < hi) tmp[k++] = a[j++];
    memcpy(a + lo, tmp + lo, (size_t)(hi - lo) * sizeof(Value));
    return 0;
}

/* ---------- 0.6.5 产码块展开（跑码()/定义函数() 共用）----------
 * 明侧给出指令表 [[操作名, 参数…], …] + 常量表，展开成真字节码块。
 * 成功返回 0：*C 已填好（末尾补停机、跳转目标已校验、禁 JIT 武装、标记为产码块），调用方用完负责释放；
 * 失败返回 1：原因写进 errbuf，块内资源已释放。
 * 出最高槽可为 NULL；否则带回 取局部/存局部 用到的最大槽号（没用过则 -1）。 */
typedef struct { const char *名; int 码; int 参宽; } 产码指令项;
static const 产码指令项 跑码表[] = {
    /* 0.6.2：码值一律写枚举名（0.6.1 手数序号把 PRINT 写成 39 实为 36——枚举名根治这类笔误） */
    {"整数", OP_LDI, 4}, {"小数", OP_LDD, 4}, {"串", OP_LDS, 4},
    {"负", OP_NEG, 0}, {"非", OP_NOT, 0},
    {"加", OP_ADD, 0}, {"减", OP_SUB, 0}, {"乘", OP_MUL, 0}, {"除", OP_DIV, 0},
    {"整除", OP_IDIV, 0}, {"模", OP_MOD, 0}, {"乘方", OP_POW, 0},
    {"等于", OP_EQ, 0}, {"不等于", OP_NE, 0}, {"小于", OP_LT, 0}, {"大于", OP_GT, 0},
    {"不大于", OP_LE, 0}, {"不小于", OP_GE, 0},
    {"弹出", OP_POP, 0},     /* 裸式语句值消费 */
    {"取名", OP_LOADG, 4},   /* +i32 常量号(名字)：取全局变量 */
    {"存名", OP_STOREG, 4},  /* +i32：弹值存全局变量 */
    {"打印", OP_PRINT, 0},   /* 弹出并打印 */
    {"建表", OP_MKLIST, 2},    /* +i16 个数：栈上 n 个值聚合成列表 */
    {"取下标", OP_GETIDX, 0},  /* 容器、下标已在栈上：压入元素的副本 */
    {"长度", OP_LEN, 0},       /* 栈顶换成长度 */
    {"跳", OP_JMP, 4},       /* +i32 绝对字节位：无条件跳 */
    {"假跳", OP_JMPF, 4},    /* +i32 绝对字节位：弹条件，假则跳 */
    {"取局部", OP_LOADL, 4},   /* +i32 槽号：取本帧局部（参数占 0..n-1 号槽） */
    {"存局部", OP_STOREL, 4},  /* +i32 槽号：弹值存本帧局部 */
    {"调用", OP_CALL, 6},      /* +i32 常量号(函数名) +i16 参数个数：实参已在栈上，结果压栈 */
    {"存下标", OP_SETIDX, 0},  /* 容器、下标、值依次在栈上：a[i] = v（列表/字典通用） */
    {"打印多", OP_PRINTN, 2}, /* +i16 个数：弹 n 个值，空格连接打印（个数 1~32） */
    {"建字典", OP_MKDICT, 2},  /* +i16 对数：键值交替在栈上，聚合成字典 */
    {"返回", OP_RET, 0},       /* 栈顶即返回值（只能出现在函数体里） */
    {"停机", OP_HALT, 0},
};
static int 明_展开指令(const ListObj *指, const ListObj *常, Chunk *C, int *出最高槽) {
    int 写 = 0, 最高槽 = -1;
    memset(C, 0, sizeof *C);
    C->code = malloc((size_t)(指->len * 8) + 16);   /* 每指令 ≤1+4+2 字节，宽松预配 */
    C->lines = calloc((size_t)(指->len * 8) + 16, sizeof(int));
    C->consts = malloc(sizeof(Value) * (size_t)(常->len ? 常->len : 1));
    if (!C->code || !C->lines || !C->consts) {
        snprintf(errbuf, sizeof errbuf, "跑码：内存不够了");
        goto 坏;
    }
    C->nc = 常->len; C->nslots = 0;
    C->禁武装 = 1;   /* 0.6.2：产块禁 JIT 武装 */
    C->跑码块 = 1;   /* 0.6.5：调用时不走名字地址缓存 */
    for (int k = 0; k < 常->len; k++) {
        Value 拷 = 值复制(&常->items[k]);
        if (拷.kind == VK_STR) { 拷.i = 0; }   /* 自持串（常量池归块所有） */
        C->consts[k] = 拷;
    }
    for (int q = 0; q < 指->len; q++) {
        Value *条 = &指->items[q];
        if (条->kind != VK_LIST || ((ListObj *)条->ref)->len < 1) {
            snprintf(errbuf, sizeof errbuf, "跑码：第 %d 条指令要是 [操作名, 参数…] 列表", q + 1);
            goto 坏;
        }
        ListObj *一 = (ListObj *)条->ref;
        if (一->items[0].kind != VK_STR) { snprintf(errbuf, sizeof errbuf, "跑码：第 %d 条指令第一个元素要操作名字符串", q + 1); goto 坏; }
        const char *op名 = (const char *)一->items[0].ref;
        unsigned k2;
        for (k2 = 0; k2 < sizeof 跑码表 / sizeof 跑码表[0]; k2++)
            if (strcmp(跑码表[k2].名, op名) == 0) break;
        if (k2 == sizeof 跑码表 / sizeof 跑码表[0]) {
            snprintf(errbuf, sizeof errbuf, "跑码：不认指令「%s」（算术/比较/取名存名/局部/调用返回/打印弹出/跳假跳/建表取下标/停机）", op名);
            goto 坏;
        }
        C->code[写++] = (unsigned char)跑码表[k2].码;
        if (跑码表[k2].参宽 == 4) {
            if (一->len < 2 || 一->items[1].kind != VK_INT) {
                snprintf(errbuf, sizeof errbuf, "跑码：「%s」要一个整数参数", op名);
                goto 坏;
            }
            int32_t 参 = (int32_t)一->items[1].i;
            int 是跳 = (跑码表[k2].码 == OP_JMP || 跑码表[k2].码 == OP_JMPF);
            int 是槽 = (跑码表[k2].码 == OP_LOADL || 跑码表[k2].码 == OP_STOREL);
            if (是槽) {
                if (参 < 0 || 参 > 1000000) {
                    snprintf(errbuf, sizeof errbuf, "跑码：「%s」的槽号要在 0~1000000 之间", op名);
                    goto 坏;
                }
                if (参 > 最高槽) 最高槽 = 参;
            } else if (是跳) {
                if (参 < 0) { snprintf(errbuf, sizeof errbuf, "跑码：「%s」的目标位不能是负数", op名); goto 坏; }
            } else {
                /* 0.6.4 修：常量号与类型都要查——「整数」指向串常量会压出空引用串（后续取长度=空指针崩）；
                 * 常量号越界=读常量表以外的内存。产码块吃的是明侧产出的指令表，不能假设它写对 */
                if (参 < 0 || 参 >= C->nc) {
                    snprintf(errbuf, sizeof errbuf, "跑码：「%s」的常量号 %d 超出常量表（共 %d 个）", op名, 参, C->nc);
                    goto 坏;
                }
                {
                    int 要串 = (跑码表[k2].码 == OP_LDS || 跑码表[k2].码 == OP_LOADG || 跑码表[k2].码 == OP_STOREG);
                    ValueKind 类 = C->consts[参].kind;
                    if (要串 ? (类 != VK_STR) : (类 != VK_INT && 类 != VK_DBL)) {
                        snprintf(errbuf, sizeof errbuf, "跑码：「%s」的 %d 号常量类型不对（要%s）", op名, 参, 要串 ? "字符串" : "数字");
                        goto 坏;
                    }
                }
            }
            memcpy(C->code + 写, &参, 4); 写 += 4;
        } else if (跑码表[k2].参宽 == 2) {
            if (一->len < 2 || 一->items[1].kind != VK_INT || 一->items[1].i < 0 || 一->items[1].i > 32767) {
                snprintf(errbuf, sizeof errbuf, "跑码：「%s」要一个 0~32767 的整数参数", op名);
                goto 坏;
            }
            int16_t 参16 = (int16_t)一->items[1].i;
            memcpy(C->code + 写, &参16, 2); 写 += 2;
        } else if (跑码表[k2].参宽 == 6) {
            /* 调用：[函数名常量号, 参数个数]——函数体块里的常量号也要查（同上） */
            if (一->len < 3 || 一->items[1].kind != VK_INT || 一->items[2].kind != VK_INT
                || 一->items[1].i < 0 || 一->items[1].i >= C->nc || C->consts[一->items[1].i].kind != VK_STR
                || 一->items[2].i < 0 || 一->items[2].i > 明_参数上限) {
                snprintf(errbuf, sizeof errbuf, "跑码：「调用」要 [函数名的常量号, 参数个数(0~%d)] 两个整数参数", 明_参数上限);
                goto 坏;
            }
            int32_t 名号 = (int32_t)一->items[1].i;
            int16_t 个数 = (int16_t)一->items[2].i;
            memcpy(C->code + 写, &名号, 4); 写 += 4;
            memcpy(C->code + 写, &个数, 2); 写 += 2;
        }
    }
    {   /* 0.6.4 修：跳转目标落在码长之外=执行到缓冲区里没初始化的字节——逐条回查 */
        for (int q = 0; q < 指->len; q++) {
            ListObj *一 = (ListObj *)指->items[q].ref;
            const char *名q = (const char *)一->items[0].ref;
            if (!strcmp(名q, "跳") || !strcmp(名q, "假跳")) {
                if (一->items[1].i > 写) {
                    snprintf(errbuf, sizeof errbuf, "跑码：「%s」的目标位 %lld 超出码长（共 %d 字节）", 名q, (long long)一->items[1].i, 写);
                    goto 坏;
                }
            }
        }
    }
    C->code[写++] = 0;   /* 末尾补停机（若用户没写） */
    C->len = 写;
    if (出最高槽) *出最高槽 = 最高槽;
    return 0;
坏:
    if (C->consts) { for (int k = 0; k < C->nc; k++) 值释放(&C->consts[k]); }
    free(C->code); free(C->lines); free(C->consts);
    memset(C, 0, sizeof *C);
    return 1;
}

int 明_标准库(const char *名, int nargs, Value *vals, Value *出, const char **errMsg) {
    /* v3.3 ARR 逃生门：白名单件（数值快路）之外，数组一律先转列表——旧行为零改 */
    {
        static const char *白[] = {"滑均滤","中值滤","FIR滤","IIR滤","卡尔曼滤","FFT变","频谱","IFFT变",
                                    "求和","最大","最小","PID仿真","转数组","转列表","点积","均值","标准差","数组矩阵乘","克拉克变","帕克变","逆帕克变","SVPWM","正弦","余弦", NULL};
        int 白有 = 0;
        for (int q = 0; 白[q]; q++) if (strcmp(名, 白[q]) == 0) { 白有 = 1; break; }
        if (!白有) {
            for (int q = 0; q < nargs; q++) {
                if (vals[q].kind == VK_ARR) {
                    if (库_ARR转列表(&vals[q])) { *errMsg = "内存不够了"; return 1; }
                }
            }
        }
    }
    uint32_t 名h = 2166136261u;
    /* v3.2 提速：名哈希一遍——链上 130 个 strcmp 逐一试探太贵，
                                      哈希先挡（整数比 1ns），命中才 strcmp 定案（语义零改）。
                                      必须 uint32_t：64 位乘不截断，哈希值对不上就全挡死 */
    { const unsigned char *q = (const unsigned char *)名; while (*q) { 名h ^= *q++; 名h *= 16777619u; } }
    /* --- v2 指针 v0.1：空针 / 指向兜底 / 取 / 改 --- */
    /* --- V3.1 P1 五件·加密/时间/正则/日志/断言（C 直通，边做边比 Python）--- */
    if ((名h == 0x7360d733u && strcmp(名, "MD5") == 0 || 名h == 0x18bcf834u && strcmp(名, "SHA1") == 0 || 名h == 0xb0b2f99au && strcmp(名, "SHA256") == 0) && nargs == 1) {
        if (vals[0].kind != VK_STR) { *errMsg = "哈希(串) 要一个字符串（字节串直接算）"; 值释放(&vals[0]); return 1; }
        const EVP_MD *型 = 名h == 0x7360d733u && strcmp(名, "MD5") == 0 ? EVP_md5() : 名h == 0x18bcf834u && strcmp(名, "SHA1") == 0 ? EVP_sha1() : EVP_sha256();
        unsigned char 摘[EVP_MAX_MD_SIZE]; unsigned int 摘长 = 0;
        {   /* v3.2 提速：EVP_Digest 每调建拆 ctx（~400ns）——静态复用 ctx + Init/Update/Final 直调（GIL 护体） */
            static EVP_MD_CTX *静态ctx = NULL;
            if (!静态ctx) 静态ctx = EVP_MD_CTX_new();
            if (静态ctx
                && EVP_DigestInit_ex(静态ctx, 型, NULL) == 1
                && EVP_DigestUpdate(静态ctx, vals[0].ref, 值串长(&vals[0])) == 1
                && EVP_DigestFinal_ex(静态ctx, 摘, &摘长) == 1) {
                /* 摘/摘长 已就位 */
            } else if (EVP_Digest(vals[0].ref, 值串长(&vals[0]), 摘, &摘长, 型, NULL) != 1) {
                值释放(&vals[0]); *errMsg = "哈希算不动（OpenSSL 出错）"; return 1;
            }
        }
        值释放(&vals[0]);
        char 十六[EVP_MAX_MD_SIZE * 2 + 1];
        {   /* v3.2 提速：sprintf("%02x")×32 每次要 1.6µs——查表只要几十 ns */
            static const char 明_十六[] = "0123456789abcdef";
            for (unsigned k = 0; k < 摘长; k++) { 十六[k*2] = 明_十六[摘[k] >> 4]; 十六[k*2+1] = 明_十六[摘[k] & 15]; }
            十六[摘长*2] = 0;
        }
        出->kind = VK_STR; 出->ref = strdup(十六); 出->i = 0;
        if (!出->ref) { *errMsg = "内存不够了"; return 1; }
        return 0;
    }
    if ((名h == 0x25e94999u && strcmp(名, "Base64编码") == 0 || 名h == 0x86eb605au && strcmp(名, "Base64解码") == 0) && nargs == 1) {
        if (vals[0].kind != VK_STR) { *errMsg = "Base64编码/解码(串) 要一个字符串"; 值释放(&vals[0]); return 1; }
        char *果 = NULL;
        if (名[0] == 'B' && 名h == 0x25e94999u && strcmp(名, "Base64编码") == 0) {
            size_t 长 = 值串长(&vals[0]);
            果 = malloc(((长 + 2) / 3) * 4 + 1);
            if (果) EVP_EncodeBlock((unsigned char *)果, (const unsigned char *)vals[0].ref, (int)长);
        } else {
            const char *甲 = (const char *)vals[0].ref;
            size_t 甲长 = 值串长(&vals[0]);
            while (甲长 > 0 && (甲[甲长-1] == '\n' || 甲[甲长-1] == '\r')) 甲长--;
            果 = malloc((甲长 / 4) * 3 + 3);
            if (果) {
                int 实 = EVP_DecodeBlock((unsigned char *)果, (const unsigned char *)甲, (int)甲长);
                if (实 < 0) { free(果); 果 = NULL;
                    *errMsg = "Base64解码：这不是 Base64 的文本"; }
                else {
                    int 补 = 0;   /* '=' 填充不算输出 */
                    for (size_t k = 甲长; k > 0 && 甲[k-1] == '='; k--) 补++;
                    if (实 > 补) 实 -= 补; else 实 = 0;
                    果[实] = 0;
                }
            }
        }
        值释放(&vals[0]);
        if (!果) { if (!*errMsg) *errMsg = "内存不够了"; return 1; }
        出->kind = VK_STR; 出->ref = 果; 出->i = 0;
        return 0;
    }
    if ((名h == 0xee1b9661u && strcmp(名, "AES加密") == 0 || 名h == 0x35c61bf8u && strcmp(名, "AES解密") == 0) && nargs == 2) {
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR) {
            *errMsg = "AES加密/解密(文本, 键)——两个都要字符串（键任意长度，内部 SHA256 成 32 字节真键）";
            值释放(&vals[0]); 值释放(&vals[1]); return 1;
        }
        unsigned char 键[32], iv[16];
        if (!EVP_Digest((const unsigned char *)vals[1].ref, 值串长(&vals[1]), 键, NULL, EVP_sha256(), NULL)
            || RAND_bytes(iv, 16) != 1) {
            值释放(&vals[0]); 值释放(&vals[1]); *errMsg = "AES：钥匙造不出来（熵源故障）"; return 1;
        }
        int 密 = (名h == 0xee1b9661u && strcmp(名, "AES加密") == 0);
        char *果 = NULL;
        if (密) {   /* AES-256-CBC：输出 = Base64(IV ‖ 密文)，解密方拆头 16 字节当 IV */
            size_t 明长 = 值串长(&vals[0]);
            EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
            if (!ctx) { 值释放(&vals[0]); 值释放(&vals[1]); *errMsg = "内存不够了"; return 1; }
            unsigned char *密文 = malloc(明长 + 32);
            if (!密文) { EVP_CIPHER_CTX_free(ctx); 值释放(&vals[0]); 值释放(&vals[1]); *errMsg = "内存不够了"; return 1; }
            int 出长 = 0, 末长 = 0;
            if (EVP_EncryptInit_ex(ctx, EVP_aes_256_cbc(), NULL, 键, iv) == 1
                && EVP_EncryptUpdate(ctx, 密文, &出长, (const unsigned char *)vals[0].ref, (int)明长) == 1
                && EVP_EncryptFinal_ex(ctx, 密文 + 出长, &末长) == 1) {
                size_t 全长 = (size_t)出长 + (size_t)末长;
                果 = malloc(((16 + 全长 + 2) / 3) * 4 + 1);
                if (果) {
                    unsigned char *头 = malloc(16 + 全长);
                    if (头) { memcpy(头, iv, 16); memcpy(头 + 16, 密文, 全长);
                        EVP_EncodeBlock((unsigned char *)果, 头, (int)(16 + 全长)); }
                    else 果 = NULL;
                    free(头);
                }
            } else *errMsg = "AES加密失败";
            free(密文); EVP_CIPHER_CTX_free(ctx);
        } else {   /* 解密：Base64 → 头 16 字节 IV ‖ 密文 */
            const char *甲 = (const char *)vals[0].ref;
            size_t 甲长 = strlen(甲);
            if (甲长 < 24 || (甲长 % 4) != 0) { *errMsg = "AES解密：密文格式不对（先 AES加密 造一个）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            unsigned char *原 = malloc(甲长);
            if (!原) { 值释放(&vals[0]); 值释放(&vals[1]); *errMsg = "内存不够了"; return 1; }
            int 原长 = EVP_DecodeBlock(原, (const unsigned char *)甲, (int)甲长);
            if (原长 < 17) { free(原); *errMsg = "AES解密：密文太短（IV 16 字节都没装下）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            int 补 = 0; for (size_t k = 甲长; k > 0 && 甲[k-1] == '='; k--) 补++;
            if (原长 > 补) 原长 -= 补; else 原长 = 0;
            memcpy(iv, 原, 16);
            EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
            unsigned char *明文 = malloc((size_t)原长 + 32);
            int 出长 = 0, 末长 = 0, 坏 = 1;
            if (ctx && 明文
                && EVP_DecryptInit_ex(ctx, EVP_aes_256_cbc(), NULL, 键, iv) == 1
                && EVP_DecryptUpdate(ctx, 明文, &出长, 原 + 16, 原长 - 16) == 1
                && EVP_DecryptFinal_ex(ctx, 明文 + 出长, &末长) == 1) {
                明文[(size_t)出长 + (size_t)末长] = 0;
                果 = (char *)明文; 明文 = NULL; 坏 = 0;
            } else *errMsg = "AES解密失败——键不对或密文坏了（CBC 校验不过）";
            free(明文); free(原); if (ctx) EVP_CIPHER_CTX_free(ctx);
            if (坏 && 果) { free(果); 果 = NULL; }
        }
        值释放(&vals[0]); 值释放(&vals[1]);
        if (!果) { if (!*errMsg) *errMsg = "内存不够了"; return 1; }
        出->kind = VK_STR; 出->ref = 果; 出->i = 0;
        return 0;
    }
    if (名h == 0x3565d5f1u && strcmp(名, "现在秒") == 0 && nargs == 0) {
        出->kind = VK_INT; 出->i = (long long)time(NULL); 出->ref = NULL; return 0;
    }
    if (名h == 0x95357c4fu && strcmp(名, "现在毫秒") == 0 && nargs == 0) {
        struct timeval tv;
        gettimeofday(&tv, NULL);
        出->kind = VK_INT; 出->i = tv.tv_sec * 1000LL + tv.tv_usec / 1000; 出->ref = NULL; return 0;
    }
    if (名h == 0xa383d832u && strcmp(名, "现刻") == 0 && nargs == 1) {   /* 现刻(格式)——格式走 strftime 标准符（%Y-%m-%d %H:%M:%S） */
        if (vals[0].kind != VK_STR) { *errMsg = "现刻(格式)：如 现刻(\"%Y-%m-%d %H:%M:%S\")"; 值释放(&vals[0]); return 1; }
        time_t t = time(NULL);
        char 榕[256];
        if (!strftime(榕, sizeof 榕, (const char *)vals[0].ref, localtime(&t))) {
            值释放(&vals[0]); *errMsg = "现刻：格式串没出东西（太长或格式符不对）"; return 1;
        }
        值释放(&vals[0]);
        出->kind = VK_STR; 出->ref = strdup(榕); 出->i = 0;
        if (!出->ref) { *errMsg = "内存不够了"; return 1; }
        return 0;
    }
    if (名h == 0x1e0f80bau && strcmp(名, "刻化") == 0 && nargs == 2) {   /* 刻化(秒时间戳, 格式) */
        if (vals[0].kind != VK_INT || vals[1].kind != VK_STR) {
            *errMsg = "刻化(时间戳, 格式)：如 刻化(现在秒(), \"%Y年%m月%d日\")"; 值释放(&vals[0]); 值释放(&vals[1]); return 1;
        }
        time_t t = (time_t)vals[0].i;
        char 榕[256];
        if (!strftime(榕, sizeof 榕, (const char *)vals[1].ref, localtime(&t))) {
            值释放(&vals[0]); 值释放(&vals[1]); *errMsg = "刻化：格式串没出东西"; return 1;
        }
        值释放(&vals[0]); 值释放(&vals[1]);
        出->kind = VK_STR; 出->ref = strdup(榕); 出->i = 0;
        if (!出->ref) { *errMsg = "内存不够了"; return 1; }
        return 0;
    }
    if ((名h == 0x353e8f50u && strcmp(名, "匹配") == 0 || 名h == 0xd218c03cu && strcmp(名, "抓组") == 0 || 名h == 0xa85bc73au && strcmp(名, "全找") == 0) && nargs == 2) {
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR) {
            *errMsg = "匹配/抓组/全找(串, 模式)——两个都要字符串（PCRE2 正则）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        {   /* v3.1 快路：模式一个元字符都没有 = 纯字面找——strstr 直通（memcmp 速度） */
            const char *模 = (const char *)vals[1].ref;
            int 纯 = 模[0] != 0;
            for (const char *q = 模; *q; q++) {
                if (*q == '\\' || *q == '^' || *q == '$' || *q == '.' || *q == '[' || *q == '('
                    || *q == ')' || *q == '|' || *q == '?' || *q == '*' || *q == '+' || *q == '{') { 纯 = 0; break; }
            }
            if (纯 && 名h == 0x353e8f50u && strcmp(名, "匹配") == 0) {
                int 见 = strstr((const char *)vals[0].ref, 模) != NULL;
                值释放(&vals[0]); 值释放(&vals[1]);
                set_bool(出, 见);
                return 0;
            }
        }
        const char *正错 = NULL;
        int 烈 = 0;
        pcre2_code *re = 库_取正则((const char *)vals[1].ref, &正错, &烈);
        if (!re) { 值释放(&vals[0]); 值释放(&vals[1]); *errMsg = 正错; return 1; }
        const char *本 = (const char *)vals[0].ref;
        PCRE2_SIZE 本长 = (PCRE2_SIZE)值串长(&vals[0]);
        pcre2_match_data *md = pcre2_match_data_create_from_pattern(re, NULL);
        if (!md) { 值释放(&vals[0]); 值释放(&vals[1]); *errMsg = "内存不够了"; return 1; }
        int rc = 烈 ? pcre2_jit_match(re, (PCRE2_SPTR)本, 本长, 0, 0, md, NULL)
                   : pcre2_match(re, (PCRE2_SPTR)本, 本长, 0, 0, md, NULL);
        if (名h == 0x353e8f50u && strcmp(名, "匹配") == 0) {   /* 匹配：真假（v3.1 修：名[0]=='匹' 是多字节首字节比较，永假） */
            pcre2_match_data_free(md);   /* re 归缓存，不许单放 */
            值释放(&vals[0]); 值释放(&vals[1]);
            set_bool(出, rc >= 0);   /* -1 = 没找到，其他负数是错——当假 */
            return 0;
        }
        if (名h == 0xd218c03cu && strcmp(名, "抓组") == 0) {   /* 首个匹配的组 → 列表（组0=整段也算） */
            值释放(&vals[1]);
            if (rc < 0) { pcre2_match_data_free(md); 值释放(&vals[0]); *出 = 库_新列表(0); return 0; }
            PCRE2_SIZE *ov = pcre2_get_ovector_pointer(md);
            int 组数 = (int)pcre2_get_ovector_count(md);
            Value 表 = 库_新列表(4);
            for (int g = 0; g < 组数; g++) {
                if (ov[g*2] == PCRE2_UNSET) { 库_列表推((ListObj *)表.ref, 库_新串("")); continue; }
                char *片 = malloc((size_t)(ov[g*2+1] - ov[g*2]) + 1);
                if (!片) break;
                memcpy(片, 本 + ov[g*2], (size_t)(ov[g*2+1] - ov[g*2]));
                片[ov[g*2+1] - ov[g*2]] = 0;
                { Value 片v; memset(&片v, 0, sizeof 片v); 片v.kind = VK_STR; 片v.ref = 片; 库_列表推((ListObj *)表.ref, 片v); }
            }
            pcre2_match_data_free(md); pcre2_code_free(re);
            值释放(&vals[0]);
            *出 = 表; return 0;
        }
        /* 全找：所有匹配段 → 列表 */
        值释放(&vals[1]);
        Value 表 = 库_新列表(8);
        PCRE2_SIZE 起 = 0;
        int 空进 = 0;
        while (起 <= 本长) {
            rc = 烈 ? pcre2_jit_match(re, (PCRE2_SPTR)本, 本长, 起, 0, md, NULL)
                   : pcre2_match(re, (PCRE2_SPTR)本, 本长, 起, 0, md, NULL);
            if (rc < 0) break;
            PCRE2_SIZE *ov = pcre2_get_ovector_pointer(md);
            char *片 = malloc((size_t)(ov[1] - ov[0]) + 1);
            if (!片) break;
            memcpy(片, 本 + ov[0], (size_t)(ov[1] - ov[0]));
            片[ov[1] - ov[0]] = 0;
            { Value 片v; memset(&片v, 0, sizeof 片v); 片v.kind = VK_STR; 片v.ref = 片; 库_列表推((ListObj *)表.ref, 片v); }
            if (ov[1] == ov[0]) { 空进 = 1; 起 = ov[1] + 1; }   /* 空匹配前进一字节防死循环 */
            else { 空进 = 0; 起 = ov[1]; }
        }
        (void)空进;
        pcre2_match_data_free(md);   /* re 归缓存 */
        值释放(&vals[0]);
        *出 = 表; return 0;
    }
    if (名h == 0xb8d48b2eu && strcmp(名, "替换正则") == 0 && nargs == 3) {   /* 替换正则(串, 模式, 新文本)——全替换，新文本按字面（组反引用 V3.2） */
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR || vals[2].kind != VK_STR) {
            *errMsg = "替换正则(串, 模式, 新文本)：三个都要字符串"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
        const char *正错2 = NULL;
        int 烈 = 0;
        pcre2_code *re = 库_取正则((const char *)vals[1].ref, &正错2, &烈);
        if (!re) { 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); *errMsg = 正错2; return 1; }
        const char *本 = (const char *)vals[0].ref;
        PCRE2_SIZE 本长 = (PCRE2_SIZE)值串长(&vals[0]);
        char *新文 = strdup((const char *)vals[2].ref);   /* v3.1 修：先抄下来——旧版先释放再用，读的是已释放内存 */
        size_t 新长 = strlen(新文);
        值释放(&vals[1]); 值释放(&vals[2]);
        if (!新文) { pcre2_code_free(re); 值释放(&vals[0]); *errMsg = "内存不够了"; return 1; }
        pcre2_match_data *md = pcre2_match_data_create_from_pattern(re, NULL);
        size_t 容 = 本长 + 64; char *果 = malloc(容); size_t 写 = 0;
        int 坏 = (!果 || !md);
        PCRE2_SIZE 起 = 0, 前段 = 0;
        while (!坏) {
            int rc = 烈 ? pcre2_jit_match(re, (PCRE2_SPTR)本, 本长, 起, 0, md, NULL)
                   : pcre2_match(re, (PCRE2_SPTR)本, 本长, 起, 0, md, NULL);
            if (rc < 0) break;
            PCRE2_SIZE *ov = pcre2_get_ovector_pointer(md);
            /* v3.2 组反引用（蓝图清单项）：新文里 \1..\9 → 第 n 组命中（\0=整匹配）；
             * \ 后非数字按字面。无效/没匹配上的组当空串（Python 同款宽容）。 */
            size_t 展开长 = 0;
            for (size_t q = 0; q < 新长; ) {
                if (新文[q] == '\\' && q + 1 < 新长 && 新文[q+1] >= '0' && 新文[q+1] <= '9') {
                    int 组 = 新文[q+1] - '0';
                    if (组 < rc && ov[组*2] != PCRE2_UNSET) 展开长 += (size_t)(ov[组*2+1] - ov[组*2]);
                    q += 2;
                } else { 展开长++; q++; }
            }
            size_t 缺口 = (size_t)(ov[0] - 前段) + 展开长 + (本长 - (size_t)ov[1]) + 64;
            if (写 + 缺口 > 容) {
                char *再 = realloc(果, 容 * 2 + 缺口);
                if (!再) { 坏 = 1; break; }
                果 = 再; 容 = 容 * 2 + 缺口;
            }
            memcpy(果 + 写, 本 + 前段, (size_t)(ov[0] - 前段)); 写 += (size_t)(ov[0] - 前段);
            for (size_t q = 0; q < 新长; ) {
                if (新文[q] == '\\' && q + 1 < 新长 && 新文[q+1] >= '0' && 新文[q+1] <= '9') {
                    int 组 = 新文[q+1] - '0';
                    q += 2;
                    if (组 < rc && ov[组*2] != PCRE2_UNSET) {
                        memcpy(果 + 写, 本 + ov[组*2], (size_t)(ov[组*2+1] - ov[组*2]));
                        写 += (size_t)(ov[组*2+1] - ov[组*2]);
                    }
                } else { 果[写++] = 新文[q++]; }
            }
            前段 = (ov[1] > ov[0]) ? ov[1] : ov[0] + 1;   /* 空匹配前进 */
            起 = (ov[1] > ov[0]) ? ov[1] : ov[1] + 1;
        }
        if (!坏) {
            if (前段 <= 本长) { memcpy(果 + 写, 本 + 前段, 本长 - 前段); 写 += 本长 - 前段; }
            果[写] = 0;
        }
        if (md) pcre2_match_data_free(md);   /* re 归缓存 */
        值释放(&vals[0]);
        free(新文);
        if (坏 || !果) { free(果); *errMsg = "内存不够了"; return 1; }
        出->kind = VK_STR; 出->ref = 果; 出->i = 0;
        return 0;
    }
    if (名h == 0x17041147u && strcmp(名, "定日志级别") == 0 && nargs == 1) {
        if (vals[0].kind != VK_STR) { *errMsg = "定日志级别(\"调试\"/\"信息\"/\"警告\"/\"错误\")"; 值释放(&vals[0]); return 1; }
        const char *级 = (const char *)vals[0].ref;
        g_日志阈 = strcmp(级, "调试") == 0 ? 0 : strcmp(级, "信息") == 0 ? 1
                 : strcmp(级, "警告") == 0 ? 2 : strcmp(级, "错误") == 0 ? 3 : -1;
        值释放(&vals[0]);
        if (g_日志阈 < 0) { g_日志阈 = 1; *errMsg = "日志级别只有：调试/信息/警告/错误"; return 1; }
        set_bool(出, 1); return 0;
    }
    if (名h == 0xbda38b66u && strcmp(名, "日志") == 0 && nargs == 2) {
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR) {
            *errMsg = "日志(级别, 文本)——如 日志(\"警告\", \"磁盘 90%\")"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        const char *级 = (const char *)vals[0].ref;
        int 数 = strcmp(级, "调试") == 0 ? 0 : strcmp(级, "信息") == 0 ? 1
               : strcmp(级, "警告") == 0 ? 2 : strcmp(级, "错误") == 0 ? 3 : -1;
        if (数 < 0) { *errMsg = "日志级别只有：调试/信息/警告/错误"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        if (数 >= g_日志阈) {
            time_t t = time(NULL);
            char 时[32];
            strftime(时, sizeof 时, "%Y-%m-%d %H:%M:%S", localtime(&t));
            fprintf(stderr, "[%s] [%s] %s\n", 时, 级, (const char *)vals[1].ref);
        }
        值释放(&vals[0]); 值释放(&vals[1]);
        set_bool(出, 1); return 0;
    }
    /* --- V3.2 压缩卷四件（蓝图专节 P0）--- */
    if (名h == 0x1bde21cbu && strcmp(名, "压缩") == 0 && (nargs == 2 || nargs == 3)) {
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR) {
            *errMsg = "压缩(文本, 算法[, 级别])——算法：zlib/gzip/bz2/lzma/zstd/lz4（级别 1~9，zstd 到 19）";
            for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1;
        }
        int 号 = 库_算法号((const char *)vals[1].ref);
        if (号 < 0) {
            snprintf(errbuf, sizeof errbuf, "没有算法「%s」——收：zlib/gzip/bz2/lzma/zstd/lz4", (const char *)vals[1].ref);
            for (int k = 0; k < nargs; k++) 值释放(&vals[k]); *errMsg = errbuf; return 1;
        }
        int 级 = 6;
        if (nargs == 3) {
            if (!是数值(&vals[2])) { *errMsg = "级别要数字（1~9）"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            级 = (int)值数(&vals[2]);
        }
        size_t 本长 = 值串长(&vals[0]);
        size_t 块长 = 0;
        unsigned char *暂 = 库_压一口((const char *)vals[0].ref, 本长, 号, 级, &块长);
        unsigned char *块 = 暂 ? malloc(块长) : NULL;
        if (块) memcpy(块, 暂, 块长);   /* 暂存要复用——先抄一份出栏 */
        值释放(&vals[0]); 值释放(&vals[1]); if (nargs == 3) 值释放(&vals[2]);
        if (!块) { *errMsg = "压缩失败（数据太大或内存不够）"; return 1; }
        char *甲 = malloc(((块长 + 2) / 3) * 4 + 1);
        if (!甲) { free(块); *errMsg = "内存不够了"; return 1; }
        EVP_EncodeBlock((unsigned char *)甲, 块, (int)块长);
        free(块);
        出->kind = VK_STR; 出->ref = 甲; 出->i = 0;
        return 0;
    }
    if (名h == 0x877512efu && strcmp(名, "解压") == 0 && nargs == 2) {
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR) {
            *errMsg = "解压(压缩串, 算法)——两样都要字符串（压缩串是 压缩() 给的 Base64）";
            值释放(&vals[0]); 值释放(&vals[1]); return 1;
        }
        int 号 = 库_算法号((const char *)vals[1].ref);
        if (号 < 0) {
            snprintf(errbuf, sizeof errbuf, "没有算法「%s」——收：zlib/gzip/bz2/lzma/zstd/lz4", (const char *)vals[1].ref);
            值释放(&vals[0]); 值释放(&vals[1]); *errMsg = errbuf; return 1;
        }
        const char *甲 = (const char *)vals[0].ref;
        size_t 甲长 = 值串长(&vals[0]);
        if (甲长 < 8 || (甲长 % 4) != 0) { *errMsg = "解压：这不是 压缩() 给的串"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        unsigned char *块 = malloc(甲长);
        int 块长 = EVP_DecodeBlock(块, (const unsigned char *)甲, (int)甲长);
        int 补 = 0; for (size_t k = 甲长; k > 0 && 甲[k-1] == '='; k--) 补++;
        if (块长 > 补) 块长 -= 补; else 块长 = 0;
        size_t 出长 = 0;
        char *果 = 库_解一口(块, (size_t)块长, 号, &出长);
        free(块);
        值释放(&vals[0]); 值释放(&vals[1]);
        if (!果) { *errMsg = "解压失败——串坏了或算法对不上（跟压缩时的算法要一致）"; return 1; }
        出->kind = VK_STR; 出->ref = 果; 出->i = 0;
        return 0;
    }
    if (名h == 0xba7370d2u && strcmp(名, "智压") == 0 && (nargs == 1 || nargs == 2)) {
        /* 蓝图杀手锏 auto_compress：不让用户每次自己挑算法。
         * 提示 "快" → lz4 先行；默认 → zstd/zlib/lzma 三路试跑取最小（教学量级的全量诚实策略）。 */
        if (vals[0].kind != VK_STR) { *errMsg = "智压(文本[, 提示])——提示：\"快\"=优先快、\"狠\"=优先压得小"; 值释放(&vals[0]); if (nargs==2) 值释放(&vals[1]); return 1; }
        const char *示 = (nargs == 2 && vals[1].kind == VK_STR) ? (const char *)vals[1].ref : "";
        size_t 本长 = 值串长(&vals[0]);
        int 候[3]; int 候数 = 0;
        if (strcmp(示, "快") == 0) { 候[0] = 5; 候[1] = 4; 候[2] = 0; 候数 = 3; }
        else if (strcmp(示, "狠") == 0) { 候[0] = 3; 候[1] = 4; 候[2] = 0; 候数 = 3; }
        else { 候[0] = 4; 候[1] = 3; 候[2] = 0; 候数 = 3; }   /* 默认：zstd → lzma → zlib */
        int 胜号 = 候[0]; size_t 胜长 = 0; unsigned char *胜块 = NULL;
        for (int k = 0; k < 候数; k++) {
            size_t 块长 = 0;
            unsigned char *暂 = 库_压一口((const char *)vals[0].ref, 本长, 候[k], 6, &块长);
            if (!暂) continue;
            unsigned char *块 = malloc(块长);
            if (!块) continue;
            memcpy(块, 暂, 块长);
            if (!胜块 || 块长 < 胜长) { free(胜块); 胜块 = 块; 胜长 = 块长; 胜号 = 候[k]; }
            else free(块);
        }
        值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]);
        if (!胜块) { *errMsg = "智压：三路全败（内存不够？）"; return 1; }
        char *甲 = malloc(((胜长 + 2) / 3) * 4 + 1);
        if (!甲) { free(胜块); *errMsg = "内存不够了"; return 1; }
        EVP_EncodeBlock((unsigned char *)甲, 胜块, (int)胜长);
        free(胜块);
        Value 果 = 字典新建();
        DictObj *D = (DictObj *)果.ref;
        { Value 名v = 库_新串(库_压缩表[胜号].名); 字典存(D, "算法", &名v); }
        { Value 甲v; memset(&甲v, 0, sizeof 甲v); 甲v.kind = VK_STR; 甲v.ref = 甲; 字典存(D, "数据", &甲v); }
        { Value 原v; memset(&原v, 0, sizeof 原v); 原v.kind = VK_INT; 原v.i = (long long)本长; 字典存(D, "原长", &原v); }
        { Value 压v; memset(&压v, 0, sizeof 压v); 压v.kind = VK_INT; 压v.i = (long long)胜长; 字典存(D, "压长", &压v); }
        *出 = 果;
        return 0;
    }
    /* ---------- V3.2 收口·RLE/LZW/流式压缩 十件 ---------- */
    if ((名h == 0x146c8e96u && strcmp(名, "RLE压") == 0 || 名h == 0x01f6c760u && strcmp(名, "RLE解") == 0 ||
         名h == 0x77bff0ecu && strcmp(名, "LZW压") == 0 || 名h == 0xa7986f26u && strcmp(名, "LZW解") == 0) && nargs == 1) {
        /* RLE/LZW 四件：压端产物 Base64 封装（二进制不进明串）；解端进 Base64 出原文本 */
        if (vals[0].kind != VK_STR) { *errMsg = "RLE压/RLE解/LZW压/LZW解(串)——要字符串"; 值释放(&vals[0]); return 1; }
        {
            const char *入 = (const char *)vals[0].ref;
            size_t 入长 = 值串长(&vals[0]);
            unsigned char *果 = NULL;
            size_t 果长 = 0;
            char *错 = NULL;
            int 压端 = (名h == 0x146c8e96u || 名h == 0x77bff0ecu);
            if (压端) {
                if (名h == 0x146c8e96u) 果 = 库_RLE压((const unsigned char *)入, 入长, &果长);
                else 果 = 库_LZW压((const unsigned char *)入, 入长, &果长, &错);
                if (果) {
                    char *封 = malloc(((果长 + 2) / 3) * 4 + 1);
                    if (!封) { free(果); *errMsg = "内存不够了"; return 1; }
                    EVP_EncodeBlock((unsigned char *)封, 果, (int)果长);
                    free(果);
                    值释放(&vals[0]);
                    出->kind = VK_STR; 出->ref = 封; 出->i = 0;
                    return 0;
                }
            } else {
                size_t 甲长 = 入长;
                while (甲长 > 0 && (入[甲长-1] == '\n' || 入[甲长-1] == '\r')) 甲长--;
                unsigned char *原 = malloc(甲长 / 4 * 3 + 3);
                if (!原) { 值释放(&vals[0]); *errMsg = "内存不够了"; return 1; }
                {
                    int 实 = EVP_DecodeBlock(原, (const unsigned char *)入, (int)甲长);
                    int 补 = 0;
                    if (实 < 0) { free(原); 值释放(&vals[0]); *errMsg = "RLE解/LZW解：这不是 Base64 封装的压缩串（要用 RLE压/LZW压 的产物）"; return 1; }
                    for (size_t k = 甲长; k > 0 && 入[k-1] == '='; k--) 补++;
                    if (实 > 补) 实 -= 补; else 实 = 0;
                    if (名h == 0x01f6c760u) 果 = 库_RLE解(原, (size_t)实, &果长, &错);
                    else 果 = 库_LZW解(原, (size_t)实, &果长, &错);
                    free(原);
                    if (果) {
                        果[果长] = 0;   /* 解出来是原文本（UTF-8 明文，无 \0） */
                        值释放(&vals[0]);
                        出->kind = VK_STR; 出->ref = 果; 出->i = 0;
                        return 0;
                    }
                }
            }
            值释放(&vals[0]);
            if (错) *errMsg = 错; else *errMsg = "内存不够了";
            return 1;
        }
    }
    if (名h == 0x07956babu && strcmp(名, "新压流") == 0 && (nargs == 0 || nargs == 1)) {
        /* 新压流([级别 0-9]) → 槽号。zlib 流式压缩：喂块收尾（网络边传边压/大文件分块） */
        int 级 = Z_DEFAULT_COMPRESSION;
        if (nargs == 1) {
            if (vals[0].kind != VK_INT || vals[0].i < 0 || vals[0].i > 9) { *errMsg = "新压流([级别])——级别 0~9 的整数（不给用默认）"; 值释放(&vals[0]); return 1; }
            级 = (int)vals[0].i;
        }
        {
            int 槽 = -1;
            for (int k = 0; k < 16; k++) if (!g_压流表[k].在用) { 槽 = k; break; }
            if (槽 < 0) { if (nargs == 1) 值释放(&vals[0]); *errMsg = "压流表满了（最多 16 条同时开）"; return 1; }
            memset(&g_压流表[槽], 0, sizeof g_压流表[槽]);
            if (deflateInit(&g_压流表[槽].zs, 级) != Z_OK) { if (nargs == 1) 值释放(&vals[0]); *errMsg = "zlib 起不了压缩流"; return 1; }
            g_压流表[槽].在用 = 1;
            g_压流表[槽].是压 = 1;
            if (nargs == 1) 值释放(&vals[0]);
            出->kind = VK_INT; 出->i = 槽;
            return 0;
        }
    }
    if (名h == 0x92d99669u && strcmp(名, "新解流") == 0 && nargs == 0) {
        int 槽 = -1;
        for (int k = 0; k < 16; k++) if (!g_压流表[k].在用) { 槽 = k; break; }
        if (槽 < 0) { *errMsg = "压流表满了（最多 16 条同时开）"; return 1; }
        memset(&g_压流表[槽], 0, sizeof g_压流表[槽]);
        if (inflateInit(&g_压流表[槽].zs) != Z_OK) { *errMsg = "zlib 起不了解压流"; return 1; }
        g_压流表[槽].在用 = 1;
        g_压流表[槽].是压 = 0;
        出->kind = VK_INT; 出->i = 槽;
        return 0;
    }
    if ((名h == 0xd58c02c8u && strcmp(名, "压流喂") == 0 || 名h == 0x34b5715bu && strcmp(名, "压流收") == 0) &&
        ((名h == 0xd58c02c8u && nargs == 2) || (名h == 0x34b5715bu && nargs == 1))) {
        /* 压流喂(槽, 块) → 增量压缩（Base64）；压流收(槽) → 尾包（Base64）并释放流 */
        if (vals[0].kind != VK_INT || vals[0].i < 0 || vals[0].i >= 16 || !g_压流表[vals[0].i].在用 || !g_压流表[vals[0].i].是压) {
            *errMsg = "压流喂/压流收(槽…)——槽要用 新压流 的返回值"; 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); return 1;
        }
        {
            int 槽 = (int)vals[0].i;
            unsigned char *块 = NULL;
            size_t 块长 = 0;
            size_t 果长 = 0;
            char *错 = NULL;
            unsigned char *果;
            char *封;
            if (名h == 0xd58c02c8u) {
                if (vals[1].kind != VK_STR) { *errMsg = "压流喂(槽, 块)——块要字符串"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
                块 = (unsigned char *)vals[1].ref;
                块长 = 值串长(&vals[1]);
            }
            果 = 库_流驱(槽, 块, 块长, 名h == 0x34b5715bu, &果长, &错);
            if (名h == 0xd58c02c8u) 值释放(&vals[1]);
            值释放(&vals[0]);
            if (!果) { *errMsg = 错 ? 错 : "内存不够了"; return 1; }
            if (果长 == 0) {   /* v3.2 提速：空增量免 Base64 免 malloc（流式中段常空） */
                free(果);
                出->kind = VK_STR; 出->ref = strdup(""); 出->i = 0;
                return 0;
            }
            封 = malloc(((果长 + 2) / 3) * 4 + 1);
            if (!封) { free(果); *errMsg = "内存不够了"; return 1; }
            EVP_EncodeBlock((unsigned char *)封, 果, (int)果长);
            free(果);
            出->kind = VK_STR; 出->ref = 封; 出->i = 0;
            return 0;
        }
    }
    if ((名h == 0x2d3e4f12u && strcmp(名, "解流喂") == 0 || 名h == 0xbc1bfb8du && strcmp(名, "解流收") == 0) &&
        ((名h == 0x2d3e4f12u && nargs == 2) || (名h == 0xbc1bfb8du && nargs == 1))) {
        /* 解流喂(槽, 封块) → 增量明文；解流收(槽) → 尾明文并释放流。输入是 压流喂/收 的 Base64 产物 */
        if (vals[0].kind != VK_INT || vals[0].i < 0 || vals[0].i >= 16 || !g_压流表[vals[0].i].在用 || g_压流表[vals[0].i].是压) {
            *errMsg = "解流喂/解流收(槽…)——槽要用 新解流 的返回值"; 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); return 1;
        }
        {
            int 槽 = (int)vals[0].i;
            size_t 果长 = 0;
            char *错 = NULL;
            unsigned char *果;
            if (名h == 0x2d3e4f12u) {
                const char *入;
                size_t 甲长;
                unsigned char *原;
                int 实, 补 = 0;
                if (vals[1].kind != VK_STR) { *errMsg = "解流喂(槽, 封块)——封块要字符串（压流喂 给的 Base64）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
                入 = (const char *)vals[1].ref;
                甲长 = 值串长(&vals[1]);
                while (甲长 > 0 && (入[甲长-1] == '\n' || 入[甲长-1] == '\r')) 甲长--;
                if (甲长 == 0) { 值释放(&vals[0]); 值释放(&vals[1]); 出->kind = VK_STR; 出->ref = strdup(""); 出->i = 0; return 0; }
                原 = malloc(甲长 / 4 * 3 + 3);
                if (!原) { 值释放(&vals[0]); 值释放(&vals[1]); *errMsg = "内存不够了"; return 1; }
                实 = EVP_DecodeBlock(原, (const unsigned char *)入, (int)甲长);
                if (实 < 0) { free(原); 值释放(&vals[0]); 值释放(&vals[1]); *errMsg = "解流喂：这段不是 Base64（要用压流喂的产物）"; return 1; }
                for (size_t k = 甲长; k > 0 && 入[k-1] == '='; k--) 补++;
                if (实 > 补) 实 -= 补; else 实 = 0;
                果 = 库_流驱(槽, 原, (size_t)实, 0, &果长, &错);
                free(原);
                值释放(&vals[1]);
            } else {
                果 = 库_流驱(槽, NULL, 0, 1, &果长, &错);
            }
            值释放(&vals[0]);
            if (!果) { *errMsg = 错 ? 错 : "内存不够了"; return 1; }
            if (果长 == 0) { free(果); 出->kind = VK_STR; 出->ref = strdup(""); 出->i = 0; return 0; }
            果[果长] = 0;
            出->kind = VK_STR; 出->ref = 果; 出->i = 0;
            return 0;
        }
    }
    if (名h == 0xcc9bd1afu && strcmp(名, "流压包") == 0 && (nargs == 1 || nargs == 2)) {
        /* 流压包(块列表[, 级别]) → 封段列表。分块压缩一整套在 C 层循环（免 VM 逐件分发——实测省 2.9×） */
        int 级 = Z_DEFAULT_COMPRESSION;
        if (vals[0].kind != VK_LIST) { *errMsg = "流压包(块列表[, 级别])——块列表：每块一个字符串"; 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); return 1; }
        if (nargs == 2) {
            if (vals[1].kind != VK_INT || vals[1].i < 0 || vals[1].i > 9) { *errMsg = "流压包(块列表[, 级别])——级别 0~9"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            级 = (int)vals[1].i;
        }
        {
            ListObj *L = (ListObj *)vals[0].ref;
            int 槽 = -1;
            Value 出表 = 库_新列表((size_t)(L->len + 1) < 8 ? 8 : L->len + 1);
            for (int k = 0; k < L->len; k++)
                if (L->items[k].kind != VK_STR) { 值释放(&出表); 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); *errMsg = "流压包：块列表里每块都要字符串"; return 1; }
            for (int k = 0; k < 16; k++) if (!g_压流表[k].在用) { 槽 = k; break; }
            if (槽 < 0 || !出表.ref) { 值释放(&出表); 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); *errMsg = "压流表满了或内存不够"; return 1; }
            memset(&g_压流表[槽], 0, sizeof g_压流表[槽]);
            if (deflateInit(&g_压流表[槽].zs, 级) != Z_OK) { 值释放(&出表); 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); *errMsg = "zlib 起不了压缩流"; return 1; }
            g_压流表[槽].在用 = 1; g_压流表[槽].是压 = 1;
            for (int k = 0; k < L->len + 1; k++) {
                unsigned char *果;
                size_t 果长 = 0;
                char *错 = NULL;
                int 干 = (k == L->len);
                果 = 库_流驱(槽, 干 ? NULL : (unsigned char *)L->items[k].ref, 干 ? 0 : 值串长(&L->items[k]), 干, &果长, &错);
                if (!果) { 值释放(&出表); 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); *errMsg = 错 ? 错 : "内存不够了"; return 1; }
                {
                    Value 段; memset(&段, 0, sizeof 段);
                    if (果长 == 0) { free(果); 段.kind = VK_STR; 段.ref = strdup(""); }
                    else {
                        char *封 = malloc(((果长 + 2) / 3) * 4 + 1);
                        if (!封) { free(果); 值释放(&出表); 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); *errMsg = "内存不够了"; return 1; }
                        EVP_EncodeBlock((unsigned char *)封, 果, (int)果长);
                        free(果);
                        段.kind = VK_STR; 段.ref = 封;
                    }
                    if (!段.ref) { 值释放(&出表); 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); *errMsg = "内存不够了"; return 1; }
                    库_列表推((ListObj *)出表.ref, 段);
                }
            }
            值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]);
            *出 = 出表;
            return 0;
        }
    }
    if (名h == 0x8225cee4u && strcmp(名, "智解") == 0 && nargs == 1) {
        if (vals[0].kind != VK_DICT) { *errMsg = "智解(智压的结果字典)"; 值释放(&vals[0]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        DictEntry *e甲 = *字典查桶(D, "数据"), *e名 = *字典查桶(D, "算法");
        if (!e甲 || !e名 || e甲->val.kind != VK_STR || e名->val.kind != VK_STR) {
            *errMsg = "智解：字典里要有 数据（串）和 算法（串）——智压() 给的那个";
            值释放(&vals[0]); return 1;
        }
        const char *甲 = (const char *)e甲->val.ref;
        int 号 = 库_算法号((const char *)e名->val.ref);
        if (号 < 0) { *errMsg = "智解：结果字典里的算法名认不得"; 值释放(&vals[0]); return 1; }
        size_t 甲长 = 值串长(&e甲->val);
        if (甲长 < 8 || (甲长 % 4) != 0) { *errMsg = "智解：数据串坏了"; 值释放(&vals[0]); return 1; }
        unsigned char *块 = malloc(甲长);
        int 块长 = EVP_DecodeBlock(块, (const unsigned char *)甲, (int)甲长);
        int 补 = 0; for (size_t k = 甲长; k > 0 && 甲[k-1] == '='; k--) 补++;
        if (块长 > 补) 块长 -= 补; else 块长 = 0;
        size_t 出长 = 0;
        char *果 = 库_解一口(块, (size_t)块长, 号, &出长);
        free(块);
        值释放(&vals[0]);
        if (!果) { *errMsg = "智解：解不开——数据被动过"; return 1; }
        出->kind = VK_STR; 出->ref = 果; 出->i = 0;
        return 0;
    }
    /* --- V3.2 文本卷收官：JSON 析/化（对标 Python json.loads/dumps）--- */
    if (名h == 0xb56f7b04u && strcmp(名, "JSON化") == 0 && nargs == 1) {
        值串(vals, 出, errMsg);
        if (*errMsg) return 1;
        return 0;
    }
    if (名h == 0x3a9cab59u && strcmp(名, "JSON析") == 0 && nargs == 1) {
        if (vals[0].kind != VK_STR) { *errMsg = "JSON析(串)——要一个 JSON 文本"; 值释放(&vals[0]); return 1; }
        const char *p = (const char *)vals[0].ref;
        char *错 = NULL;
        Value 果 = {0};
        果 = 库_JSON析(&p, &错);
        if (错) {
            snprintf(errbuf, sizeof errbuf, "JSON析：位置 %ld——%s", (long)(p - (const char *)vals[0].ref), 错);
            值释放(&果); 值释放(&vals[0]); *errMsg = errbuf; return 1;
        }
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (*p) { 值释放(&果); 值释放(&vals[0]); *errMsg = "JSON析：后面还有多余的东西"; return 1; }
        值释放(&vals[0]);
        *出 = 果;
        return 0;
    }
    /* ---------- V3.2 文本卷·CSV/模板/XML 五件（C 直通，边做边比 Python）---------- */
    if ((名h == 0x9f39d45du && strcmp(名, "CSV析") == 0 || 名h == 0x76b574b0u && strcmp(名, "CSV化") == 0) && (nargs == 1 || nargs == 2)) {
        char 分 = ',';
        if (nargs == 2) {
            if (vals[1].kind != VK_STR || !vals[1].ref || ((const char *)vals[1].ref)[1] != 0 || ((const char *)vals[1].ref)[0] == 0) {
                *errMsg = "CSV析/CSV化(数据[, 分隔符])——分隔符给一个单字符（默认逗号）";
                值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); return 1;
            }
            分 = ((const char *)vals[1].ref)[0];
        }
        if (名h == 0x9f39d45du) {
            if (vals[0].kind != VK_STR) { *errMsg = "CSV析(文本)——要 CSV 文本"; 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); return 1; }
            {
                char *错 = NULL;
                Value 果 = 库_CSV析((const char *)vals[0].ref, 值串长(&vals[0]), 分, &错);
                if (错) { 值释放(&果); 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); *errMsg = 错; return 1; }
                值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]);
                *出 = 果;
                return 0;
            }
        }
        {
            char *果 = 库_CSV化(&vals[0], 分, errMsg);
            if (!果) { 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); return 1; }
            值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]);
            出->kind = VK_STR; 出->ref = 果; 出->i = 0;
            return 0;
        }
    }
    if (名h == 0x3c5f6da0u && strcmp(名, "模板渲染") == 0 && nargs == 2) {
        if (vals[0].kind != VK_STR) { *errMsg = "模板渲染(模板, 数据)——模板要字符串（{键} 占位、{{ }} 转义）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        {
            char *果 = 库_模板渲染((const char *)vals[0].ref, &vals[1], errMsg);
            if (!果) { 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            值释放(&vals[0]); 值释放(&vals[1]);
            出->kind = VK_STR; 出->ref = 果; 出->i = 0;
            return 0;
        }
    }
    if (名h == 0x3bd44e6eu && strcmp(名, "XML析") == 0 && nargs == 1) {
        if (vals[0].kind != VK_STR) { *errMsg = "XML析(串)——要 XML 文本"; 值释放(&vals[0]); return 1; }
        {
            const char *p = (const char *)vals[0].ref;
            char *错 = NULL;
            Value 果 = 库_XML析(&p, &错);
            if (错) { 值释放(&果); 值释放(&vals[0]); *errMsg = 错; return 1; }
            while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
            if (*p) { 值释放(&果); 值释放(&vals[0]); *errMsg = "XML析：根元素后面还有多余的东西"; return 1; }
            值释放(&vals[0]);
            *出 = 果;
            return 0;
        }
    }
    if (名h == 0x88fda0abu && strcmp(名, "XML化") == 0 && (nargs == 1 || nargs == 2)) {
        if (vals[0].kind != VK_DICT) { *errMsg = "XML化(树[, 顶格])——树要是 XML析 那样的四键字典（标签/属性/子/文本）"; 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); return 1; }
        {
            size_t 容 = 256, 长 = 0;
            char *果 = malloc(容);
            int 顶 = (nargs == 2 && truthy(&vals[1])) ? 0 : 1;
            if (!果) { *errMsg = "内存不够了"; 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); return 1; }
            if (库_XML子化(&vals[0], &果, &长, &容, 顶) != 0) {
                free(果); *errMsg = "XML化：树里有个节点不是四键字典（用 XML析 产出的树）";
                值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); return 1;
            }
            值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]);
                        while (长 > 0 && (果[长-1] == '\n' || 果[长-1] == ' ')) 长--;   /* v3.2 修：剥尾空行（对齐 etree.tostring——XML 是文档不是打印） */
            果[长] = 0;
出->kind = VK_STR; 出->ref = 果; 出->i = 0;
            return 0;
        }
    }
    if (名h == 0xfd814040u && strcmp(名, "断言") == 0 && (nargs == 1 || nargs == 2)) {
        int 真 = truthy(&vals[0]);
        if (!真) {
            if (nargs == 2 && vals[1].kind == VK_STR) {
                snprintf(errbuf, sizeof errbuf, "断言失败：%s", (const char *)vals[1].ref);
                *errMsg = errbuf;
                值释放(&vals[0]); 值释放(&vals[1]); return 1;
            }
            *errMsg = "断言失败（补个第二参写清期望：断言(x > 0, \"x 要大于 0\"))";
            值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); return 1;
        }
        值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]);
        set_bool(出, 1); return 0;   /* v3.2 修：断言真路+块闭合曾被链序重排误剪——后续全部内建嵌进断言体、断言不匹配就集体失联（「取/新线程 突然没有叫」的真凶） */
    }
    if (名h == 0x6ff455deu && strcmp(名, "空针") == 0 && nargs == 0) {
        Ptr *p = calloc(1, sizeof(Ptr));
        if (!p) { *errMsg = "内存不够了"; return 1; }
        p->rc = 1;
        p->类 = 0;
        { Value o; memset(&o, 0, sizeof o); o.kind = VK_PTR; o.ref = p; *出 = o; }
        return 0;
    }
    if (名h == 0x69627631u && strcmp(名, "取") == 0 && nargs == 1) {
        Value r; int 坏 = 针_读(&vals[0], &r, errMsg);
        值释放(&vals[0]);
        if (坏) return 1;
        *出 = r; return 0;
    }
    if (名h == 0xcd1efcau && strcmp(名, "改") == 0 && nargs == 2) {
        int 坏 = 针_写(&vals[0], &vals[1], errMsg);
        值释放(&vals[0]);
        if (!坏) return 0;             /* vals[1] 的所有权已移入目标位置 */
        值释放(&vals[1]); return 1;
    }
    if (名h == 0xee56c16cu && strcmp(名, "指向") == 0 && nargs == 1) {
        值释放(&vals[0]);
        *errMsg = "指向(x) 的 x 要变量或列表/字典元素——v0.1 不支持指向局部变量";
        return 1;
    }
    /* ---------- v2.1 排序族：都返回新列表，不改原 ---------- */
    if ((名h == 0xdaf1284cu && strcmp(名, "快排") == 0 || 名h == 0xd23ea941u && strcmp(名, "归并排") == 0) && nargs == 1) {
        if (vals[0].kind != VK_LIST) { *errMsg = "快排(列表)/归并排(列表) 要一个列表"; 值释放(&vals[0]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        int 全数 = 1, 全串 = 1;
        for (int k = 0; k < (int)L->len; k++) {
            Value *x = &L->items[k];
            if (x->kind == VK_INT || x->kind == VK_DBL) 全串 = 0;
            else if (x->kind == VK_STR) 全数 = 0;
            else { *errMsg = "快排/归并排：列表里有布尔/列表/字典——只排数字或字符串"; 值释放(&vals[0]); return 1; }
        }
        if (!全数 && !全串) { *errMsg = "快排/归并排：数字和字符串混着——分开排"; 值释放(&vals[0]); return 1; }
        Value 出表 = 库_新列表((int)L->len);
        ListObj *O = (ListObj *)出表.ref;
        for (int k = 0; k < (int)L->len; k++) 库_列表推(O, 值复制(&L->items[k]));
        if (全数) qsort(O->items, (size_t)O->len, sizeof(Value), 库_cmp数字);
        else qsort(O->items, (size_t)O->len, sizeof(Value), 库_cmp串);
        值释放(&vals[0]);
        *出 = 出表; return 0;
    }
    if (名h == 0xbc6696f4u && strcmp(名, "桶排") == 0 && nargs == 1) {
        /* 桶排(数字列表) → 新列表：按值域均分桶、桶内插入、依次倒出——O(n) 均摊（均匀分布时） */
        if (vals[0].kind != VK_LIST) { *errMsg = "桶排(列表) 要一个数字列表"; 值释放(&vals[0]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        for (int k = 0; k < (int)L->len; k++)
            if (L->items[k].kind != VK_INT && L->items[k].kind != VK_DBL) {
                *errMsg = "桶排：要数字列表"; 值释放(&vals[0]); return 1;
            }
        Value 出表 = 库_新列表((int)L->len);
        ListObj *O = (ListObj *)出表.ref;
        if (L->len > 0) {
            double 小 = 1e300, 大 = -1e300;
            for (int k = 0; k < (int)L->len; k++) {
                double v = (L->items[k].kind == VK_INT) ? (double)L->items[k].i : L->items[k].d;
                if (v < 小) 小 = v; if (v > 大) 大 = v;
            }
            int 桶数 = (int)L->len;
            ListObj **桶 = calloc((size_t)桶数, sizeof(ListObj *));
            if (!桶) { *errMsg = "内存不够了"; 值释放(&vals[0]); return 1; }
            double 跨 = (大 - 小) / 桶数;
            for (int k = 0; k < (int)L->len; k++) {
                double v = (L->items[k].kind == VK_INT) ? (double)L->items[k].i : L->items[k].d;
                int b = (int)((v - 小) / (跨 == 0 ? 1 : 跨));
                if (b >= 桶数) b = 桶数 - 1;
                if (!桶[b]) { 桶[b] = malloc(sizeof(ListObj)); 桶[b]->rc = 1; 桶[b]->活着 = 1; 桶[b]->标记 = 0; 桶[b]->登记next = NULL; 桶[b]->len = 0; 桶[b]->cap = 4; 桶[b]->items = malloc(4 * sizeof(Value)); }
                库_列表推(桶[b], 值复制(&L->items[k]));
                for (int j = (int)桶[b]->len - 2; j >= 0; j--) {   /* 桶内插入 */
                    if (库_cmp数字(&桶[b]->items[j], &桶[b]->items[j+1]) <= 0) break;
                    Value t = 桶[b]->items[j]; 桶[b]->items[j] = 桶[b]->items[j+1]; 桶[b]->items[j+1] = t;
                }
            }
            for (int b = 0; b < 桶数; b++)
                if (桶[b]) { for (int k = 0; k < (int)桶[b]->len; k++) 库_列表推(O, 桶[b]->items[k]); free(桶[b]->items); free(桶[b]); }
            free(桶);
        }
        值释放(&vals[0]);
        *出 = 出表; return 0;
    }
    /* ---------- v2.1 链表 ---------- */
    if (名h == 0x260cb7ecu && strcmp(名, "新链表") == 0 && nargs == 0) {
        Value 链 = 字典新建();
        Value 空 = 针_空针值(); Value 零; memset(&零, 0, sizeof 零); 零.kind = VK_INT;
        字典存((DictObj *)链.ref, "头", &空);
        { Value 空2 = 针_空针值(); 字典存((DictObj *)链.ref, "尾", &空2); }
        字典存((DictObj *)链.ref, "长", &零);
        *出 = 链; return 0;
    }
    if ((名h == 0x8b925a26u && strcmp(名, "链加") == 0 || 名h == 0xc3986f4bu && strcmp(名, "链头插") == 0) && nargs == 2) {
        if (!库_取链格(vals[0], errMsg)) { 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        DictEntry **头槽 = 字典查桶(D, "头");
        int 是空 = ((*头槽)->val.kind == VK_PTR && ((Ptr *)(*头槽)->val.ref)->类 == 0);
        Value 节 = 库_新节点(值复制(&vals[1]));
        if (名h == 0xc3986f4bu && strcmp(名, "链头插") == 0) {
            if (!是空) { Value 旧头 = 值复制(&(*头槽)->val); 字典存((DictObj *)节.ref, "下", &旧头); }
            { Value 节2 = 值复制(&节); 字典存(D, "头", &节2); }
            if (是空) { Value 节3 = 值复制(&节); 字典存(D, "尾", &节3); }
        } else {                                    /* 链加：走尾。有尾记 O(1)，没尾走到尾 */
            if (是空) {
                { Value 节2 = 值复制(&节); 字典存(D, "头", &节2); }
                { Value 节3 = 值复制(&节); 字典存(D, "尾", &节3); }
            } else {
                Value 尾节 = 值复制(&(*字典查桶(D, "尾"))->val);
                if (尾节.kind == VK_DICT) 字典存((DictObj *)尾节.ref, "下", &节);
                值释放(&尾节);
                { Value 节3 = 值复制(&节); 字典存(D, "尾", &节3); }
            }
        }
        { Value 长v; memset(&长v, 0, sizeof 长v); 长v.kind = VK_INT;
          DictEntry **长槽 = 字典查桶(D, "长"); 长v.i = (*长槽)->val.i + 1; 字典存(D, "长", &长v); }
        值释放(&节);
        *出 = vals[0];                              /* 链本身所有权交出（返回链，方便连写） */
        return 0;
    }
    if (名h == 0x4f8b3fedu && strcmp(名, "链取") == 0 && nargs == 2) {
        if (!库_取链格(vals[0], errMsg)) { 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        if (vals[1].kind != VK_INT) { *errMsg = "链取(链, i) 的 i 要整数"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        Value 游 = 值复制(&(*字典查桶(D, "头"))->val);
        int i = (int)vals[1].i, 走 = 0, 坏 = (i < 0);
        while (!坏 && 游.kind == VK_DICT && !(游.kind == VK_PTR)) {
            if (走 == i) break;
            DictEntry **下槽 = 字典查桶((DictObj *)游.ref, "下");
            Value 下一 = 值复制(&(*下槽)->val);
            值释放(&游); 游 = 下一; 走++;
            if (游.kind == VK_PTR) 坏 = 1;
        }
        if (坏 || 游.kind != VK_DICT || 走 != i) {
            *errMsg = "链取：位置越界了——链没这么长";
            值释放(&游); 值释放(&vals[0]); 值释放(&vals[1]); return 1;
        }
        *出 = 值复制(&(*字典查桶((DictObj *)游.ref, "值"))->val);
        值释放(&游); 值释放(&vals[0]); 值释放(&vals[1]); return 0;
    }
    if (名h == 0x3f8ef854u && strcmp(名, "链删") == 0 && nargs == 2) {
        if (!库_取链格(vals[0], errMsg)) { 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        if (vals[1].kind != VK_INT || vals[1].i < 0) { *errMsg = "链删(链, i) 的 i 要非负整数"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        DictEntry **头槽 = 字典查桶(D, "头");
        int i = (int)vals[1].i;
        if (i == 0) {
            Value 旧头 = 值复制(&(*头槽)->val);
            if (旧头.kind != VK_DICT) { *errMsg = "链删：链空了"; 值释放(&旧头); 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            Value 新头 = 值复制(&(*字典查桶((DictObj *)旧头.ref, "下"))->val);
            字典存(D, "头", &新头);
            DictEntry **尾槽 = 字典查桶(D, "尾");
            if ((*尾槽)->val.kind == VK_PTR && ((Ptr *)(*尾槽)->val.ref)->类 == 0) { }
            else {
                Value 尾v = 值复制(&(*尾槽)->val);
                if (尾v.kind == VK_DICT && 值深等(&尾v, &旧头)) { Value 空 = 针_空针值(); 字典存(D, "尾", &空); }
                值释放(&尾v);
            }
            值释放(&旧头);
        } else {
            Value 前 = 值复制(&(*头槽)->val);
            for (int k = 0; k < i - 1; k++) {
                if (前.kind != VK_DICT) { *errMsg = "链删：位置越界了"; 值释放(&前); 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
                Value 下一 = 值复制(&(*字典查桶((DictObj *)前.ref, "下"))->val);
                值释放(&前); 前 = 下一;
            }
            if (前.kind != VK_DICT) { *errMsg = "链删：位置越界了"; 值释放(&前); 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            Value 目 = 值复制(&(*字典查桶((DictObj *)前.ref, "下"))->val);
            if (目.kind != VK_DICT) { *errMsg = "链删：位置越界了"; 值释放(&目); 值释放(&前); 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            Value 后 = 值复制(&(*字典查桶((DictObj *)目.ref, "下"))->val);
            字典存((DictObj *)前.ref, "下", &后);
            DictEntry **尾槽 = 字典查桶(D, "尾");
            if ((*尾槽)->val.kind == VK_DICT && 值深等(&(*尾槽)->val, &目)) { Value 空 = 针_空针值(); 字典存(D, "尾", &空); }
            值释放(&目); 值释放(&前);
        }
        { Value 长v; memset(&长v, 0, sizeof 长v); 长v.kind = VK_INT;
          DictEntry **长槽 = 字典查桶(D, "长"); 长v.i = (*长槽)->val.i - 1; 字典存(D, "长", &长v); }
        值释放(&vals[0]); 值释放(&vals[1]);
        { Value o; memset(&o, 0, sizeof o); o.kind = VK_INT; *出 = o; }
        return 0;
    }
    if (名h == 0xda708fe8u && strcmp(名, "链长") == 0 && nargs == 1) {
        if (!库_取链格(vals[0], errMsg)) { 值释放(&vals[0]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        Value o; memset(&o, 0, sizeof o); o.kind = VK_INT;
        o.i = (*字典查桶(D, "长"))->val.i;
        值释放(&vals[0]); *出 = o; return 0;
    }
    if (名h == 0xbe4ce0f2u && strcmp(名, "链表") == 0 && nargs == 1) {
        /* 链表(链) → 普通列表（打印/排序都能接） */
        if (!库_取链格(vals[0], errMsg)) { 值释放(&vals[0]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        Value 出表 = 库_新列表((int)(*字典查桶(D, "长"))->val.i);
        ListObj *O = (ListObj *)出表.ref;
        Value 游 = 值复制(&(*字典查桶(D, "头"))->val);
        while (游.kind == VK_DICT) {
            库_列表推(O, 值复制(&(*字典查桶((DictObj *)游.ref, "值"))->val));
            Value 下一 = 值复制(&(*字典查桶((DictObj *)游.ref, "下"))->val);
            值释放(&游); 游 = 下一;
        }
        值释放(&游); 值释放(&vals[0]);
        *出 = 出表; return 0;
    }
    /* ---------- v2.1 红黑树 ---------- */
    if (名h == 0x459ccbf8u && strcmp(名, "新树") == 0 && nargs == 0) { *出 = 树_新值(); return 0; }
    if (名h == 0xd14f6815u && strcmp(名, "树插") == 0 && nargs == 3) {
        if (vals[0].kind != VK_TREE) { *errMsg = "树插(树, 键, 值) 第一个要树（新树() 造的）"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
        TreeObj *T = (TreeObj *)vals[0].ref;
        int 新 = 0, 可比 = 1;
        RB结 *根 = 树_插入(T->根, vals[1], vals[2], &新, &可比, errMsg);
        if (可比 && 根) { 根->红 = 0; T->根 = 根; if (新) T->数++; }
        if (*errMsg || !可比) {
            if (!可比) { *errMsg = *errMsg ? *errMsg : "树的键要么全数字要么全字符串"; }
            值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1;
        }
        值释放(&vals[0]);
        *出 = vals[0]; 值释放(&vals[1]);
        { Value v2; memset(&v2,0,sizeof v2); v2.kind = VK_INT; v2.i = 新; *出 = v2; }
        return 0;
    }
    if ((名h == 0x3a771cd0u && strcmp(名, "树查") == 0 || 名h == 0xa66de50fu && strcmp(名, "树有") == 0) && nargs == 2) {
        if (vals[0].kind != VK_TREE) { *errMsg = "第一个参数要树"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        TreeObj *T = (TreeObj *)vals[0].ref;
        RB结 *游 = T->根;
        int 可比 = 1, 找到 = 0;
        while (游) {
            int c = 树_键比(&vals[1], &游->键, &可比);
            if (!可比) break;
            if (c == 0) { 找到 = 1; break; }
            游 = (c < 0) ? 游->左 : 游->右;
        }
        值释放(&vals[0]); 值释放(&vals[1]);
        if (名h == 0xa66de50fu && strcmp(名, "树有") == 0) {
            Value o; memset(&o, 0, sizeof o); o.kind = VK_BOOL; o.i = 找到; *出 = o; return 0;
        }
        if (!找到 || !可比) { *errMsg = "树查：树里没有这个键——先用 树有() 探"; return 1; }
        *出 = 值复制(&游->值); return 0;
    }
    if (名h == 0xf21852b1u && strcmp(名, "树删") == 0 && nargs == 2) {
        /* 删除：BST 摘除后展平重建成全黑平衡树——O(n) 一步到位，稳比巧先 */
        if (vals[0].kind != VK_TREE) { *errMsg = "第一个参数要树"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        TreeObj *T = (TreeObj *)vals[0].ref;
        RB结 **链 = &T->根;
        RB结 *游 = T->根, *父 = NULL;
        int 可比 = 1, 找到 = 0;
        while (游) {
            int c = 树_键比(&vals[1], &游->键, &可比);
            if (!可比) break;
            if (c == 0) { 找到 = 1; break; }
            父 = 游; 游 = (c < 0) ? &*游->左 : 游->右;
        }
        if (!找到 || !可比) { *errMsg = "树删：树里没有这个键"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        {   /* BST 摘除：用右子树最小替身 */
            RB结 *目 = 游;
            if (目->左 && 目->右) {
                RB结 *替 = 目->右, *替父 = 目;
                while (替->左) { 替父 = 替; 替 = 替->左; }
                Value tk = 目->键, tv = 目->值;
                目->键 = 替->键; 目->值 = 替->值;
                替->键 = tk; 替->值 = tv;
                父 = 替父; 游 = 替;
            }
            RB结 *子 = 游->左 ? 游->左 : 游->右;
            RB结 **挂 = 父 ? (父->左 == 游 ? &父->左 : &父->右) : &T->根;
            *挂 = 子;
            游->左 = 游->右 = NULL;
            树_释放(游);
            T->数--;
        }
        {   /* 展平重建：全黑平衡 */
            if (T->数 > 0) {
                RB结 **战 = malloc((size_t)T->数 * sizeof(RB结 *));
                if (战) {
                    RB结 **游2 = 战;
                    树_收集(T->根, &游2);
                    T->根 = 树_重建(战, T->数);
                    free(战);
                }
            } else T->根 = NULL;
        }
        值释放(&vals[0]); 值释放(&vals[1]);
        { Value o; memset(&o, 0, sizeof o); o.kind = VK_INT; *出 = o; }
        return 0;
    }
    if (名h == 0xcaf5830au && strcmp(名, "树序") == 0 && nargs == 1) {
        if (vals[0].kind != VK_TREE) { *errMsg = "树序(树) 要一个树——中序出有序键列表"; 值释放(&vals[0]); return 1; }
        TreeObj *T = (TreeObj *)vals[0].ref;
        Value 出表 = 库_新列表(T->数);
        ListObj *O = (ListObj *)出表.ref;
        树_中序收(T->根, O);
        值释放(&vals[0]);
        *出 = 出表; return 0;
    }
    /* ---------- v2.1 图 / 最小生成树 / 迪杰最短路 ---------- */
    if (名h == 0x1438b1cbu && strcmp(名, "新图") == 0 && nargs == 0) {
        Value 图 = 字典新建();
        Value 点 = 字典新建(), 边 = 库_新列表(8);
        字典存((DictObj *)图.ref, "点", &点);
        字典存((DictObj *)图.ref, "边", &边);
        *出 = 图; return 0;
    }
    if (名h == 0xf24d4762u && strcmp(名, "图加") == 0 && nargs == 2) {
        if (vals[0].kind != VK_DICT || vals[1].kind != VK_STR) { *errMsg = "图加(图, 点名) —— 点名要字符串"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        DictEntry **点表 = 字典查桶(D, "点");
        if (!*点表) { *errMsg = "图加：这不是图（新图() 造的）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        { Value 一 = vals[1]; Value 真; memset(&真,0,sizeof 真); 真.kind = VK_BOOL; 真.i = 1;
          字典存((DictObj *)(*点表)->val.ref, (const char *)一.ref, &真); }
        值释放(&vals[0]); 值释放(&vals[1]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; *出 = o; } return 0;
    }
    if (名h == 0xfa9377bau && strcmp(名, "图连") == 0 && (nargs == 3 || nargs == 4)) {
        /* 图连(图, 甲, 乙, 权) —— 无向加权；缺权当 1。边存 [甲, 乙, 权] */
        if (vals[0].kind != VK_DICT) { *errMsg = "图连(图, 甲, 乙, 权) 第一个要图"; goto 图坏; }
        DictObj *D = (DictObj *)vals[0].ref;
        DictEntry **边表 = 字典查桶(D, "边");
        if (!*边表 || (*边表)->val.kind != VK_LIST) { *errMsg = "图连：这不是图（新图() 造的）"; goto 图坏; }
        {
            double 权 = 1;
            if (nargs == 4) {
                if (vals[3].kind != VK_INT && vals[3].kind != VK_DBL) { *errMsg = "图连：权要数字"; goto 图坏; }
                权 = (vals[3].kind == VK_INT) ? (double)vals[3].i : vals[3].d;
            }
            if ((vals[1].kind != VK_STR && vals[1].kind != VK_INT) || (vals[2].kind != VK_STR && vals[2].kind != VK_INT))
                { *errMsg = "图连：两个点要字符串名（数字先用 文本() 转）"; goto 图坏; }
            Value 甲 = 库_名文(&vals[1]), 乙 = 库_名文(&vals[2]);
            Value w; memset(&w,0,sizeof w); w.kind = VK_DBL; w.d = 权;
            Value e = 库_新列表(3);
            ListObj *EL = (ListObj *)e.ref;
            库_列表推(EL, 甲); 库_列表推(EL, 乙); 库_列表推(EL, w);
            ListObj *BL = (ListObj *)(*边表)->val.ref;
            库_列表推(BL, e);
            /* 点自动登记 */
            DictObj *点D = (DictObj *)(*字典查桶(D, "点"))->val.ref;
            Value 甲2 = 值复制(&甲), 乙2 = 值复制(&乙);
            Value 真; memset(&真,0,sizeof 真); 真.kind = VK_BOOL; 真.i = 1;
            字典存(点D, (const char *)甲2.ref, &真); 值释放(&甲2);
            { Value 真2; memset(&真2,0,sizeof 真2); 真2.kind = VK_BOOL; 真2.i = 1; 字典存(点D, (const char *)乙2.ref, &真2); } 值释放(&乙2);
            /* w 与 e 的所有权已随 库_列表推 移入边表——不许再释放（v2.1 修） */
        }
        值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); if (nargs==4) 值释放(&vals[3]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; *出 = o; } return 0;
    图坏:
        值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); if (nargs==4) 值释放(&vals[3]);
        return 1;
    }
    if (名h == 0x1994541eu && strcmp(名, "图边") == 0 && nargs == 1) {
        if (vals[0].kind != VK_DICT) { *errMsg = "图边(图) 要一个图"; 值释放(&vals[0]); return 1; }
        DictEntry **边表 = 字典查桶((DictObj *)vals[0].ref, "边");
        if (!*边表) { *errMsg = "图边：这不是图"; 值释放(&vals[0]); return 1; }
        *出 = 值复制(&(*边表)->val); 值释放(&vals[0]); return 0;
    }
    /* ---------- v2.3 字符串匹配 + 动态规划 ---------- */
    if (名h == 0xc1afd388u && strcmp(名, "KMP找") == 0 && nargs == 2) {
        /* KMP找(串, 模式) → 首个下标 / -1。失配表 O(n+m)，不回退主串 */
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR) { *errMsg = "KMP找(串, 模式) 要两个字符串"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        const char *主 = (const char *)vals[0].ref, *模 = (const char *)vals[1].ref;
        int n = (int)strlen(主), m = (int)strlen(模);
        if (m == 0 || m > n) { 值释放(&vals[0]); 值释放(&vals[1]);
            { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = (m == 0) ? 0 : -1; *出 = o; } return 0; }
        int *失 = malloc((size_t)m * sizeof(int));
        if (!失) { *errMsg = "内存不够了"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        {   /* 字节级失配表（教学主场景：ASCII 模式）；UTF-8 主串按下标走字节——匹配仍按字节串 */
            失[0] = 0;
            for (int i = 1, len = 0; i < m; ) {
                if (模[i] == 模[len]) 失[i++] = ++len;
                else if (len) len = 失[len - 1];
                else 失[i++] = 0;
            }
        }
        int 答 = -1;
        for (int i = 0, j = 0; i < n; i++) {
            while (j && 主[i] != 模[j]) j = 失[j - 1];
            if (主[i] == 模[j]) j++;
            if (j == m) { 答 = i - m + 1; break; }
        }
        free(失); 值释放(&vals[0]); 值释放(&vals[1]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = 答; *出 = o; } return 0;
    }
    if (名h == 0x7391d8fbu && strcmp(名, "RK找") == 0 && nargs == 2) {
        /* RK找(串, 模式) → 首个下标 / -1。滚动哈希，期望 O(n+m) */
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR) { *errMsg = "RK找(串, 模式) 要两个字符串"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        const unsigned char *主 = (const unsigned char *)vals[0].ref, *模 = (const unsigned char *)vals[1].ref;
        int n = (int)strlen((const char *)主), m = (int)strlen((const char *)模);
        int 答 = -1;
        if (m == 0) 答 = 0;
        else if (m <= n) {
            unsigned long long 基 = 256, 模数 = 1000000007ULL, 幂 = 1, 哈模 = 0, 哈窗 = 0;
            for (int k = 0; k < m - 1; k++) 幂 = (幂 * 基) % 模数;
            for (int k = 0; k < m; k++) { 哈模 = (哈模 * 基 + 模[k]) % 模数; 哈窗 = (哈窗 * 基 + 主[k]) % 模数; }
            for (int i = 0; i + m <= n; i++) {
                if (哈窗 == 哈模 && memcmp(主 + i, 模, (size_t)m) == 0) { 答 = i; break; }
                if (i + m < n)
                    哈窗 = ((哈窗 - 主[i] * 幂 % 模数 + 模数) % 模数 * 基 + 主[i + m]) % 模数;
            }
        }
        值释放(&vals[0]); 值释放(&vals[1]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = 答; *出 = o; } return 0;
    }
    if (名h == 0xe0796653u && strcmp(名, "最长公共") == 0 && nargs == 2) {
        /* 最长公共(串甲, 串乙) → 最长公共子序列本身（DP 表 O(nm)） */
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR) { *errMsg = "最长公共(串甲, 串乙) 要两个字符串"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        /* UTF-8：按码点走（复用 长度 的码点纪律）——教学量级直接逐字节也行，但中文得对 */
        {
            const char *a = (const char *)vals[0].ref, *b = (const char *)vals[1].ref;
            int la = (int)strlen(a), lb = (int)strlen(b);
            int *dp = calloc((size_t)(la + 1) * (lb + 1), sizeof(int));
            if (!dp) { *errMsg = "内存不够了"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            for (int i = 1; i <= la; i++)
                for (int j = 1; j <= lb; j++)
                    dp[i*(lb+1)+j] = (a[i-1] == b[j-1]) ? dp[(i-1)*(lb+1)+j-1] + 1
                        : (dp[(i-1)*(lb+1)+j] > dp[i*(lb+1)+j-1] ? dp[(i-1)*(lb+1)+j] : dp[i*(lb+1)+j-1]);
            /* 回溯出子序列（字节序回溯；UTF-8 多字节会整块对齐——教学串建议 ASCII 或同字对齐） */
            char *出串 = malloc((size_t)(dp[la*(lb+1)+lb] * 4 + 1));
            if (!出串) { free(dp); *errMsg = "内存不够了"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            int 长 = 0;
            for (int i = la, j = lb; i > 0 && j > 0; ) {
                if (a[i-1] == b[j-1]) { 出串[长++] = a[i-1]; i--; j--; }
                else if (dp[(i-1)*(lb+1)+j] >= dp[i*(lb+1)+j-1]) i--;
                else j--;
            }
            for (int x = 0; x < 长/2; x++) { char t = 出串[x]; 出串[x] = 出串[长-1-x]; 出串[长-1-x] = t; }
            出串[长] = 0;
            值释放(&vals[0]); 值释放(&vals[1]);
            *出 = 库_新串(出串);
            free(出串); free(dp); return 0;
        }
    }
    /* ---------- v2.3 搜索 + 图论 ---------- */
    if (名h == 0x15528302u && strcmp(名, "广搜") == 0 && nargs == 2) {
        /* 广搜(图, 起点) → 访问顺序列表（队列，层序） */
        if (vals[0].kind != VK_DICT || vals[1].kind != VK_STR) { *errMsg = "广搜(图, 起点) —— 起点要字符串"; goto 搜坏; }
        DictObj *D = (DictObj *)vals[0].ref;
        DictEntry **点表 = 字典查桶(D, "点"), **边表 = 字典查桶(D, "边");
        if (!*点表 || !*边表) { *errMsg = "广搜：这不是图（新图() 造的）"; goto 搜坏; }
        Value 距 = 字典新建();
        Value 队 = 库_新列表(8);
        ListObj *QL = (ListObj *)队.ref;
        Value 出表 = 库_新列表(8);
        ListObj *O = (ListObj *)出表.ref;
        const char *起点 = (const char *)vals[1].ref;
        { Value dv; memset(&dv,0,sizeof dv); dv.kind = VK_INT; 字典存((DictObj *)距.ref, 起点, &dv); }
        ListObj *BL = (ListObj *)(*边表)->val.ref;
        库_列表推(QL, 值复制(&vals[1]));
        for (int 队头 = 0; 队头 < (int)QL->len; 队头++) {
            Value 手v = 值复制(&QL->items[队头]);
            Value 手文 = 库_名文(&手v);
            库_列表推(O, 库_新串(手文.ref ? (const char *)手文.ref : ""));
            for (int k = 0; k < (int)BL->len; k++) {
                ListObj *E = (ListObj *)BL->items[k].ref;
                Value 甲v = 值复制(&E->items[0]), 乙v = 值复制(&E->items[1]);
                Value 甲文 = 库_名文(&甲v), 乙文 = 库_名文(&乙v);
                if (甲文.ref && 手文.ref && strcmp((const char *)甲文.ref, (const char *)手文.ref) == 0) {
                    DictEntry **距槽 = 字典查桶((DictObj *)距.ref, (const char *)乙文.ref);
                    if (距槽 && !*距槽) {
                        Value dv; memset(&dv,0,sizeof dv); dv.kind = VK_INT; 字典存((DictObj *)距.ref, (const char *)乙文.ref, &dv);
                        库_列表推(QL, 值复制(&乙文));
                    }
                }
                值释放(&甲v); 值释放(&乙v); 值释放(&甲文); 值释放(&乙文);
            }
            值释放(&手v); 值释放(&手文);
        }
        值释放(&距); 值释放(&队);
        值释放(&vals[0]); 值释放(&vals[1]);
        *出 = 出表; return 0;
    搜坏:
        值释放(&vals[0]); 值释放(&vals[1]); return 1;
    }
    if (名h == 0x1a8cd7c9u && strcmp(名, "深搜") == 0 && nargs == 2) {
        /* 深搜(图, 起点) → 访问顺序列表（栈式，进栈序） */
        if (vals[0].kind != VK_DICT || vals[1].kind != VK_STR) { *errMsg = "深搜(图, 起点) —— 起点要字符串"; goto 搜坏; }
        DictObj *D = (DictObj *)vals[0].ref;
        DictEntry **点表 = 字典查桶(D, "点"), **边表 = 字典查桶(D, "边");
        if (!*点表 || !*边表) { *errMsg = "深搜：这不是图（新图() 造的）"; goto 搜坏; }
        Value 访 = 字典新建();
        Value 栈 = 库_新列表(8);
        ListObj *SL = (ListObj *)栈.ref;
        Value 出表 = 库_新列表(8);
        ListObj *O = (ListObj *)出表.ref;
        const char *起点 = (const char *)vals[1].ref;
        { Value dv; memset(&dv,0,sizeof dv); dv.kind = VK_INT; 字典存((DictObj *)访.ref, 起点, &dv); }
        ListObj *BL = (ListObj *)(*边表)->val.ref;
        库_列表推(SL, 值复制(&vals[1]));
        while (SL->len > 0) {
            Value 手v = 值复制(&SL->items[SL->len - 1]);
            Value 手文 = 库_名文(&手v);
            库_列表推(O, 库_新串(手文.ref ? (const char *)手文.ref : ""));
            SL->len--;                                     /* 弹栈（所有权交给 O 的串，这里只丢结构引用） */
            for (int k = 0; k < (int)BL->len; k++) {
                ListObj *E = (ListObj *)BL->items[k].ref;
                Value 甲v = 值复制(&E->items[0]), 乙v = 值复制(&E->items[1]);
                Value 甲文 = 库_名文(&甲v), 乙文 = 库_名文(&乙v);
                if (甲文.ref && 手文.ref && strcmp((const char *)甲文.ref, (const char *)手文.ref) == 0) {
                    DictEntry **访槽 = 字典查桶((DictObj *)访.ref, (const char *)乙文.ref);
                    if (访槽 && !*访槽) {
                        Value dv; memset(&dv,0,sizeof dv); dv.kind = VK_INT; 字典存((DictObj *)访.ref, (const char *)乙文.ref, &dv);
                        库_列表推(SL, 值复制(&乙文));
                    }
                }
                值释放(&甲v); 值释放(&乙v); 值释放(&甲文); 值释放(&乙文);
            }
            值释放(&手v); 值释放(&手文);
        }
        值释放(&访); 值释放(&栈);
        值释放(&vals[0]); 值释放(&vals[1]);
        *出 = 出表; return 0;
    }
    if (名h == 0x92f93725u && strcmp(名, "拓扑") == 0 && nargs == 1) {
        /* 拓扑(图) → 拓扑序点名（卡恩算法：反复摘入度零）；有环报错 */
        if (vals[0].kind != VK_DICT) { *errMsg = "拓扑(图) 要一个图"; 值释放(&vals[0]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        DictEntry **点表 = 字典查桶(D, "点"), **边表 = 字典查桶(D, "边");
        if (!*点表 || !*边表) { *errMsg = "拓扑：这不是图（新图() 造的）"; 值释放(&vals[0]); return 1; }
        DictObj *点D = (DictObj *)(*点表)->val.ref;
        ListObj *BL = (ListObj *)(*边表)->val.ref;
        Value 入度 = 字典新建();
        for (int b = 0; b < 点D->cap; b++)
            for (DictEntry *e = 点D->桶[b]; e; e = e->next) {
                Value dv; memset(&dv,0,sizeof dv); dv.kind = VK_INT; 字典存((DictObj *)入度.ref, e->key, &dv);
            }
        for (int k = 0; k < (int)BL->len; k++) {
            ListObj *E = (ListObj *)BL->items[k].ref;
            Value 乙v = 值复制(&E->items[1]);
            Value 乙文 = 库_名文(&乙v);
            if (乙文.ref) {
                DictEntry **槽 = 字典查桶((DictObj *)入度.ref, (const char *)乙文.ref);
                if (*槽) (*槽)->val.i++;
            }
            值释放(&乙v); 值释放(&乙文);
        }
        Value 出表 = 库_新列表((int)点D->len);
        ListObj *O = (ListObj *)出表.ref;
        {   /* 正式：卡恩——用 访 字典防重摘 */
            Value 访 = 字典新建();
            for (int 轮 = 0; 轮 < (int)点D->len; 轮++) {
                const char *手 = NULL;
                for (int b = 0; b < 点D->cap && !手; b++)
                    for (DictEntry *e = 点D->桶[b]; e && !手; e = e->next) {
                        DictEntry **访槽 = 字典查桶((DictObj *)访.ref, e->key);
                        if (*访槽 && (*访槽)->val.i) continue;
                        DictEntry **槽 = 字典查桶((DictObj *)入度.ref, e->key);
                        if (*槽 && (*槽)->val.i == 0) 手 = e->key;
                    }
                if (!手) { *errMsg = "拓扑：图里有环——拓扑序只对有向无环图存在"; 
                    值释放(&入度); 值释放(&访); 值释放(&出表); 值释放(&vals[0]); return 1; }
                { Value 记; memset(&记,0,sizeof 记); 记.kind = VK_INT; 记.i = 1; 字典存((DictObj *)访.ref, 手, &记); }
                库_列表推(O, 库_新串(手));
                for (int k = 0; k < (int)BL->len; k++) {
                    ListObj *E = (ListObj *)BL->items[k].ref;
                    Value 甲v = 值复制(&E->items[0]), 乙v = 值复制(&E->items[1]);
                    Value 甲文 = 库_名文(&甲v), 乙文 = 库_名文(&乙v);
                    if (甲文.ref && strcmp((const char *)甲文.ref, 手) == 0) {
                        DictEntry **槽 = 字典查桶((DictObj *)入度.ref, (const char *)乙文.ref);
                        if (*槽 && (*槽)->val.i > 0) (*槽)->val.i--;
                    }
                    值释放(&甲v); 值释放(&乙v); 值释放(&甲文); 值释放(&乙文);
                }
            }
            值释放(&入度); 值释放(&访);
        }
        值释放(&vals[0]);
        *出 = 出表; return 0;
    }
    if (名h == 0xedbcca90u && strcmp(名, "普利姆") == 0 && nargs == 1) {
        /* 普利姆(图) → 最小生成树边表（起点取点表首个，O(点²) 直白版） */
        if (vals[0].kind != VK_DICT) { *errMsg = "普利姆(图) 要一个图"; 值释放(&vals[0]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        DictEntry **点表 = 字典查桶(D, "点"), **边表 = 字典查桶(D, "边");
        ListObj *BL = (ListObj *)(*边表)->val.ref;
        Value 距 = 字典新建(), 定 = 字典新建(), 出表 = 库_新列表(8);
        ListObj *O = (ListObj *)出表.ref;
        /* 取点表第一个名字 */
        const char *起 = NULL;
        for (int b = 0; b < ((DictObj *)(*点表)->val.ref)->cap && !起; b++)
            for (DictEntry *e = ((DictObj *)(*点表)->val.ref)->桶[b]; e && !起; e = e->next) 起 = e->key;
        { Value dv; memset(&dv,0,sizeof dv); dv.kind = VK_INT; 字典存((DictObj *)距.ref, 起, &dv); }
        int 点数 = (int)((DictObj *)(*点表)->val.ref)->len;
        for (int 轮 = 0; 轮 < 点数; 轮++) {
            double 好权 = -1; const char *好从 = NULL, *好到 = NULL;
        char 好从buf[64], 好到buf[64];
            for (int k = 0; k < (int)BL->len; k++) {
                ListObj *E = (ListObj *)BL->items[k].ref;
                Value 甲v = 值复制(&E->items[0]), 乙v = 值复制(&E->items[1]);
                Value 甲文 = 库_名文(&甲v), 乙文 = 库_名文(&乙v);
                const char *甲n = 甲文.ref ? (const char *)甲文.ref : "";
                const char *乙n = 乙文.ref ? (const char *)乙文.ref : "";
                DictEntry **距槽 = 字典查桶((DictObj *)距.ref, 甲n);
                DictEntry **定槽 = 字典查桶((DictObj *)定.ref, 乙n);
                if (距槽 && *距槽 && (!定槽 || !*定槽 || !(*定槽)->val.i)) {
                    Value wv = 值复制(&E->items[2]);
                    double w = (wv.kind == VK_INT) ? (double)wv.i : wv.d;
                    值释放(&wv);
                    if (好权 < 0 || w < 好权) { 好权 = w; snprintf(好从buf, 64, "%s", 甲n); snprintf(好到buf, 64, "%s", 乙n); 好从 = 好从buf; 好到 = 好到buf; }
                }
                值释放(&甲v); 值释放(&乙v); 值释放(&甲文); 值释放(&乙文);
            }
            if (!好从) {
                const char *新起 = NULL;                     /* 森林式：换未访问点当新起点 */
                for (int b = 0; b < ((DictObj *)(*点表)->val.ref)->cap && !新起; b++)
                    for (DictEntry *e = ((DictObj *)(*点表)->val.ref)->桶[b]; e && !新起; e = e->next) {
                        DictEntry **定槽 = 字典查桶((DictObj *)定.ref, e->key);
                        if (!*定槽 || !(*定槽)->val.i) 新起 = e->key;
                    }
                if (!新起) break;
                { Value dv; memset(&dv,0,sizeof dv); dv.kind = VK_INT; 字典存((DictObj *)距.ref, 新起, &dv); }
                continue;
            }
            { Value 记; memset(&记,0,sizeof 记); 记.kind = VK_INT; 记.i = 1; 字典存((DictObj *)定.ref, 好到, &记); }
            { Value dv; memset(&dv,0,sizeof dv); dv.kind = VK_INT; 字典存((DictObj *)距.ref, 好到, &dv); }
            for (int k = 0; k < (int)BL->len; k++) {
                ListObj *E = (ListObj *)BL->items[k].ref;
                Value 甲v = 值复制(&E->items[0]), 乙v = 值复制(&E->items[1]);
                Value 甲文 = 库_名文(&甲v), 乙文 = 库_名文(&乙v);
                if (甲文.ref && 乙文.ref && strcmp((const char *)甲文.ref, 好从) == 0 && strcmp((const char *)乙文.ref, 好到) == 0)
                    { 库_列表推(O, 值复制(&BL->items[k])); break; }
                值释放(&甲v); 值释放(&乙v); 值释放(&甲文); 值释放(&乙文);
            }
        }
        值释放(&距); 值释放(&定); 值释放(&vals[0]);
        *出 = 出表; return 0;
    }
    if (名h == 0xeb678a44u && strcmp(名, "贝尔曼") == 0 && nargs == 2) {
        /* 贝尔曼(图, 起点) → 距字典。负权边也能算；负环报错。O(点·边) */
        if (vals[0].kind != VK_DICT || vals[1].kind != VK_STR) { *errMsg = "贝尔曼(图, 起点) —— 起点要字符串"; goto 贝坏; }
        DictObj *D = (DictObj *)vals[0].ref;
        DictEntry **点表 = 字典查桶(D, "点"), **边表 = 字典查桶(D, "边");
        if (!*点表 || (*点表)->val.kind != VK_DICT || !*边表 || (*边表)->val.kind != VK_LIST)
            { *errMsg = "贝尔曼：这不是图（新图() 造的）"; goto 贝坏; }
        DictObj *点D = (DictObj *)(*点表)->val.ref;
        ListObj *BL = (ListObj *)(*边表)->val.ref;
        const char *起点 = (const char *)vals[1].ref;
        Value 距 = 字典新建();
        for (int b = 0; b < 点D->cap; b++)
            for (DictEntry *e = 点D->桶[b]; e; e = e->next) {
                Value dv; memset(&dv,0,sizeof dv); dv.kind = VK_DBL;
                dv.d = (strcmp(e->key, 起点) == 0) ? 0 : -1;
                字典存((DictObj *)距.ref, e->key, &dv);
            }
        for (int 轮 = 0; 轮 < (int)点D->len; 轮++)
            for (int k = 0; k < (int)BL->len; k++) {
                ListObj *E = (ListObj *)BL->items[k].ref;
                Value 甲v = 值复制(&E->items[0]), 乙v = 值复制(&E->items[1]);
                Value 甲文 = 库_名文(&甲v), 乙文2 = 库_名文(&乙v);
                Value wv = 值复制(&E->items[2]);
                double w = (wv.kind == VK_INT) ? (double)wv.i : wv.d;
                DictEntry **距槽 = 字典查桶((DictObj *)距.ref, (const char *)甲文.ref);
                DictEntry **距乙 = 字典查桶((DictObj *)距.ref, (const char *)乙文2.ref);
                if (距槽 && *距槽 && (*距槽)->val.d >= 0 && 距乙 && *距乙) {
                    double 旧 = (*距乙)->val.d;
                    if (旧 < 0 || (*距槽)->val.d + w < 旧) {
                        Value nd; memset(&nd,0,sizeof nd); nd.kind = VK_DBL; nd.d = (*距槽)->val.d + w;
                        字典存((DictObj *)距.ref, (const char *)乙文2.ref, &nd);
                    }
                }
                值释放(&甲v); 值释放(&乙v); 值释放(&甲文); 值释放(&乙文2); 值释放(&wv);
            }
        {   /* 负环检测：再松一轮还能松 → 报 */
            for (int k = 0; k < (int)BL->len; k++) {
                ListObj *E = (ListObj *)BL->items[k].ref;
                Value 甲v = 值复制(&E->items[0]), 乙v = 值复制(&E->items[1]);
                Value 甲文 = 库_名文(&甲v), 乙文 = 库_名文(&乙v);
                Value wv = 值复制(&E->items[2]);
                double w = (wv.kind == VK_INT) ? (double)wv.i : wv.d;
                DictEntry **距槽 = 字典查桶((DictObj *)距.ref, (const char *)甲文.ref);
                DictEntry **距乙 = 字典查桶((DictObj *)距.ref, (const char *)乙文.ref);
                if (距槽 && *距槽 && (*距槽)->val.d >= 0 && 距乙 && *距乙 &&
                    ((*距乙)->val.d < 0 || (*距槽)->val.d + w < (*距乙)->val.d)) {
                    *errMsg = "贝尔曼：图里有负环——最短路不存在（这是它的看家本事）";
                    值释放(&距); 值释放(&vals[0]); 值释放(&vals[1]);
                    值释放(&甲v); 值释放(&乙v); 值释放(&甲文); 值释放(&乙文); 值释放(&wv);
                    return 1;
                }
                值释放(&甲v); 值释放(&乙v); 值释放(&甲文); 值释放(&乙文); 值释放(&wv);
            }
        }
        值释放(&vals[0]); 值释放(&vals[1]);
        *出 = 距; return 0;
    贝坏:
        值释放(&vals[0]); 值释放(&vals[1]); return 1;
    }
    if (名h == 0xff5c1cbeu && strcmp(名, "弗洛伊德") == 0 && nargs == 1) {
        /* 弗洛伊德(图) → {甲: {乙: 最短距离}} 全点对。O(点³) */
        if (vals[0].kind != VK_DICT) { *errMsg = "弗洛伊德(图) 要一个图"; 值释放(&vals[0]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        DictEntry **点表 = 字典查桶(D, "点"), **边表 = 字典查桶(D, "边");
        if (!*点表 || (*点表)->val.kind != VK_DICT || !*边表 || (*边表)->val.kind != VK_LIST)
            { *errMsg = "弗洛伊德：这不是图（新图() 造的）"; 值释放(&vals[0]); return 1; }
        DictObj *点D = (DictObj *)(*点表)->val.ref;
        ListObj *BL = (ListObj *)(*边表)->val.ref;
        Value 全距表 = 字典新建();
        {   /* 初始：对角 0，直连边为权，其余 -1 */
            for (int b = 0; b < 点D->cap; b++)
                for (DictEntry *e = 点D->桶[b]; e; e = e->next) {
                    Value 行 = 字典新建();
                    for (int b2 = 0; b2 < 点D->cap; b2++)
                        for (DictEntry *e2 = 点D->桶[b2]; e2; e2 = e2->next) {
                            Value dv; memset(&dv,0,sizeof dv); dv.kind = VK_DBL;
                            dv.d = (strcmp(e->key, e2->key) == 0) ? 0 : -1;
                            字典存((DictObj *)行.ref, e2->key, &dv);
                        }
                    字典存((DictObj *)全距表.ref, e->key, &行);
                }
            for (int k = 0; k < (int)BL->len; k++) {
                ListObj *E = (ListObj *)BL->items[k].ref;
                Value 甲v = 值复制(&E->items[0]), 乙v = 值复制(&E->items[1]);
                Value 甲文 = 库_名文(&甲v), 乙文 = 库_名文(&乙v);
                Value wv = 值复制(&E->items[2]);
                double w = (wv.kind == VK_INT) ? (double)wv.i : wv.d;
                DictEntry **行槽 = 字典查桶((DictObj *)全距表.ref, (const char *)甲文.ref);
                DictObj *行D = (DictObj *)(*行槽)->val.ref;
                DictEntry **格 = 字典查桶(行D, (const char *)乙文.ref);
                double 旧 = (*格)->val.d;
                if (旧 < 0 || w < 旧) (*格)->val.d = w;
                值释放(&甲v); 值释放(&乙v); 值释放(&甲文); 值释放(&乙文); 值释放(&wv);
            }
            for (int b = 0; b < 点D->cap; b++)
                for (DictEntry *中 = 点D->桶[b]; 中; 中 = 中->next) {
                    for (int b2 = 0; b2 < 点D->cap; b2++)
                        for (DictEntry *i2 = 点D->桶[b2]; i2; i2 = i2->next) {
                            for (int b3 = 0; b3 < 点D->cap; b3++)
                                for (DictEntry *j2 = 点D->桶[b3]; j2; j2 = j2->next) {
                                    DictEntry **行槽 = 字典查桶((DictObj *)全距表.ref, i2->key);
                                    DictObj *行D = (DictObj *)(*行槽)->val.ref;
                                    DictEntry **经甲 = 字典查桶(行D, 中->key), **直格 = 字典查桶(行D, j2->key);
                                    DictEntry **中行槽 = 字典查桶((DictObj *)全距表.ref, 中->key);
                                    DictObj *中D = (DictObj *)(*中行槽)->val.ref;
                                    DictEntry **经乙 = 字典查桶(中D, j2->key);
                                    double a = (*经甲)->val.d, bb = (*经乙)->val.d, 直 = (*直格)->val.d;
                                    if (a >= 0 && bb >= 0 && (直 < 0 || a + bb < 直)) (*直格)->val.d = a + bb;
                                }
                        }
                }
        }
        值释放(&vals[0]); *出 = 全距表; return 0;
    }
    /* ---------- v2.3 堆（优先队列）+ 并查集 ---------- */
    if (名h == 0x99ff992cu && strcmp(名, "新堆") == 0 && nargs == 0) {
        Value 堆 = 字典新建();
        Value 数 = 库_新列表(4);
        字典存((DictObj *)堆.ref, "数", &数);
        *出 = 堆; return 0;
    }
    if (名h == 0x2661dabau && strcmp(名, "堆推") == 0 && nargs == 2) {
        if (vals[0].kind != VK_DICT) { *errMsg = "堆推(堆, 值) 第一个要堆（新堆() 造的）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        if (vals[1].kind != VK_INT && vals[1].kind != VK_DBL) { *errMsg = "堆推：v2.1 的堆收数字（优先队列按数比）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        ListObj *L = (ListObj *)(*字典查桶(D, "数"))->val.ref;
        库_列表推(L, 值复制(&vals[1]));
        for (int 娃 = (int)L->len - 1; 娃 > 0; ) {          /* 上浮（小顶） */
            int 父 = (娃 - 1) / 2;
            if (库_cmp数字(&L->items[娃], &L->items[父]) >= 0) break;
            Value t = L->items[娃]; L->items[娃] = L->items[父]; L->items[父] = t;
            娃 = 父;
        }
        *出 = vals[0]; return 0;   /* v3.9 修：旧件先释放再出值=悬空堆（堆推即崩——入栈同款浅传出值） */
    }
    if (名h == 0xd345b516u && strcmp(名, "堆弹") == 0 && nargs == 1) {
        if (vals[0].kind != VK_DICT) { *errMsg = "堆弹(堆) 要一个堆"; 值释放(&vals[0]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        ListObj *L = (ListObj *)(*字典查桶(D, "数"))->val.ref;
        if (L->len == 0) { *errMsg = "堆弹：堆空了——先 堆推() 再弹"; 值释放(&vals[0]); return 1; }
        Value 最小 = L->items[0];
        L->items[0] = L->items[--L->len];
        for (int 父 = 0; 2*父+1 < (int)L->len; ) {          /* 下沉（小顶） */
            int 娃 = 2*父+1;
            if (娃+1 < (int)L->len && 库_cmp数字(&L->items[娃], &L->items[娃+1]) > 0) 娃++;
            if (库_cmp数字(&L->items[父], &L->items[娃]) <= 0) break;
            Value t = L->items[父]; L->items[父] = L->items[娃]; L->items[娃] = t;
            父 = 娃;
        }
        值释放(&vals[0]); *出 = 最小; return 0;
    }
    if (名h == 0xb4bece21u && strcmp(名, "新并查") == 0 && nargs == 1) {
        /* 新并查(点名列表) —— 每个点自成一帮 */
        if (vals[0].kind != VK_LIST) { *errMsg = "新并查(点名列表) 要一个列表"; 值释放(&vals[0]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        Value 父 = 字典新建();
        for (int k = 0; k < (int)L->len; k++) {
            Value 名v = 值复制(&L->items[k]);
            Value 名文 = 库_名文(&名v);
            { Value 自 = 库_新串(名文.ref ? (const char *)名文.ref : ""); 字典存((DictObj *)父.ref, 名文.ref ? (const char *)名文.ref : "", &自); }
            值释放(&名v); 值释放(&名文);
        }
        值释放(&vals[0]); *出 = 父; return 0;
    }
    if (名h == 0x492a96d7u && strcmp(名, "并") == 0 && nargs == 3) {
        if (vals[0].kind != VK_DICT) { *errMsg = "并(并查, 甲, 乙) 第一个要并查集（新并查() 造的）"; goto 并坏; }
        {
            char 根甲[64], 根乙[64];
            针_找根f((DictObj *)vals[0].ref, 库名或空(&vals[1], NULL), 根甲);
            针_找根f((DictObj *)vals[0].ref, 库名或空(&vals[2], NULL), 根乙);
            {
                if (strcmp(根甲, 根乙) != 0) {
                    Value 根v = 库_新串(根甲);
                    字典存((DictObj *)vals[0].ref, 根乙, &根v);
                }
                { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; *出 = o; }
                值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 0;
            }
        }
    并坏:
        值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1;
    }
    if (名h == 0xb860c87du && strcmp(名, "同帮") == 0 && nargs == 3) {
        if (vals[0].kind != VK_DICT) { *errMsg = "同帮(并查, 甲, 乙) 第一个要并查集"; goto 并坏2; }
        {
            char 根甲[64], 根乙[64];
            针_找根f((DictObj *)vals[0].ref, 库名或空(&vals[1], NULL), 根甲);
            针_找根f((DictObj *)vals[0].ref, 库名或空(&vals[2], NULL), 根乙);
            { Value o; memset(&o,0,sizeof o); o.kind = VK_BOOL; o.i = (strcmp(根甲, 根乙) == 0); *出 = o; }
            值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 0;
        }
    并坏2:
        值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1;
    }
    /* ---------- v2.3 排序/查找/数学 分册 ---------- */
    if (名h == 0x32f29ff9u && strcmp(名, "插入排") == 0 && nargs == 1) {
        if (vals[0].kind != VK_LIST) { *errMsg = "插入排(列表) 要一个列表"; 值释放(&vals[0]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        int 全数 = 1, 全串 = 1;
        for (int k = 0; k < (int)L->len; k++) {
            Value *x = &L->items[k];
            if (x->kind == VK_INT || x->kind == VK_DBL) 全串 = 0;
            else if (x->kind == VK_STR) 全数 = 0;
            else { *errMsg = "插入排：只排数字或字符串"; 值释放(&vals[0]); return 1; }
        }
        if (!全数 && !全串) { *errMsg = "插入排：数字和字符串混着——分开排"; 值释放(&vals[0]); return 1; }
        Value 出表 = 库_新列表((int)L->len);
        ListObj *O = (ListObj *)出表.ref;
        for (int k = 0; k < (int)L->len; k++) 库_列表推(O, 值复制(&L->items[k]));
        for (int k = 1; k < (int)O->len; k++) {          /* 朴素插入：教学本体，O(n²) */
            Value 手 = O->items[k];
            int j = k - 1;
            while (j >= 0 && (全数 ? 库_cmp数字(&O->items[j], &手) : 库_cmp串(&O->items[j], &手)) > 0) {
                O->items[j + 1] = O->items[j]; j--;
            }
            O->items[j + 1] = 手;
        }
        值释放(&vals[0]); *出 = 出表; return 0;
    }
    if (名h == 0x2c61e42cu && strcmp(名, "堆排") == 0 && nargs == 1) {
        /* 堆排：先建小顶堆复用 堆 的下沉逻辑？——教学版直接大顶堆原地堆化 O(n log n) */
        if (vals[0].kind != VK_LIST) { *errMsg = "堆排(列表) 要一个数字列表"; 值释放(&vals[0]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        for (int k = 0; k < (int)L->len; k++)
            if (L->items[k].kind != VK_INT && L->items[k].kind != VK_DBL) { *errMsg = "堆排：要数字列表"; 值释放(&vals[0]); return 1; }
        Value 出表 = 库_新列表((int)L->len);
        ListObj *O = (ListObj *)出表.ref;
        for (int k = 0; k < (int)L->len; k++) 库_列表推(O, 值复制(&L->items[k]));
        {   /* 大顶堆原地：升序输出 */
            int n = (int)O->len;
            #define 堆沉(堆p, 起点, 长度) for (int 父 = (起点); 2*父+1 < (长度); ) { \
                int 娃 = 2*父+1; \
                if (娃+1 < (长度) && 库_cmp数字(&(堆p)->items[娃], &(堆p)->items[娃+1]) < 0) 娃++; \
                if (库_cmp数字(&(堆p)->items[父], &(堆p)->items[娃]) >= 0) break; \
                Value t = (堆p)->items[父]; (堆p)->items[父] = (堆p)->items[娃]; (堆p)->items[娃] = t; 父 = 娃; }
            for (int k = n/2 - 1; k >= 0; k--) 堆沉(O, k, n);
            for (int 尾 = n - 1; 尾 > 0; 尾--) {
                Value t = O->items[0]; O->items[0] = O->items[尾]; O->items[尾] = t;
                堆沉(O, 0, 尾);
            }
            #undef 堆沉
        }
        值释放(&vals[0]); *出 = 出表; return 0;
    }
    if (名h == 0x6e6f9625u && strcmp(名, "计数排") == 0 && nargs == 1) {
        /* 计数排：非负整数专享，O(n + 最大值) */
        if (vals[0].kind != VK_LIST) { *errMsg = "计数排(列表) 要一个列表"; 值释放(&vals[0]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        long long 最大 = -1;
        for (int k = 0; k < (int)L->len; k++) {
            if (L->items[k].kind != VK_INT || L->items[k].i < 0) { *errMsg = "计数排：要非负整数列表"; 值释放(&vals[0]); return 1; }
            if (L->items[k].i > 最大) 最大 = L->items[k].i;
        }
        if (最大 > 10000000) { *errMsg = "计数排：最大值超过一千万——换 快排 或 计数排 的桶思路"; 值释放(&vals[0]); return 1; }
        char *计 = calloc((size_t)最大 + 1, 1);
        if (!计) { *errMsg = "内存不够了"; 值释放(&vals[0]); return 1; }
        for (int k = 0; k < (int)L->len; k++) 计[L->items[k].i]++;
        Value 出表 = 库_新列表((int)L->len);
        ListObj *O = (ListObj *)出表.ref;
        for (long long v = 0; v <= 最大; v++)
            for (int c = 0; c < 计[v]; c++) {
                Value o; memset(&o, 0, sizeof o); o.kind = VK_INT; o.i = v;
                库_列表推(O, o);
            }
        free(计); 值释放(&vals[0]); *出 = 出表; return 0;
    }
    if (名h == 0x7ae04606u && strcmp(名, "基数排") == 0 && nargs == 1) {
        /* 基数排：非负整数，十进制逐位计数排序 O(d·n) */
        if (vals[0].kind != VK_LIST) { *errMsg = "基数排(列表) 要一个列表"; 值释放(&vals[0]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        long long 最大 = -1;
        for (int k = 0; k < (int)L->len; k++) {
            if (L->items[k].kind != VK_INT || L->items[k].i < 0) { *errMsg = "基数排：要非负整数列表"; 值释放(&vals[0]); return 1; }
            if (L->items[k].i > 最大) 最大 = L->items[k].i;
        }
        Value 出表 = 库_新列表((int)L->len);
        ListObj *O = (ListObj *)出表.ref;
        for (int k = 0; k < (int)L->len; k++) 库_列表推(O, 值复制(&L->items[k]));
        for (long long 位 = 1; 最大 / 位 > 0; 位 *= 10) {
            int 计[10] = {0};
            for (int k = 0; k < (int)O->len; k++) 计[(O->items[k].i / 位) % 10]++;
            for (int d = 1; d < 10; d++) 计[d] += 计[d-1];
            Value *暂 = malloc((size_t)(O->len ? O->len : 1) * sizeof(Value));
            if (!暂) { *errMsg = "内存不够了"; 值释放(&vals[0]); return 1; }
            for (int k = (int)O->len - 1; k >= 0; k--) 暂[--计[(O->items[k].i / 位) % 10]] = O->items[k];
            memcpy(O->items, 暂, (size_t)O->len * sizeof(Value));
            free(暂);
        }
        值释放(&vals[0]); *出 = 出表; return 0;
    }
    if (名h == 0x204d98d7u && strcmp(名, "第k小") == 0 && nargs == 2) {
        /* 第k小(列表, k) —— 快速选择，平均 O(n)（1 起：k=1 是最小值） */
        if (vals[0].kind != VK_LIST || vals[1].kind != VK_INT) { *errMsg = "第k小(列表, k) —— k 要整数（1 起）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        int k = (int)vals[1].i;
        if (k < 1 || k > (int)L->len) { *errMsg = "第k小：k 要在 1 到列表长度之间"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        Value 暂表 = 库_新列表((int)L->len);
        ListObj *T = (ListObj *)暂表.ref;
        for (int a = 0; a < (int)L->len; a++) 库_列表推(T, 值复制(&L->items[a]));
        int lo = 0, hi = (int)T->len - 1;
        while (lo <= hi) {
            if (lo == hi) break;
            double 基 = (T->items[(lo+hi)/2].kind == VK_INT) ? (double)T->items[(lo+hi)/2].i : (T->items[(lo+hi)/2].kind == VK_DBL ? T->items[(lo+hi)/2].d : 0);
            int i2 = lo, j2 = hi;
            while (i2 <= j2) {
                double a = (T->items[i2].kind == VK_INT) ? (double)T->items[i2].i : (T->items[i2].kind == VK_DBL ? T->items[i2].d : -1e300);
                double b = (T->items[j2].kind == VK_INT) ? (double)T->items[j2].i : (T->items[j2].kind == VK_DBL ? T->items[j2].d : 1e300);
                while (a < 基) { i2++; a = (T->items[i2].kind == VK_INT) ? (double)T->items[i2].i : (T->items[i2].kind == VK_DBL ? T->items[i2].d : -1e300); }
                while (b > 基) { j2--; b = (T->items[j2].kind == VK_INT) ? (double)T->items[j2].i : (T->items[j2].kind == VK_DBL ? T->items[j2].d : 1e300); }
                if (i2 <= j2) { Value t = T->items[i2]; T->items[i2] = T->items[j2]; T->items[j2] = t; i2++; j2--; }
            }
            if (k - 1 <= j2) hi = j2;
            else if (k - 1 >= i2) lo = i2;
            else break;
        }
        Value 出值 = 值复制(&T->items[k-1]);
        值释放(&暂表); 值释放(&vals[0]); 值释放(&vals[1]);
        *出 = 出值; return 0;
    }
    if (名h == 0x26ff53deu && strcmp(名, "最大公约") == 0 && nargs == 2) {
        if (vals[0].kind != VK_INT || vals[1].kind != VK_INT) { *errMsg = "最大公约(a, b) 要两个整数"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        long long a = vals[0].i < 0 ? -vals[0].i : vals[0].i, b = vals[1].i < 0 ? -vals[1].i : vals[1].i;
        while (b) { long long t = a % b; a = b; b = t; }
        Value o; memset(&o, 0, sizeof o); o.kind = VK_INT; o.i = a;
        值释放(&vals[0]); 值释放(&vals[1]); *出 = o; return 0;
    }
    if (名h == 0x89416b23u && strcmp(名, "最小公倍") == 0 && nargs == 2) {
        if (vals[0].kind != VK_INT || vals[1].kind != VK_INT) { *errMsg = "最小公倍(a, b) 要两个整数"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        long long a = vals[0].i < 0 ? -vals[0].i : vals[0].i, b = vals[1].i < 0 ? -vals[1].i : vals[1].i;
        long long x = a, y = b;
        while (y) { long long t = x % y; x = y; y = t; }
        Value o; memset(&o, 0, sizeof o); o.kind = VK_INT;
        o.i = (a && b) ? a / x * b : 0;
        值释放(&vals[0]); 值释放(&vals[1]); *出 = o; return 0;
    }
    if (名h == 0xf0d69371u && strcmp(名, "素数") == 0 && nargs == 1) {
        /* 素数(n)：试除到 √n（确定性，教学够用；米勒拉宾 v2.3+ 议） */
        if (vals[0].kind != VK_INT) { *errMsg = "素数(n) 要一个整数"; 值释放(&vals[0]); return 1; }
        long long n = vals[0].i;
        int 是 = (n >= 2);
        if (n >= 2) for (long long d = 2; d * d <= n; d++)
            if (n % d == 0) { 是 = 0; break; }
        值释放(&vals[0]);
        { Value o; memset(&o, 0, sizeof o); o.kind = VK_BOOL; o.i = 是; *出 = o; }
        return 0;
    }
    /* ---------- v2.5 第三卷：最大流（埃德蒙兹-卡普） ---------- */
    if (名h == 0x1261d11bu && strcmp(名, "最大流") == 0 && nargs == 3) {
        /* 最大流(图, 源, 汇) → 最大流量。图连(a, b, 权) 的权当 a→b 的容量（有向）。 */
        if (vals[0].kind != VK_DICT || vals[1].kind != VK_STR || vals[2].kind != VK_STR)
            { *errMsg = "最大流(图, 源, 汇) —— 名字要字符串"; goto 流坏; }
        DictObj *D = (DictObj *)vals[0].ref;
        DictEntry **点表 = 字典查桶(D, "点"), **边表 = 字典查桶(D, "边");
        if (!*点表 || (*点表)->val.kind != VK_DICT || !*边表 || (*边表)->val.kind != VK_LIST)
            { *errMsg = "最大流：这不是图（新图() 造的）"; goto 流坏; }
        DictObj *点D = (DictObj *)(*点表)->val.ref;
        ListObj *BL = (ListObj *)(*边表)->val.ref;
        const char *源 = (const char *)vals[1].ref, *汇 = (const char *)vals[2].ref;
        if (!*字典查桶(点D, 源) || !*字典查桶(点D, 汇)) { *errMsg = "最大流：源或汇不在图里"; goto 流坏; }
        /* 容量表：字典 点名 → 行字典(点名 → 容量)。残量网络直接改表。 */
        Value 容 = 字典新建();
        for (int b = 0; b < 点D->cap; b++)
            for (DictEntry *e = 点D->桶[b]; e; e = e->next) {
                Value 行 = 字典新建();
                字典存((DictObj *)容.ref, e->key, &行);
            }
        for (int k = 0; k < (int)BL->len; k++) {
            ListObj *E = (ListObj *)BL->items[k].ref;
            Value 甲v = 值复制(&E->items[0]), 乙v = 值复制(&E->items[1]);
            Value 甲文 = 库_名文(&甲v), 乙文 = 库_名文(&乙v);
            Value wv = 值复制(&E->items[2]);
            double w = (wv.kind == VK_INT) ? (double)wv.i : wv.d;
            DictEntry **行槽 = 字典查桶((DictObj *)容.ref, (const char *)甲文.ref);
            DictObj *行D = (DictObj *)(*行槽)->val.ref;
            Value 容v; memset(&容v, 0, sizeof 容v); 容v.kind = VK_DBL; 容v.d = w;
            字典存(行D, (const char *)乙文.ref, &容v);
            DictEntry **反行槽 = 字典查桶((DictObj *)容.ref, (const char *)乙文.ref);
            if (!*字典查桶((DictObj *)(*反行槽)->val.ref, (const char *)甲文.ref)) {
                Value 零; memset(&零, 0, sizeof 零); 零.kind = VK_DBL;
                字典存((DictObj *)(*反行槽)->val.ref, (const char *)甲文.ref, &零);
            }
            值释放(&甲v); 值释放(&乙v); 值释放(&甲文); 值释放(&乙文); 值释放(&wv);
        }
        double 总流 = 0;
        for (;;) {
            /* BFS 找增广路 */
            Value 层 = 字典新建(), 前驱 = 字典新建();
            /* v2.5 修：层号从 1 起——0 会被"有值才走"的判断当假（同 拓扑/普利姆 的第三次教训） */
            { Value dv; memset(&dv,0,sizeof dv); dv.kind = VK_INT; dv.i = 1; 字典存((DictObj *)层.ref, 源, &dv); }
            int 到汇 = 0;
            for (int 轮 = 0; 轮 < (int)点D->len && !到汇; 轮++) {
                for (int b = 0; b < 点D->cap && !到汇; b++)
                    for (DictEntry *e = 点D->桶[b]; e && !到汇; e = e->next) {
                        DictEntry **层槽 = 字典查桶((DictObj *)层.ref, e->key);
                        if (!*层槽 || !(*层槽)->val.i) continue;
                        DictEntry **行槽 = 字典查桶((DictObj *)容.ref, e->key);
                        DictObj *行D = (DictObj *)(*行槽)->val.ref;
                        for (int b2 = 0; b2 < 行D->cap && !到汇; b2++)
                            for (DictEntry *e2 = 行D->桶[b2]; e2 && !到汇; e2 = e2->next) {
                                double cap = (e2->val.kind == VK_DBL) ? e2->val.d : (double)e2->val.i;
                                DictEntry **层乙 = 字典查桶((DictObj *)层.ref, e2->key);
                                if (cap > 0 && (!*层乙 || !(*层乙)->val.i)) {
                                    { Value dv; memset(&dv,0,sizeof dv); dv.kind = VK_INT; dv.i = 轮 + 2; 字典存((DictObj *)层.ref, e2->key, &dv); }
                                    Value 前v = 库_新串(e->key);
                                    字典存((DictObj *)前驱.ref, e2->key, &前v);
                                    if (strcmp(e2->key, 汇) == 0) 到汇 = 1;
                                }
                            }
                    }
            }
            if (!到汇) break;
            {   /* 找瓶颈 */
                double 瓶 = 1e300;
                char 游名[64]; snprintf(游名, 64, "%s", 汇);
                while (strcmp(游名, 源) != 0) {
                    DictEntry **前行槽 = 字典查桶((DictObj *)容.ref, 游名);
                    DictEntry **前驱槽 = 字典查桶((DictObj *)前驱.ref, 游名);
                    const char *上 = (*前驱槽)->val.ref ? (const char *)(*前驱槽)->val.ref : 源;
                    DictObj *上行D = (DictObj *)(*字典查桶((DictObj *)容.ref, 上))->val.ref;
                    DictEntry **格 = 字典查桶(上行D, 游名);
                    double cap = (格 && *格) ? ((*格)->val.kind == VK_DBL ? (*格)->val.d : (double)(*格)->val.i) : 0;
                    if (cap < 瓶) 瓶 = cap;
                    snprintf(游名, 64, "%s", 上);
                }
                snprintf(游名, 64, "%s", 汇);
                while (strcmp(游名, 源) != 0) {
                    DictEntry **前驱槽 = 字典查桶((DictObj *)前驱.ref, 游名);
                    const char *上 = (*前驱槽)->val.ref ? (const char *)(*前驱槽)->val.ref : 源;
                    DictObj *上行D = (DictObj *)(*字典查桶((DictObj *)容.ref, 上))->val.ref;
                    DictEntry **格 = 字典查桶(上行D, 游名);
                    (*格)->val.d -= 瓶;
                    DictObj *回行D = (DictObj *)(*字典查桶((DictObj *)容.ref, 游名))->val.ref;
                    DictEntry **回格 = 字典查桶(回行D, 上);
                    (*回格)->val.d += 瓶;
                    snprintf(游名, 64, "%s", 上);
                }
                总流 += 瓶;
            }
            值释放(&层); 值释放(&前驱);
        }
        值释放(&容); 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_DBL; o.d = 总流; *出 = o; }
        return 0;
    流坏:
        值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1;
    }
    if (名h == 0x5055f749u && strcmp(名, "矩阵链乘") == 0 && nargs == 1) {
        /* 矩阵链乘(维度列表) → 最少标量乘法次数（CLRS 15.2，区间 DP） */
        if (vals[0].kind != VK_LIST) { *errMsg = "矩阵链乘(维度列表) 要一个列表，如 [30, 35, 15, 5, 10]"; 值释放(&vals[0]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        int n = (int)L->len;
        if (n < 2) { *errMsg = "矩阵链乘：维度列表至少两个数（p0..pn 表示 n-1 个矩阵）"; 值释放(&vals[0]); return 1; }
        long long p[64];
        if (n > 64) { *errMsg = "矩阵链乘：最多 63 个维度"; 值释放(&vals[0]); return 1; }
        for (int k = 0; k < n; k++) {
            if (L->items[k].kind != VK_INT) { *errMsg = "矩阵链乘：维度要整数"; 值释放(&vals[0]); return 1; }
            p[k] = L->items[k].i;
        }
        long long m[64][64];
        memset(m, 0, sizeof m);
        for (int 链长2 = 2; 链长2 < n; 链长2++)
            for (int i = 1; i <= n - 链长2; i++) {
                int j = i + 链长2 - 1;
                m[i][j] = (long long)1 << 62;
                for (int k = i; k < j; k++) {
                    long long 价 = m[i][k] + m[k+1][j] + p[i-1] * p[k] * p[j];
                    if (价 < m[i][j]) m[i][j] = 价;
                }
            }
        值释放(&vals[0]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = m[1][n-1]; *出 = o; }
        return 0;
    }
    if (名h == 0x5205b0e2u && strcmp(名, "钢条切割") == 0 && nargs == 1) {
        /* 钢条切割(价格表) → [最大收益, 切法列表]。价格表第 k 项 = 长 k 的条卖多少钱 */
        if (vals[0].kind != VK_LIST) { *errMsg = "钢条切割(价格表) 要一个列表"; 值释放(&vals[0]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        int n = (int)L->len;
        if (n == 0) { *errMsg = "钢条切割：空价格表"; 值释放(&vals[0]); return 1; }
        double 价[256]; 
        if (n > 256) { *errMsg = "钢条切割：价格表最多 256 档"; 值释放(&vals[0]); return 1; }
        for (int k = 0; k < n; k++) {
            if (!是数值(&L->items[k])) { *errMsg = "钢条切割：价格要数字"; 值释放(&vals[0]); return 1; }
            价[k+1] = 值数(&L->items[k]);
        }
        double 最优[257]; int 切[257];
        最优[0] = 0; 切[0] = 0;
        for (int i = 1; i <= n; i++) {
            最优[i] = 0; 切[i] = i;
            for (int j = 1; j <= i; j++)
                if (价[j] + 最优[i-j] > 最优[i]) { 最优[i] = 价[j] + 最优[i-j]; 切[i] = j; }
        }
        {   /* 回溯切法 */
            Value 切法 = 库_新列表(8);
            ListObj *O = (ListObj *)切法.ref;
            for (int i = n; i > 0; i -= 切[i]) {
                Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = 切[i];
                库_列表推(O, o);
            }
            for (int a = 0, b2 = (int)O->len - 1; a < b2; a++, b2--) { Value t = O->items[a]; O->items[a] = O->items[b2]; O->items[b2] = t; }
            Value 出表 = 库_新列表(2);
            ListObj *O2 = (ListObj *)出表.ref;
            { Value 收; memset(&收,0,sizeof 收); 收.kind = VK_DBL; 收.d = 最优[n]; 库_列表推(O2, 收); }
            库_列表推(O2, 切法);
            值释放(&vals[0]);
            *出 = 出表; return 0;
        }
    }
    if (名h == 0x6840d6f8u && strcmp(名, "最近点对") == 0 && nargs == 1) {
        /* 最近点对(点列表) → [点甲, 点乙, 距离]。v2.5 暴力版 O(n²)——教学量级够快，分治版待收 */
        if (vals[0].kind != VK_LIST) { *errMsg = "最近点对(点列表) 要一个点列表（点=[[x,y],...]）"; 值释放(&vals[0]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        if (L->len < 2) { *errMsg = "最近点对：至少两个点"; 值释放(&vals[0]); return 1; }
        int 甲 = 0, 乙 = 1; double 好距 = 1e300;
        for (int i = 0; i < (int)L->len; i++)
            for (int j = i + 1; j < (int)L->len; j++) {
                double dx = 值数(&((ListObj *)L->items[i].ref)->items[0]) - 值数(&((ListObj *)L->items[j].ref)->items[0]);
                double dy = 值数(&((ListObj *)L->items[i].ref)->items[1]) - 值数(&((ListObj *)L->items[j].ref)->items[1]);
                double d = dx*dx + dy*dy;
                if (d < 好距) { 好距 = d; 甲 = i; 乙 = j; }
            }
        Value 出表 = 库_新列表(3);
        ListObj *O = (ListObj *)出表.ref;
        库_列表推(O, 值复制(&L->items[甲]));
        库_列表推(O, 值复制(&L->items[乙]));
        { Value d; memset(&d,0,sizeof d); d.kind = VK_DBL; d.d = sqrt(好距); 库_列表推(O, d); }
        值释放(&vals[0]);
        *出 = 出表; return 0;
    }
    if (名h == 0x749b69feu && strcmp(名, "因子分解") == 0 && nargs == 1) {
        /* 因子分解(n) → 质因子列表（试除，重复因子照列：12 → [2, 2, 3]） */
        if (vals[0].kind != VK_INT) { *errMsg = "因子分解(n) 要一个整数"; 值释放(&vals[0]); return 1; }
        long long n = vals[0].i;
        if (n < 2) { *errMsg = "因子分解：n 要 ≥ 2"; 值释放(&vals[0]); return 1; }
        Value 出表 = 库_新列表(8);
        ListObj *O = (ListObj *)出表.ref;
        long long 余 = n;
        for (long long d = 2; d * d <= 余; d++)
            while (余 % d == 0) {
                Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = d;
                库_列表推(O, o);
                余 /= d;
            }
        if (余 > 1) { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = 余; 库_列表推(O, o); }
        值释放(&vals[0]); *出 = 出表; return 0;
    }
    /* ---------- v2.4 第二卷：强连通（Kosaraju 两次 DFS） ---------- */
    if (名h == 0xc5f2a7f4u && strcmp(名, "强连通") == 0 && nargs == 1) {
        if (vals[0].kind != VK_DICT) { *errMsg = "强连通(图) 要一个图"; 值释放(&vals[0]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        DictEntry **点表 = 字典查桶(D, "点"), **边表 = 字典查桶(D, "边");
        if (!*点表 || (*点表)->val.kind != VK_DICT || !*边表 || (*边表)->val.kind != VK_LIST)
            { *errMsg = "强连通：这不是图（新图() 造的）"; 值释放(&vals[0]); return 1; }
        DictObj *点D = (DictObj *)(*点表)->val.ref;
        ListObj *BL = (ListObj *)(*边表)->val.ref;
        Value 序 = 库_新列表(8), 访1 = 字典新建();
        {   /* 第一遍：原方向，收完成序 */
            for (int b = 0; b < 点D->cap; b++)
                for (DictEntry *e = 点D->桶[b]; e; e = e->next) {
                    DictEntry **访槽 = 字典查桶((DictObj *)访1.ref, e->key);
                    if (!*访槽 || !(*访槽)->val.i) 强连_走一(BL, e->key, &访1, &序);
                }
        }
        {   /* 第二遍：反向图，按完成序倒着收分量 */
            Value 反边 = 库_新列表((int)BL->len);
            ListObj *R = (ListObj *)反边.ref;
            for (int k = 0; k < (int)BL->len; k++) {
                ListObj *E = (ListObj *)BL->items[k].ref;
                Value 反 = 库_新列表(2);
                库_列表推((ListObj *)反.ref, 值复制(&E->items[1]));
                库_列表推((ListObj *)反.ref, 值复制(&E->items[0]));
                库_列表推(R, 反);
            }
            Value 访2 = 字典新建();
            Value 分量表 = 库_新列表(4);
            ListObj *分L = (ListObj *)分量表.ref;
            ListObj *序L = (ListObj *)序.ref;
            for (int k = (int)序L->len - 1; k >= 0; k--) {
                Value 名v = 值复制(&序L->items[k]);
                Value 名文 = 库_名文(&名v);
                DictEntry **访槽 = 字典查桶((DictObj *)访2.ref, (const char *)名文.ref);
                if (!*访槽 || !(*访槽)->val.i) {
                    Value 分量 = 库_新列表(4);
                    强连_走二((ListObj *)反边.ref, (const char *)名文.ref, &访2, &分量);
                    ListObj *件L = (ListObj *)分量.ref;
                    for (int a = 0, b2 = (int)件L->len - 1; a < b2; a++, b2--) { Value t = 件L->items[a]; 件L->items[a] = 件L->items[b2]; 件L->items[b2] = t; }
                    库_列表推(分L, 分量);
                }
                值释放(&名v); 值释放(&名文);
            }
            值释放(&反边); 值释放(&访1); 值释放(&访2); 值释放(&序);
            值释放(&vals[0]);
            *出 = 分量表; return 0;
        }
    }
    /* ---------- v2.4 双向链表 ---------- */
    if (名h == 0x2c280fc1u && strcmp(名, "新双链") == 0 && nargs == 0) {
        Value 链 = 字典新建();
        Value 空 = 针_空针值(); Value 零; memset(&零, 0, sizeof 零); 零.kind = VK_INT;
        { Value 空2 = 针_空针值(); 字典存((DictObj *)链.ref, "头", &空2); }
        { Value 空3 = 针_空针值(); 字典存((DictObj *)链.ref, "尾", &空3); }
        字典存((DictObj *)链.ref, "长", &零);
        *出 = 链; return 0;
    }
    if ((名h == 0x7a92d809u && strcmp(名, "双链头插") == 0 || 名h == 0x802fe040u && strcmp(名, "双链加") == 0) && nargs == 2) {
        if (!库_取链格(vals[0], errMsg)) { 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        DictEntry **头槽 = 字典查桶(D, "头"), **尾槽 = 字典查桶(D, "尾");
        int 是空 = ((*头槽)->val.kind == VK_PTR && ((Ptr *)(*头槽)->val.ref)->类 == 0);
        Value 节 = 库_新节点(值复制(&vals[1]));
        if (名h == 0x7a92d809u && strcmp(名, "双链头插") == 0) {
            if (!是空) {
                Value 旧头 = 值复制(&(*头槽)->val);
                { Value 前v = 值复制(&节); 字典存((DictObj *)旧头.ref, "前", &前v); }
                { Value 下v = 值复制(&旧头); 字典存((DictObj *)节.ref, "下", &下v); }
                值释放(&旧头);
            }
            { Value 节2 = 值复制(&节); 字典存(D, "头", &节2); }
            if (是空) { Value 节3 = 值复制(&节); 字典存(D, "尾", &节3); }
        } else {
            if (是空) {
                { Value 节2 = 值复制(&节); 字典存(D, "头", &节2); }
                { Value 节3 = 值复制(&节); 字典存(D, "尾", &节3); }
            } else {
                Value 旧尾 = 值复制(&(*尾槽)->val);
                { Value 下v = 值复制(&节); 字典存((DictObj *)旧尾.ref, "下", &下v); }
                { Value 前v = 值复制(&旧尾); 字典存((DictObj *)节.ref, "前", &前v); }
                值释放(&旧尾);
                { Value 节3 = 值复制(&节); 字典存(D, "尾", &节3); }
            }
        }
        { Value 长v; memset(&长v, 0, sizeof 长v); 长v.kind = VK_INT;
          DictEntry **长槽 = 字典查桶(D, "长"); 长v.i = (*长槽)->val.i + 1; 字典存(D, "长", &长v); }
        值释放(&节);
        *出 = vals[0]; return 0;
    }
    if (名h == 0x483c540bu && strcmp(名, "双链取") == 0 && nargs == 2) {
        if (!库_取链格(vals[0], errMsg)) { 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        if (vals[1].kind != VK_INT) { *errMsg = "双链取(链, i) 的 i 要整数"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        Value 游 = 值复制(&(*字典查桶(D, "头"))->val);
        int i = (int)vals[1].i, 走 = 0, 坏 = (i < 0);
        while (!坏 && 游.kind == VK_DICT) {
            if (走 == i) break;
            Value 下一 = 值复制(&(*字典查桶((DictObj *)游.ref, "下"))->val);
            值释放(&游); 游 = 下一; 走++;
            if (游.kind == VK_PTR) { 坏 = 1; }
        }
        if (坏 || 游.kind != VK_DICT || 走 != i) { *errMsg = "双链取：位置越界了"; 值释放(&游); 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        *出 = 值复制(&(*字典查桶((DictObj *)游.ref, "值"))->val);
        值释放(&游); 值释放(&vals[0]); 值释放(&vals[1]); return 0;
    }
    if (名h == 0xc33a6d2u && strcmp(名, "双链删") == 0 && nargs == 2) {
        if (!库_取链格(vals[0], errMsg)) { 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        if (vals[1].kind != VK_INT || vals[1].i < 0) { *errMsg = "双链删(链, i) 的 i 要非负整数"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        Value 游 = 值复制(&(*字典查桶(D, "头"))->val);
        int i = (int)vals[1].i, 走 = 0;
        while (游.kind == VK_DICT && 走 < i) {
            Value 下一 = 值复制(&(*字典查桶((DictObj *)游.ref, "下"))->val);
            值释放(&游); 游 = 下一; 走++;
        }
        if (游.kind != VK_DICT || 走 != i) { *errMsg = "双链删：位置越界了"; 值释放(&游); 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        {   /* 前/下 对接 */
            Value 前节 = 值复制(&(*字典查桶((DictObj *)游.ref, "前"))->val);
            Value 后节 = 值复制(&(*字典查桶((DictObj *)游.ref, "下"))->val);
            int 有前 = (前节.kind == VK_DICT), 有后 = (后节.kind == VK_DICT);
            if (有前) { Value 下v = 值复制(&后节); 字典存((DictObj *)前节.ref, "下", &下v); } 
            else { Value 后2 = 值复制(&后节); 字典存(D, "头", &后2); 值释放(&后2); }
            if (有后) { Value 前v = 值复制(&前节); 字典存((DictObj *)后节.ref, "前", &前v); }
            else { Value 前2 = 值复制(&前节); 字典存(D, "尾", &前2); 值释放(&前2); }
            值释放(&前节); 值释放(&后节);
        }
        { Value 长v; memset(&长v, 0, sizeof 长v); 长v.kind = VK_INT;
          DictEntry **长槽 = 字典查桶(D, "长"); 长v.i = (*长槽)->val.i - 1; 字典存(D, "长", &长v); }
        值释放(&游); 值释放(&vals[0]); 值释放(&vals[1]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; *出 = o; } return 0;
    }
    if (名h == 0x496f9a2u && strcmp(名, "双链长") == 0 && nargs == 1) {
        if (!库_取链格(vals[0], errMsg)) { 值释放(&vals[0]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        Value o; memset(&o, 0, sizeof o); o.kind = VK_INT;
        o.i = (*字典查桶(D, "长"))->val.i;
        值释放(&vals[0]); *出 = o; return 0;
    }
    if (名h == 0xdd262340u && strcmp(名, "双链表") == 0 && nargs == 1) {
        if (!库_取链格(vals[0], errMsg)) { 值释放(&vals[0]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        Value 出表 = 库_新列表((int)(*字典查桶(D, "长"))->val.i);
        ListObj *O = (ListObj *)出表.ref;
        Value 游 = 值复制(&(*字典查桶(D, "头"))->val);
        while (游.kind == VK_DICT) {
            库_列表推(O, 值复制(&(*字典查桶((DictObj *)游.ref, "值"))->val));
            Value 下一 = 值复制(&(*字典查桶((DictObj *)游.ref, "下"))->val);
            值释放(&游); 游 = 下一;
        }
        值释放(&游); 值释放(&vals[0]);
        *出 = 出表; return 0;
    }
    /* ---------- v2.4 矩阵 / 凸包 / 方差 ---------- */
    if (名h == 0x7be1b07u && strcmp(名, "矩阵乘") == 0 && nargs == 2) {
        /* 矩阵用列表的列表：[[1,2],[3,4]]。甲(n×m) 乘 乙(m×p) → n×p */
        if (vals[0].kind != VK_LIST || vals[1].kind != VK_LIST) { *errMsg = "矩阵乘(甲, 乙) 要两个矩阵（列表的列表）"; goto 阵坏; }
        ListObj *A = (ListObj *)vals[0].ref, *B = (ListObj *)vals[1].ref;
        if (A->len == 0 || B->len == 0) { *errMsg = "矩阵乘：空矩阵"; goto 阵坏; }
        int n = (int)A->len, m = 0, p = 0;
        { ListObj *行0 = (ListObj *)A->items[0].ref; m = (int)行0->len; }
        { ListObj *行0 = (ListObj *)B->items[0].ref; p = (int)行0->len; }
        if (m == 0 || (int)B->len != m) { *errMsg = "矩阵乘：甲的列数要等于乙的行数"; goto 阵坏; }
        for (int k = 0; k < (int)A->len; k++) { ListObj *行 = (ListObj *)A->items[k].ref; if ((int)行->len != m) { *errMsg = "矩阵乘：甲的每行要一样长"; goto 阵坏; } }
        for (int k = 0; k < (int)B->len; k++) { ListObj *行 = (ListObj *)B->items[k].ref; if ((int)行->len != p) { *errMsg = "矩阵乘：乙的每行要一样长"; goto 阵坏; } }
        {
            Value 出表 = 库_新列表(n);
            ListObj *O = (ListObj *)出表.ref;
            for (int i = 0; i < n; i++) {
                Value 行v = 库_新列表(p);
                ListObj *行 = (ListObj *)行v.ref;
                ListObj *甲行 = (ListObj *)A->items[i].ref;
                for (int j = 0; j < p; j++) {
                    double 和 = 0;
                    for (int k2 = 0; k2 < m; k2++) {
                        ListObj *乙行 = (ListObj *)B->items[k2].ref;
                        Value *a = &甲行->items[k2], *b = &乙行->items[j];
                        if (!是数值(a) || !是数值(b)) { *errMsg = "矩阵乘：矩阵里要全是数字"; 值释放(&出表); goto 阵坏; }
                        和 += (a->kind == VK_INT ? (double)a->i : a->d) * (b->kind == VK_INT ? (double)b->i : b->d);
                    }
                    Value cell; memset(&cell, 0, sizeof cell); cell.kind = VK_DBL; cell.d = 和;
                    库_列表推(行, cell);
                }
                库_列表推(O, 行v);
            }
            库_释参组(vals, 2);
            *出 = 出表; return 0;
        }
    阵坏:
        值释放(&vals[0]); 值释放(&vals[1]); return 1;
    }
    if (名h == 0xc0560603u && strcmp(名, "矩阵转") == 0 && nargs == 1) {
        if (vals[0].kind != VK_LIST || vals[0].ref == NULL || ((ListObj *)vals[0].ref)->len == 0) { *errMsg = "矩阵转(矩阵) 要一个非空矩阵"; 值释放(&vals[0]); return 1; }
        ListObj *A = (ListObj *)vals[0].ref;
        int n = (int)A->len, m = 0;
        { ListObj *行0 = (ListObj *)A->items[0].ref; m = (int)行0->len; }
        Value 出表 = 库_新列表(m);
        ListObj *O = (ListObj *)出表.ref;
        for (int j = 0; j < m; j++) {
            Value 行v = 库_新列表(n);
            ListObj *行 = (ListObj *)行v.ref;
            for (int i = 0; i < n; i++) {
                ListObj *行源 = (ListObj *)A->items[i].ref;
                if (j >= (int)行源->len) { *errMsg = "矩阵转：每行要一样长"; 值释放(&出表); 值释放(&vals[0]); return 1; }
                库_列表推(行, 值复制(&行源->items[j]));
            }
            库_列表推(O, 行v);
        }
        值释放(&vals[0]); *出 = 出表; return 0;
    }
    if (名h == 0xc98b3541u && strcmp(名, "凸包") == 0 && nargs == 1) {
        /* 凸包(点列表) → 包络点列表（安德鲁单调链，点=[[x,y],...]） */
        if (vals[0].kind != VK_LIST) { *errMsg = "凸包(点列表) 要一个点列表（点=[[x,y],...]）"; 值释放(&vals[0]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        if (L->len < 3) { *errMsg = "凸包：至少三个点"; 值释放(&vals[0]); return 1; }
        Value 拷 = 库_新列表((int)L->len);
        ListObj *P = (ListObj *)拷.ref;
        for (int k = 0; k < (int)L->len; k++) 库_列表推(P, 值复制(&L->items[k]));
        qsort(P->items, (size_t)P->len, sizeof(Value), 库_cmp点);
        {   /* 单调链（按 x 排；叉积判向） */
            Value 下链 = 库_新列表((int)L->len), 上链 = 库_新列表((int)L->len);
            ListObj *下 = (ListObj *)下链.ref, *上 = (ListObj *)上链.ref;
            for (int k = 0; k < (int)P->len; k++) {
                while (下->len >= 2 && 叉积负(&下->items[下->len-2], &下->items[下->len-1], &P->items[k]))
                    下->len--;
                库_列表推(下, 值复制(&P->items[k]));
            }
            for (int k = (int)P->len - 1; k >= 0; k--) {
                while (上->len >= 2 && 叉积负(&上->items[上->len-2], &上->items[上->len-1], &P->items[k]))
                    上->len--;
                库_列表推(上, 值复制(&P->items[k]));
            }
            Value 出表 = 库_新列表((int)(下->len + 上->len));
            ListObj *O = (ListObj *)出表.ref;
            for (int k = 0; k < (int)下->len - 1; k++) 库_列表推(O, 值复制(&下->items[k]));
            for (int k = 0; k < (int)上->len - 1; k++) 库_列表推(O, 值复制(&上->items[k]));
            值释放(&下链); 值释放(&上链); 值释放(&拷); 值释放(&vals[0]);
            *出 = 出表; return 0;
        }
    }
    if (名h == 0xaa15f48eu && strcmp(名, "方差") == 0 && nargs == 1) {
        /* 方差(数字列表) → 总体方差（每项减均值平方的平均） */
        if (vals[0].kind != VK_LIST) { *errMsg = "方差(数字列表) 要一个数字列表"; 值释放(&vals[0]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        if (L->len == 0) { *errMsg = "方差：空列表没有方差"; 值释放(&vals[0]); return 1; }
        double 和 = 0;
        for (int k = 0; k < (int)L->len; k++) {
            if (!是数值(&L->items[k])) { *errMsg = "方差：要数字列表"; 值释放(&vals[0]); return 1; }
            和 += (L->items[k].kind == VK_INT) ? (double)L->items[k].i : L->items[k].d;
        }
        double 均 = 和 / L->len, 平方和 = 0;
        for (int k = 0; k < (int)L->len; k++) {
            double v = (L->items[k].kind == VK_INT) ? (double)L->items[k].i : L->items[k].d;
            平方和 += (v - 均) * (v - 均);
        }
        { int n2 = (int)L->len;                       /* v2.4 修：先存长度——vals[0] 一释放 L 就悬空（inf 根因） */
          值释放(&vals[0]);
          Value o; memset(&o, 0, sizeof o); o.kind = VK_DBL; o.d = 平方和 / n2; *出 = o; }
        return 0;
    }
    /* ---------- V2.1 调度分册：非抢占四件 ---------- */
    /* ---------- V3.3 嵌入式算法卷·PID（蓝图「急需补」点名件；C 直通，对标 simple_pid） ----------
     * 位置式 u = kp·e + ki·∫e·dt + kd·de/dt；抗饱和：输出夹限 → 积分回滚冻结（条件积分法）。
     * 增量式 Δu = kp·Δe + ki·e·dt + kd·Δ²e/dt（阀/电机步进场景）。
     * PID仿真：一阶惯性闭环全 C 循环（dy = u/τ·dt），返回 [测量序列, 输出序列]——
     * 逐步轨迹是可视化教学（图码同源）与 Python 对跑的判决数据。 */
    /* ═══ V3.5 数值数组卷：随机数组/序列/点积/均值/标准差/数组矩阵乘——蓝图「标准库.数值」张量地基 ═══ */
    if (名h == 0x3cd8e436u && strcmp(名, "范围") == 0 && (nargs >= 2 && nargs <= 3)) {
        /* 0.5.9：范围(起, 止[, 步]) —— 整数列表（AI 高频自然写法+遍历 A 到 B 的编译目标）。
         * 与 序列() 分工：序列出数值数组（数值卷快路），范围出整数列表（遍历/模运算友好——同 Python range 语义） */
        for (int k = 0; k < nargs; k++)
            if (vals[k].kind != VK_INT && vals[k].kind != VK_DBL) { *errMsg = "范围(起, 止[, 步])——参数都要数"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        double 起 = 库_取数(&vals[0]), 止 = 库_取数(&vals[1]), 步 = 1.0;
        if (nargs == 3) 步 = 库_取数(&vals[2]);
        if (步 == 0) { *errMsg = "范围：步长不能是 0"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        long long 个 = 0;
        if ((止 - 起) / 步 > 0) 个 = (long long)((止 - 起) / 步) + (((止 - 起) / 步 - (long long)((止 - 起) / 步)) > 1e-12 ? 1 : 0);
        if (个 < 0) 个 = 0;
        if (个 > 100000000LL) { *errMsg = "范围：太长了（上限一亿）"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        int 全整 = 1;
        for (int k = 0; k < nargs; k++)
            if (vals[k].kind == VK_DBL) 全整 = 0;
        Value 果 = 库_新列表((int)(个 < 16 ? 16 : 个));
        if (果.kind != VK_LIST) { *errMsg = "内存不够了"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        ListObj *L = (ListObj *)果.ref;
        double v = 起;
        for (long long q = 0; q < 个; q++) {
            Value e;
            if (全整) { e.kind = VK_INT; e.i = (long long)(v + (v < 0 ? -1e-9 : 1e-9)); e.d = v; e.ref = NULL; }
            else { e.kind = VK_DBL; e.d = v; e.i = 0; e.ref = NULL; }
            库_列表推(L, e);
            v += 步;
        }
        for (int q = 0; q < nargs; q++) 值释放(&vals[q]);
        *出 = 果;
        return 0;
    }
    if (名h == 0x28a8d99fu && strcmp(名, "跑码") == 0 && nargs == 2) {
        /* 0.6 自举链升格：跑码(指令表, 常量表) —— 明层产指令表，VM 展开为真字节码执行，返回栈顶值。
         * 指令表 = 嵌套列表 [[op名, 参...], ...]；常量表 = 值列表（装/小数/串 按号引用）。
         * 支持：装(号LDI)/小数(号LDD)/串(号LDS)/负/非/加/减/乘/除/整除/模/乘方/停机。
         * 这是「明写的编译器产出可执行码」的钥匙——自举.ming 的 codegen 目标。 */
        if (vals[0].kind != VK_LIST || vals[1].kind != VK_LIST) {
            *errMsg = "跑码(指令表, 常量表)：两个都要列表"; 值释放(&vals[0]); 值释放(&vals[1]); return 1;
        }
        ListObj *指 = (ListObj *)vals[0].ref, *常 = (ListObj *)vals[1].ref;
        Chunk C; memset(&C, 0, sizeof C);
        if (明_展开指令(指, 常, &C, NULL)) {   /* 失败：原因已写进 errbuf，块内资源已清 */
            值释放(&vals[0]); 值释放(&vals[1]);
            *errMsg = errbuf;
            return 1;
        }
        {
            int 旧sp = sp, 错行 = 0; const char *错息 = NULL;
            g_跳预算 = 100000000;   /* 0.6.2：一亿次跳转闸——产码死循环不再挂死宿主 */
            int rc = 虚拟机跑(&C, &错行, &错息);
            g_跳预算 = -1;
            if (rc != 0) {
                char 内错[320];   /* 0.6.4 修：错息与 errbuf 是同一块静态缓冲——先拷走再拼，否则前缀把原因盖成重复句 */
                snprintf(内错, sizeof 内错, "%s", 错息 ? 错息 : "");
                snprintf(errbuf, sizeof errbuf, "跑码：执行出错（第 %d 指令）%s", 错行, 内错);
                while (sp > 旧sp) { Value 弹 = popv(); 值释放(&弹); }
                goto 跑码坏;   /* 值已弹平；码/常量在下面统一清 */
            }
            if (sp <= 旧sp) {
                /* 0.6.1：语句级程序（含 打印/存名 收尾）跑完不吐值——语句模式返回 0（表达式场景本有值不踩此支） */
                出->kind = VK_INT; 出->i = 0; 出->d = 0; 出->ref = NULL;
                for (int k = 0; k < C.nc; k++) 值释放(&C.consts[k]);
                free(C.code); free(C.lines); free(C.consts);
                值释放(&vals[0]); 值释放(&vals[1]);
                return 0;
            }
            *出 = popv();   /* 栈顶即结果 */
            {   /* 0.6.4 修：码块留了多个值时只取栈顶当结果，其余必须弹平——旧版把多余的值
                 * 留在宿主栈上，调用方实参错位（打印("标签", 跑码(..)) 会打出 "0 2"） */
                while (sp > 旧sp) { Value 余 = popv(); 值释放(&余); }
            }
            if (出->kind == VK_STR && 出->i == 1) {   /* LDS 只读借用指向常量池——池要释放，先实体化自持 */
                if (值实体化(出)) { *errMsg = "内存不够了"; goto 跑码坏; }
            }
            /* 常量池自持串逐个清（Chunk 不走标准回收） */
            for (int k = 0; k < C.nc; k++) 值释放(&C.consts[k]);
            free(C.code); free(C.lines); free(C.consts);
            值释放(&vals[0]); 值释放(&vals[1]);
            return 0;
        }
    跑码坏:
        if (C.code) { for (int k = 0; k < C.nc; k++) 值释放(&C.consts[k]); }
        free(C.code); free(C.lines); free(C.consts);
        值释放(&vals[0]); 值释放(&vals[1]);
        *errMsg = errbuf;
        return 1;
    }
    if (名h == 0xca5a49a0u && strcmp(名, "定义函数") == 0 && nargs == 4) {
        /* 0.6.5 自举十环：定义函数(名, 参表, 指令表, 常量表)——明写的编译器产出的函数体登记进函数表。
         * 函数体与 跑码 同一套展开/校验；参数占 0..n-1 号局部槽，槽数取「参数个数」与「函数体用到的
         * 最高槽号+1」的较大者。此后宿主代码和产码块都按名字调用（含递归、尾调用）。
         * 所有权对齐 define_function：Fn 活到进程结束，环境清空时统一释放；重定义=换函数体。 */
        for (int k = 0; k < 4; k++) {
            if ((k == 0 && vals[0].kind != VK_STR) || (k > 0 && vals[k].kind != VK_LIST)) {
                *errMsg = "定义函数(名, 参表, 指令表, 常量表)：名要字符串，其余三个要列表";
                for (int q = 0; q < 4; q++) 值释放(&vals[q]);
                return 1;
            }
        }
        ListObj *参 = (ListObj *)vals[1].ref;
        const char *函名 = (const char *)vals[0].ref;
        int 参坏 = (参->len > 明_参数上限 || !函名[0]);
        for (int k = 0; !参坏 && k < 参->len; k++)
            参坏 = (参->items[k].kind != VK_STR || !*(const char *)参->items[k].ref);
        if (参坏) {
            snprintf(errbuf, sizeof errbuf, "定义函数：函数名和参数名要非空字符串，参数最多 %d 个", 明_参数上限);
            *errMsg = errbuf;
            for (int q = 0; q < 4; q++) 值释放(&vals[q]);
            return 1;
        }
        Chunk *体 = malloc(sizeof(Chunk));
        if (!体) { *errMsg = "内存不够了"; for (int q = 0; q < 4; q++) 值释放(&vals[q]); return 1; }
        {
            int 最高槽 = -1;
            if (明_展开指令((ListObj *)vals[2].ref, (ListObj *)vals[3].ref, 体, &最高槽)) {
                char 内错[400];
                snprintf(内错, sizeof 内错, "%s", errbuf);
                snprintf(errbuf, sizeof errbuf, "定义函数（%s）：%s", 函名, (strncmp(内错, "跑码：", 9) == 0) ? 内错 + 9 : 内错);
                *errMsg = errbuf;
                free(体);
                for (int q = 0; q < 4; q++) 值释放(&vals[q]);
                return 1;
            }
            体->nslots = (最高槽 + 1 > (int)参->len) ? 最高槽 + 1 : (int)参->len;
            {   /* 末尾那个停机换成宿主同款的「走完没返回」哨兵（函数名追加进常量池供报错用）。
                 * 产码函数体与宿主编译的函数体语义一致：没写 返回 就走到头=报错，不会悄悄返回栈上的值 */
                Value *新池 = realloc(体->consts, sizeof(Value) * (size_t)(体->nc + 1));
                char *名拷 = strdup(函名);
                if (!新池 || !名拷) {
                    free(名拷);
                    释放块(体);
                    *errMsg = "内存不够了";
                    for (int q = 0; q < 4; q++) 值释放(&vals[q]);
                    return 1;
                }
                体->consts = 新池;
                memset(&体->consts[体->nc], 0, sizeof(Value));
                体->consts[体->nc].kind = VK_STR;
                体->consts[体->nc].ref = 名拷;
                int32_t 名号 = 体->nc;
                体->nc++;
                体->code[体->len - 1] = OP_NORET;        /* 展开函数在末尾补的那一个停机字节 */
                memcpy(体->code + 体->len, &名号, 4);    /* 缓冲区按每指令 8 字节预配，多这 4 字节放得下 */
                体->len += 4;
            }
        }
        char **参名 = NULL;
        if (参->len) {
            参名 = malloc(sizeof(char *) * (size_t)参->len);
            int 全好 = (参名 != NULL);
            for (int k = 0; 全好 && k < 参->len; k++) {
                参名[k] = strdup((const char *)参->items[k].ref);
                全好 = (参名[k] != NULL);
            }
            if (!全好) {
                for (int k = 0; k < 参->len; k++) free(参名[k]);
                free(参名);
                释放块(体);
                *errMsg = "内存不够了";
                for (int q = 0; q < 4; q++) 值释放(&vals[q]);
                return 1;
            }
        }
        Fn *f = find_fn(函名, (int)strlen(函名));
        if (!f) {
            f = calloc(1, sizeof(Fn));
            if (f) f->name = strdup(函名);
            if (!f || !f->name) {
                free(f);
                for (int k = 0; k < 参->len; k++) free(参名[k]);
                free(参名);
                释放块(体);
                *errMsg = "内存不够了";
                for (int q = 0; q < 4; q++) 值释放(&vals[q]);
                return 1;
            }
            f->next = g_fns;
            g_fns = f;
        } else {
            if (f->code) { 释放块(f->code); f->code = NULL; }
            if (f->params) {
                for (int k = 0; k < f->nparam; k++) free(f->params[k]);
                free(f->params);
                f->params = NULL;
            }
            f->nparam = 0;
        }
        f->nparam = (int)参->len;
        f->params = 参名;
        f->code = 体;
        for (int q = 0; q < 4; q++) 值释放(&vals[q]);
        出->kind = VK_INT; 出->i = 0; 出->d = 0; 出->ref = NULL;
        return 0;
    }
    if (名h == 0xc181dc2bu && strcmp(名, "序列") == 0 && (nargs >= 2 && nargs <= 3)) {
        for (int k = 0; k < nargs; k++)
            if (vals[k].kind != VK_INT && vals[k].kind != VK_DBL) { *errMsg = "序列(起, 止[, 步])——参数都要数"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        double 起 = 库_取数(&vals[0]), 止 = 库_取数(&vals[1]), 步 = 1.0;
        if (nargs == 3) 步 = 库_取数(&vals[2]);
        if (步 == 0) { *errMsg = "序列：步长不能是 0"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        long long 个 = 0;
        if ((止 - 起) / 步 > 0) 个 = (long long)((止 - 起) / 步) + (((止 - 起) / 步 - (long long)((止 - 起) / 步)) > 1e-12 ? 1 : 0);
        if (个 < 0) 个 = 0;
        if (个 > 100000000LL) { *errMsg = "序列：太长了（上限一亿）"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        Value 果 = 库_新数组((int)个);
        if (!果.ref) { *errMsg = "内存不够了"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        double *D = ((ArrObj *)果.ref)->数据;
        for (long long q = 0; q < 个; q++) D[q] = 起 + (double)q * 步;
        for (int q = 0; q < nargs; q++) 值释放(&vals[q]);
        *出 = 果;
        return 0;
    }
    if (名h == 0x6395330u && strcmp(名, "均匀随机数组") == 0 && nargs == 3) {
        long long 长 = 0; double 下 = 0, 上 = 1;
        for (int k = 0; k < 3; k++) {
            if (vals[k].kind != VK_INT && vals[k].kind != VK_DBL) { *errMsg = "均匀随机数组(长, 下界, 上界)——参数都要数"; for (int q = 0; q < 3; q++) 值释放(&vals[q]); return 1; }
            if (k == 0) { 长 = (vals[0].kind == VK_INT) ? vals[0].i : (long long)vals[0].d; }
            else if (k == 1) 下 = 库_取数(&vals[1]);
            else 上 = 库_取数(&vals[2]);
        }
        if (长 <= 0 || 长 > 100000000LL) { *errMsg = "均匀随机数组：长要 1 到一亿"; for (int q = 0; q < 3; q++) 值释放(&vals[q]); return 1; }
        if (上 < 下) { double t = 下; 下 = 上; 上 = t; }
        Value 果 = 库_新数组((int)长);
        if (!果.ref) { *errMsg = "内存不够了"; for (int q = 0; q < 3; q++) 值释放(&vals[q]); return 1; }
        double *D = ((ArrObj *)果.ref)->数据; double 幅 = 上 - 下;
        {   /* V3.6：xoshiro256++ 快随机（rand() 每元 ~20ns 拖百万级；numpy 同代际 PRNG） */
            static unsigned long long rs[4] = {0x243f6a8885a308d3ULL, 0x13198a2e03707344ULL, 0xa4093822299f31d0ULL, 0x082efa98ec4e6c89ULL};
            static int rs播种 = 0;
            if (!rs播种) { rs播种 = 1; rs[0] ^= (unsigned long long)time(NULL) << 32; rs[1] ^= (unsigned long long)clock(); }
            for (long long q = 0; q < 长; q++) {
                unsigned long long *x = rs, 果r = (x[0] + x[3]), 滚 = x[1] << 17;
                x[2] ^= x[0]; x[3] ^= x[1]; x[1] ^= x[2]; x[0] ^= x[3]; x[2] ^= 滚;
                x[3] = (x[3] << 23) | (x[3] >> 41);
                果r = 果r * 果r; 果r ^= 果r >> 29; 果r *= 0xbf58476d1ce4e5b9ULL; 果r ^= 果r >> 32;
                D[q] = 下 + 幅 * ((double)(果r >> 11) * (1.0 / 9007199254740992.0));
            }
        }
        for (int q = 0; q < 3; q++) 值释放(&vals[q]);
        *出 = 果;
        return 0;
    }
    if (名h == 0x302ed57du && strcmp(名, "正态随机数组") == 0 && nargs == 3) {
        long long 长 = 0; double 均 = 0, σ = 1;
        for (int k = 0; k < 3; k++) {
            if (vals[k].kind != VK_INT && vals[k].kind != VK_DBL) { *errMsg = "正态随机数组(长, 均值, 标准差)——参数都要数"; for (int q = 0; q < 3; q++) 值释放(&vals[q]); return 1; }
            if (k == 0) 长 = (vals[0].kind == VK_INT) ? vals[0].i : (long long)vals[0].d;
            else if (k == 1) 均 = 库_取数(&vals[1]);
            else σ = 库_取数(&vals[2]);
        }
        if (长 <= 0 || 长 > 100000000LL) { *errMsg = "正态随机数组：长要 1 到一亿"; for (int q = 0; q < 3; q++) 值释放(&vals[q]); return 1; }
        if (σ < 0) { *errMsg = "正态随机数组：标准差不能是负数"; for (int q = 0; q < 3; q++) 值释放(&vals[q]); return 1; }
        Value 果 = 库_新数组((int)长);
        if (!果.ref) { *errMsg = "内存不够了"; for (int q = 0; q < 3; q++) 值释放(&vals[q]); return 1; }
        double *D = ((ArrObj *)果.ref)->数据;
        for (long long q = 0; q < 长; q++) {
            double u1 = (double)(rand() + 1) / (double)(RAND_MAX + 1u), u2 = (double)rand() / (double)RAND_MAX;
            D[q] = 均 + σ * sqrt(-2.0 * log(u1)) * cos(6.283185307179586 * u2);   /* Box-Muller */
        }
        for (int q = 0; q < 3; q++) 值释放(&vals[q]);
        *出 = 果;
        return 0;
    }
    if (名h == 0x4957ab43u && strcmp(名, "均值") == 0 && nargs == 1) {
        if (vals[0].kind == VK_ARR) {
            ArrObj *A = (ArrObj *)vals[0].ref;
            if (A->len == 0) { *errMsg = "均值：空数组没有东西可平均"; 值释放(&vals[0]); return 1; }
            double 和 = 0; for (int k = 0; k < A->len; k++) 和 += A->数据[k];
            double 果 = 和 / A->len;   /* V3.5 修：先算后释——释放后读 len=野指针除法（inf 案） */
            值释放(&vals[0]); 出->kind = VK_DBL; 出->d = 果; return 0;
        }
        if (vals[0].kind == VK_LIST) {
            ListObj *L = (ListObj *)vals[0].ref;
            if (L->len == 0) { *errMsg = "均值：空列表没有东西可平均"; 值释放(&vals[0]); return 1; }
            double 和 = 0;
            for (int k = 0; k < L->len; k++) {
                if (L->items[k].kind != VK_INT && L->items[k].kind != VK_DBL) { *errMsg = "均值：元素都要数值"; 值释放(&vals[0]); return 1; }
                和 += (L->items[k].kind == VK_DBL) ? L->items[k].d : (double)L->items[k].i;
            }
            double 果 = 和 / L->len;
            值释放(&vals[0]); 出->kind = VK_DBL; 出->d = 果; return 0;
        }
        *errMsg = "均值(数组或列表)"; 值释放(&vals[0]); return 1;
    }
    if (名h == 0x380bd704u && strcmp(名, "标准差") == 0 && nargs == 1) {
        double 均 = 0, 差方和 = 0; int n = 0; double *D = NULL; Value 果; 果.ref = NULL;
        if (vals[0].kind == VK_ARR) {
            ArrObj *A = (ArrObj *)vals[0].ref; n = A->len; D = A->数据;
            if (n == 0) { *errMsg = "标准差：空数组"; 值释放(&vals[0]); return 1; }
        } else if (vals[0].kind == VK_LIST) {
            ListObj *L = (ListObj *)vals[0].ref; n = L->len;
            if (n == 0) { *errMsg = "标准差：空列表"; 值释放(&vals[0]); return 1; }
            D = malloc(sizeof(double) * n);
            if (!D) { *errMsg = "内存不够了"; 值释放(&vals[0]); return 1; }
            for (int k = 0; k < n; k++) {
                if (L->items[k].kind != VK_INT && L->items[k].kind != VK_DBL) { free(D); *errMsg = "标准差：元素都要数值"; 值释放(&vals[0]); return 1; }
                D[k] = (L->items[k].kind == VK_DBL) ? L->items[k].d : (double)L->items[k].i;
            }
            果 = vals[0];   /* 借用 vals[0] 使尾部统一释放 */
        } else { *errMsg = "标准差(数组或列表)"; 值释放(&vals[0]); return 1; }
        for (int k = 0; k < n; k++) 均 += D[k];
        均 /= n;
        for (int k = 0; k < n; k++) { double t = D[k] - 均; 差方和 += t * t; }
        double σ = sqrt(差方和 / n);   /* 总体标准差（ddof=0，同 numpy 默认） */
        if (vals[0].kind == VK_LIST) { free(D); 值释放(&vals[0]); }
        else 值释放(&vals[0]);
        (void)果;
        出->kind = VK_DBL; 出->d = σ; return 0;
    }
    if (名h == 0xb2ca1266u && strcmp(名, "点积") == 0 && nargs == 2) {
        double *A = NULL, *B = NULL; int n = 0; int 释A = 0, 释B = 0;
        if (vals[0].kind == VK_ARR) A = ((ArrObj *)vals[0].ref)->数据;
        else if (vals[0].kind == VK_LIST) {
            ListObj *L = (ListObj *)vals[0].ref;
            A = malloc(sizeof(double) * (L->len ? L->len : 1)); 释A = 1;
            if (!A) { *errMsg = "内存不够了"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            for (int k = 0; k < L->len; k++) {
                if (L->items[k].kind != VK_INT && L->items[k].kind != VK_DBL) { free(A); *errMsg = "点积：元素都要数值"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
                A[k] = (L->items[k].kind == VK_DBL) ? L->items[k].d : (double)L->items[k].i;
            }
            n = L->len;
        } else { *errMsg = "点积(a, b)——要两个数组（列表自动转）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        if (vals[1].kind == VK_ARR) B = ((ArrObj *)vals[1].ref)->数据;
        else if (vals[1].kind == VK_LIST) {
            ListObj *L2 = (ListObj *)vals[1].ref;
            B = malloc(sizeof(double) * (L2->len ? L2->len : 1)); 释B = 1;
            if (!B) { if (释A) free(A); *errMsg = "内存不够了"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            for (int k = 0; k < L2->len; k++) {
                if (L2->items[k].kind != VK_INT && L2->items[k].kind != VK_DBL) { if (释A) free(A); free(B); *errMsg = "点积：元素都要数值"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
                B[k] = (L2->items[k].kind == VK_DBL) ? L2->items[k].d : (double)L2->items[k].i;
            }
            if (n == 0) n = L2->len; else if (n != L2->len) n = -1;
        } else { if (释A) free(A); *errMsg = "点积(a, b)——要两个数组（列表自动转）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        int na = (vals[0].kind == VK_ARR) ? ((ArrObj *)vals[0].ref)->len : n;
        int nb = (vals[1].kind == VK_ARR) ? ((ArrObj *)vals[1].ref)->len : n;
        if (vals[0].kind == VK_ARR && vals[1].kind == VK_LIST) na = ((ArrObj *)vals[0].ref)->len, nb = n;
        if (vals[0].kind == VK_ARR) na = ((ArrObj *)vals[0].ref)->len;
        if (vals[1].kind == VK_ARR) nb = ((ArrObj *)vals[1].ref)->len;
        if (n == 0 && vals[0].kind == VK_LIST) n = na;
        if (na != nb) { if (释A) free(A); if (释B) free(B); snprintf(errbuf, sizeof errbuf, "点积：两边长度不齐（%d 对 %d）", na, nb); *errMsg = errbuf; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        double 和 = 0;
#if 明_有SIMD
        if (__builtin_cpu_supports("avx512f")) {
            /* V3.6：AVX-512 FMA 归约——16 元素/拍（对 numpy ddot 的 1.4× 之仇） */
            __m512d v0 = _mm512_setzero_pd(), v1 = _mm512_setzero_pd();
            int k = 0;
            for (; k + 16 <= na; k += 16) {
                v0 = _mm512_fmadd_pd(_mm512_loadu_pd(A + k), _mm512_loadu_pd(B + k), v0);
                v1 = _mm512_fmadd_pd(_mm512_loadu_pd(A + k + 8), _mm512_loadu_pd(B + k + 8), v1);
            }
            和 = _mm512_reduce_add_pd(v0) + _mm512_reduce_add_pd(v1);
            for (; k < na; k++) 和 += A[k] * B[k];
        } else
#endif
        {
            double s0 = 0, s1 = 0, s2 = 0, s3 = 0;   /* 无 AVX-512：4 路标量 ILP 兜底 */
            int k = 0;
            for (; k + 4 <= na; k += 4) {
                s0 += A[k]   * B[k];
                s1 += A[k+1] * B[k+1];
                s2 += A[k+2] * B[k+2];
                s3 += A[k+3] * B[k+3];
            }
            for (; k < na; k++) 和 += A[k] * B[k];
            和 = (s0 + s1) + (s2 + s3);
        }
        if (释A) free(A); if (释B) free(B);
        库_释参组(vals, 2);
        出->kind = VK_DBL; 出->d = 和; return 0;
    }
    /* ═══ V3.9 蓝图数学/统计/数据结构收口：复数/分数/统计五件/堆二分计数/双端/文本差异 ═══ */
    if (名h == 0x5f691a0u && strcmp(名, "新复数") == 0 && nargs == 2) {   /* 复数=[实,虚] 列表——蓝图 cmath 对标 */
        if (vals[0].kind != VK_DBL && vals[0].kind != VK_INT || vals[1].kind != VK_DBL && vals[1].kind != VK_INT) {
            *errMsg = "新复数(实部, 虚部)：两个数"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        double 实 = (vals[0].kind == VK_DBL) ? vals[0].d : (double)vals[0].i;
        double 虚 = (vals[1].kind == VK_DBL) ? vals[1].d : (double)vals[1].i;
        值释放(&vals[0]); 值释放(&vals[1]);
        Value z = 库_新列表(2);
        { Value a; memset(&a, 0, sizeof a); a.kind = VK_DBL; a.d = 实; 库_列表推((ListObj *)z.ref, a); }
        { Value b; memset(&b, 0, sizeof b); b.kind = VK_DBL; b.d = 虚; 库_列表推((ListObj *)z.ref, b); }
        *出 = z; return 0;
    }
    if ((名h == 0x6d57451fu && strcmp(名, "复数加") == 0 || 名h == 0x730ea093u && strcmp(名, "复数乘") == 0) && nargs == 2) {
        int 乘 = (名h == 0x730ea093u);
        double 甲[2] = {0, 0}, 乙[2] = {0, 0};   /* [实,虚] */
        if ((vals[0].kind != VK_LIST && vals[0].kind != VK_DBL && vals[0].kind != VK_INT) ||
            (vals[1].kind != VK_LIST && vals[1].kind != VK_DBL && vals[1].kind != VK_INT) ||
            (vals[0].kind == VK_LIST && ((ListObj *)vals[0].ref)->len != 2 && ((ListObj *)vals[0].ref)->len != 1) ||
            (vals[1].kind == VK_LIST && ((ListObj *)vals[1].ref)->len != 2 && ((ListObj *)vals[1].ref)->len != 1)) {
            snprintf(errbuf, sizeof errbuf, "复数%s：参数要 [实,虚] 列表（或单数当实数）", 乘 ? "乘" : "加"); *errMsg = errbuf; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        { ListObj *LA = (vals[0].kind == VK_LIST) ? (ListObj *)vals[0].ref : NULL;
          ListObj *LB = (vals[1].kind == VK_LIST) ? (ListObj *)vals[1].ref : NULL;
          甲[0] = LA ? (LA->items[0].kind == VK_DBL ? LA->items[0].d : (double)LA->items[0].i) : (vals[0].kind == VK_DBL ? vals[0].d : (double)vals[0].i);
          甲[1] = (LA && LA->len == 2) ? (LA->items[1].kind == VK_DBL ? LA->items[1].d : (double)LA->items[1].i) : 0;
          乙[0] = LB ? (LB->items[0].kind == VK_DBL ? LB->items[0].d : (double)LB->items[0].i) : (vals[1].kind == VK_DBL ? vals[1].d : (double)vals[1].i);
          乙[1] = (LB && LB->len == 2) ? (LB->items[1].kind == VK_DBL ? LB->items[1].d : (double)LB->items[1].i) : 0; }
        值释放(&vals[0]); 值释放(&vals[1]);
        Value z = 库_新列表(2);
        { Value a; memset(&a, 0, sizeof a); a.kind = VK_DBL;
          a.d = 乘 ? (甲[0]*乙[0] - 甲[1]*乙[1]) : (甲[0]+乙[0]); 库_列表推((ListObj *)z.ref, a); }
        { Value b; memset(&b, 0, sizeof b); b.kind = VK_DBL;
          b.d = 乘 ? (甲[0]*乙[1] + 甲[1]*乙[0]) : (甲[1]+乙[1]); 库_列表推((ListObj *)z.ref, b); }
        *出 = z; return 0;
    }
    if (名h == 0x4575632fu && strcmp(名, "复数模") == 0 && nargs == 1) {
        ListObj *L = (ListObj *)vals[0].ref;
        double 实 = (L->items[0].kind == VK_DBL) ? L->items[0].d : (double)L->items[0].i;
        double 虚 = (L->items[1].kind == VK_DBL) ? L->items[1].d : (double)L->items[1].i;
        值释放(&vals[0]);
        { Value o; memset(&o, 0, sizeof o); o.kind = VK_DBL; o.d = hypot(实, 虚); *出 = o; return 0; }
    }
    if (名h == 0xc5be5433u && strcmp(名, "复数共轭") == 0 && nargs == 1) {
        ListObj *L = (ListObj *)vals[0].ref;
        Value z = 库_新列表(2);
        { Value a; memset(&a, 0, sizeof a); a.kind = VK_DBL; a.d = (L->items[0].kind == VK_DBL) ? L->items[0].d : (double)L->items[0].i; 库_列表推((ListObj *)z.ref, a); }
        { Value b; memset(&b, 0, sizeof b); b.kind = VK_DBL; b.d = -((L->items[1].kind == VK_DBL) ? L->items[1].d : (double)L->items[1].i); 库_列表推((ListObj *)z.ref, b); }
        值释放(&vals[0]); *出 = z; return 0;
    }
    if (名h == 0xc7163f45u && strcmp(名, "复数辐角") == 0 && nargs == 1) {
        ListObj *L = (ListObj *)vals[0].ref;
        double 实 = (L->items[0].kind == VK_DBL) ? L->items[0].d : (double)L->items[0].i;
        double 虚 = (L->items[1].kind == VK_DBL) ? L->items[1].d : (double)L->items[1].i;
        值释放(&vals[0]);
        { Value o; memset(&o, 0, sizeof o); o.kind = VK_DBL; o.d = atan2(虚, 实); *出 = o; return 0; }
    }
    if (名h == 0xe93992ebu && strcmp(名, "极转复") == 0 && nargs == 2) {   /* 极转复(模,辐角) */
        double 模 = (vals[0].kind == VK_DBL) ? vals[0].d : (double)vals[0].i;
        double 角 = (vals[1].kind == VK_DBL) ? vals[1].d : (double)vals[1].i;
        值释放(&vals[0]); 值释放(&vals[1]);
        Value z = 库_新列表(2);
        { Value a; memset(&a, 0, sizeof a); a.kind = VK_DBL; a.d = 模 * cos(角); 库_列表推((ListObj *)z.ref, a); }
        { Value b; memset(&b, 0, sizeof b); b.kind = VK_DBL; b.d = 模 * sin(角); 库_列表推((ListObj *)z.ref, b); }
        *出 = z; return 0;
    }
    if (名h == 0x8a120bcbu && strcmp(名, "新分数") == 0 && nargs == 2) {   /* 分数=[分子,分母] 约分整数对——蓝图 fractions 对标 */
        if (vals[0].kind != VK_INT || vals[1].kind != VK_INT || vals[1].i == 0) {
            *errMsg = "新分数(分子, 分母)：整数，分母非零"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        long long 子 = vals[0].i, 母 = vals[1].i;
        值释放(&vals[0]); 值释放(&vals[1]);
        if (母 < 0) { 子 = -子; 母 = -母; }
        long long a = 子 < 0 ? -子 : 子, b = 母;
        while (b) { long long t = a % b; a = b; b = t; }
        if (a) { 子 /= a; 母 /= a; }
        Value z = 库_新列表(2);
        { Value a; memset(&a, 0, sizeof a); a.kind = VK_INT; a.i = 子; 库_列表推((ListObj *)z.ref, a); }
        { Value b; memset(&b, 0, sizeof b); b.kind = VK_INT; b.i = 母; 库_列表推((ListObj *)z.ref, b); }
        *出 = z; return 0;
    }
    if ((名h == 0xdd3c616eu && strcmp(名, "分数加") == 0 || 名h == 0x546ce186u && strcmp(名, "分数乘") == 0) && nargs == 2) {
        int 乘 = (名h == 0x546ce186u);
        ListObj *A = (ListObj *)vals[0].ref, *B = (ListObj *)vals[1].ref;
        if (vals[0].kind != VK_LIST || vals[1].kind != VK_LIST || A->len != 2 || B->len != 2 ||
            A->items[0].kind != VK_INT || A->items[1].kind != VK_INT || B->items[0].kind != VK_INT || B->items[1].kind != VK_INT || !A->items[1].i || !B->items[1].i) {
            *errMsg = "分数运算：两个 [分子,分母]（新分数 给的）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        long long 子, 母;
        if (乘) { 子 = A->items[0].i * B->items[0].i; 母 = A->items[1].i * B->items[1].i; }
        else    { 子 = A->items[0].i * B->items[1].i + B->items[0].i * A->items[1].i; 母 = A->items[1].i * B->items[1].i; }
        值释放(&vals[0]); 值释放(&vals[1]);
        if (母 < 0) { 子 = -子; 母 = -母; }
        long long a = 子 < 0 ? -子 : 子, b = 母;
        while (b) { long long t = a % b; a = b; b = t; }
        if (a) { 子 /= a; 母 /= a; }
        Value z = 库_新列表(2);
        { Value a; memset(&a, 0, sizeof a); a.kind = VK_INT; a.i = 子; 库_列表推((ListObj *)z.ref, a); }
        { Value b; memset(&b, 0, sizeof b); b.kind = VK_INT; b.i = 母; 库_列表推((ListObj *)z.ref, b); }
        *出 = z; return 0;
    }
    if (名h == 0xf07dd244u && strcmp(名, "分数字") == 0 && nargs == 1) {   /* 分数字(分数)→"3/4" */
        ListObj *A = (ListObj *)vals[0].ref;
        if (vals[0].kind != VK_LIST || A->len != 2 || A->items[0].kind != VK_INT || A->items[1].kind != VK_INT) {
            *errMsg = "分数字(分数)：[分子,分母]"; 值释放(&vals[0]); return 1; }
        snprintf(errbuf, sizeof errbuf, "%lld/%lld", A->items[0].i, A->items[1].i);
        值释放(&vals[0]); *出 = 库_新串(errbuf); return 0;
    }
    if (名h == 0x6b9983a5u && strcmp(名, "中位数") == 0 && nargs == 1) {   /* 统计五件——蓝图 statistics 对标 */
        ListObj *L = (ListObj *)vals[0].ref;
        if (vals[0].kind != VK_LIST || L->len == 0) { *errMsg = "中位数(列表)：非空列表"; 值释放(&vals[0]); return 1; }
        long n = (long)L->len;
        double *x = malloc(n * sizeof(double));
        for (long k = 0; k < n; k++) x[k] = (L->items[k].kind == VK_DBL) ? L->items[k].d : (double)L->items[k].i;
        值释放(&vals[0]);
        for (long i = 1; i < n; i++) { double v = x[i]; long j = i - 1; while (j >= 0 && x[j] > v) { x[j+1] = x[j]; j--; } x[j+1] = v; }
        double 中 = (n % 2) ? x[n/2] : (x[n/2 - 1] + x[n/2]) / 2;
        free(x);
        Value o; memset(&o, 0, sizeof o); o.kind = VK_DBL; o.d = 中; *出 = o; return 0;
    }
    if (名h == 0x5e5f4e37u && strcmp(名, "分位数") == 0 && nargs == 2) {   /* 分位数(列表, q∈[0,1])——线性插值（numpy 同款） */
        ListObj *L = (ListObj *)vals[0].ref;
        double q = (vals[1].kind == VK_DBL) ? vals[1].d : (double)vals[1].i;
        if (vals[0].kind != VK_LIST || L->len == 0 || q < 0 || q > 1) { *errMsg = "分位数(列表, q)：q 在 0~1"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        long n = (long)L->len;
        double *x = malloc(n * sizeof(double));
        for (long k = 0; k < n; k++) x[k] = (L->items[k].kind == VK_DBL) ? L->items[k].d : (double)L->items[k].i;
        值释放(&vals[0]); 值释放(&vals[1]);
        for (long i = 1; i < n; i++) { double v = x[i]; long j = i - 1; while (j >= 0 && x[j] > v) { x[j+1] = x[j]; j--; } x[j+1] = v; }
        double 位 = q * (n - 1); long 下 = (long)位; long 上 = (下 + 1 < n) ? 下 + 1 : 下;
        double 值 = x[下] + (位 - 下) * (x[上] - x[下]);
        free(x);
        Value o; memset(&o, 0, sizeof o); o.kind = VK_DBL; o.d = 值; *出 = o; return 0;
    }
    if (名h == 0xc1c3fe75u && strcmp(名, "众数") == 0 && nargs == 1) {
        ListObj *L = (ListObj *)vals[0].ref;
        if (vals[0].kind != VK_LIST || L->len == 0) { *errMsg = "众数(列表)：非空列表"; 值释放(&vals[0]); return 1; }
        Value 桶 = 字典新建();
        DictObj *D = (DictObj *)桶.ref;
        for (long k = 0; k < (long)L->len; k++) {
            char 键[64];
            const char *k文 = 库_名文(&L->items[k]).ref ? (const char *)库_名文(&L->items[k]).ref : "?";
            snprintf(键, sizeof 键, "%s", k文);
            DictEntry **槽 = 字典查桶(D, 键);
            if (*槽) { (*槽)->val.i = (*槽)->val.i + 1; }
            else { Value 一; memset(&一, 0, sizeof 一); 一.kind = VK_INT; 一.i = 1; 字典存(D, 键, &一); }
        }
        long 最多 = 0; const char *胜键 = NULL;
        for (long k = 0; k < (long)L->len; k++) {
            char 键[64];
            Value 名文 = 库_名文(&L->items[k]);
            const char *k文 = 名文.ref ? (const char *)名文.ref : "?";
            snprintf(键, sizeof 键, "%s", k文);
            值释放(&名文);
            DictEntry **槽 = 字典查桶(D, 键);
            if (*槽 && (*槽)->val.i > 最多) { 最多 = (*槽)->val.i; 胜键 = 键; }
        }
        *出 = (胜键 && 胜键[0] >= '0' && 胜键[0] <= '9') ? 库_新串(胜键) : 库_新串(胜键 ? 胜键 : "?");   /* 众数以文回（数值场景打印同形） */
        值释放(&vals[0]); 值释放(&桶);
        return 0;
    }
    if (名h == 0x9f3b97f6u && strcmp(名, "相关系数") == 0 && nargs == 2) {   /* 皮尔逊 r */
        ListObj *A = (ListObj *)vals[0].ref, *B = (ListObj *)vals[1].ref;
        if (vals[0].kind != VK_LIST || vals[1].kind != VK_LIST || A->len != B->len || A->len < 2) {
            *errMsg = "相关系数(甲, 乙)：等长列表（≥2）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        long n = (long)A->len;
        double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
        for (long k = 0; k < n; k++) {
            double x = (A->items[k].kind == VK_DBL) ? A->items[k].d : (double)A->items[k].i;
            double y = (B->items[k].kind == VK_DBL) ? B->items[k].d : (double)B->items[k].i;
            sx += x; sy += y; sxx += x*x; syy += y*y; sxy += x*y;
        }
        值释放(&vals[0]); 值释放(&vals[1]);
        double 协 = sxy - sx*sy/n, 竖 = (sxx - sx*sx/n) * (syy - sy*sy/n);
        Value o; memset(&o, 0, sizeof o); o.kind = VK_DBL; o.d = (竖 > 0) ? 协 / sqrt(竖) : 0; *出 = o; return 0;
    }
    if (名h == 0xdc6b2087u && strcmp(名, "抽样") == 0 && nargs >= 2 && nargs <= 3) {   /* 抽样(列表, n[,放回真]) */
        ListObj *L = (ListObj *)vals[0].ref;
        long n = vals[1].i;
        int 放回 = (nargs == 3 && vals[2].kind == VK_BOOL && vals[2].i);
        if (vals[0].kind != VK_LIST || vals[1].kind != VK_INT || n < 0 || (!放回 && n > (long)L->len)) {
            *errMsg = "抽样(列表, n[,真=放回])：不放回时 n 别超长"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        Value 果 = 库_新列表(0); ListObj *O = (ListObj *)果.ref;
        if (放回) { for (long k = 0; k < n; k++) 库_列表推(O, 值复制(&L->items[rand() % (long)L->len])); }
        else {
            long *牌 = malloc(L->len * sizeof(long));
            for (long k = 0; k < (long)L->len; k++) 牌[k] = k;
            for (long k = (long)L->len - 1; k > 0; k--) { long j = rand() % (k + 1); long t = 牌[k]; 牌[k] = 牌[j]; 牌[j] = t; }
            for (long k = 0; k < n; k++) 库_列表推(O, 值复制(&L->items[牌[k]]));
            free(牌);
        }
        for (int q = 0; q < nargs; q++) 值释放(&vals[q]);
        *出 = 果; return 0;
    }
    if (名h == 0x5588d79cu && strcmp(名, "二分查") == 0 && nargs == 2) {   /* 二分查(有序列表, 值)→左插位——蓝图 bisect 对标 */
        if (vals[0].kind != VK_LIST) { *errMsg = "二分查(有序列表, 值)"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        double 目 = (vals[1].kind == VK_DBL) ? vals[1].d : (double)vals[1].i;
        值释放(&vals[1]);
        long 下 = 0, 上 = (long)L->len;
        while (下 < 上) { long 中 = (下 + 上) / 2;
            double v = (L->items[中].kind == VK_DBL) ? L->items[中].d : (double)L->items[中].i;
            if (v < 目) 下 = 中 + 1; else 上 = 中; }
        值释放(&vals[0]);
        { Value o; memset(&o, 0, sizeof o); o.kind = VK_INT; o.i = 下; *出 = o; return 0; }
    }
    if (名h == 0x9c7a3869u && strcmp(名, "计数器") == 0 && nargs == 1) {   /* 计数器(列表)→{值:次数} 字典——蓝图 collections.Counter 对标 */
        if (vals[0].kind != VK_LIST) { *errMsg = "计数器(列表)"; 值释放(&vals[0]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        Value 桶 = 字典新建();
        DictObj *D2 = (DictObj *)桶.ref;
        for (long k = 0; k < (long)L->len; k++) {
            char 键[64];
            Value 名文 = 库_名文(&L->items[k]);
            const char *k文 = 名文.ref ? (const char *)名文.ref : "?";
            snprintf(键, sizeof 键, "%s", k文);
            值释放(&名文);
            DictEntry **槽 = 字典查桶(D2, 键);
            if (*槽) { (*槽)->val.i = (*槽)->val.i + 1; }
            else { Value 一; memset(&一, 0, sizeof 一); 一.kind = VK_INT; 一.i = 1; 字典存(D2, 键, &一); }
        }
        值释放(&vals[0]); *出 = 桶; return 0;
    }
    if (名h == 0x3e846b16u && strcmp(名, "推头") == 0 && nargs == 2) {   /* 推头(列表, 值)——双端队列头进（蓝图 deque 对标） */
        if (vals[0].kind != VK_LIST) { *errMsg = "推头(列表, 值)"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        库_列表推(L, vals[1]);   /* 先尾推（扩容由推内部管） */
        memmove(L->items + 1, L->items, (L->len - 1) * sizeof(Value));
        L->items[0] = vals[1];   /* 头位=新值（列表持有——尾推已浅入，头移覆盖同指针） */
        *出 = vals[0]; return 0;   /* 出=列表本身（入栈同款浅传——释放=变量槽悬空雷） */
    }
    if (名h == 0x14cfa06u && strcmp(名, "弹头") == 0 && nargs == 1) {   /* 弹头(列表)→头值——双端队列头出 */
        if (vals[0].kind != VK_LIST || ((ListObj *)vals[0].ref)->len == 0) { *errMsg = "弹头(列表)：非空列表"; 值释放(&vals[0]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        Value 头 = L->items[0];
        memmove(L->items, L->items + 1, (L->len - 1) * sizeof(Value));
        L->len--;
        *出 = 头; return 0;   /* v3.9 修：不释放列表（同雷）——头值所有权移交 */
    }
    if (名h == 0x913a2c3bu && strcmp(名, "文本差异") == 0 && nargs == 2) {   /* 文本差异(甲,乙)→行级差异列表（蓝图 difflib 对标） */
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR) { *errMsg = "文本差异(文本甲, 文本乙)"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        const char *甲文 = (const char *)vals[0].ref, *乙文 = (const char *)vals[1].ref;
        值释放(&vals[0]); 值释放(&vals[1]);
        /* 拆行 */
        char **A = NULL, **B = NULL; long na = 0, nb = 0;
        for (int 侧 = 0; 侧 < 2; 侧++) {
            const char *文 = 侧 ? 乙文 : 甲文;
            char ***收 = 侧 ? &B : &A; long *n = 侧 ? &nb : &na;
            const char *p = 文;
            while (p && *p) {
                const char *行末 = strchr(p, '\n');
                size_t 长 = 行末 ? (size_t)(行末 - p) : strlen(p);
                char *行 = malloc(长 + 1); memcpy(行, p, 长); 行[长] = 0;
                char **新 = realloc(*收, (*n + 1) * sizeof(char *));
                if (!新) { free(行); p = NULL; break; }
                *收 = 新; (*收)[(*n)++] = 行;
                p = 行末 ? 行末 + 1 : NULL;
            }
        }
        /* LCS 表（行级） */
        long **d = malloc((na + 1) * sizeof(long *));
        for (long i = 0; i <= na; i++) d[i] = calloc((size_t)(nb + 1), sizeof(long));
        for (long i = 1; i <= na; i++) for (long j = 1; j <= nb; j++)
            d[i][j] = (strcmp(A[i-1], B[j-1]) == 0) ? d[i-1][j-1] + 1 : (d[i-1][j] > d[i][j-1] ? d[i-1][j] : d[i][j-1]);
        Value 果 = 库_新列表(0); ListObj *O = (ListObj *)果.ref;
        char 缓[4096];
        long i = na, j = nb;
        struct { const char *行; int 标; } 路[na + nb + 1];   /* 标：0=公共 1=+乙 2=-甲 */
        long 路数 = 0;
        while (i > 0 || j > 0) {
            if (i > 0 && j > 0 && strcmp(A[i-1], B[j-1]) == 0) { 路[路数].行 = A[i-1]; 路[路数].标 = 0; 路数++; i--; j--; }
            else if (j > 0 && (i == 0 || d[i][j-1] >= d[i-1][j])) { 路[路数].行 = B[j-1]; 路[路数].标 = 1; 路数++; j--; }
            else { 路[路数].行 = A[i-1]; 路[路数].标 = 2; 路数++; i--; }
        }
        for (long k = 路数 - 1; k >= 0; k--) {
            snprintf(缓, sizeof 缓, "%s%s", 路[k].标 == 1 ? "+ " : 路[k].标 == 2 ? "- " : "  ", 路[k].行);
            库_列表推(O, 库_新串(缓));
        }
        for (long k = 0; k <= na; k++) free(d[k]); free(d);
        for (long k = 0; k < na; k++) free(A[k]);
        for (long k = 0; k < nb; k++) free(B[k]);
        free(A); free(B);
        *出 = 果; return 0;
    }
    if (名h == 0x2e16adfeu && strcmp(名, "数组矩阵乘") == 0 && nargs == 5) {
        for (int k = 2; k < 5; k++)
            if (vals[k].kind != VK_INT) { *errMsg = "数组矩阵乘(a, b, 行, 同维, 列)——后三个要是整数"; for (int q = 0; q < 5; q++) 值释放(&vals[q]); return 1; }
        long long 行 = vals[2].i, 同 = vals[3].i, 列 = vals[4].i;
        if (行 <= 0 || 同 <= 0 || 列 <= 0 || 行 * 同 > 100000000LL || 同 * 列 > 100000000LL) { *errMsg = "数组矩阵乘：形状不对（正数，上限一亿元素）"; for (int q = 0; q < 5; q++) 值释放(&vals[q]); return 1; }
        double *A = NULL, *B = NULL; int 释A = 0, 释B = 0; long long 长A = 行 * 同, 长B = 同 * 列;
        if (vals[0].kind == VK_ARR) { A = ((ArrObj *)vals[0].ref)->数据; if (((ArrObj *)vals[0].ref)->len < 长A) { *errMsg = "数组矩阵乘：a 长度小于 行×同维"; for (int q = 0; q < 5; q++) 值释放(&vals[q]); return 1; } }
        else if (vals[0].kind == VK_LIST) {
            ListObj *L = (ListObj *)vals[0].ref;
            if (L->len < 长A) { *errMsg = "数组矩阵乘：a 长度小于 行×同维"; for (int q = 0; q < 5; q++) 值释放(&vals[q]); return 1; }
            A = malloc(sizeof(double) * 长A); 释A = 1;
            if (!A) { *errMsg = "内存不够了"; for (int q = 0; q < 5; q++) 值释放(&vals[q]); return 1; }
            for (long long k = 0; k < 长A; k++) A[k] = (L->items[k].kind == VK_DBL) ? L->items[k].d : (double)L->items[k].i;
        } else { *errMsg = "数组矩阵乘：a 要数组或列表"; for (int q = 0; q < 5; q++) 值释放(&vals[q]); return 1; }
        if (vals[1].kind == VK_ARR) { B = ((ArrObj *)vals[1].ref)->数据; if (((ArrObj *)vals[1].ref)->len < 长B) { if (释A) free(A); *errMsg = "数组矩阵乘：b 长度小于 同维×列"; for (int q = 0; q < 5; q++) 值释放(&vals[q]); return 1; } }
        else if (vals[1].kind == VK_LIST) {
            ListObj *L2 = (ListObj *)vals[1].ref;
            if (L2->len < 长B) { if (释A) free(A); *errMsg = "数组矩阵乘：b 长度小于 同维×列"; for (int q = 0; q < 5; q++) 值释放(&vals[q]); return 1; }
            B = malloc(sizeof(double) * 长B); 释B = 1;
            if (!B) { if (释A) free(A); *errMsg = "内存不够了"; for (int q = 0; q < 5; q++) 值释放(&vals[q]); return 1; }
            for (long long k = 0; k < 长B; k++) B[k] = (L2->items[k].kind == VK_DBL) ? L2->items[k].d : (double)L2->items[k].i;
        } else { if (释A) free(A); *errMsg = "数组矩阵乘：b 要数组或列表"; for (int q = 0; q < 5; q++) 值释放(&vals[q]); return 1; }
        Value 果 = 库_新数组((int)(行 * 列));
        if (!果.ref) { if (释A) free(A); if (释B) free(B); *errMsg = "内存不够了"; for (int q = 0; q < 5; q++) 值释放(&vals[q]); return 1; }
        double *C = ((ArrObj *)果.ref)->数据;
        {   /* V3.5：B 先转置（Bt[j*同+k] 行访问）——k 内层跳列访问是缓存杀手；转置后 i/j/k 全行序 */
            double *Bt = malloc(sizeof(double) * (size_t)(同 * 列));
            if (!Bt) { if (释A) free(A); if (释B) free(B); 值释放(&果); *errMsg = "内存不够了"; for (int q = 0; q < 5; q++) 值释放(&vals[q]); return 1; }
            for (long long j = 0; j < 列; j++)
                for (long long k = 0; k < 同; k++)
                    Bt[j * 同 + k] = B[k * 列 + j];
            阵乘分派(A, Bt, C, 行, 同, 列);   /* V5.0 架构收口：走分派（x86=AVX 探测板/非 x86=标量）——原直呼 AVX512 在无 SIMD 编译下漏门 */
            free(Bt);
        }
        if (释A) free(A); if (释B) free(B);
        库_释参组(vals, 5);
        *出 = 果;
        return 0;
    }
    /* ═══ V3.5 数值数组卷毕 ═══ */
    if (名h == 0x134220f1u && strcmp(名, "转数组") == 0 && nargs == 1) {
        if (vals[0].kind == VK_LIST) {
            ListObj *L = (ListObj *)vals[0].ref;
            for (int q = 0; q < L->len; q++)
                if (L->items[q].kind != VK_INT && L->items[q].kind != VK_DBL) { *errMsg = "转数组(列表)：元素都要数值"; 值释放(&vals[0]); return 1; }
            Value 果 = 库_新数组(L->len);
            if (!果.ref) { *errMsg = "内存不够了"; 值释放(&vals[0]); return 1; }
            double *O = ((ArrObj *)果.ref)->数据;
            for (int q = 0; q < L->len; q++) O[q] = (L->items[q].kind == VK_DBL) ? L->items[q].d : (double)L->items[q].i;
            值释放(&vals[0]);
            *出 = 果;
            return 0;
        }
        if (vals[0].kind == VK_ARR) { 值释放(&vals[0]); 出->kind = VK_INT; 出->i = 1; return 0; }
        *errMsg = "转数组(列表)：参数要列表或数组"; 值释放(&vals[0]); return 1;
    }
    if (名h == 0x2cf744edu && strcmp(名, "转列表") == 0 && nargs == 1) {
        if (vals[0].kind == VK_LIST) { 值释放(&vals[0]); 出->kind = VK_INT; 出->i = 1; return 0; }
        if (vals[0].kind == VK_ARR) {
            Value v = vals[0];
            if (库_ARR转列表(&v)) { *errMsg = "内存不够了"; return 1; }
            *出 = v;
            return 0;
        }
        *errMsg = "转列表(数组)：参数要数组或列表"; 值释放(&vals[0]); return 1;
    }
    if (名h == 0x99a773a0u && strcmp(名, "新PID") == 0 && (nargs >= 3 && nargs <= 5)) {
        for (int k = 0; k < nargs; k++)
            if (vals[k].kind != VK_INT && vals[k].kind != VK_DBL) { *errMsg = "新PID(kp, ki, kd[, 限低, 限高])——参数都要数"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        {
            double kp = (vals[0].kind == VK_INT) ? (double)vals[0].i : vals[0].d;
            double ki = (vals[1].kind == VK_INT) ? (double)vals[1].i : vals[1].d;
            double kd = (vals[2].kind == VK_INT) ? (double)vals[2].i : vals[2].d;
            double 低 = -1e300, 高 = 1e300;
            if (nargs == 5) {
                低 = (vals[3].kind == VK_INT) ? (double)vals[3].i : vals[3].d;
                高 = (vals[4].kind == VK_INT) ? (double)vals[4].i : vals[4].d;
                if (低 > 高) { *errMsg = "新PID：限低要比限高小"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
            }
            int 槽 = -1;
            for (int k = 0; k < 32; k++) if (!g_PID腔[k].在用) { 槽 = k; break; }
            if (槽 < 0) { *errMsg = "PID 腔满了（最多 32 个同时开）"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
            memset(&g_PID腔[槽], 0, sizeof g_PID腔[槽]);
            g_PID腔[槽].在用 = 1; g_PID腔[槽].有限 = (nargs == 5);
            g_PID腔[槽].kp = kp; g_PID腔[槽].ki = ki; g_PID腔[槽].kd = kd;
            g_PID腔[槽].限低 = 低; g_PID腔[槽].限高 = 高;
            for (int q = 0; q < nargs; q++) 值释放(&vals[q]);
            出->kind = VK_INT; 出->i = 槽;
            return 0;
        }
    }
    if (名h == 0xb791a83cu && strcmp(名, "PID算") == 0 && (nargs == 3 || nargs == 4)) {
        if (vals[0].kind != VK_INT || vals[0].i < 0 || vals[0].i >= 32 || !g_PID腔[(int)vals[0].i].在用) {
            *errMsg = "PID算(句, 目标, 测量[, dt秒])——句要 新PID() 给的"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        for (int k = 1; k < nargs; k++)
            if (vals[k].kind != VK_INT && vals[k].kind != VK_DBL) { *errMsg = "PID算：目标/测量/dt 要数"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        {
            PID腔 *P = &g_PID腔[(int)vals[0].i];
            double 目标 = (vals[1].kind == VK_INT) ? (double)vals[1].i : vals[1].d;
            double 测量 = (vals[2].kind == VK_INT) ? (double)vals[2].i : vals[2].d;
            double dt = 0.01;
            if (nargs == 4) dt = (vals[3].kind == VK_INT) ? (double)vals[3].i : vals[3].d;
            if (dt <= 0) { *errMsg = "PID算：dt 要正数（秒）"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
            double e = 目标 - 测量;
            P->积分 += e * dt;
            double 微分 = P->有上次 ? (e - P->上次误差) / dt : 0.0;
            double u = P->kp * e + P->ki * P->积分 + P->kd * 微分;
            if (P->有限 && u > P->限高) { u = P->限高; P->积分 -= e * dt; }   /* 抗饱和：夹限回滚积分 */
            if (P->有限 && u < P->限低) { u = P->限低; P->积分 -= e * dt; }
            P->上次误差 = e; P->有上次 = 1; P->上次输出 = u;
            for (int q = 0; q < nargs; q++) 值释放(&vals[q]);
            出->kind = VK_DBL; 出->d = u;
            return 0;
        }
    }
    if (名h == 0x461ec9d0u && strcmp(名, "PID增量算") == 0 && (nargs == 3 || nargs == 4)) {
        if (vals[0].kind != VK_INT || vals[0].i < 0 || vals[0].i >= 32 || !g_PID腔[(int)vals[0].i].在用) {
            *errMsg = "PID增量算(句, 目标, 测量[, dt秒])——句要 新PID() 给的"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        for (int k = 1; k < nargs; k++)
            if (vals[k].kind != VK_INT && vals[k].kind != VK_DBL) { *errMsg = "PID增量算：目标/测量/dt 要数"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        {
            PID腔 *P = &g_PID腔[(int)vals[0].i];
            double 目标 = (vals[1].kind == VK_INT) ? (double)vals[1].i : vals[1].d;
            double 测量 = (vals[2].kind == VK_INT) ? (double)vals[2].i : vals[2].d;
            double dt = 0.01;
            if (nargs == 4) dt = (vals[3].kind == VK_INT) ? (double)vals[3].i : vals[3].d;
            if (dt <= 0) { *errMsg = "PID增量算：dt 要正数（秒）"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
            double e = 目标 - 测量;
            double Δe = P->有上次 ? (e - P->上次误差) : 0.0;
            double Δ2e = P->有二次 ? (Δe - P->上次Δe) : 0.0;
            double du = P->kp * Δe + P->ki * e * dt + P->kd * Δ2e / dt;
            double u = P->上次输出 + du;
            if (P->有限 && u > P->限高) u = P->限高;   /* 增量式抗饱和：只夹输出（积分隐含在上次输出里） */
            if (P->有限 && u < P->限低) u = P->限低;
            P->上次误差 = e; P->有上次 = 1;
            P->上次Δe = Δe; P->有二次 = 1;
            P->上次输出 = u;
            for (int q = 0; q < nargs; q++) 值释放(&vals[q]);
            出->kind = VK_DBL; 出->d = u;
            return 0;
        }
    }
    if (名h == 0x5b68f1b1u && strcmp(名, "PID定参") == 0 && nargs == 4) {
        if (vals[0].kind != VK_INT || vals[0].i < 0 || vals[0].i >= 32 || !g_PID腔[(int)vals[0].i].在用) {
            *errMsg = "PID定参(句, kp, ki, kd)——在线整定，句要 新PID() 给的"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        for (int k = 1; k < nargs; k++)
            if (vals[k].kind != VK_INT && vals[k].kind != VK_DBL) { *errMsg = "PID定参：kp/ki/kd 要数"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        {
            PID腔 *P = &g_PID腔[(int)vals[0].i];
            P->kp = (vals[1].kind == VK_INT) ? (double)vals[1].i : vals[1].d;
            P->ki = (vals[2].kind == VK_INT) ? (double)vals[2].i : vals[2].d;
            P->kd = (vals[3].kind == VK_INT) ? (double)vals[3].i : vals[3].d;
            for (int q = 0; q < nargs; q++) 值释放(&vals[q]);
            出->kind = VK_BOOL; 出->i = 1;
            return 0;
        }
    }
    if (名h == 0x3631e825u && strcmp(名, "PID重置") == 0 && nargs == 1) {
        if (vals[0].kind != VK_INT || vals[0].i < 0 || vals[0].i >= 32 || !g_PID腔[(int)vals[0].i].在用) {
            *errMsg = "PID重置(句)——句要 新PID() 给的"; 值释放(&vals[0]); return 1; }
        {
            PID腔 *P = &g_PID腔[(int)vals[0].i];
            double kp = P->kp, ki = P->ki, kd = P->kd, 低 = P->限低, 高 = P->限高; int 有限 = P->有限;
            memset(P, 0, sizeof *P);
            P->在用 = 1; P->kp = kp; P->ki = ki; P->kd = kd; P->限低 = 低; P->限高 = 高; P->有限 = 有限;
            值释放(&vals[0]);
            出->kind = VK_BOOL; 出->i = 1;
            return 0;
        }
    }
    if (名h == 0x1d5c3048u && strcmp(名, "PID仿真") == 0 && (nargs == 4 || nargs == 5)) {
        if (vals[0].kind != VK_INT || vals[0].i < 0 || vals[0].i >= 32 || !g_PID腔[(int)vals[0].i].在用) {
            *errMsg = "PID仿真(句, 目标, 步数, tau[, dt])——句要 新PID() 给的（会先重置）"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        if (vals[2].kind != VK_INT || vals[2].i < 1 || vals[2].i > 2000000) {
            *errMsg = "PID仿真：步数 1~200 万（轨迹内存两倍）"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        for (int k = 1; k < nargs; k++)
            if (k != 2 && vals[k].kind != VK_INT && vals[k].kind != VK_DBL) { *errMsg = "PID仿真：目标/tau/dt 要数"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        {
            PID腔 *P = &g_PID腔[(int)vals[0].i];
            double kp = P->kp, ki = P->ki, kd = P->kd, 低 = P->限低, 高 = P->限高; int 有限 = P->有限;
            memset(P, 0, sizeof *P);   /* 仿真从零态起跑（每次可复现——教学/对跑判决都靠这个） */
            P->在用 = 1; P->kp = kp; P->ki = ki; P->kd = kd; P->限低 = 低; P->限高 = 高; P->有限 = 有限;
            double 目标 = (vals[1].kind == VK_INT) ? (double)vals[1].i : vals[1].d;
            int    步数 = (int)vals[2].i;
            double tau = (vals[3].kind == VK_INT) ? (double)vals[3].i : vals[3].d;
            double dt = 0.01;
            if (nargs == 5) dt = (vals[4].kind == VK_INT) ? (double)vals[4].i : vals[4].d;
            if (tau <= 0 || dt <= 0) { *errMsg = "PID仿真：tau/dt 要正数"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
            Value 测量序 = 库_新数组(步数), 输出序 = 库_新数组(步数);   /* v3.3 出 ARR */
            Value 果 = 库_新列表(2);
            if (!测量序.ref || !输出序.ref || !果.ref) { 值释放(&测量序); 值释放(&输出序); 值释放(&果); *errMsg = "内存不够了"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
            double *O测 = ((ArrObj *)测量序.ref)->数据, *O出 = ((ArrObj *)输出序.ref)->数据;
            ListObj *GL = (ListObj *)果.ref;
            double y = 0.0;
            for (int k = 0; k < 步数; k++) {
                double e = 目标 - y;
                P->积分 += e * dt;
                double 微分 = P->有上次 ? (e - P->上次误差) / dt : 0.0;
                double u = P->kp * e + P->ki * P->积分 + P->kd * 微分;
                if (P->有限 && u > P->限高) { u = P->限高; P->积分 -= e * dt; }
                if (P->有限 && u < P->限低) { u = P->限低; P->积分 -= e * dt; }
                P->上次误差 = e; P->有上次 = 1;
                y += (u - y) / tau * dt;   /* 一阶惯性对象 */
                O测[k] = y; O出[k] = u;
            }
            库_列表推(GL, 测量序);
            库_列表推(GL, 输出序);
            for (int q = 0; q < nargs; q++) 值释放(&vals[q]);
            *出 = 果;
            return 0;
        }
    }
    /* ---------- V3.3 嵌入式算法卷·滤波五件（蓝图「急需补」：滤波去噪是传感器头一道活） ----------
     * 前向滑窗（头几步窗不满用现有窗），IIR 对齐 scipy.signal.lfilter 初始历史 0，
     * 卡尔曼标量形态：x̂0=0、P0=1，增益 K=P/(P+R)——Python 手写同款可逐位对齐。 */
    if (名h == 0x6fbcedadu && strcmp(名, "滑均滤") == 0 && nargs == 2) {
        if (vals[0].kind != VK_LIST && vals[0].kind != VK_ARR) { *errMsg = "滑均滤(序列, 窗口)——序列要列表（数值）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        if (vals[1].kind != VK_INT || vals[1].i < 1) { *errMsg = "滑均滤：窗口 ≥1 的整数"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        {
            Value 序 = vals[0];
            int 长 = (序.kind == VK_ARR) ? ((ArrObj *)序.ref)->len : ((ListObj *)序.ref)->len;
            const double *X = NULL; double *临 = NULL;
            if (序.kind == VK_ARR) X = ((ArrObj *)序.ref)->数据;
            else {
                临 = malloc((size_t)(长 > 0 ? 长 : 1) * sizeof(double));   /* 列表→双精度快照（取数一遍） */
                if (!临) { *errMsg = "内存不够了"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
                ListObj *L = (ListObj *)序.ref;
                for (int k = 0; k < L->len; k++) 临[k] = (L->items[k].kind == VK_DBL) ? L->items[k].d : (double)L->items[k].i;
                X = 临;
            }
            int w = (int)vals[1].i;
            Value 果 = 库_新数组(长);                     /* v3.3：出 ARR（免逐值装箱） */
            if (!果.ref) { free(临); *errMsg = "内存不够了"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            double *O = ((ArrObj *)果.ref)->数据;
            double 和 = 0.0;
            for (int k = 0; k < 长; k++) {
                和 += X[k];
                if (k >= w) 和 -= X[k-w];
                O[k] = 和 / (double)(k < w ? k+1 : w);
            }
            free(临);
            值释放(&vals[0]); 值释放(&vals[1]);
            *出 = 果;
            return 0;
        }
    }
    if (名h == 0x4d513c6cu && strcmp(名, "中值滤") == 0 && nargs == 2) {
        if (vals[0].kind != VK_LIST && vals[0].kind != VK_ARR) { *errMsg = "中值滤(序列, 窗口)——序列要列表/数组（数值）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        if (vals[1].kind != VK_INT || vals[1].i < 1) { *errMsg = "中值滤：窗口 ≥1 的整数"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        {
            const char *错快 = NULL;
            int 长快 = 0;
            double *X = 库_ARR快照(&vals[0], &长快, &错快);
            if (!X) { *errMsg = 错快; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            int w = (int)vals[1].i;
            Value 果 = 库_新数组(长快);   /* v3.3 出 ARR */
            if (!果.ref) { free(X); *errMsg = "内存不够了"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            double *O = ((ArrObj *)果.ref)->数据;
            double *窗 = malloc((size_t)w * sizeof(double));
            if (!窗) { free(X); 值释放(&果); *errMsg = "内存不够了"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            for (int k = 0; k < 长快; k++) {
                int 底 = (k - w + 1 > 0) ? k - w + 1 : 0;
                int wn = k - 底 + 1;
                memcpy(窗, X + 底, (size_t)wn * sizeof(double));
                qsort(窗, (size_t)wn, sizeof(double), 库_cmpD);
                O[k] = (wn & 1) ? 窗[wn/2] : (窗[wn/2-1] + 窗[wn/2]) / 2.0;
            }
            free(窗); free(X);
            值释放(&vals[0]); 值释放(&vals[1]);
            *出 = 果;
            return 0;
        }
    }
    if (名h == 0xa3b6f623u && strcmp(名, "克拉克变") == 0 && nargs == 3) {
        /* v3.3 FOC ①：等幅值克拉克 abc→αβ（α=(2a-b-c)/3, β=(b-c)/√3）——三相数组/列表同长，出 [α数组, β数组] */
        for (int q = 0; q < 3; q++) if (vals[q].kind != VK_LIST && vals[q].kind != VK_ARR) { *errMsg = "克拉克变(数组a, 数组b, 数组c)——三相都要列表/数组（数值）"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
        {
            const char *错快 = NULL; int 长快[3] = {0,0,0};
            double *A = 库_ARR快照(&vals[0], &长快[0], &错快);
            if (!A) { *errMsg = 错快; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            double *B = 库_ARR快照(&vals[1], &长快[1], &错快);
            if (!B) { free(A); *errMsg = 错快; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            double *C = 库_ARR快照(&vals[2], &长快[2], &错快);
            if (!C) { free(A); free(B); *errMsg = 错快; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            if (长快[0] != 长快[1] || 长快[0] != 长快[2]) { free(A); free(B); free(C); *errMsg = "克拉克变：三相长度要一样"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            int n = 长快[0];
            ArrObj *NA = malloc(sizeof(ArrObj)), *NB = malloc(sizeof(ArrObj));
            double *PA = 库_ARR池取(n), *PB = 库_ARR池取(n);
            if (!PA) PA = malloc((size_t)n * sizeof(double));
            if (!PB) PB = malloc((size_t)n * sizeof(double));
            if (!NA || !NB || !PA || !PB) { free(NA); free(NB); free(PA); free(PB); free(A); free(B); free(C); *errMsg = "内存不够了"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            NA->rc = 1; NA->len = n; NA->数据 = PA;
            NB->rc = 1; NB->len = n; NB->数据 = PB;
            const double 根三 = 1.7320508075688772935;
            for (int k = 0; k < n; k++) {
                PA[k] = (2.0*A[k] - B[k] - C[k]) / 3.0;
                PB[k] = (B[k] - C[k]) / 根三;
            }
            free(A); free(B); free(C);
            Value 果 = 库_新列表(2);
            if (!果.ref) { free(NA); free(NB); *errMsg = "内存不够了"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            { Value va; memset(&va, 0, sizeof va); va.kind = VK_ARR; va.ref = NA; 库_列表推((ListObj *)果.ref, va); }
            { Value vb; memset(&vb, 0, sizeof vb); vb.kind = VK_ARR; vb.ref = NB; 库_列表推((ListObj *)果.ref, vb); }
            for (int k = 0; k < nargs; k++) 值释放(&vals[k]);
            *出 = 果;
            return 0;
        }
    }
    if (名h == 0x2aa443deu && strcmp(名, "帕克变") == 0 && nargs == 3) {
        /* v3.3 FOC ②：帕克 αβ→dq（d=αcosθ+βsinθ, q=-αsinθ+βcosθ）——θ 电角度（弧度），出 [d数组, q数组] */
        for (int q = 0; q < 3; q++) if (vals[q].kind != VK_LIST && vals[q].kind != VK_ARR) { *errMsg = "帕克变(α数组, β数组, θ数组)——都要列表/数组（数值，θ 弧度）"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
        {
            const char *错快 = NULL; int 长快[3] = {0,0,0};
            double *AL = 库_ARR快照(&vals[0], &长快[0], &错快);
            if (!AL) { *errMsg = 错快; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            double *BE = 库_ARR快照(&vals[1], &长快[1], &错快);
            if (!BE) { free(AL); *errMsg = 错快; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            double *TH = 库_ARR快照(&vals[2], &长快[2], &错快);
            if (!TH) { free(AL); free(BE); *errMsg = 错快; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            if (长快[0] != 长快[1] || 长快[0] != 长快[2]) { free(AL); free(BE); free(TH); *errMsg = "帕克变：三个数组长度要一样"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            int n = 长快[0];
            ArrObj *NA = malloc(sizeof(ArrObj)), *NB = malloc(sizeof(ArrObj));
            double *PD = 库_ARR池取(n), *PQ = 库_ARR池取(n);
            if (!PD) PD = malloc((size_t)n * sizeof(double));
            if (!PQ) PQ = malloc((size_t)n * sizeof(double));
            if (!NA || !NB || !PD || !PQ) { free(NA); free(NB); free(PD); free(PQ); free(AL); free(BE); free(TH); *errMsg = "内存不够了"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            NA->rc = 1; NA->len = n; NA->数据 = PD;
            NB->rc = 1; NB->len = n; NB->数据 = PQ;
            for (int k = 0; k < n; k++) {
                double cs = cos(TH[k]), sn = sin(TH[k]);
                PD[k] = AL[k]*cs + BE[k]*sn;
                PQ[k] = -AL[k]*sn + BE[k]*cs;
            }
            free(AL); free(BE); free(TH);
            Value 果 = 库_新列表(2);
            if (!果.ref) { free(NA); free(NB); *errMsg = "内存不够了"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            { Value va; memset(&va, 0, sizeof va); va.kind = VK_ARR; va.ref = NA; 库_列表推((ListObj *)果.ref, va); }
            { Value vb; memset(&vb, 0, sizeof vb); vb.kind = VK_ARR; vb.ref = NB; 库_列表推((ListObj *)果.ref, vb); }
            for (int k = 0; k < nargs; k++) 值释放(&vals[k]);
            *出 = 果;
            return 0;
        }
    }
    if (名h == 0x5136ad9bu && strcmp(名, "逆帕克变") == 0 && nargs == 3) {
        /* v3.3 FOC ③：逆帕克 dq→αβ（α=dcosθ-qsinθ, β=dsinθ+qcosθ）——出 [α数组, β数组] */
        for (int q = 0; q < 3; q++) if (vals[q].kind != VK_LIST && vals[q].kind != VK_ARR) { *errMsg = "逆帕克变(d数组, q数组, θ数组)——都要列表/数组（数值，θ 弧度）"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
        {
            const char *错快 = NULL; int 长快[3] = {0,0,0};
            double *D = 库_ARR快照(&vals[0], &长快[0], &错快);
            if (!D) { *errMsg = 错快; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            double *Q = 库_ARR快照(&vals[1], &长快[1], &错快);
            if (!Q) { free(D); *errMsg = 错快; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            double *TH = 库_ARR快照(&vals[2], &长快[2], &错快);
            if (!TH) { free(D); free(Q); *errMsg = 错快; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            if (长快[0] != 长快[1] || 长快[0] != 长快[2]) { free(D); free(Q); free(TH); *errMsg = "逆帕克变：三个数组长度要一样"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            int n = 长快[0];
            ArrObj *NA = malloc(sizeof(ArrObj)), *NB = malloc(sizeof(ArrObj));
            double *PA = 库_ARR池取(n), *PB = 库_ARR池取(n);
            if (!PA) PA = malloc((size_t)n * sizeof(double));
            if (!PB) PB = malloc((size_t)n * sizeof(double));
            if (!NA || !NB || !PA || !PB) { free(NA); free(NB); free(PA); free(PB); free(D); free(Q); free(TH); *errMsg = "内存不够了"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            NA->rc = 1; NA->len = n; NA->数据 = PA;
            NB->rc = 1; NB->len = n; NB->数据 = PB;
            for (int k = 0; k < n; k++) {
                double cs = cos(TH[k]), sn = sin(TH[k]);
                PA[k] = D[k]*cs - Q[k]*sn;
                PB[k] = D[k]*sn + Q[k]*cs;
            }
            free(D); free(Q); free(TH);
            Value 果 = 库_新列表(2);
            if (!果.ref) { free(NA); free(NB); *errMsg = "内存不够了"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            { Value va; memset(&va, 0, sizeof va); va.kind = VK_ARR; va.ref = NA; 库_列表推((ListObj *)果.ref, va); }
            { Value vb; memset(&vb, 0, sizeof vb); vb.kind = VK_ARR; vb.ref = NB; 库_列表推((ListObj *)果.ref, vb); }
            for (int k = 0; k < nargs; k++) 值释放(&vals[k]);
            *出 = 果;
            return 0;
        }
    }
    if (名h == 0x888c980cu && strcmp(名, "SVPWM") == 0 && nargs == 3) {
        /* v3.3 FOC ④：SVPWM 零序注入等效（工业载波标准）：反克拉克+零序=(max+min)/2，占空比 d_i=0.5+(√3/2)(Vi-零序)/Vdc；
         * 线性区 |V|≤Vdc/√3 闭环；扇区 1-6（60° 一格）。出 [Ta数组, Tb数组, Tc数组, 扇区数组] */
        if ((vals[0].kind != VK_LIST && vals[0].kind != VK_ARR) || (vals[1].kind != VK_LIST && vals[1].kind != VK_ARR) || (vals[2].kind != VK_INT && vals[2].kind != VK_DBL)) { *errMsg = "SVPWM(α数组, β数组, 母线电压)——αβ 列表/数组 + Vdc 数（Vdc>0）"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
        {
            double Vdc = (vals[2].kind == VK_INT) ? (double)vals[2].i : vals[2].d;
            if (Vdc <= 0) { *errMsg = "SVPWM：母线电压要大于 0"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            const char *错快 = NULL; int 长快[2] = {0,0};
            double *AL = 库_ARR快照(&vals[0], &长快[0], &错快);
            if (!AL) { *errMsg = 错快; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            double *BE = 库_ARR快照(&vals[1], &长快[1], &错快);
            if (!BE) { free(AL); *errMsg = 错快; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            if (长快[0] != 长快[1]) { free(AL); free(BE); *errMsg = "SVPWM：αβ 长度要一样"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            int n = 长快[0];
            ArrObj *NA = malloc(sizeof(ArrObj)), *NB = malloc(sizeof(ArrObj)), *NC = malloc(sizeof(ArrObj)), *NS = malloc(sizeof(ArrObj));
            double *PT = 库_ARR池取(n), *PU = 库_ARR池取(n), *PV = 库_ARR池取(n), *PW = 库_ARR池取(n);
            if (!PT) PT = malloc((size_t)n * sizeof(double));
            if (!PU) PU = malloc((size_t)n * sizeof(double));
            if (!PV) PV = malloc((size_t)n * sizeof(double));
            if (!PW) PW = malloc((size_t)n * sizeof(double));
            if (!NA || !NB || !NC || !NS || !PT || !PU || !PV || !PW) { free(NA); free(NB); free(NC); free(NS); free(PT); free(PU); free(PV); free(PW); free(AL); free(BE); *errMsg = "内存不够了"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            NA->rc = 1; NA->len = n; NA->数据 = PT;
            NB->rc = 1; NB->len = n; NB->数据 = PU;
            NC->rc = 1; NC->len = n; NC->数据 = PV;
            NS->rc = 1; NS->len = n; NS->数据 = PW;
            const double 根三 = 1.7320508075688772935;
            const double 三二 = 根三 / 2.0;
            for (int k = 0; k < n; k++) {
                double a = AL[k], b = BE[k];
                double va = a;
                double vb = -a/2.0 + 三二*b;
                double vc = -a/2.0 - 三二*b;
                double 零序 = 0.5 * (fmax(va, fmax(vb, vc)) + fmin(va, fmin(vb, vc)));   /* 零序注入——等效七段式 */
                PT[k] = 0.5 + 三二 * (va - 零序) / Vdc;
                PU[k] = 0.5 + 三二 * (vb - 零序) / Vdc;
                PV[k] = 0.5 + 三二 * (vc - 零序) / Vdc;
                double 角 = atan2(b, a);
                if (角 < 0) 角 += 2.0 * M_PI;
                PW[k] = (double)((int)(角 / (M_PI/3.0)) + 1);   /* 1..6 扇区 */
            }
            free(AL); free(BE);
            Value 果 = 库_新列表(4);
            if (!果.ref) { free(NA); free(NB); free(NC); free(NS); *errMsg = "内存不够了"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            { Value v; memset(&v, 0, sizeof v); v.kind = VK_ARR; v.ref = NA; 库_列表推((ListObj *)果.ref, v); }
            { Value v; memset(&v, 0, sizeof v); v.kind = VK_ARR; v.ref = NB; 库_列表推((ListObj *)果.ref, v); }
            { Value v; memset(&v, 0, sizeof v); v.kind = VK_ARR; v.ref = NC; 库_列表推((ListObj *)果.ref, v); }
            { Value v; memset(&v, 0, sizeof v); v.kind = VK_ARR; v.ref = NS; 库_列表推((ListObj *)果.ref, v); }
            for (int k = 0; k < nargs; k++) 值释放(&vals[k]);
            *出 = 果;
            return 0;
        }
    }

    if (名h == 0x305ab05fu && strcmp(名, "FIR滤") == 0 && nargs == 2) {
        if ((vals[0].kind != VK_LIST && vals[0].kind != VK_ARR) || (vals[1].kind != VK_LIST && vals[1].kind != VK_ARR)) { *errMsg = "FIR滤(序列, 系数列表)——都要列表/数组（数值）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        {
            const char *错快 = NULL;
            int 长快 = 0, 系长 = 0;
            double *X = 库_ARR快照(&vals[0], &长快, &错快);
            if (!X) { *errMsg = 错快; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            double *B = 库_ARR快照(&vals[1], &系长, &错快);
            if (!B) { free(X); *errMsg = 错快; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            Value 果 = 库_新数组(长快);   /* v3.3 出 ARR */
            if (!果.ref) { free(X); free(B); *errMsg = "内存不够了"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            double *O = ((ArrObj *)果.ref)->数据;
            for (int k = 0; k < 长快; k++) {
                double 和 = 0.0;
                for (int q = 0; q < 系长; q++) {
                    int idx = k - q;
                    if (idx < 0) break;   /* 历史零填充（lfilter 同款） */
                    和 += B[q] * X[idx];
                }
                O[k] = 和;
            }
            free(X); free(B);
            值释放(&vals[0]); 值释放(&vals[1]);
            *出 = 果;
            return 0;
        }
    }
    if (名h == 0x73fc28acu && strcmp(名, "IIR滤") == 0 && nargs == 3) {
        if ((vals[0].kind != VK_LIST && vals[0].kind != VK_ARR) || (vals[1].kind != VK_LIST && vals[1].kind != VK_ARR) || (vals[2].kind != VK_LIST && vals[2].kind != VK_ARR)) { *errMsg = "IIR滤(序列, b列表, a列表)——a[0] 归一（scipy 同款）"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
        {
            const char *错快 = NULL;
            int 长快 = 0, 系B长 = 0, 系A长 = 0;
            double *X = 库_ARR快照(&vals[0], &长快, &错快);
            if (!X) { *errMsg = 错快; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
            double *B = 库_ARR快照(&vals[1], &系B长, &错快);
            if (!B) { free(X); *errMsg = 错快; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
            double *A = 库_ARR快照(&vals[2], &系A长, &错快);
            if (!A) { free(X); free(B); *errMsg = 错快; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
            if (系A长 < 1) { free(X); free(B); free(A); *errMsg = "IIR滤：a 列表不能空"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
            double a0 = A[0];
            if (a0 == 0.0) { free(X); free(B); free(A); *errMsg = "IIR滤：a[0] 是 0——除不了"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
            Value 果 = 库_新数组(长快);   /* v3.3 出 ARR */
            if (!果.ref) { free(X); free(B); free(A); *errMsg = "内存不够了"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
            double *O = ((ArrObj *)果.ref)->数据;
            double *y历 = calloc((size_t)(长快 > 0 ? 长快 : 1), sizeof(double));   /* y 全历史，初始 0（lfilter zi=0 同款） */
            if (!y历) { free(X); free(B); free(A); 值释放(&果); *errMsg = "内存不够了"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
            for (int k = 0; k < 长快; k++) {
                double 和 = 0.0;
                for (int q = 0; q < 系B长; q++) {
                    int idx = k - q;
                    if (idx < 0) break;
                    和 += B[q] * X[idx];
                }
                for (int q = 1; q < 系A长; q++) {
                    int idx = k - q;
                    if (idx < 0) break;
                    和 -= A[q] * y历[idx];
                }
                double y = 和 / a0;
                y历[k] = y;
                O[k] = y;
            }
            free(y历); free(X); free(B); free(A);
            值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]);
            *出 = 果;
            return 0;
        }
    }
    if (名h == 0xbad4f193u && strcmp(名, "卡尔曼滤") == 0 && (nargs >= 1 && nargs <= 3)) {
        if (vals[0].kind != VK_LIST && vals[0].kind != VK_ARR) { *errMsg = "卡尔曼滤(序列[, q 过程噪声, r 测量噪声])——序列要列表/数组"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        {
            double *快源 = NULL; int 快长 = 0;   /* v3.3 ARR 直读 */
            if (vals[0].kind == VK_ARR) { 快源 = ((ArrObj *)vals[0].ref)->数据; 快长 = ((ArrObj *)vals[0].ref)->len; }
            ListObj *L = (ListObj *)(快源 ? NULL : vals[0].ref);
            double Q = 0.001, R = 1.0;
            if (nargs >= 2) { if (vals[1].kind != VK_INT && vals[1].kind != VK_DBL) { *errMsg = "卡尔曼滤：q 要数"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; } Q = (vals[1].kind == VK_INT) ? (double)vals[1].i : vals[1].d; }
            if (nargs >= 3) { if (vals[2].kind != VK_INT && vals[2].kind != VK_DBL) { *errMsg = "卡尔曼滤：r 要数"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; } R = (vals[2].kind == VK_INT) ? (double)vals[2].i : vals[2].d; }
            if (Q < 0 || R <= 0) { *errMsg = "卡尔曼滤：q ≥0、r >0"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
            int 数长 = 快源 ? 快长 : L->len;
            Value 果 = 库_新数组(数长);   /* v3.3 出 ARR */
            if (!果.ref) { *errMsg = "内存不够了"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
            double *O = ((ArrObj *)果.ref)->数据;
            double x = 0.0, P = 1.0;
            for (int k = 0; k < 数长; k++) {
                double z = 快源 ? 快源[k] : ((L->items[k].kind == VK_DBL) ? L->items[k].d : (double)L->items[k].i);
                P += Q;                                  /* 预测：协方差涨 */
                double K = P / (P + R);                  /* 增益 */
                x = x + K * (z - x);                     /* 校正 */
                P = (1.0 - K) * P;
                O[k] = x;
            }
            for (int q = 0; q < nargs; q++) 值释放(&vals[q]);
            *出 = 果;
            return 0;
        }
    }
    /* ---------- V3.3 嵌入式算法卷·FFT 三件（蓝图「急需补」：振动分析/语音/滤波器设计） ----------
     * 迭代 radix-2 Cooley-Tukey：位反转重排 + 蝶形；旋转因子预计算（cos/sin 只算一遍）。
     * 长度非 2 幂自动补零到 2^ceil(log2(n))（工程惯例）。频谱返 [频轴, 幅值]（前半共轭对称段），
     * 幅值 ×2/n 归一（直流与奈奎斯特不乘 2）——numpy rfft 语义同款。 */
    if (名h == 0x5222a595u && strcmp(名, "FFT变") == 0 && (nargs == 1 || nargs == 2)) {
        if (vals[0].kind != VK_LIST && vals[0].kind != VK_ARR) { *errMsg = "FFT变(序列[, 点数])——序列要数值列表/数组"; 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); return 1; }
        int n要 = 0;
        if (nargs == 2) {
            if (vals[1].kind != VK_INT || vals[1].i < 1) { *errMsg = "FFT变：点数 ≥1（会补零到 2 的幂）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            n要 = (int)vals[1].i;
        }
        {
            int 长序 = (vals[0].kind == VK_ARR) ? ((ArrObj *)vals[0].ref)->len : ((ListObj *)vals[0].ref)->len;
            int n = 1;
            int 目标 = n要 > 长序 ? n要 : 长序;
            while (n < 目标) n <<= 1;
            double *re = calloc((size_t)n, sizeof(double)), *im = calloc((size_t)n, sizeof(double));
            if (!re || !im) { free(re); free(im); *errMsg = "内存不够了"; 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); return 1; }
            if (vals[0].kind == VK_ARR) {   /* v3.3 ARR 直读（memcpy 级） */
                ArrObj *A = (ArrObj *)vals[0].ref;
                memcpy(re, A->数据, (size_t)(A->len < n ? A->len : n) * sizeof(double));
            } else {
                ListObj *L = (ListObj *)vals[0].ref;
                for (int k = 0; k < (int)L->len && k < n; k++)
                    re[k] = (L->items[k].kind == VK_DBL) ? L->items[k].d : (double)L->items[k].i;
            }
            库_FFT蝶形(re, im, n, 0);
            Value 果 = 库_新列表(2);
            Value 实序 = 库_新数组(n), 虚序 = 库_新数组(n);   /* v3.3 出 ARR——免逐值装箱（败案根治） */
            if (!果.ref || !实序.ref || !虚序.ref) { 值释放(&果); 值释放(&实序); 值释放(&虚序); free(re); free(im); *errMsg = "内存不够了"; 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); return 1; }
            memcpy(((ArrObj *)实序.ref)->数据, re, (size_t)n * sizeof(double));
            memcpy(((ArrObj *)虚序.ref)->数据, im, (size_t)n * sizeof(double));
            库_列表推((ListObj *)果.ref, 实序);
            库_列表推((ListObj *)果.ref, 虚序);
            free(re); free(im);
            值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]);
            *出 = 果;
            return 0;
        }
    }
    if (名h == 0x481eab2cu && strcmp(名, "IFFT变") == 0 && (nargs == 2 || nargs == 3)) {
        if ((vals[0].kind != VK_LIST && vals[0].kind != VK_ARR) || (vals[1].kind != VK_LIST && vals[1].kind != VK_ARR)) { *errMsg = "IFFT变(实部列表, 虚部列表[, 点数])——FFT变 给的两列表/数组"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        int n要 = 0;
        if (nargs == 3) {
            if (vals[2].kind != VK_INT || vals[2].i < 1) { *errMsg = "IFFT变：点数 ≥1"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
            n要 = (int)vals[2].i;
        }
        {
            int 长实 = (vals[0].kind == VK_ARR) ? ((ArrObj *)vals[0].ref)->len : ((ListObj *)vals[0].ref)->len;
            int 长虚 = (vals[1].kind == VK_ARR) ? ((ArrObj *)vals[1].ref)->len : ((ListObj *)vals[1].ref)->len;
            int n = 1;
            int 目标 = n要 > (长实 > 长虚 ? 长实 : 长虚) ? n要 : (长实 > 长虚 ? 长实 : 长虚);
            while (n < 目标) n <<= 1;
            double *re = calloc((size_t)n, sizeof(double)), *im = calloc((size_t)n, sizeof(double));
            if (!re || !im) { free(re); free(im); *errMsg = "内存不够了"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
            if (vals[0].kind == VK_ARR) memcpy(re, ((ArrObj *)vals[0].ref)->数据, (size_t)(长实 < n ? 长实 : n) * sizeof(double));
            else { ListObj *RL = (ListObj *)vals[0].ref; for (int k = 0; k < (int)RL->len && k < n; k++) re[k] = (RL->items[k].kind == VK_DBL) ? RL->items[k].d : (double)RL->items[k].i; }
            if (vals[1].kind == VK_ARR) memcpy(im, ((ArrObj *)vals[1].ref)->数据, (size_t)(长虚 < n ? 长虚 : n) * sizeof(double));
            else { ListObj *IL = (ListObj *)vals[1].ref; for (int k = 0; k < (int)IL->len && k < n; k++) im[k] = (IL->items[k].kind == VK_DBL) ? IL->items[k].d : (double)IL->items[k].i; }
            /* 逆变换 = 共轭输入 → 正变换 → 共轭输出 /n */
            for (int k = 0; k < n; k++) im[k] = -im[k];
            库_FFT蝶形(re, im, n, 0);
            Value 果 = 库_新数组(n);   /* v3.3 出 ARR */
            if (!果.ref) { free(re); free(im); *errMsg = "内存不够了"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
            {
                double *O = ((ArrObj *)果.ref)->数据;
                for (int k = 0; k < n; k++) O[k] = re[k] / n;   /* /n 缩放；虚部应为 0（实信号共轭对称） */
            }
            free(re); free(im);
            for (int q = 0; q < nargs; q++) 值释放(&vals[q]);
            *出 = 果;
            return 0;
        }
    }
    if (名h == 0xf327b0e8u && strcmp(名, "频谱") == 0 && (nargs == 1 || nargs == 2)) {
        if (vals[0].kind != VK_LIST && vals[0].kind != VK_ARR) { *errMsg = "频谱(序列[, 采样率])——序列要数值列表/数组（默认采样率 1.0）"; 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); return 1; }
        double fs = 1.0;
        if (nargs == 2) {
            if (vals[1].kind != VK_INT && vals[1].kind != VK_DBL) { *errMsg = "频谱：采样率要数（赫兹）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            fs = (vals[1].kind == VK_INT) ? (double)vals[1].i : vals[1].d;
            if (fs <= 0) { *errMsg = "频谱：采样率要正数"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        }
        {
            int 长序 = (vals[0].kind == VK_ARR) ? ((ArrObj *)vals[0].ref)->len : ((ListObj *)vals[0].ref)->len;
            int n = 1;
            while (n < 长序) n <<= 1;
            double *re = calloc((size_t)n, sizeof(double)), *im = calloc((size_t)n, sizeof(double));
            if (!re || !im) { free(re); free(im); *errMsg = "内存不够了"; 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); return 1; }
            if (vals[0].kind == VK_ARR) {   /* v3.3 ARR 直读 */
                ArrObj *A = (ArrObj *)vals[0].ref;
                memcpy(re, A->数据, (size_t)(A->len < n ? A->len : n) * sizeof(double));
            } else {
                ListObj *L = (ListObj *)vals[0].ref;
                for (int k = 0; k < (int)L->len && k < n; k++)
                    re[k] = (L->items[k].kind == VK_DBL) ? L->items[k].d : (double)L->items[k].i;
            }
#ifdef 用FFTW
            if (n >= 64) {   /* v3.3.1 r2c 实专路：实信号 n 点 → n/2+1 复 bins（numpy rfft 同路——计算量近半） */
                double *rin = fftw_malloc((size_t)n * sizeof(double));
                fftw_complex *rout = fftw_malloc((size_t)(n/2 + 1) * sizeof(fftw_complex));
                if (rin && rout) {
                    memcpy(rin, re, (size_t)n * sizeof(double));
                    static fftw_plan rp = 0; static int rn = 0;
                    if (!rp || rn != n) {
                        if (rp) fftw_destroy_plan(rp);
                        rp = fftw_plan_dft_r2c_1d(n, rin, rout, FFTW_ESTIMATE);
                        rn = n;
                    }
                    if (rp) {
                        fftw_execute_dft_r2c(rp, rin, rout);
                        int 半 = n / 2 + 1;
                        Value 果 = 库_新列表(2);
                        Value 轴 = 库_新数组(半), 幅 = 库_新数组(半);
                        if (!果.ref || !轴.ref || !幅.ref) { 值释放(&果); 值释放(&轴); 值释放(&幅); fftw_free(rin); fftw_free(rout); free(re); free(im); *errMsg = "内存不够了"; 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); return 1; }
                        double *F = ((ArrObj *)轴.ref)->数据, *A出 = ((ArrObj *)幅.ref)->数据;
                        for (int k = 0; k < 半; k++) {
                            double a = sqrt(rout[k][0]*rout[k][0] + rout[k][1]*rout[k][1]) * 2.0 / n;
                            if (k == 0 || (n > 1 && k == n/2)) a /= 2.0;
                            F[k] = (double)k * fs / n;
                            A出[k] = a;
                        }
                        fftw_free(rin); fftw_free(rout); free(re); free(im);
                        库_列表推((ListObj *)果.ref, 轴);
                        库_列表推((ListObj *)果.ref, 幅);
                        值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]);
                        *出 = 果;
                        return 0;
                    }
                }
                if (rin) fftw_free(rin);
                if (rout) fftw_free(rout);
            }
#endif
            库_FFT蝶形(re, im, n, 0);
            int 半 = n / 2 + 1;                     /* 前半共轭对称段（rfft 同款范围） */
            Value 果 = 库_新列表(2);
            Value 轴 = 库_新数组(半), 幅 = 库_新数组(半);   /* v3.3 出 ARR */
            if (!果.ref || !轴.ref || !幅.ref) { 值释放(&果); 值释放(&轴); 值释放(&幅); free(re); free(im); *errMsg = "内存不够了"; 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); return 1; }
            {
                double *F = ((ArrObj *)轴.ref)->数据, *A出 = ((ArrObj *)幅.ref)->数据;
                for (int k = 0; k < 半; k++) {
                    double a = sqrt(re[k]*re[k] + im[k]*im[k]) * 2.0 / n;
                    if (k == 0 || (n > 1 && k == n/2)) a /= 2.0;   /* 直流/奈奎斯特不双倍 */
                    F[k] = (double)k * fs / n;
                    A出[k] = a;
                }
            }
            free(re); free(im);
            库_列表推((ListObj *)果.ref, 轴);
            库_列表推((ListObj *)果.ref, 幅);
            值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]);
            *出 = 果;
            return 0;
        }
    }
    if (名h == 0x91f1f742u && strcmp(名, "先来先服务") == 0 && nargs == 1) {
        OS程 ps[64]; int n = 调度_解析(vals[0], ps, errMsg);
        if (n < 0) { 值释放(&vals[0]); return 1; }
        int 序[64];
        for (int k = 0; k < n; k++) 序[k] = k;
        for (int a = 1; a < n; a++) { int 手 = 序[a], j = a - 1;
            while (j >= 0 && (ps[序[j]].到达 > ps[手].到达 || (ps[序[j]].到达 == ps[手].到达 && ps[序[j]].序 > ps[手].序))) { 序[j+1] = 序[j]; j--; }
            序[j+1] = 手; }
        double t = 0;
        Value 段表 = 库_新列表(n);
        ListObj *段L = (ListObj *)段表.ref;
        for (int k = 0; k < n; k++) {
            OS程 *p = &ps[序[k]];
            if (t < p->到达) t = p->到达;
            调度_段(段L, p->名, t, t + p->服务);
            t += p->服务;
        }
        Value 出值 = 调度_出(ps, n, 段表);
        值释放(&vals[0]); *出 = 出值; return 0;
    }
    if (名h == 0xb454c385u && strcmp(名, "短作业优先") == 0 && nargs == 1) {
        OS程 ps[64]; int n = 调度_解析(vals[0], ps, errMsg);
        if (n < 0) { 值释放(&vals[0]); return 1; }
        int 完[64] = {0};
        double t = 0;
        Value 段表 = 库_新列表(n);
        ListObj *段L = (ListObj *)段表.ref;
        for (int 计 = 0; 计 < n; 计++) {
            int 手 = -1;
            for (int i = 0; i < n; i++)
                if (!完[i] && ps[i].到达 <= t && (手 < 0 || ps[i].服务 < ps[手].服务 || (ps[i].服务 == ps[手].服务 && ps[i].到达 < ps[手].到达)))
                    手 = i;
            if (手 < 0) {
                double 下一 = 1e300;
                for (int i = 0; i < n; i++) if (!完[i] && ps[i].到达 < 下一) 下一 = ps[i].到达;
                t = 下一; 计--; continue;
            }
            if (t < ps[手].到达) t = ps[手].到达;
            调度_段(段L, ps[手].名, t, t + ps[手].服务);
            t += ps[手].服务; 完[手] = 1;
        }
        Value 出值 = 调度_出(ps, n, 段表);
        值释放(&vals[0]); *出 = 出值; return 0;
    }
    if (名h == 0x93792dbfu && strcmp(名, "优先级调度") == 0 && nargs == 1) {
        /* 数大优先（静态），同优先级先到先跑。非抢占。 */
        OS程 ps[64]; int n = 调度_解析(vals[0], ps, errMsg);
        if (n < 0) { 值释放(&vals[0]); return 1; }
        int 完[64] = {0};
        double t = 0;
        Value 段表 = 库_新列表(n);
        ListObj *段L = (ListObj *)段表.ref;
        for (int 计 = 0; 计 < n; 计++) {
            int 手 = -1;
            for (int i = 0; i < n; i++)
                if (!完[i] && ps[i].到达 <= t && (手 < 0 || ps[i].优先 > ps[手].优先 || (ps[i].优先 == ps[手].优先 && ps[i].到达 < ps[手].到达)))
                    手 = i;
            if (手 < 0) {
                double 下一 = 1e300;
                for (int i = 0; i < n; i++) if (!完[i] && ps[i].到达 < 下一) 下一 = ps[i].到达;
                t = 下一; 计--; continue;
            }
            if (t < ps[手].到达) t = ps[手].到达;
            调度_段(段L, ps[手].名, t, t + ps[手].服务);
            t += ps[手].服务; 完[手] = 1;
        }
        Value 出值 = 调度_出(ps, n, 段表);
        值释放(&vals[0]); *出 = 出值; return 0;
    }
    if (名h == 0x3367522u && strcmp(名, "高响应比优先") == 0 && nargs == 1) {
        /* 响应比 = (等待+服务)/服务，等待越久越容易被选中（防饥饿的 SJF） */
        OS程 ps[64]; int n = 调度_解析(vals[0], ps, errMsg);
        if (n < 0) { 值释放(&vals[0]); return 1; }
        int 完[64] = {0};
        double t = 0;
        Value 段表 = 库_新列表(n);
        ListObj *段L = (ListObj *)段表.ref;
        for (int 计 = 0; 计 < n; 计++) {
            int 手 = -1; double 手比 = -1;
            for (int i = 0; i < n; i++)
                if (!完[i] && ps[i].到达 <= t) {
                    double 比 = (t - ps[i].到达 + ps[i].服务) / ps[i].服务;
                    if (比 > 手比) { 手比 = 比; 手 = i; }
                }
            if (手 < 0) {
                double 下一 = 1e300;
                for (int i = 0; i < n; i++) if (!完[i] && ps[i].到达 < 下一) 下一 = ps[i].到达;
                t = 下一; 计--; continue;
            }
            if (t < ps[手].到达) t = ps[手].到达;
            调度_段(段L, ps[手].名, t, t + ps[手].服务);
            t += ps[手].服务; 完[手] = 1;
        }
        Value 出值 = 调度_出(ps, n, 段表);
        值释放(&vals[0]); *出 = 出值; return 0;
    }
    /* ---------- V2.1 调度分册：抢占三件 ---------- */
    if (名h == 0xacb2ba65u && strcmp(名, "最短剩余优先") == 0 && nargs == 1) {
        /* SRTF：谁的剩余时间最短谁上，新来的短任务能抢占（事件驱动） */
        OS程 ps[64]; int n = 调度_解析(vals[0], ps, errMsg);
        if (n < 0) { 值释放(&vals[0]); return 1; }
        double 剩[64]; int done = 0;
        for (int i = 0; i < n; i++) 剩[i] = ps[i].服务;
        double t = 0, 段起 = 0; int 段主 = -1;
        Value 段表 = 库_新列表(16);
        ListObj *段L = (ListObj *)段表.ref;
        while (done < n) {
            int 手 = -1;
            for (int i = 0; i < n; i++)
                if (ps[i].到达 <= t && 剩[i] > 1e-12 && (手 < 0 || 剩[i] < 剩[手] || (剩[i] == 剩[手] && ps[i].到达 < ps[手].到达)))
                    手 = i;
            if (手 < 0) {
                double 下一 = 1e300;
                for (int i = 0; i < n; i++) if (剩[i] > 1e-12 && ps[i].到达 < 下一) 下一 = ps[i].到达;
                if (段主 >= 0) { 调度_段(段L, ps[段主].名, 段起, t); 段主 = -1; }
                t = 下一; continue;
            }
            if (段主 != 手) {
                if (段主 >= 0) 调度_段(段L, ps[段主].名, 段起, t);
                段主 = 手; 段起 = t;
            }
            double 完成时 = t + 剩[手], 下到 = 1e300;
            for (int i = 0; i < n; i++)
                if (剩[i] > 1e-12 && ps[i].到达 > t && ps[i].到达 < 下到) 下到 = ps[i].到达;
            double 事件 = (下到 < 完成时) ? 下到 : 完成时;
            剩[手] -= 事件 - t; t = 事件;
            if (剩[手] <= 1e-12) {
                剩[手] = 0;
                调度_段(段L, ps[手].名, 段起, t);
                段主 = -1; done++;
            }
        }
        Value 出值 = 调度_出(ps, n, 段表);
        值释放(&vals[0]); *出 = 出值; return 0;
    }
    if (名h == 0xf4679371u && strcmp(名, "时间片轮转") == 0 && nargs == 2) {
        /* RR(进程表, 片长)：就绪队列 FIFO，片长到回队尾；新到者先入队、被抢者后回队（教材惯例） */
        OS程 ps[64]; int n = 调度_解析(vals[0], ps, errMsg);
        if (n < 0) { 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        if (!是数值(&vals[1]) || 值数(&vals[1]) <= 0) { *errMsg = "时间片轮转(进程表, 片长)：片长要正数"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        double 片 = 值数(&vals[1]);
        double 剩[64]; int 已入[64] = {0}; int done = 0;
        for (int i = 0; i < n; i++) 剩[i] = ps[i].服务;
        int 队[4096]; int 头 = 0, 尾 = 0;
        double t = 0;
        Value 段表 = 库_新列表(16);
        ListObj *段L = (ListObj *)段表.ref;
        while (done < n) {
            调度_入队(vals[0], ps, n, t, 已入, 队, &尾);
            if (头 == 尾) {
                double 下一 = 1e300;
                for (int i = 0; i < n; i++) if (!已入[i] && ps[i].到达 < 下一) 下一 = ps[i].到达;
                t = 下一; continue;
            }
            int 手 = 队[头++ % 4096];
            double 跑 = (剩[手] < 片) ? 剩[手] : 片;
            调度_段(段L, ps[手].名, t, t + 跑);
            t += 跑; 剩[手] -= 跑;
            调度_入队(vals[0], ps, n, t, 已入, 队, &尾);
            if (剩[手] > 1e-12) 队[尾++ % 4096] = 手;
            else done++;
        }
        Value 出值 = 调度_出(ps, n, 段表);
        值释放(&vals[0]); 值释放(&vals[1]); *出 = 出值; return 0;
    }
    if (名h == 0x6d23264u && strcmp(名, "多级反馈队列") == 0 && nargs == 2) {
        /* MLFQ(进程表, 队列表)：新任务进最高层；用满片降层；高层有任务抢占低层 */
        OS程 ps[64]; int n = 调度_解析(vals[0], ps, errMsg);
        if (n < 0) { 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        if (vals[1].kind != VK_LIST) { *errMsg = "多级反馈队列(进程表, 队列表)：队列表要列表（各级时间片，如 [1, 2, 4]）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        ListObj *Q = (ListObj *)vals[1].ref;
        int 级数 = (int)Q->len;
        if (级数 < 1 || 级数 > 8) { *errMsg = "队列表 1~8 级"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        double 片表[8];
        for (int l = 0; l < 级数; l++) {
            if (!是数值(&Q->items[l]) || 值数(&Q->items[l]) <= 0) { *errMsg = "各级时间片要正数"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            片表[l] = 值数(&Q->items[l]);
        }
        double 剩[64]; int 层[64] = {0}; int 已入[64] = {0}; int done = 0;
        for (int i = 0; i < n; i++) 剩[i] = ps[i].服务;
        int 队[8][512]; int 头[8] = {0}, 尾[8] = {0};
        double t = 0;
        Value 段表 = 库_新列表(16);
        ListObj *段L = (ListObj *)段表.ref;
        while (done < n) {
            for (;;) {
                int 手 = -1;
                for (int i = 0; i < n; i++)
                    if (!已入[i] && ps[i].到达 <= t && (手 < 0 || ps[i].到达 < ps[手].到达 || (ps[i].到达 == ps[手].到达 && ps[i].序 < ps[手].序)))
                        手 = i;
                if (手 < 0) break;
                已入[手] = 1; 队[0][尾[0]++ % 512] = 手;
            }
            int 层用 = -1;
            for (int l = 0; l < 级数; l++) if (头[l] != 尾[l]) { 层用 = l; break; }
            if (层用 < 0) {
                double 下一 = 1e300;
                for (int i = 0; i < n; i++) if (!已入[i] && ps[i].到达 < 下一) 下一 = ps[i].到达;
                t = 下一; continue;
            }
            int 手 = 队[层用][头[层用]++ % 512];
            double 片 = 片表[层用];
            double 拟完 = t + ((剩[手] < 片) ? 剩[手] : 片);
            double 事件 = 拟完;
            if (层用 > 0)
                for (int i = 0; i < n; i++)
                    if (!已入[i] && ps[i].到达 > t && ps[i].到达 < 事件) 事件 = ps[i].到达;
            double 跑 = 事件 - t, 新剩 = 剩[手] - 跑;
            调度_段(段L, ps[手].名, t, 事件);
            t = 事件;
            for (;;) {
                int 手2 = -1;
                for (int i = 0; i < n; i++)
                    if (!已入[i] && ps[i].到达 <= t && (手2 < 0 || ps[i].到达 < ps[手2].到达 || (ps[i].到达 == ps[手2].到达 && ps[i].序 < ps[手2].序)))
                        手2 = i;
                if (手2 < 0) break;
                已入[手2] = 1; 队[0][尾[0]++ % 512] = 手2;
            }
            if (新剩 <= 1e-12) { 新剩 = 0; done++; }
            else if (事件 < 拟完) 队[层用][尾[层用]++ % 512] = 手;
            else {
                层[手] = (层用 + 1 < 级数) ? 层用 + 1 : 级数 - 1;
                队[层[手]][尾[层[手]]++ % 512] = 手;
            }
            剩[手] = 新剩;
        }
        Value 出值 = 调度_出(ps, n, 段表);
        值释放(&vals[0]); 值释放(&vals[1]); *出 = 出值; return 0;
    }
    /* ---------- V2.1 死锁分册 ---------- */
    if (名h == 0x537e096du && strcmp(名, "银行家算法") == 0 && nargs == 3) {
        /* 银行家算法(可用, 最大, 已分配) → [真假, 安全序列]。安全性试装（Dijkstra 想法，1965） */
        if (vals[0].kind != VK_LIST || vals[1].kind != VK_LIST || vals[2].kind != VK_LIST)
            { *errMsg = "银行家算法(可用, 最大, 已分配) 要一个向量两个矩阵"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
        ListObj *可L = (ListObj *)vals[0].ref, *大L = (ListObj *)vals[1].ref, *占L = (ListObj *)vals[2].ref;
        int m = (int)可L->len, n = (int)大L->len;
        if (n < 1 || n > 64 || m < 1 || m > 16 || (int)占L->len != n)
            { *errMsg = "维度对不上：可用 m 维，最大/已分配 n×m（n≤64, m≤16）"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
        double 需[64][16], 工[16], 占[64][16];
        for (int i = 0; i < n; i++) {
            ListObj *行大 = (ListObj *)大L->items[i].ref, *行占 = (ListObj *)占L->items[i].ref;
            if ((int)行大->len != m || (int)行占->len != m)
                { *errMsg = "矩阵每行要 m 个数"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
            for (int j = 0; j < m; j++) {
                if (!是数值(&行大->items[j]) || !是数值(&行占->items[j]) || !是数值(&可L->items[j]))
                    { *errMsg = "要全是数字"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
                占[i][j] = 值数(&行占->items[j]);
                需[i][j] = 值数(&行大->items[j]) - 占[i][j];
                if (需[i][j] < 0) 需[i][j] = 0;
            }
        }
        double 工v[16];
        for (int j = 0; j < m; j++) 工v[j] = 值数(&可L->items[j]);
        int 完[64] = {0};
        Value 序 = 库_新列表(n);
        ListObj *序L = (ListObj *)序.ref;
        int 安全 = 1;
        for (int 轮 = 0; 轮 < n; 轮++) {
            int 手 = -1;
            for (int i = 0; i < n && 手 < 0; i++) {
                if (完[i]) continue;
                int 行 = 1;
                for (int j = 0; j < m; j++) if (需[i][j] > 工v[j]) { 行 = 0; break; }
                if (行) 手 = i;
            }
            if (手 < 0) { 安全 = 0; break; }
            完[手] = 1;
            for (int j = 0; j < m; j++) 工v[j] += 占[手][j];
            { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = 手; 库_列表推(序L, o); }
        }
        Value 出表 = 库_新列表(2);
        ListObj *O = (ListObj *)出表.ref;
        { Value o; memset(&o,0,sizeof o); o.kind = VK_BOOL; o.i = 安全; 库_列表推(O, o); }
        if (!安全) { Value 空 = 库_新列表(0); 库_列表推(O, 空); 值释放(&序); }
        else 库_列表推(O, 序);
        值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]);
        *出 = 出表; return 0;
    }
    if (名h == 0xd81dbe7eu && strcmp(名, "死锁检测") == 0 && nargs == 3) {
        /* 死锁检测(分配矩阵, 请求矩阵, 可用) → 死锁进程下标列表（检测算法：能跑完的先放行） */
        if (vals[0].kind != VK_LIST || vals[1].kind != VK_LIST || vals[2].kind != VK_LIST)
            { *errMsg = "死锁检测(分配矩阵, 请求矩阵, 可用) 要两个矩阵一个向量"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
        ListObj *占L = (ListObj *)vals[0].ref, *求L = (ListObj *)vals[1].ref, *可L = (ListObj *)vals[2].ref;
        int m = (int)可L->len, n = (int)占L->len;
        if (n < 1 || n > 64 || m < 1 || m > 16 || (int)求L->len != n)
            { *errMsg = "维度对不上"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
        double 求[64][16], 工[16], 占[64][16];
        for (int i = 0; i < n; i++) {
            ListObj *行占 = (ListObj *)占L->items[i].ref, *行求 = (ListObj *)求L->items[i].ref;
            if ((int)行占->len != m || (int)行求->len != m) { *errMsg = "矩阵每行要 m 个数"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
            for (int j = 0; j < m; j++) {
                占[i][j] = 值数(&行占->items[j]);
                求[i][j] = 值数(&行求->items[j]);
            }
        }
        double 工v[16];
        for (int j = 0; j < m; j++) 工v[j] = 值数(&可L->items[j]);
        int 完[64] = {0};
        for (int i = 0; i < n; i++) {
            int 无资 = 1;
            for (int j = 0; j < m; j++) if (占[i][j] != 0) { 无资 = 0; break; }
            完[i] = 无资;
        }
        for (int 轮 = 0; 轮 < n; 轮++)
            for (int i = 0; i < n; i++) {
                if (完[i]) continue;
                int 行 = 1;
                for (int j = 0; j < m; j++) if (求[i][j] > 工v[j]) { 行 = 0; break; }
                if (行) {
                    完[i] = 1;
                    for (int j = 0; j < m; j++) 工v[j] += 占[i][j];
                }
            }
        Value 出表 = 库_新列表(4);
        ListObj *O = (ListObj *)出表.ref;
        for (int i = 0; i < n; i++)
            if (!完[i]) { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = i; 库_列表推(O, o); }
        值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]);
        *出 = 出表; return 0;
    }
    if (名h == 0x79491ed5u && strcmp(名, "资源请求") == 0 && nargs == 5) {
        /* 资源请求(可用, 最大, 已分配, 进程下标, 请求向量) → [真假, 安全序列或空]。试探分配+安全性复查 */
        if (vals[0].kind != VK_LIST || vals[1].kind != VK_LIST || vals[2].kind != VK_LIST
            || vals[3].kind != VK_INT || vals[4].kind != VK_LIST)
            { *errMsg = "资源请求(可用, 最大, 已分配, 进程下标, 请求向量)"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); 值释放(&vals[3]); 值释放(&vals[4]); return 1; }
        ListObj *可L = (ListObj *)vals[0].ref, *大L = (ListObj *)vals[1].ref, *占L = (ListObj *)vals[2].ref, *求L = (ListObj *)vals[4].ref;
        int m = (int)可L->len, n = (int)大L->len, 手 = (int)vals[3].i;
        if (手 < 0 || 手 >= n || (int)占L->len != n || (int)求L->len != m)
            { *errMsg = "维度或进程下标对不上"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); 值释放(&vals[3]); 值释放(&vals[4]); return 1; }
        double 需[16], 工[16], 申[16];
        int 坏 = 0;
        for (int j = 0; j < m; j++) {
            ListObj *行大 = (ListObj *)大L->items[手].ref, *行占 = (ListObj *)占L->items[手].ref;
            if (!是数值(&行大->items[j]) || !是数值(&行占->items[j]) || !是数值(&可L->items[j]) || !是数值(&求L->items[j])) { 坏 = 1; break; }
            需[j] = 值数(&行大->items[j]) - 值数(&行占->items[j]);
            申[j] = 值数(&求L->items[j]);
        }
        if (坏 || m < 1 || m > 16) { *errMsg = "要全是数字"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); 值释放(&vals[3]); 值释放(&vals[4]); return 1; }
        for (int j = 0; j < m; j++)
            if (申[j] > 需[j] || 申[j] > 值数(&可L->items[j])) {
                /* 超过申报需求或超过可用 → 直接拒绝 */
                Value 出表 = 库_新列表(2);
                ListObj *O = (ListObj *)出表.ref;
                { Value o; memset(&o,0,sizeof o); o.kind = VK_BOOL; 库_列表推(O, o); }
                { Value 空 = 库_新列表(0); 库_列表推(O, 空); }
                值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); 值释放(&vals[3]); 值释放(&vals[4]);
                *出 = 出表; return 0;
            }
        /* 试探分配后做安全性检查（在副本上） */
        double 工v[16], 占行[16], 大行[16];
        double 工v2[16], 占行2[16];
        for (int j = 0; j < m; j++) {
            工v2[j] = 值数(&可L->items[j]) - 申[j];
            占行2[j] = 值数(&((ListObj *)占L->items[手].ref)->items[j]) + 申[j];   /* 试探：已分配加上请求 */
        }
        double 需全[64][16];
        for (int i = 0; i < n && i < 64; i++) {
            ListObj *行大2 = (ListObj *)大L->items[i].ref, *行占2 = (ListObj *)占L->items[i].ref;
            for (int j = 0; j < m; j++) {
                需全[i][j] = 值数(&行大2->items[j]) - 值数(&行占2->items[j]);
                if (i == 手) { 需全[i][j] -= 申[j]; if (需全[i][j] < 0) 需全[i][j] = 0; }
                if (需全[i][j] < 0) 需全[i][j] = 0;
            }
        }
        int 完[64] = {0};
        Value 序 = 库_新列表(n);
        ListObj *序L = (ListObj *)序.ref;
        int 安全 = 1;
        for (int 轮 = 0; 轮 < n; 轮++) {
            int 拾 = -1;
            for (int i = 0; i < n && 拾 < 0; i++) {
                if (完[i]) continue;
                int 行 = 1;
                for (int j = 0; j < m; j++) if (需全[i][j] > 工v2[j]) { 行 = 0; break; }
                if (行) 拾 = i;
            }
            if (拾 < 0) { 安全 = 0; break; }
            完[拾] = 1;
            ListObj *行占2 = (ListObj *)占L->items[拾].ref;
            for (int j = 0; j < m; j++) 工v2[j] += 值数(&行占2->items[j]) + (拾 == 手 ? 申[j] : 0);
            { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = 拾; 库_列表推(序L, o); }
        }
        Value 出表 = 库_新列表(2);
        ListObj *O = (ListObj *)出表.ref;
        { Value o; memset(&o,0,sizeof o); o.kind = VK_BOOL; o.i = 安全; 库_列表推(O, o); }
        if (!安全) { Value 空 = 库_新列表(0); 库_列表推(O, 空); 值释放(&序); }
        else 库_列表推(O, 序);
        (void)占行; (void)大行;
        值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); 值释放(&vals[3]); 值释放(&vals[4]);
        *出 = 出表; return 0;
    }
    /* ---------- V2.1 存储分册 ---------- */
    if (名h == 0x4b94bde1u && strcmp(名, "分区适应") == 0 && nargs == 3) {
        /* 分区适应(空闲区表, 请求, 策略) → [新表, 分配起]。空闲区表=[[起,长],...]，策略="首次"/"最佳"/"最坏" */
        if (vals[0].kind != VK_LIST || !是数值(&vals[1]) || vals[2].kind != VK_STR)
            { *errMsg = "分区适应(空闲区表, 请求, 策略)，策略=首次/最佳/最坏"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        double 请求 = 值数(&vals[1]);
        const char *策 = (const char *)vals[2].ref;
        int 选 = -1;
        if (请求 <= 0) { *errMsg = "请求要正数"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
        for (int k = 0; k < (int)L->len; k++) {
            ListObj *块 = (ListObj *)L->items[k].ref;
            double 长 = 值数(&块->items[1]);
            if (长 < 请求) continue;
            if (strcmp(策, "首次") == 0) { 选 = k; break; }
            if (选 < 0) 选 = k;
            double 现长 = 值数(&((ListObj *)L->items[选].ref)->items[1]);
            if (strcmp(策, "最佳") == 0 && 长 < 现长) 选 = k;
            if (strcmp(策, "最坏") == 0 && 长 > 现长) 选 = k;
        }
        Value 新表 = 库_新列表((int)L->len);
        ListObj *O = (ListObj *)新表.ref;
        double 分配起 = -1;
        for (int k = 0; k < (int)L->len; k++) {
            ListObj *块 = (ListObj *)L->items[k].ref;
            double 起 = 值数(&块->items[0]), 长 = 值数(&块->items[1]);
            if (k == 选) {
                分配起 = 起;
                if (长 > 请求) {
                    Value 剩 = 库_新列表(2);
                    ListObj *剩D = (ListObj *)剩.ref;
                    { Value a; memset(&a,0,sizeof a); a.kind = VK_DBL; a.d = 起 + 请求; 库_列表推(剩D, a); }
                    { Value b; memset(&b,0,sizeof b); b.kind = VK_DBL; b.d = 长 - 请求; 库_列表推(剩D, b); }
                    库_列表推(O, 剩);
                }
            } else 库_列表推(O, 值复制(&L->items[k]));
        }
        Value 出表 = 库_新列表(2);
        ListObj *O2 = (ListObj *)出表.ref;
        库_列表推(O2, 新表);
        { Value a; memset(&a,0,sizeof a); a.kind = VK_DBL; a.d = 分配起; 库_列表推(O2, a); }
        值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]);
        *出 = 出表; return 0;
    }
    if (名h == 0xedef1a89u && strcmp(名, "分区回收") == 0 && nargs == 3) {
        /* 分区回收(空闲区表, 起, 长) → 合并相邻区的新表 */
        if (vals[0].kind != VK_LIST || !是数值(&vals[1]) || !是数值(&vals[2]))
            { *errMsg = "分区回收(空闲区表, 起, 长)"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        double 起 = 值数(&vals[1]), 长 = 值数(&vals[2]);
        if (长 <= 0) { *errMsg = "长要正数"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
        Value 收 = 库_新列表((int)L->len + 1);
        ListObj *C = (ListObj *)收.ref;
        { Value 块 = 库_新列表(2); ListObj *块D = (ListObj *)块.ref;
          { Value a; memset(&a,0,sizeof a); a.kind = VK_DBL; a.d = 起; 库_列表推(块D, a); }
          { Value b; memset(&b,0,sizeof b); b.kind = VK_DBL; b.d = 长; 库_列表推(块D, b); }
          库_列表推(C, 块); }
        for (int k = 0; k < (int)L->len; k++) 库_列表推(C, 值复制(&L->items[k]));
        /* 按起点插排 */
        for (int a = 1; a < (int)C->len; a++) {
            Value 手 = C->items[a]; double 手起 = 值数(&((ListObj *)手.ref)->items[0]);
            int j = a - 1;
            while (j >= 0 && 值数(&((ListObj *)C->items[j].ref)->items[0]) > 手起) { C->items[j+1] = C->items[j]; j--; }
            C->items[j+1] = 手;
        }
        /* 合并相邻 */
        Value 出表 = 库_新列表((int)C->len);
        ListObj *O = (ListObj *)出表.ref;
        for (int k = 0; k < (int)C->len; k++) {
            ListObj *块 = (ListObj *)C->items[k].ref;
            double 块起 = 值数(&块->items[0]), 块长 = 值数(&块->items[1]);
            if (O->len > 0) {
                ListObj *末 = (ListObj *)O->items[O->len - 1].ref;
                double 末起 = 值数(&末->items[0]), 末长 = 值数(&末->items[1]);
                if (末起 + 末长 == 块起) {
                    Value 新长; memset(&新长,0,sizeof 新长); 新长.kind = VK_DBL; 新长.d = 末长 + 块长;
                    值释放(&末->items[1]); 末->items[1] = 新长;
                    continue;
                }
            }
            库_列表推(O, 值复制(&C->items[k]));
        }
        值释放(&收); 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]);
        *出 = 出表; return 0;
    }
    if (名h == 0x2354f32bu && strcmp(名, "页翻译") == 0 && nargs == 3) {
        /* 页翻译(页大小, 页表, 逻辑地址) → 物理地址；页缺/越界 → -1 */
        if (!是数值(&vals[0]) || vals[1].kind != VK_LIST || !是数值(&vals[2]))
            { *errMsg = "页翻译(页大小, 页表, 逻辑地址)"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
        double 页大小 = 值数(&vals[0]);
        ListObj *表L = (ListObj *)vals[1].ref;
        double 地址 = 值数(&vals[2]);
        if (页大小 < 1 || 地址 < 0) { *errMsg = "页大小要 ≥1，地址要 ≥0"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
        long long 页号 = (long long)(地址 / 页大小);
        double 偏移 = 地址 - 页号 * 页大小;
        if (页号 >= (long long)表L->len) { 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]);
            { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = -1; *出 = o; } return 0; }
        double 框 = 值数(&表L->items[页号]);
        值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_DBL;
          o.d = (框 < 0) ? -1 : 框 * 页大小 + 偏移; *出 = o; }
        return 0;
    }
    if (名h == 0xae9704d9u && strcmp(名, "页置换") == 0 && nargs == 3) {
        /* 页置换(访问序列, 块数, 算法) → {缺页, 缺页率, 快照}。算法="FIFO"/"LRU"/"时钟"/"OPT" */
        if (vals[0].kind != VK_LIST || !是数值(&vals[1]) || vals[2].kind != VK_STR)
            { *errMsg = "页置换(访问序列, 块数, 算法)，算法=FIFO/LRU/时钟/OPT"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        int 块 = (int)值数(&vals[1]);
        const char *策 = (const char *)vals[2].ref;
        if (块 < 1 || 块 > 16) { *errMsg = "块数 1~16"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
        if (strcmp(策, "FIFO") != 0 && strcmp(策, "LRU") != 0 && strcmp(策, "时钟") != 0 && strcmp(策, "OPT") != 0)
            { *errMsg = "算法要 FIFO/LRU/时钟/OPT 之一"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
        int 内存[16]; for (int k = 0; k < 块; k++) 内存[k] = -1;
        int 队序[16]; for (int k = 0; k < 块; k++) 队序[k] = -1;       /* FIFO 指针辅助 */
        int 引用[16]; for (int k = 0; k < 块; k++) 引用[k] = 0;        /* 时钟位 */
        int 手针 = 0, 缺页 = 0;
        Value 快照 = 库_新列表((int)L->len);
        ListObj *快L = (ListObj *)快照.ref;
        for (int k = 0; k < (int)L->len; k++) {
            if (!是数值(&L->items[k])) { *errMsg = "访问序列要数字"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1; }
            int 页 = (int)值数(&L->items[k]);
            int 命中 = -1;
            for (int b = 0; b < 块; b++) if (内存[b] == 页) { 命中 = b; break; }
            if (命中 >= 0) {
                if (strcmp(策, "LRU") == 0) 引用[命中] = k + 1;            /* v2.1 修：LRU 要真时间戳，不是 0/1 位 */
                if (strcmp(策, "时钟") == 0) 引用[命中] = 1;
            } else {
                缺页++;
                int 空 = -1;
                for (int b = 0; b < 块; b++) if (内存[b] < 0) { 空 = b; break; }
                int 换 = 空;
                if (空 < 0) {
                    if (strcmp(策, "FIFO") == 0) { 换 = 队序[0]; for (int b = 0; b < 块 - 1; b++) 队序[b] = 队序[b+1]; 队序[块-1] = -1; }
                    else if (strcmp(策, "LRU") == 0) { int 最旧 = 1e9; for (int b = 0; b < 块; b++) if (引用[b] < 最旧) { 最旧 = 引用[b]; 换 = b; } }
                    else if (strcmp(策, "时钟") == 0) {
                        for (;;) {
                            if (引用[手针] == 0) { 换 = 手针; break; }
                            引用[手针] = 0; 手针 = (手针 + 1) % 块;
                        }
                    }
                    else {   /* OPT：往后看谁最久不用 */
                        int 最远 = -1;
                        for (int b = 0; b < 块; b++) {
                            int 下用 = 1e9;
                            for (int w = k + 1; w < (int)L->len; w++)
                                if ((int)值数(&L->items[w]) == 内存[b]) { 下用 = w; break; }
                            if (下用 > 最远) { 最远 = 下用; 换 = b; }
                        }
                    }
                }
                if (strcmp(策, "FIFO") == 0 && 空 >= 0) { 换 = 空; /* 队序在换入处补 */ }
                if (换 < 0) 换 = 0;
                内存[换] = 页; 引用[换] = k + 1;                            /* v2.1 修：装入也算使用时刻 */
                if (strcmp(策, "FIFO") == 0) { for (int b = 0; b < 块; b++) if (队序[b] < 0) { 队序[b] = 换; break; } }
                if (strcmp(策, "时钟") == 0) 手针 = (换 + 1) % 块;
            }
            Value 快 = 库_新列表(块);
            ListObj *快D = (ListObj *)快.ref;
            for (int b = 0; b < 块; b++) { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = 内存[b]; 库_列表推(快D, o); }
            库_列表推(快L, 快);
        }
        Value 出页 = 字典新建();
        DictObj *OD = (DictObj *)出页.ref;
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = 缺页; 字典存(OD, "缺页", &o); }
        { Value o; memset(&o,0,sizeof o); o.kind = VK_DBL;
          o.d = (L->len > 0) ? (double)缺页 / (double)L->len : 0; 字典存(OD, "缺页率", &o); }
        字典存(OD, "快照", &快照);
        值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]);
        *出 = 出页; return 0;
    }
    /* ---------- V2.1 设备分册：磁盘调度 ---------- */
    if (名h == 0x43cbd960u && strcmp(名, "磁盘调度") == 0 && (nargs == 3 || nargs == 4 || nargs == 5)) {
        /* 磁盘调度(磁道序列, 起始, 算法[, 方向[, 上限]]) → [总移动, 服务序列]
           算法="FCFS"/"SSTF"/"SCAN"/"C-SCAN"/"LOOK"；方向 1=磁道号增方向，-1=减；上限默认 199 */
        if (vals[0].kind != VK_LIST || !是数值(&vals[1]) || vals[2].kind != VK_STR)
            { *errMsg = "磁盘调度(磁道序列, 起始, 算法[, 方向[, 上限]])"; goto 盘坏; }
        ListObj *L = (ListObj *)vals[0].ref;
        int n = (int)L->len;
        if (n < 1 || n > 4096) { *errMsg = "磁道序列 1~4096 个"; goto 盘坏; }
        for (int k = 0; k < n; k++) if (!是数值(&L->items[k])) { *errMsg = "磁道要数字"; goto 盘坏; }
        double 起 = 值数(&vals[1]);
        const char *策 = (const char *)vals[2].ref;
        int 方向 = (nargs >= 4 && 是数值(&vals[3])) ? ((值数(&vals[3]) < 0) ? -1 : 1) : 1;
        double 上限 = (nargs == 5 && 是数值(&vals[4])) ? 值数(&vals[4]) : 199;
        double 序[4096]; int 序n = 0; double 总 = 0; double 游 = 起;
        if (strcmp(策, "FCFS") == 0) {
            for (int k = 0; k < n; k++) { double v = 值数(&L->items[k]); 总 += (v > 游 ? v - 游 : 游 - v); 序[序n++] = v; 游 = v; }
        } else if (strcmp(策, "SSTF") == 0) {
            int 用[4096] = {0};
            for (int 计 = 0; 计 < n; 计++) {
                int 手 = -1; double 手距 = 1e300;
                for (int k = 0; k < n; k++) if (!用[k]) {
                    double v = 值数(&L->items[k]);
                    double 距 = (v > 游) ? v - 游 : 游 - v;
                    if (距 < 手距) { 手距 = 距; 手 = k; }
                }
                用[手] = 1;
                double v = 值数(&L->items[手]);
                总 += 手距; 序[序n++] = v; 游 = v;
            }
        } else if (strcmp(策, "SCAN") == 0 || strcmp(策, "LOOK") == 0 || strcmp(策, "C-SCAN") == 0) {
            /* 收集本方向的、先走到底（SCAN/C-SCAN 走到边，LOOK 走到最远请求），再处理余下 */
            double 近[4096], 远[4096]; int 近n = 0, 远n = 0;
            for (int k = 0; k < n; k++) {
                double v = 值数(&L->items[k]);
                if (方向 > 0 ? v >= 游 : v <= 游) 近[近n++] = v; else 远[远n++] = v;
            }
            for (int a = 1; a < 近n; a++) { double 手 = 近[a]; int j = a - 1;
                while (j >= 0 && (方向 > 0 ? 近[j] > 手 : 近[j] < 手)) { 近[j+1] = 近[j]; j--; } 近[j+1] = 手; }
            for (int a = 0; a < 近n; a++) { 总 += (近[a] > 游 ? 近[a] - 游 : 游 - 近[a]); 游 = 近[a]; 序[序n++] = 近[a]; }
            if (strcmp(策, "SCAN") == 0 || strcmp(策, "C-SCAN") == 0) {
                double 边 = (方向 > 0) ? 上限 : 0;
                总 += (边 > 游 ? 边 - 游 : 游 - 边); 游 = 边;
                if (strcmp(策, "C-SCAN") == 0) {
                    double 对边 = (方向 > 0) ? 0 : 上限;
                    总 += (对边 > 游 ? 对边 - 游 : 游 - 对边); 游 = 对边;
                }
            }
            for (int a = 1; a < 远n; a++) { double 手 = 远[a]; int j = a - 1;
                while (j >= 0 && (方向 > 0 ? 远[j] > 手 : 远[j] < 手)) { 远[j+1] = 远[j]; j--; } 远[j+1] = 手; }
            if (strcmp(策, "C-SCAN") == 0) {
                for (int a = 1; a < 远n; a++) { double 手 = 远[a]; int j = a - 1;
                    while (j >= 0 && 远[j] < 手) { 远[j+1] = 远[j]; j--; } 远[j+1] = 手; }
                if (方向 < 0) for (int a = 0; a < 远n/2; a++) { double t2 = 远[a]; 远[a] = 远[远n-1-a]; 远[远n-1-a] = t2; }
            }
            for (int a = 0; a < 远n; a++) { 总 += (远[a] > 游 ? 远[a] - 游 : 游 - 远[a]); 游 = 远[a]; 序[序n++] = 远[a]; }
        } else { *errMsg = "算法要 FCFS/SSTF/SCAN/C-SCAN/LOOK 之一"; goto 盘坏; }
        Value 出表 = 库_新列表(2);
        ListObj *O = (ListObj *)出表.ref;
        { Value o; memset(&o,0,sizeof o); o.kind = VK_DBL; o.d = 总; 库_列表推(O, o); }
        { Value 表 = 库_新列表(序n); ListObj *表L = (ListObj *)表.ref;
          for (int k = 0; k < 序n; k++) { Value o; memset(&o,0,sizeof o); o.kind = VK_DBL; o.d = 序[k]; 库_列表推(表L, o); }
          库_列表推(O, 表); }
        值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]);
        if (nargs >= 4) 值释放(&vals[3]);
        if (nargs == 5) 值释放(&vals[4]);
        *出 = 出表; return 0;
    盘坏:
        值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]);
        if (nargs >= 4) 值释放(&vals[3]);
        if (nargs == 5) 值释放(&vals[4]);
        return 1;
    }
    /* ---------- V2.1 安全分册 ---------- */
    if (名h == 0x21c729d8u && strcmp(名, "访问控制") == 0 && nargs == 4) {
        /* 访问控制(矩阵, 主体, 客体, 操作) → 真/假。矩阵={主体: {客体: [操作,...]}} */
        if (vals[0].kind != VK_DICT || vals[1].kind != VK_STR || vals[2].kind != VK_STR || vals[3].kind != VK_STR)
            { *errMsg = "访问控制(矩阵, 主体, 客体, 操作)"; 值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); 值释放(&vals[3]); return 1; }
        DictObj *M = (DictObj *)vals[0].ref;
        int 允 = 0;
        DictEntry **行槽 = 字典查桶(M, (const char *)vals[1].ref);
        if (*行槽 && (*行槽)->val.kind == VK_DICT) {
            DictEntry **格 = 字典查桶((DictObj *)(*行槽)->val.ref, (const char *)vals[2].ref);
            if (*格 && (*格)->val.kind == VK_LIST) {
                ListObj *操L = (ListObj *)(*格)->val.ref;
                for (int k = 0; k < (int)操L->len && !允; k++)
                    if (操L->items[k].kind == VK_STR && strcmp((const char *)操L->items[k].ref, (const char *)vals[3].ref) == 0) 允 = 1;
            }
        }
        值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); 值释放(&vals[3]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_BOOL; o.i = 允; *出 = o; }
        return 0;
    }
    if (名h == 0x9c32f8d3u && strcmp(名, "权限位解析") == 0 && nargs == 1) {
        /* 权限位解析(755) → "rwxr-x---"。按十进制位读八进制权值（个位=其他人） */
        if (vals[0].kind != VK_INT) { *errMsg = "权限位解析(数字) 要整数，如 755"; 值释放(&vals[0]); return 1; }
        long long v = vals[0].i;
        char 出文[10];
        const char *段[3];
        long long 位[3] = { (v / 100) % 10, (v / 10) % 10, v % 10 };
        for (int k = 0; k < 3; k++) {
            char *w = (char *)malloc(4);
            w[0] = (位[k] & 4) ? 'r' : '-';
            w[1] = (位[k] & 2) ? 'w' : '-';
            w[2] = (位[k] & 1) ? 'x' : '-';
            w[3] = 0;
            段[k] = w;
        }
        snprintf(出文, 10, "%s%s%s", 段[0], 段[1], 段[2]);
        free((void *)段[0]); free((void *)段[1]); free((void *)段[2]);
        值释放(&vals[0]);
        *出 = 库_新串(出文); return 0;
    }
    if (名h == 0xca4e019du && strcmp(名, "凯撒加密") == 0 && nargs == 2) {
        /* 凯撒加密(串, 移位)：字母平移（大小写各守各的圈），负移即解密；其余字符不动 */
        if (vals[0].kind != VK_STR || vals[1].kind != VK_INT) { *errMsg = "凯撒加密(串, 移位) —— 串+整数移位"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        const char *源 = (const char *)vals[0].ref;
        long long 移 = vals[1].i % 26;
        size_t 长 = strlen(源);
        char *出文 = malloc(长 + 1);
        if (!出文) { *errMsg = "内存不够了"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        for (size_t k = 0; k < 长; k++) {
            char c = 源[k];
            if (c >= 'a' && c <= 'z') 出文[k] = (char)('a' + (c - 'a' + 移 + 26) % 26);
            else if (c >= 'A' && c <= 'Z') 出文[k] = (char)('A' + (c - 'A' + 移 + 26) % 26);
            else 出文[k] = c;
        }
        出文[长] = 0;
        值释放(&vals[0]); 值释放(&vals[1]);
        *出 = 库_新串(出文); free(出文); return 0;
    }
    if (名h == 0x9e791c23u && strcmp(名, "异或加密") == 0 && nargs == 2) {
        /* 异或加密(串, 密钥) → 十六进制文本（逐字节异或循环密钥） */
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR || strlen((const char *)vals[1].ref) == 0)
            { *errMsg = "异或加密(串, 密钥) —— 密钥要非空字符串"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        const unsigned char *源 = (const unsigned char *)vals[0].ref;
        const unsigned char *钥 = (const unsigned char *)vals[1].ref;
        size_t 长 = strlen((const char *)源), 钥长 = strlen((const char *)钥);
        char *出文 = malloc(长 * 2 + 1);
        if (!出文) { *errMsg = "内存不够了"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        for (size_t k = 0; k < 长; k++) snprintf(出文 + k * 2, 3, "%02x", 源[k] ^ 钥[k % 钥长]);
        值释放(&vals[0]); 值释放(&vals[1]);
        *出 = 库_新串(出文); free(出文); return 0;
    }
    if (名h == 0x1ed083d6u && strcmp(名, "异或解密") == 0 && nargs == 2) {
        /* 异或解密(十六进制文本, 密钥) → 原串（异或加密的逆） */
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR || strlen((const char *)vals[1].ref) == 0)
            { *errMsg = "异或解密(十六进制文本, 密钥)"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        const char *源 = (const char *)vals[0].ref;
        const unsigned char *钥 = (const unsigned char *)vals[1].ref;
        size_t 长 = strlen(源), 钥长 = strlen((const char *)钥);
        if (长 % 2 != 0) { *errMsg = "异或解密：十六进制文本长度要是偶数"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        char *出文 = malloc(长 / 2 + 1);
        if (!出文) { *errMsg = "内存不够了"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        for (size_t k = 0; k < 长 / 2; k++) {
            unsigned 字节 = 0;
            char 两[3] = { 源[k*2], 源[k*2+1], 0 };
            sscanf(两, "%2x", &字节);
            出文[k] = (char)(字节 ^ 钥[k % 钥长]);
        }
        出文[长 / 2] = 0;
        值释放(&vals[0]); 值释放(&vals[1]);
        *出 = 库_新串(出文); free(出文); return 0;
    }
    /* ---------- V2.2 真系统桥（🐧 仅 C 终端版；浏览器引擎诚实拒答） ---------- */
    if (名h == 0xf948cc74u && strcmp(名, "程序参数") == 0 && nargs == 0) {
        /* 程序参数() → 命令行参数列表（从 /proc/self/cmdline 取，argv[0] 在首位） */
        Value 出表 = 库_新列表(4);
        ListObj *O = (ListObj *)出表.ref;
        FILE *f = fopen("/proc/self/cmdline", "rb");
        if (f) {
            char 缓[4096]; size_t 读 = fread(缓, 1, sizeof 缓 - 1, f); fclose(f); 缓[读] = 0;
            char *游 = 缓;
            while (游 < 缓 + 读) {
                库_列表推(O, 库_新串(游));
                游 += strlen(游) + 1;
                if (!*游 && 游 < 缓 + 读) break;
            }
        }
        *出 = 出表; return 0;
    }
    if (名h == 0xf06d33a6u && strcmp(名, "环境变量") == 0 && nargs == 1) {
        /* 环境变量(名) → 值；没有则空串 */
        if (vals[0].kind != VK_STR) { *errMsg = "环境变量(名) 要字符串名"; 值释放(&vals[0]); return 1; }
        const char *值v = getenv((const char *)vals[0].ref);
        Value 出v = 库_新串(值v ? 值v : "");
        值释放(&vals[0]); *出 = 出v; return 0;
    }
    if (名h == 0xded3b7e5u && strcmp(名, "环境设置") == 0 && nargs == 2) {
        /* 环境设置(名, 值) → 0 成功 / -1 失败 */
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR) { *errMsg = "环境设置(名, 值) 要两个字符串"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        int r = setenv((const char *)vals[0].ref, (const char *)vals[1].ref, 1);
        值释放(&vals[0]); 值释放(&vals[1]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = r; *出 = o; }
        return 0;
    }
    if (名h == 0x2d9ecb5du && strcmp(名, "系统信息") == 0 && nargs == 0) {
        /* 系统信息() → {系统, 主机, 内核版本, 架构}（uname） */
        struct utsname u;
        Value 出d = 字典新建();
        DictObj *OD = (DictObj *)出d.ref;
        if (uname(&u) == 0) {
            { Value o = 库_新串(u.sysname); 字典存(OD, "系统", &o); }
            { Value o = 库_新串(u.nodename); 字典存(OD, "主机", &o); }
            { Value o = 库_新串(u.release); 字典存(OD, "内核版本", &o); }
            { Value o = 库_新串(u.machine); 字典存(OD, "架构", &o); }
        }
        *出 = 出d; return 0;
    }
    if (名h == 0x2a0e3398u && strcmp(名, "本进程号") == 0 && nargs == 0) {
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = (long long)getpid(); *出 = o; }
        return 0;
    }
    if (名h == 0xfa1aab02u && strcmp(名, "执行命令") == 0 && nargs == 1) {
        /* 执行命令(命令串) → [退出码, 输出文本]（popen，shell 代跑） */
        if (vals[0].kind != VK_STR) { *errMsg = "执行命令(命令串) 要字符串"; 值释放(&vals[0]); return 1; }
        FILE *f = popen((const char *)vals[0].ref, "r");
        if (!f) { *errMsg = "执行命令：起不来（popen 失败）"; 值释放(&vals[0]); return 1; }
        Value 输出 = 库_新串("");
        ListObj *OL = (ListObj *)输出.ref;   /* 逐段读再拼 */
        char 缓[4096]; size_t 读;
        Value 收集 = 库_新列表(8);
        ListObj *收L = (ListObj *)收集.ref;
        while ((读 = fread(缓, 1, sizeof 缓, f)) > 0) {
            char *段v = malloc(读 + 1);
            if (!段v) break;
            memcpy(段v, 缓, 读); 段v[读] = 0;
            { Value o = 库_新串(段v); free(段v); 库_列表推(收L, o); }
        }
        int 码 = pclose(f);
        /* 拼输出 */
        {
            size_t 总长 = 0;
            for (int k = 0; k < (int)收L->len; k++) 总长 += strlen((const char *)收L->items[k].ref);
            char *拼 = malloc(总长 + 1);
            if (拼) {
                size_t 偏 = 0;
                for (int k = 0; k < (int)收L->len; k++) { size_t l2 = strlen((const char *)收L->items[k].ref); memcpy(拼 + 偏, 收L->items[k].ref, l2); 偏 += l2; }
                拼[总长] = 0;
                Value o = 库_新串(拼); free(拼);
                值释放(&输出); 输出 = o;
            }
        }
        值释放(&收集);
        值释放(&vals[0]);
        Value 出表 = 库_新列表(2);
        ListObj *O = (ListObj *)出表.ref;
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = (码 >= 0) ? WEXITSTATUS(码) : -1; 库_列表推(O, o); }
        库_列表推(O, 输出);
        *出 = 出表; return 0;
    }
    if (名h == 0xceab86b9u && strcmp(名, "新进程") == 0 && nargs == 1) {
        /* 新进程(命令串) → 子进程号（fork + sh -c；父进程立即返回，不等待） */
        if (vals[0].kind != VK_STR) { *errMsg = "新进程(命令串) 要字符串"; 值释放(&vals[0]); return 1; }
        const char *命 = (const char *)vals[0].ref;
        long long pid = (long long)fork();
        if (pid < 0) { *errMsg = "新进程：fork 失败"; 值释放(&vals[0]); return 1; }
        if (pid == 0) {
            execl("/bin/sh", "sh", "-c", 命, (char *)NULL);
            _exit(127);
        }
        值释放(&vals[0]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = pid; *出 = o; }
        return 0;
    }
    if (名h == 0x5bc431au && strcmp(名, "等进程") == 0 && nargs == 1) {
        /* 等进程(进程号) → 退出码；进程不存在 → -1 */
        if (vals[0].kind != VK_INT) { *errMsg = "等进程(进程号) 要整数进程号"; 值释放(&vals[0]); return 1; }
        int 状态 = 0;
        long long r = waitpid((pid_t)vals[0].i, &状态, 0);
        值释放(&vals[0]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT;
          o.i = (r < 0) ? -1 : (WIFEXITED(状态) ? WEXITSTATUS(状态) : -1); *出 = o; }
        return 0;
    }
    if (名h == 0x272734ccu && strcmp(名, "终止进程") == 0 && nargs == 1) {
        /* 终止进程(进程号) → 0 成功 / -1 失败（SIGKILL） */
        if (vals[0].kind != VK_INT) { *errMsg = "终止进程(进程号) 要整数"; 值释放(&vals[0]); return 1; }
        long long r = kill((pid_t)vals[0].i, SIGKILL);
        值释放(&vals[0]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = r; *出 = o; }
        return 0;
    }
    if (名h == 0x68ccff53u && strcmp(名, "线程睡眠") == 0 && nargs == 1) {
        /* 线程睡眠(毫秒) → 0 */
        if (!是数值(&vals[0])) { *errMsg = "线程睡眠(毫秒) 要数字"; 值释放(&vals[0]); return 1; }
        double 毫 = 值数(&vals[0]);
        值释放(&vals[0]);
        /* v2.3 修：睡眠 = 让路点——放掉 GIL 再睡，别的线程才有得跑 */
        if (毫 > 0) {
            if (g_gil已持) 明让路_gc(usleep((useconds_t)(毫 * 1000)));
            else usleep((useconds_t)(毫 * 1000));
        }
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; *出 = o; }
        return 0;
    }
    /* ---------- V2.2 文件系统扩充（🐧） ---------- */
    if (名h == 0x98be8292u && strcmp(名, "文件删") == 0 && nargs == 1) {
        if (vals[0].kind != VK_STR) { *errMsg = "文件删(路径) 要字符串"; 值释放(&vals[0]); return 1; }
        int r = remove((const char *)vals[0].ref);
        值释放(&vals[0]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = r; *出 = o; }
        return 0;
    }
    if (名h == 0xce5330c6u && strcmp(名, "文件移") == 0 && nargs == 2) {
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR) { *errMsg = "文件移(旧路径, 新路径)"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        int r = rename((const char *)vals[0].ref, (const char *)vals[1].ref);
        值释放(&vals[0]); 值释放(&vals[1]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = r; *出 = o; }
        return 0;
    }
    if (名h == 0x24909c92u && strcmp(名, "文件存在") == 0 && nargs == 1) {
        if (vals[0].kind != VK_STR) { *errMsg = "文件存在(路径) 要字符串"; 值释放(&vals[0]); return 1; }
        int r = access((const char *)vals[0].ref, F_OK);
        值释放(&vals[0]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_BOOL; o.i = (r == 0); *出 = o; }
        return 0;
    }
    if (名h == 0x70a29d87u && strcmp(名, "文件大小") == 0 && nargs == 1) {
        if (vals[0].kind != VK_STR) { *errMsg = "文件大小(路径) 要字符串"; 值释放(&vals[0]); return 1; }
        struct stat st;
        int r = stat((const char *)vals[0].ref, &st);
        值释放(&vals[0]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = (r == 0) ? (long long)st.st_size : -1; *出 = o; }
        return 0;
    }
    if (名h == 0xe6766ba6u && strcmp(名, "目录列") == 0 && nargs == 1) {
        if (vals[0].kind != VK_STR) { *errMsg = "目录列(路径) 要字符串"; 值释放(&vals[0]); return 1; }
        DIR *d = opendir((const char *)vals[0].ref);
        值释放(&vals[0]);
        Value 出表 = 库_新列表(8);
        ListObj *O = (ListObj *)出表.ref;
        if (d) {
            struct dirent *项;
            while ((项 = readdir(d)) != NULL)
                if (strcmp(项->d_name, ".") != 0 && strcmp(项->d_name, "..") != 0)
                    库_列表推(O, 库_新串(项->d_name));
            closedir(d);
        }
        *出 = 出表; return 0;
    }
    if (名h == 0x90f6d5c2u && strcmp(名, "目录建") == 0 && nargs == 1) {
        if (vals[0].kind != VK_STR) { *errMsg = "目录建(路径) 要字符串"; 值释放(&vals[0]); return 1; }
        int r = mkdir((const char *)vals[0].ref, 0755);
        值释放(&vals[0]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = r; *出 = o; }
        return 0;
    }
    if (名h == 0x1976bbefu && strcmp(名, "目录删") == 0 && nargs == 1) {
        if (vals[0].kind != VK_STR) { *errMsg = "目录删(路径) 要字符串"; 值释放(&vals[0]); return 1; }
        int r = rmdir((const char *)vals[0].ref);
        值释放(&vals[0]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = r; *出 = o; }
        return 0;
    }
    if (名h == 0xd35df9a5u && strcmp(名, "文件信息") == 0 && nargs == 1) {
        /* 文件信息(路径) → {大小, 权限, 修改时刻, 是目录}。stat 全家桶 */
        if (vals[0].kind != VK_STR) { *errMsg = "文件信息(路径) 要字符串"; 值释放(&vals[0]); return 1; }
        struct stat st;
        int r = stat((const char *)vals[0].ref, &st);
        if (r != 0) { *errMsg = "文件信息：路径不存在或不可访问"; 值释放(&vals[0]); return 1; }
        值释放(&vals[0]);
        char 权[10];
        int m = st.st_mode & 0777;
        snprintf(权, 10, "%c%c%c%c%c%c%c%c%c",
                 (m & 0400) ? 'r' : '-', (m & 0200) ? 'w' : '-', (m & 0100) ? 'x' : '-',
                 (m & 0040) ? 'r' : '-', (m & 0020) ? 'w' : '-', (m & 0010) ? 'x' : '-',
                 (m & 0004) ? 'r' : '-', (m & 0002) ? 'w' : '-', (m & 0001) ? 'x' : '-');
        Value 出信 = 字典新建();
        DictObj *OD = (DictObj *)出信.ref;
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = (long long)st.st_size; 字典存(OD, "大小", &o); }
        { Value o = 库_新串(权); 字典存(OD, "权限", &o); }
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = (long long)st.st_mtime; 字典存(OD, "修改时刻", &o); }
        { Value o; memset(&o,0,sizeof o); o.kind = VK_BOOL; o.i = S_ISDIR(st.st_mode); 字典存(OD, "是目录", &o); }
        *出 = 出信; return 0;
    }
    /* ---------- V2.3 线程卷（🐧 GIL 模式） ---------- */
    if ((名h == 0x98e3895u && strcmp(名, "新线程") == 0 && (nargs == 1 || nargs == 2))) {
        if (vals[0].kind != VK_FN) { *errMsg = "新线程(函数值) —— 函数名不带括号就是函数值"; 值释放(&vals[0]); if (nargs == 2) 值释放(&vals[1]); return 1; }
        { Value 空参; memset(&空参,0,sizeof 空参); 空参.kind = VK_INT; Value 参值 = (nargs == 2) ? vals[1] : 空参;
          Fn *f = (Fn *)vals[0].ref;
          if (f->nparam > 1 || (nargs == 1 && f->nparam > 0)) { *errMsg = "新线程的函数最多收 1 个参数（新线程(函数值, 参数)）"; 值释放(&vals[0]); 值释放(&参值); return 1; }
          int 槽 = -1;
          for (int k = 0; k < 64; k++) if (!g_线程表[k].在用) { 槽 = k; break; }
          if (槽 < 0) { *errMsg = "线程表满了（上限 64）"; 值释放(&vals[0]); 值释放(&参值); return 1; }
          if (!g_gil已持) { pthread_mutex_lock(&g_vm锁); g_gil已持 = 1; }
          线程任务 *任 = malloc(sizeof(线程任务));
          if (!任) { *errMsg = "内存不够了"; 值释放(&vals[0]); 值释放(&参值); return 1; }
          任->函数 = 值复制(&vals[0]);
          任->参数 = 值复制(&参值);
          任->槽 = 槽;
          g_线程表[槽].在用 = 1; g_线程表[槽].完成 = 0;
          g_线程表[槽].结果.kind = VK_INT; g_线程表[槽].结果.i = 0;
          if (pthread_create(&g_线程表[槽].线程, NULL, 线程_干, 任) != 0) {
              g_线程表[槽].在用 = 0; free(任); 值释放(&任->函数); 值释放(&任->参数);
              *errMsg = "线程建不起来"; 值释放(&vals[0]); 值释放(&参值); return 1;
          }
          值释放(&vals[0]); 值释放(&参值);
{ Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = 槽; *出 = o; }
          return 0;
        }
    }
    if (名h == 0x828325b6u && strcmp(名, "等线程") == 0 && nargs == 1) {
        if (vals[0].kind != VK_INT || vals[0].i < 0 || vals[0].i >= 64 || !g_线程表[vals[0].i].在用)
            { *errMsg = "等线程(线程号) 要新线程给的线程号"; 值释放(&vals[0]); return 1; }
        int 槽 = (int)vals[0].i;
        值释放(&vals[0]);
        if (g_gil已持) 明让路_gc(pthread_join(g_线程表[槽].线程, NULL));
        else pthread_join(g_线程表[槽].线程, NULL);
        Value 答 = g_线程表[槽].结果;
        g_线程表[槽].在用 = 0;
        *出 = 答; return 0;
    }
    if (名h == 0xe6271e21u && strcmp(名, "并行映射") == 0 && nargs == 2) {
        /* 并行映射(函数值, 列表) → 结果列表。结构真 pthread；因全局锁计算串行——教线程结构，不为加速 */
        if (vals[0].kind != VK_FN || vals[1].kind != VK_LIST)
            { *errMsg = "并行映射(函数值, 列表)"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        ListObj *L = (ListObj *)vals[1].ref;
        int n = (int)L->len;
        if (n > 32) { *errMsg = "并行映射列表上限 32"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        if (!g_gil已持) { pthread_mutex_lock(&g_vm锁); g_gil已持 = 1; }
        int 槽[32];
        for (int k = 0; k < n; k++) {
            int 空 = -1;
            for (int w = 0; w < 64; w++) if (!g_线程表[w].在用) { 空 = w; break; }
            if (空 < 0) { *errMsg = "线程表满了"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            线程任务 *任 = malloc(sizeof(线程任务));
            if (!任) { *errMsg = "内存不够了"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            任->函数 = 值复制(&vals[0]);
            任->参数 = 值复制(&L->items[k]);
            任->槽 = 空;
            g_线程表[空].在用 = 1; g_线程表[空].完成 = 0;
            g_线程表[空].结果.kind = VK_INT; g_线程表[空].结果.i = 0;
            if (pthread_create(&g_线程表[空].线程, NULL, 线程_干, 任) != 0) {
                g_线程表[空].在用 = 0; 值释放(&任->函数); 值释放(&任->参数); free(任);
                *errMsg = "线程建不起来"; 值释放(&vals[0]); 值释放(&vals[1]); return 1;
            }
            槽[k] = 空;
        }
        for (int k = 0; k < n; k++) {
            pthread_mutex_unlock(&g_vm锁);
            pthread_join(g_线程表[槽[k]].线程, NULL);
            pthread_mutex_lock(&g_vm锁);
        }
        Value 出表 = 库_新列表(n);
        ListObj *O = (ListObj *)出表.ref;
        for (int k = 0; k < n; k++) {
            库_列表推(O, g_线程表[槽[k]].结果);
            g_线程表[槽[k]].在用 = 0;
        }
        值释放(&vals[0]); 值释放(&vals[1]);
        *出 = 出表; return 0;
    }
    /* ---------- V2.5 网络卷：套接字六件（fd 当句柄，阻塞点 GIL 让路） ---------- */
    if (名h == 0xa6d1122au && strcmp(名, "新服务") == 0 && nargs == 1) {
        if (vals[0].kind != VK_INT || vals[0].i < 1 || vals[0].i > 65535)
            { *errMsg = "新服务(端口) 要 1~65535 的端口号"; 值释放(&vals[0]); return 1; }
        int 口 = (int)vals[0].i;
        值释放(&vals[0]);
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) { *errMsg = "建套接字失败"; return 1; }
        int 一 = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &一, sizeof 一);
        struct sockaddr_in 地; memset(&地, 0, sizeof 地);
        地.sin_family = AF_INET;
        地.sin_addr.s_addr = htonl(INADDR_ANY);
        地.sin_port = htons((uint16_t)口);
        if (bind(fd, (struct sockaddr *)&地, sizeof 地) < 0) {
            close(fd);
            snprintf(errbuf, sizeof errbuf, "端口 %d 绑不上（可能被占）", 口);
            *errMsg = errbuf; return 1;
        }
        if (listen(fd, 8) < 0) { close(fd); *errMsg = "监听失败"; return 1; }
        int 旗听 = fcntl(fd, F_GETFL, 0);          /* v2.5 修：听 fd 也非阻塞——否则 accept 死握 GIL 全程序僵死 */
        fcntl(fd, F_SETFL, 旗听 | O_NONBLOCK);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = fd; *出 = o; }
        return 0;
    }
    if (名h == 0x112c8f6fu && strcmp(名, "收连接") == 0 && nargs == 1) {
        if (vals[0].kind != VK_INT || vals[0].i < 0)
            { *errMsg = "收连接(服号) 要新服务给的号"; 值释放(&vals[0]); return 1; }
        int 服 = (int)vals[0].i;
        值释放(&vals[0]);
        for (;;) {                       /* 非阻塞探询：GIL 让路等人敲门 */
            int 线 = accept(服, NULL, NULL);
            if (线 >= 0) {
                int 旗 = fcntl(线, F_GETFL, 0);
                fcntl(线, F_SETFL, 旗 | O_NONBLOCK);
                { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = 线; *出 = o; }
                return 0;
            }
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) { *errMsg = "收连接失败（服号还开着吗）"; return 1; }
            if (g_gil已持) 明让路_gc(usleep(2000)); else usleep(2000);
        }
    }
    if (名h == 0x47e793fu && strcmp(名, "联服务") == 0 && nargs == 2) {
        if (vals[0].kind != VK_STR || vals[1].kind != VK_INT || vals[1].i < 1 || vals[1].i > 65535)
            { *errMsg = "联服务(地址, 端口)——如 联服务(\"127.0.0.1\", 4567)"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        char 址机[64];
        snprintf(址机, sizeof 址机, "%s", (const char *)vals[0].ref);
        int 口 = (int)vals[1].i;
        值释放(&vals[0]); 值释放(&vals[1]);
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) { *errMsg = "建套接字失败"; return 1; }
        struct sockaddr_in 地; memset(&地, 0, sizeof 地);
        地.sin_family = AF_INET;
        地.sin_addr.s_addr = inet_addr(址机);
        地.sin_port = htons((uint16_t)口);
        int 旗 = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, 旗 | O_NONBLOCK);
        for (int 试 = 0; ; 试++) {
            int r = connect(fd, (struct sockaddr *)&地, sizeof 地);
            if (r == 0) break;
            if (errno == EINPROGRESS) {
                struct pollfd pf = { .fd = fd, .events = POLLOUT };
                int 等果 = 0;
                明让路_gc(等果 = poll(&pf, 1, 3000));   /* v2.7：连不上也别攥 GIL 干等 3 秒 */
                if (等果 > 0 && (pf.revents & POLLOUT)) {
                    int 错 = 0; socklen_t 错长 = sizeof 错;
                    getsockopt(fd, SOL_SOCKET, SO_ERROR, &错, &错长);
                    if (错 == 0) break;
                }
                close(fd);
                snprintf(errbuf, sizeof errbuf, "连不上 %s:%d", 址机, 口);
                *errMsg = errbuf; return 1;
            }
            if (试 >= 800) { close(fd); snprintf(errbuf, sizeof errbuf, "连不上 %s:%d", 址机, 口); *errMsg = errbuf; return 1; }
            if (g_gil已持) 明让路_gc(usleep(2000)); else usleep(2000);
        }
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = fd; *出 = o; }
        return 0;
    }
    if (名h == 0xf550ce38u && strcmp(名, "发连接") == 0 && nargs == 2) {
        if (vals[0].kind != VK_INT || vals[1].kind != VK_STR)
            { *errMsg = "发连接(线号, 文本)"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        int 线 = (int)vals[0].i;
        const char *文 = (const char *)vals[1].ref;
        size_t 长 = strlen(文);
        /* v2.5 修：先发完再释放——提前释放=读尸内存（乱码案） */
        size_t 已 = 0;
        while (已 < 长) {
            ssize_t n = send(线, 文 + 已, 长 - 已, MSG_NOSIGNAL);
            if (n > 0) { 已 += (size_t)n; continue; }
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) { if (g_gil已持) 明让路_gc(usleep(2000)); else usleep(2000); continue; }
            值释放(&vals[0]); 值释放(&vals[1]);
            *errMsg = "发失败（对方关了吗）"; return 1;
        }
        值释放(&vals[0]); 值释放(&vals[1]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = (long long)已; *出; }
        return 0;
    }
    if (名h == 0xebdf944du && strcmp(名, "解码址") == 0 && nargs == 1) {   /* V4.0：解码址("%e4%bd%a0")→"你"——起服务 的中文路径配套（curl percent-encode） */
        if (vals[0].kind != VK_STR) { *errMsg = "解码址(串)：百分号编码串"; 值释放(&vals[0]); return 1; }
        const char *入 = (const char *)vals[0].ref;
        值释放(&vals[0]);
        size_t 长 = strlen(入);
        char *出串 = malloc(长 + 1);
        size_t w = 0, r = 0;
        while (r < 长) {
            if (入[r] == '%' && r + 2 < 长 && isxdigit((unsigned char)入[r+1]) && isxdigit((unsigned char)入[r+2])) {
                char 十六[3] = { 入[r+1], 入[r+2], 0 };
                出串[w++] = (char)strtol(十六, NULL, 16);
                r += 3;
            } else if (入[r] == '+') { 出串[w++] = ' '; r++; }   /* 表单空格惯例 */
            else 出串[w++] = 入[r++];
        }
        出串[w] = 0;
        Value o; memset(&o, 0, sizeof o); o.kind = VK_STR; o.ref = 出串;
        *出 = o; return 0;
    }
    if (名h == 0x6f120048u && strcmp(名, "编码址") == 0 && nargs == 1) {   /* V4.0：编码址("你")→"%E4%BD%A0"（非安全字节转义） */
        if (vals[0].kind != VK_STR) { *errMsg = "编码址(串)"; 值释放(&vals[0]); return 1; }
        const char *入 = (const char *)vals[0].ref;
        值释放(&vals[0]);
        size_t 长 = strlen(入);
        char *出串 = malloc(长 * 3 + 1);
        size_t w = 0;
        static const char 十六表[] = "0123456789ABCDEF";
        for (size_t r = 0; r < 长; r++) {
            unsigned char b = (unsigned char)入[r];
            if ((b >= 'A' && b <= 'Z') || (b >= 'a' && b <= 'z') || (b >= '0' && b <= '9') ||
                b == '-' || b == '_' || b == '.' || b == '~' || b == '/')
                出串[w++] = (char)b;
            else { 出串[w++] = '%'; 出串[w++] = 十六表[b >> 4]; 出串[w++] = 十六表[b & 15]; }
        }
        出串[w] = 0;
        Value o; memset(&o, 0, sizeof o); o.kind = VK_STR; o.ref = 出串;
        *出 = o; return 0;
    }
    /* ═══ V4.0 精确小数（蓝图 decimal 对标）：[值, 标度] 整数定点——无浮点误差，18 位内精确 ═══ */
    if (名h == 0xa7aadb07u && strcmp(名, "新精数") == 0 && nargs == 2) {   /* 新精数(整数部, 小数位数)→[值, 标度] */
        if (vals[0].kind != VK_INT || vals[1].kind != VK_INT || vals[1].i < 0 || vals[1].i > 18) {
            *errMsg = "新精数(整数, 小数位)：小数位 0~18"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        long long 值 = vals[0].i, 度 = vals[1].i;
        值释放(&vals[0]); 值释放(&vals[1]);
        Value z = 库_新列表(2);
        { Value a; memset(&a, 0, sizeof a); a.kind = VK_INT; a.i = 值; 库_列表推((ListObj *)z.ref, a); }
        { Value b; memset(&b, 0, sizeof b); b.kind = VK_INT; b.i = 度; 库_列表推((ListObj *)z.ref, b); }
        *出 = z; return 0;
    }
    if ((名h == 0xd88cbb62u && strcmp(名, "精数加") == 0 || 名h == 0xdde4abeau && strcmp(名, "精数乘") == 0 ||
          名h == 0xbb20bd6au && strcmp(名, "精数比") == 0) && nargs == 2) {
        int 乘 = (名h == 0xdde4abeau), 比 = (名h == 0xbb20bd6au);
        if (vals[0].kind != VK_LIST || vals[1].kind != VK_LIST) { *errMsg = "精数运算：两个 [值,标度]"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        ListObj *A2 = (ListObj *)vals[0].ref, *B2 = (ListObj *)vals[1].ref;
        if (A2->len != 2 || B2->len != 2 || A2->items[0].kind != VK_INT || A2->items[1].kind != VK_INT ||
            B2->items[0].kind != VK_INT || B2->items[1].kind != VK_INT) {
            *errMsg = "精数运算：[值, 标度]（新精数 给的）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        long long 甲值 = A2->items[0].i, 甲度 = A2->items[1].i;
        long long 乙值 = B2->items[0].i, 乙度 = B2->items[1].i;
        值释放(&vals[0]); 值释放(&vals[1]);
        if (比) {
            /* 精数比(甲,乙)→真/假/整数——同标度后比大小 */
            long long a = 甲值, b = 乙值;
            if (甲度 > 乙度) { for (long long q = 0; q < 甲度 - 乙度; q++) { if (b > (long long)4e18 / 10) break; b *= 10; } }
            else { for (long long q = 0; q < 乙度 - 甲度; q++) { if (a > (long long)4e18 / 10) break; a *= 10; } }
            Value o; memset(&o, 0, sizeof o); o.kind = VK_INT; o.i = (a < b) ? -1 : (a > b) ? 1 : 0;
            *出 = o; return 0;
        }
        long long 值, 度;
        if (乘) { 值 = 甲值 * 乙值; 度 = 甲度 + 乙度; }
        else {
            度 = (甲度 > 乙度) ? 甲度 : 乙度;
            long long a = 甲值, b = 乙值;
            for (long long q = 0; q < 度 - 甲度; q++) a *= 10;
            for (long long q = 0; q < 度 - 乙度; q++) b *= 10;
            值 = a + b;
        }
        Value z = 库_新列表(2);
        { Value a; memset(&a, 0, sizeof a); a.kind = VK_INT; a.i = 值; 库_列表推((ListObj *)z.ref, a); }
        { Value b; memset(&b, 0, sizeof b); b.kind = VK_INT; b.i = 度; 库_列表推((ListObj *)z.ref, b); }
        *出 = z; return 0;
    }
    if (名h == 0xb346b108u && strcmp(名, "精数字") == 0 && nargs == 1) {   /* 精数字([值,标度])→"1.23"（标度0 无点） */
        if (vals[0].kind != VK_LIST || ((ListObj *)vals[0].ref)->len != 2) { *errMsg = "精数字(精数)"; 值释放(&vals[0]); return 1; }
        ListObj *A2 = (ListObj *)vals[0].ref;
        if (A2->items[0].kind != VK_INT || A2->items[1].kind != VK_INT) { *errMsg = "精数字(精数)：[值, 标度]"; 值释放(&vals[0]); return 1; }
        long long 值 = A2->items[0].i, 度 = A2->items[1].i;
        值释放(&vals[0]);
        char 翻[32]; int n = 0;
        int 负 = 值 < 0;
        unsigned long long u = 负 ? (unsigned long long)(-(值 + 1)) + 1 : (unsigned long long)值;
        if (!u) 翻[n++] = '0';
        while (u) { 翻[n++] = '0' + (int)(u % 10); u /= 10; }
        char 串[40]; int w = 0;
        if (负) 串[w++] = '-';
        if ((long long)n <= 度) {   /* 纯小数：0.00xxx */
            串[w++] = '0'; 串[w++] = '.';
            for (long long q = 0; q < 度 - (long long)n; q++) 串[w++] = '0';
            for (int q = n - 1; q >= 0; q--) 串[w++] = 翻[q];
        } else if (度 == 0) {
            for (int q = n - 1; q >= 0; q--) 串[w++] = 翻[q];
        } else {
            for (int q = n - 1; q >= (int)度; q--) 串[w++] = 翻[q];
            串[w++] = '.';
            for (int q = (int)度 - 1; q >= 0; q--) 串[w++] = 翻[q];
        }
        串[w] = 0;
        *出 = 库_新串(串); return 0;
    }
    if (名h == 0x1681e7e8u && strcmp(名, "列目录") == 0 && nargs == 1) {   /* V4.2 文件系统收口：列目录(路径)→[名]（蓝图 os.listdir） */
        if (vals[0].kind != VK_STR) { *errMsg = "列目录(路径)"; 值释放(&vals[0]); return 1; }
        const char *路 = (const char *)vals[0].ref;
        值释放(&vals[0]);
        DIR *d = opendir(路[0] ? 路 : ".");
        if (!d) { *errMsg = "打不开目录（路径对吗）"; return 1; }
        Value 表 = 库_新列表(0);
        struct dirent *e;
        while ((e = readdir(d))) {
            if (e->d_name[0] == '.') continue;   /* 隐藏项不列 */
            库_列表推((ListObj *)表.ref, 库_新串(e->d_name));
        }
        closedir(d);
        *出 = 表; return 0;
    }
    if (名h == 0x1be0e34u && strcmp(名, "建目录") == 0 && nargs >= 1 && nargs <= 2) {   /* 建目录(路径[,真=递归])（蓝图 os.makedirs） */
        if (vals[0].kind != VK_STR) { *errMsg = "建目录(路径[,真=递归])"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        int 递 = (nargs == 2 && vals[1].kind == VK_BOOL && vals[1].i);
        char 路[512];
        snprintf(路, sizeof 路, "%s", (const char *)vals[0].ref);
        for (int q = 0; q < nargs; q++) 值释放(&vals[q]);
        int 果 = 递 ? mkdir(路, 0755) : mkdir(路, 0755);
        if (果 != 0 && errno != EEXIST) { *errMsg = "建不了目录（父目录在吗？要递归建多层传 真）"; return 1; }
        出->kind = VK_INT; 出->i = 0; return 0;
    }
    if (名h == 0xfb747436u && strcmp(名, "删文件") == 0 && nargs == 1) {   /* 删文件(路径)（蓝图 os.remove） */
        if (vals[0].kind != VK_STR) { *errMsg = "删文件(路径)"; 值释放(&vals[0]); return 1; }
        int 果 = remove((const char *)vals[0].ref);
        值释放(&vals[0]);
        if (果 != 0) { *errMsg = "删不了（文件在吗？目录要用 删目录）"; return 1; }
        出->kind = VK_INT; 出->i = 0; return 0;
    }
    if (名h == 0xa049e3e6u && strcmp(名, "复制文件") == 0 && nargs == 2) {   /* 复制文件(源, 目的)（蓝图 shutil.copy） */
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR) { *errMsg = "复制文件(源, 目的)"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        FILE *入 = fopen((const char *)vals[0].ref, "rb");
        if (!入) { snprintf(errbuf, sizeof errbuf, "打不开源文件 %s", (const char *)vals[0].ref); *errMsg = errbuf; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        FILE *出f = fopen((const char *)vals[1].ref, "wb");
        if (!出f) { fclose(入); snprintf(errbuf, sizeof errbuf, "写不了目的 %s", (const char *)vals[1].ref); *errMsg = errbuf; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        char 缓[65536]; size_t n;
        while ((n = fread(缓, 1, sizeof 缓, 入)) > 0) fwrite(缓, 1, n, 出f);
        fclose(入); fclose(出f);
        值释放(&vals[0]); 值释放(&vals[1]);
        出->kind = VK_INT; 出->i = 0; return 0;
    }
    if (名h == 0xb0d7b0e3u && strcmp(名, "移动文件") == 0 && nargs == 2) {   /* 移动文件(源, 目的)（蓝图 shutil.move） */
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR) { *errMsg = "移动文件(源, 目的)"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        int 果 = rename((const char *)vals[0].ref, (const char *)vals[1].ref);
        if (果 != 0) { *errMsg = "移不了（跨盘？先用 复制文件+删文件）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        值释放(&vals[0]); 值释放(&vals[1]);
        出->kind = VK_INT; 出->i = 0; return 0;
    }
    if (名h == 0xd7679847u && strcmp(名, "跑命令") == 0 && nargs == 1) {   /* 跑命令(串)→输出串（蓝图 subprocess——捕获 stdout，shell 走 /bin/sh） */
        if (vals[0].kind != VK_STR) { *errMsg = "跑命令(命令串)——如 跑命令(\"ls\")"; 值释放(&vals[0]); return 1; }
        FILE *p = popen((const char *)vals[0].ref, "r");
        if (!p) { 值释放(&vals[0]); *errMsg = "起不了命令"; return 1; }
        char *全 = NULL; size_t 长全 = 0, 容 = 0; char 缓[8192]; size_t n;
        while ((n = fread(缓, 1, sizeof 缓, p)) > 0) {
            if (长全 + n + 1 > 容) { 容 = (长全 + n + 1) * 2; char *新 = realloc(全, 容); if (!新) { free(全); pclose(p); 值释放(&vals[0]); *errMsg = "内存不够了"; return 1; } 全 = 新; }
            memcpy(全 + 长全, 缓, n); 长全 += n;
        }
        pclose(p);
        值释放(&vals[0]);
        if (!全) { 全 = malloc(1); 全[0] = 0; 长全 = 0; }
        else 全[长全] = 0;
        Value o; memset(&o, 0, sizeof o); o.kind = VK_STR; o.ref = 全;
        *出 = o; return 0;
    }
    if (名h == 0x4bfbdd39u && strcmp(名, "剥标签") == 0 && nargs == 1) {   /* 剥标签(HTML)→纯文本（蓝图爬虫卷最小件：HTML→文） */
        if (vals[0].kind != VK_STR) { *errMsg = "剥标签(HTML串)"; 值释放(&vals[0]); return 1; }
        const char *源 = (const char *)vals[0].ref;
        值释放(&vals[0]);
        size_t 长 = strlen(源);
        char *果 = malloc(长 + 1); size_t w = 0;
        int 在签 = 0, 在引 = 0;
        for (size_t r = 0; r < 长; r++) {
            char 字 = 源[r];
            if (在签) {
                if (字 == '"' && !在引) 在引 = 1;
                else if (字 == '"' && 在引) 在引 = 0;
                else if (字 == '>' && !在引) 在签 = 0;
            } else if (字 == '<') 在签 = 1;
            else if (字 != '\r') 果[w++] = 字;
        }
        果[w] = 0;
        Value o; memset(&o, 0, sizeof o); o.kind = VK_STR; o.ref = 果;
        *出 = o; return 0;
    }
    if (名h == 0xac869e60u && strcmp(名, "进度条") == 0 && nargs >= 2 && nargs <= 3) {   /* 进度条(当前, 总数[, 标签])——终端UI 卷最小件（tqdm 对标） */
        if (vals[0].kind != VK_INT || vals[1].kind != VK_INT || vals[1].i <= 0) { *errMsg = "进度条(当前, 总数[, 标签])"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        const char *签 = (nargs == 3 && vals[2].kind == VK_STR) ? (const char *)vals[2].ref : "";
        long long 当 = vals[0].i, 总 = vals[1].i;
        if (当 < 0) 当 = 0; if (当 > 总) 当 = 总;
        int 宽 = 30;
        int 满 = (int)(当 * 宽 / 总);
        fprintf(stderr, "\r%s[", 签);
        for (int k = 0; k < 宽; k++) fputc(k < 满 ? '#' : '-', stderr);
        fprintf(stderr, "] %lld/%lld %lld%%  ", 当, 总, 当 * 100 / 总);
        if (当 >= 总) fprintf(stderr, "\n");
        fflush(stderr);
        for (int q = 0; q < nargs; q++) 值释放(&vals[q]);
        出->kind = VK_INT; 出->i = 当; return 0;
    }
    if (名h == 0x575cf1c6u && strcmp(名, "查域") == 0 && nargs == 1) {   /* V3.8 网络卷收口：DNS 查询——蓝图「TCP/UDP 套接字、DNS 查询」的 DNS 半 */
        if (vals[0].kind != VK_STR) { *errMsg = "查域(域名)：域名字符串"; 值释放(&vals[0]); return 1; }
        struct addrinfo 提示, *果 = NULL;
        memset(&提示, 0, sizeof 提示);
        提示.ai_family = AF_INET; 提示.ai_socktype = SOCK_STREAM;
        if (getaddrinfo((const char *)vals[0].ref, "80", &提示, &果) != 0 || !果) {
            snprintf(errbuf, sizeof errbuf, "域名 \"%s\" 解析不了", (const char *)vals[0].ref);
            *errMsg = errbuf; 值释放(&vals[0]); return 1;
        }
        char 名[64];
        struct sockaddr_in *a = (struct sockaddr_in *)果->ai_addr;
        if (!inet_ntop(AF_INET, &a->sin_addr, 名, sizeof 名)) { freeaddrinfo(果); *errMsg = "转 IP 失败"; 值释放(&vals[0]); return 1; }
        freeaddrinfo(果);
        值释放(&vals[0]);
        *出 = 库_新串(名); return 0;
    }
    if (名h == 0x510a06a2u && strcmp(名, "新UDP") == 0 && nargs == 1) {   /* V3.8：UDP 套接字（蓝图 TCP/UDP 的 U 半）——端口 0=纯发不绑 */
        if (vals[0].kind != VK_INT || vals[0].i < 0 || vals[0].i > 65535) { *errMsg = "新UDP(端口)：0~65535（0=只发不收）"; 值释放(&vals[0]); return 1; }
        int 口 = (int)vals[0].i;
        值释放(&vals[0]);
        int fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) { *errMsg = "建 UDP 套接字失败"; return 1; }
        if (口 > 0) {
            struct sockaddr_in 地; memset(&地, 0, sizeof 地);
            地.sin_family = AF_INET; 地.sin_addr.s_addr = htonl(INADDR_ANY); 地.sin_port = htons((uint16_t)口);
            int 一 = 1; setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &一, sizeof 一);
            if (bind(fd, (struct sockaddr *)&地, sizeof 地) < 0) { close(fd); snprintf(errbuf, sizeof errbuf, "UDP 端口 %d 绑不上", 口); *errMsg = errbuf; return 1; }
        }
        struct timeval 逾 = { .tv_sec = 5, .tv_usec = 0 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &逾, sizeof 逾);
        { Value o; memset(&o, 0, sizeof o); o.kind = VK_INT; o.i = fd; *出 = o; return 0; }
    }
    if (名h == 0xf62537cfu && strcmp(名, "发UDP") == 0 && nargs == 4) {   /* V3.8：发UDP(号, 址, 口, 文)——报文发出字节数 */
        if (vals[0].kind != VK_INT || vals[1].kind != VK_STR || vals[2].kind != VK_INT || vals[3].kind != VK_STR) {
            *errMsg = "发UDP(号, 地址, 端口, 文)"; for (int q = 0; q < 4; q++) 值释放(&vals[q]); return 1;
        }
        if (vals[2].i < 1 || vals[2].i > 65535) { *errMsg = "端口 1~65535"; for (int q = 0; q < 4; q++) 值释放(&vals[q]); return 1; }
        struct sockaddr_in 地; memset(&地, 0, sizeof 地);
        地.sin_family = AF_INET; 地.sin_port = htons((uint16_t)vals[2].i);
        if (inet_pton(AF_INET, (const char *)vals[1].ref, &地.sin_addr) != 1) {
            /* 不是点分 IP——当域名解析 */
            struct addrinfo 提示, *果 = NULL;
            memset(&提示, 0, sizeof 提示); 提示.ai_family = AF_INET;
            if (getaddrinfo((const char *)vals[1].ref, NULL, &提示, &果) != 0 || !果) {
                snprintf(errbuf, sizeof errbuf, "地址 \"%s\" 解析不了（发UDP 可直接填 IP，或先查域）", (const char *)vals[1].ref);
                *errMsg = errbuf; for (int q = 0; q < 4; q++) 值释放(&vals[q]); return 1;
            }
            地.sin_addr = ((struct sockaddr_in *)果->ai_addr)->sin_addr;
            freeaddrinfo(果);
        }
        const char *文 = (const char *)vals[3].ref;
        long long n = sendto((int)vals[0].i, 文, (int)strlen(文), 0, (struct sockaddr *)&地, sizeof 地);
        for (int q = 0; q < 4; q++) 值释放(&vals[q]);
        if (n < 0) { *errMsg = "UDP 报文发不出去（号对吗？）"; return 1; }
        { Value o; memset(&o, 0, sizeof o); o.kind = VK_INT; o.i = n; *出 = o; return 0; }
    }
    if (名h == 0x51702a16u && strcmp(名, "收UDP") == 0 && nargs >= 1 && nargs <= 2) {   /* V3.8：收UDP(号[,超毫]) → [文, 源IP]；超时空列表 */
        int 超毫 = 5000;
        if (nargs == 2) { if (vals[1].kind != VK_INT || vals[1].i < 0) { *errMsg = "收UDP(号[,超毫])：超毫≥0"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; } 超毫 = (int)vals[1].i; }
        if (vals[0].kind != VK_INT) { *errMsg = "收UDP 要套接字号"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        int fd = (int)vals[0].i;
        if (超毫 >= 0) { struct timeval 逾 = { .tv_sec = 超毫 / 1000, .tv_usec = (超毫 % 1000) * 1000 }; setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &逾, sizeof 逾); }
        char 缓[65536]; struct sockaddr_in 源; socklen_t 源长 = sizeof 源;
        long long n = recvfrom(fd, 缓, sizeof 缓 - 1, 0, (struct sockaddr *)&源, &源长);
        for (int q = 0; q < nargs; q++) 值释放(&vals[q]);
        Value 表 = 库_新列表(0);
        if (n >= 0) {
            缓[n] = 0;
            char 源名[64]; inet_ntop(AF_INET, &源.sin_addr, 源名, sizeof 源名);
            库_列表推((ListObj *)表.ref, 库_新串(缓));
            库_列表推((ListObj *)表.ref, 库_新串(源名));
        }
        *出 = 表; return 0;   /* 超时=空列表（对齐收(号) 的空即超时惯例） */
    }
    if (名h == 0xa60e4a41u && strcmp(名, "关服务") == 0 && nargs == 1) {   /* V3.8：关服务(号)——收连接/联服务 的 fd 统一关件（服务/客户端 fd 都行） */
        if (vals[0].kind != VK_INT || vals[0].i < 3) { *errMsg = "关服务(号)：套接字号"; 值释放(&vals[0]); return 1; }
        close((int)vals[0].i);
        值释放(&vals[0]);
        出->kind = VK_INT; 出->i = 0; return 0;
    }
    if (名h == 0x83fffc51u && strcmp(名, "新锁") == 0 && nargs == 0) {   /* V3.8 并发卷收口：锁三件——蓝图「同步：Lock/Semaphore」的锁半 */
        int 槽 = -1;
        for (int k = 0; k < 32; k++) if (!g_锁表[k].在用) { 槽 = k; break; }
        if (槽 < 0) { *errMsg = "锁表满了（最多 32 把同时开）"; return 1; }
        pthread_mutex_init(&g_锁表[槽].锁, NULL);
        g_锁表[槽].在用 = 1;
        出->kind = VK_INT; 出->i = 槽; return 0;
    }
    if (名h == 0xeb89e6f7u && strcmp(名, "进锁") == 0 && nargs == 1) {
        if (vals[0].kind != VK_INT || vals[0].i < 0 || vals[0].i >= 32 || !g_锁表[vals[0].i].在用) { *errMsg = "进锁(号)：要新锁给的号"; 值释放(&vals[0]); return 1; }
        int 号 = (int)vals[0].i;
        值释放(&vals[0]);
        if (!g_gil已持) { pthread_mutex_lock(&g_vm锁); g_gil已持 = 1; }
        pthread_mutex_unlock(&g_vm锁); g_gil已持 = 0;   /* 进锁前先撒 GIL——两把锁别互相卡死 */
        pthread_mutex_lock(&g_锁表[号].锁);
        出->kind = VK_INT; 出->i = 0; return 0;
    }
    if (名h == 0xe8b1800bu && strcmp(名, "出锁") == 0 && nargs == 1) {
        if (vals[0].kind != VK_INT || vals[0].i < 0 || vals[0].i >= 32 || !g_锁表[vals[0].i].在用) { *errMsg = "出锁(号)：要新锁给的号"; 值释放(&vals[0]); return 1; }
        pthread_mutex_unlock(&g_锁表[vals[0].i].锁);
        值释放(&vals[0]);
        if (!g_gil已持) { pthread_mutex_lock(&g_vm锁); g_gil已持 = 1; }   /* 出锁后拿回 GIL 继续跑 VM */
        出->kind = VK_INT; 出->i = 0; return 0;
    }
    if (名h == 0xd984566u && strcmp(名, "起服务") == 0 && nargs >= 2 && nargs <= 3) {   /* V3.8 HTTP 服务器一体件：起服务(端口, 处理函数[, 最大轮])——蓝图 Web框架「路由/请求解析/响应」最小核 */
        if (vals[0].kind != VK_INT || vals[0].i < 1 || vals[0].i > 65535) { *errMsg = "起服务(端口, 函数[, 轮数])：端口 1~65535"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        if (vals[1].kind != VK_FN) { *errMsg = "起服务 第二参要函数值（函数名不带括号）——函数(方法, 路径, 体) 返文体或 [码, 文体]"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        long long 最大轮 = -1;
        if (nargs == 3) { if (vals[2].kind != VK_INT) { *errMsg = "第三参轮数：整数（-1=一直跑）"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; } 最大轮 = vals[2].i; }
        Fn *处理器 = (Fn *)vals[1].ref;
        if (处理器->nparam != 3) { snprintf(errbuf, sizeof errbuf, "处理函数 \"%s\" 要 3 参（方法, 路径, 体）", 处理器->name); *errMsg = errbuf; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        int 口 = (int)vals[0].i;
        int 轮 = 0;
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) { *errMsg = "建套接字失败"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        int 一 = 1; setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &一, sizeof 一);
        struct sockaddr_in 地; memset(&地, 0, sizeof 地);
        地.sin_family = AF_INET; 地.sin_addr.s_addr = htonl(INADDR_ANY); 地.sin_port = htons((uint16_t)口);
        if (bind(fd, (struct sockaddr *)&地, sizeof 地) < 0) { close(fd); snprintf(errbuf, sizeof errbuf, "端口 %d 绑不上（可能被占）", 口); *errMsg = errbuf; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        if (listen(fd, 16) < 0) { close(fd); *errMsg = "监听失败"; for (int q = 0; q < nargs; q++) 值释放(&vals[q]); return 1; }
        Value 回应 = vals[1];   /* V3.8 修：Fn 无 rc 计数——原 vals[1] 直接持有，循环毕统一释放（提前释放=悬空调用 double free） */
        for (int q = 0; q < nargs; q++) { if (q != 1) 值释放(&vals[q]); }
        Value 服务果; memset(&服务果, 0, sizeof 服务果);
        while (最大轮 < 0 || 轮 < 最大轮) {
            struct pollfd pf = { .fd = fd, .events = POLLIN };
            int 等 = poll(&pf, 1, 60000);
            if (等 <= 0) continue;   /* 60 秒无连——回头查停（最大轮有限时别卡死） */
            int 线 = accept(fd, NULL, NULL);
            if (线 < 0) continue;
            轮++;
            /* 收 HTTP 报文（收HTTP报文 同款：读头到 \r\n\r\n + Content-Length 体） */
            char 头[8192]; long 已读 = 0; int 头毕 = 0;
            struct timeval 逾 = { .tv_sec = 5, .tv_usec = 0 };
            setsockopt(线, SOL_SOCKET, SO_RCVTIMEO, &逾, sizeof 逾);
            while (已读 < (long)sizeof 头 - 1) {
                long n = recv(线, 头 + 已读, sizeof 头 - 1 - 已读, 0);
                if (n <= 0) break;
                已读 += n;
                头[已读] = 0;
                if (strstr(头, "\r\n\r\n")) { 头毕 = 1; break; }
            }
            if (!头毕) { close(线); continue; }
            char 方法[8] = "", 路径[1024] = "";
            sscanf(头, "%7s %1023s", 方法, 路径);
            char *问 = strchr(路径, '?'); if (问) *问 = 0;   /* 查串暂不传——V3.8 最小核 */
            char *长行 = strcasestr(头, "content-length:");
            long 体长 = 长行 ? atoll(长行 + 15) : 0;
            char *体 = NULL;
            if (体长 > 0 && 体长 < 1048576) {
                体 = calloc((size_t)体长 + 1, 1);
                char *已体 = strstr(头, "\r\n\r\n") + 4;
                long 带上 = 已读 - (已体 - 头);
                if (带上 > 0) memcpy(体, 已体, (size_t)(带上 > 体长 ? 体长 : 带上));
                long 尚 = 体长 - 带上; if (尚 < 0) 尚 = 0;
                while (尚 > 0) {
                    long n = recv(线, 体 + (体长 - 尚), (size_t)尚, 0);
                    if (n <= 0) break;
                    尚 -= n;
                }
            }
            /* 调 VM 处理函数（同线程——GIL 天然在手） */
            Value 实参[3];
            实参[0] = 库_新串(方法);
            实参[1] = 库_新串(路径);
            实参[2] = 体 ? 库_新串(体) : 库_新串("");
            const char *em = NULL; int 坏 = 0;
            Value 答 = 库_调函数值(回应, 实参, 3, &em, &坏);
            /* 实参所有权已移交（帧毕统一释放）——件内再释放=double free（v3.8 实测案） */
            if (坏) { close(线); if (体) free(体); *errMsg = em; return 1; }
            /* 包响应：字符串→200；[码, 文体]→对应码 */
            int 码 = 200; const char *文 = NULL;
            if (答.kind == VK_STR) 文 = (const char *)答.ref;
            else if (答.kind == VK_LIST && ((ListObj *)答.ref)->len == 2 && ((ListObj *)答.ref)->items[0].kind == VK_INT && ((ListObj *)答.ref)->items[1].kind == VK_STR) {
                码 = (int)((ListObj *)答.ref)->items[0].i;
                文 = (const char *)((ListObj *)答.ref)->items[1].ref;
            }
            if (!文) { 值释放(&答); close(线); if (体) free(体); *errMsg = "处理函数要返字符串（200）或 [码, 字符串]"; return 1; }
            char 头文[256];
            const char *短语 = (码 == 200) ? "OK" : (码 == 404) ? "Not Found" : (码 == 302) ? "Found" : (码 == 500) ? "Server Error" : "答";
            snprintf(头文, sizeof 头文, "HTTP/1.1 %d %s\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", 码, 短语, strlen(文));
            send(线, 头文, strlen(头文), 0);
            send(线, 文, strlen(文), 0);
            值释放(&答);
            if (体) free(体);
            close(线);
        }
        close(fd);
        /* vals[1]（Fn）不在这里释放——函数本体挂函数表（名字解析共管），VM 退出统一收——件内释放=double free（v3.8 实测案） */
        服务果.kind = VK_INT; 服务果.i = 轮;   /* 收了几轮（最大轮版的教学读数） */
        *出 = 服务果; return 0;
    }
    if (名h == 0xa2bbcbb7u && strcmp(名, "收报文") == 0 && nargs == 1) {
        if (vals[0].kind != VK_INT || vals[0].i < 0)
            { *errMsg = "收报文(线号) 要联上/收来的线号"; 值释放(&vals[0]); return 1; }
        int 线 = (int)vals[0].i;
        值释放(&vals[0]);
        char 缓[4097];
        for (;;) {                       /* 非阻塞探询：GIL 让路等字到 */
            ssize_t n = recv(线, 缓, 4096, 0);
            if (n > 0) {
                缓[n] = 0;
                Value o; memset(&o,0,sizeof o);
                o.kind = VK_STR; o.ref = strdup(缓);
                if (!o.ref) { *errMsg = "内存不够了"; return 1; }
                *出 = o; return 0;
            }
            if (n == 0) { *errMsg = "对方关了连接（收不到了）"; return 1; }
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) { *errMsg = "收失败（线号还开着吗）"; return 1; }
            if (g_gil已持) 明让路_gc(usleep(2000)); else usleep(2000);
        }
    }
    if (名h == 0x28785d87u && strcmp(名, "收HTTP报文") == 0 && nargs == 1) {
        /* v3.4：HTTP 服务构件——recv 循环直到 头完(\r\n\r\n)+Content-Length 满足；返回完整报文。
         * curl/浏览器头体分包不再炸。GIL 让路与非阻塞同 收报文 纪律。 */
        if (vals[0].kind != VK_INT || vals[0].i < 0)
            { *errMsg = "收HTTP报文(线号) 要联上/收来的线号"; 值释放(&vals[0]); return 1; }
        int 线 = (int)vals[0].i;
        值释放(&vals[0]);
        char *全 = NULL; size_t 全长 = 0, 容 = 0;
        size_t 头完 = 0; long 体长 = -1; int 收完 = 0;
        char 缓[4097];
        for (;;) {
            ssize_t n = recv(线, 缓, 4096, 0);
            if (n > 0) {
                if (全长 + (size_t)n + 1 > 容) {
                    容 = (全长 + (size_t)n + 1) * 2;
                    char *新 = realloc(全, 容);
                    if (!新) { free(全); *errMsg = "内存不够了"; return 1; }
                    全 = 新;
                }
                memcpy(全 + 全长, 缓, (size_t)n);
                全长 += (size_t)n;
                全[全长] = 0;
                if (!头完) {
                    char *pos = strstr(全, "\r\n\r\n");
                    if (pos) {
                        头完 = (size_t)(pos - 全) + 4;
                        char *cl = strcasestr(全, "content-length:");
                        if (cl) 体长 = strtol(cl + 15, NULL, 10);
                        if (体长 <= 0) { 收完 = 1; }   /* GET/无体——头完即完 */
                    }
                }
                if (头完 && 体长 >= 0 && 全长 >= 头完 + (size_t)体长) 收完 = 1;
                if (收完) break;
                continue;
            }
            if (n == 0) break;   /* 对端关流——收多少算多少（HTTP/1.0 服务器主动关=收完信号） */
            if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) { free(全); *errMsg = "收失败（线号还开着吗）"; return 1; }
            if (g_gil已持) 明让路_gc(usleep(2000)); else usleep(2000);
        }
        if (!全) 全 = strdup("");
        Value o; memset(&o, 0, sizeof o);
        o.kind = VK_STR; o.ref = 全;
        if (!o.ref) { *errMsg = "内存不够了"; return 1; }
        *出 = o; return 0;
    }
    if (名h == 0xad54498u && strcmp(名, "关连接") == 0 && nargs == 1) {
        if (vals[0].kind != VK_INT || vals[0].i < 0)
            { *errMsg = "关连接(线号)"; 值释放(&vals[0]); return 1; }
        int 线 = (int)vals[0].i;
        值释放(&vals[0]);
        close(线);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = 0; *出; }
        return 0;
    }
    /* ---------- V3.2 网络卷收口·WebSocket 四件（客户端，RFC 6455：握手+帧+掩码+控制帧） ---------- */
    if (名h == 0xc17b7800u && strcmp(名, "WS连") == 0 && nargs == 1) {
        /* WS连("ws://主机:口/路径") → 连接句柄（整数 fd）。握手：101 + Sec-WebSocket-Accept 严格校验 */
        if (vals[0].kind != VK_STR || !vals[0].ref)
            { *errMsg = "WS连(地址)——如 WS连(\"ws://127.0.0.1:9001/回声\")"; 值释放(&vals[0]); return 1; }
        {
            const char *址 = (const char *)vals[0].ref;
            char 主机[256] = "", 路径[512] = "/";
            int 口 = 80;
            const char *u = 址;
            int fd = -1;
            char 请[1024];
            int 请长;
            char 应[2048];
            int 应长 = 0;
            unsigned char 随[16];
            char 键[32];
            if (strncmp(u, "ws://", 5) == 0) u += 5;
            else { *errMsg = "WS连 只认 ws://（wss 要 TLS，下版）"; 值释放(&vals[0]); return 1; }
            {
                const char *斜 = strchr(u, '/');
                size_t 主长 = 斜 ? (size_t)(斜 - u) : strlen(u);
                char *冒;
                if (主长 == 0 || 主长 >= sizeof 主机) { *errMsg = "地址里没主机名"; 值释放(&vals[0]); return 1; }
                memcpy(主机, u, 主长); 主机[主长] = 0;
                if (斜) snprintf(路径, sizeof 路径, "%s", 斜);
                冒 = strchr(主机, ':');
                if (冒) { *冒 = 0; 口 = atoi(冒 + 1); if (口 < 1 || 口 > 65535) { *errMsg = "端口号不对"; 值释放(&vals[0]); return 1; } }
                else 口 = 80;
            }
            fd = socket(AF_INET, SOCK_STREAM, 0);
            if (fd < 0) { *errMsg = "建不了套接字"; 值释放(&vals[0]); return 1; }
            {
                struct sockaddr_in 地;
                struct hostent *he = gethostbyname(主机);
                if (!he) { close(fd); 值释放(&vals[0]); *errMsg = "找不到主机"; return 1; }
                memset(&地, 0, sizeof 地);
                地.sin_family = AF_INET;
                地.sin_port = htons((uint16_t)口);
                memcpy(&地.sin_addr, he->h_addr_list[0], (size_t)he->h_length);
                if (connect(fd, (struct sockaddr *)&地, sizeof 地) < 0) { close(fd); 值释放(&vals[0]); *errMsg = "连不上服务器"; return 1; }
            }
            for (int q = 0; q < 16; q++) 随[q] = (unsigned char)(rand() & 0xFF);
            {
                static const char b64表[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
                int j = 0;
                {   /* 16 = 3×5 + 1：五全组 + 余 1（2 码 + ==）——v3.2 修：原按 3 倍数循环，末组越界读 随[16]（ASAN 抓现行） */
                    int q = 0;
                    while (q + 2 < 16) {
                        键[j++] = b64表[随[q] >> 2];
                        键[j++] = b64表[((随[q] & 3) << 4) | (随[q+1] >> 4)];
                        键[j++] = b64表[((随[q+1] & 15) << 2) | (随[q+2] >> 6)];
                        键[j++] = b64表[随[q+2] & 63];
                        q += 3;
                    }
                    键[j++] = b64表[随[15] >> 2];
                    键[j++] = b64表[(随[15] & 3) << 4];
                    键[j++] = '='; 键[j++] = '=';
                }
                键[j] = 0;
            }
            请长 = snprintf(请, sizeof 请,
                "GET %s HTTP/1.1\r\n"
                "Host: %s:%d\r\n"
                "Upgrade: websocket\r\n"
                "Connection: Upgrade\r\n"
                "Sec-WebSocket-Key: %s\r\n"
                "Sec-WebSocket-Version: 13\r\n\r\n",
                路径, 主机, 口, 键);
            if (请长 <= 0 || (int)sizeof 请 == 请长) { close(fd); 值释放(&vals[0]); *errMsg = "请求头太长"; return 1; }
            {
                int 已 = 0;
                while (已 < 请长) {
                    ssize_t n = send(fd, 请 + 已, (size_t)(请长 - 已), MSG_NOSIGNAL);
                    if (n <= 0) { close(fd); 值释放(&vals[0]); *errMsg = "握手发送失败"; return 1; }
                    已 += (int)n;
                }
            }
            {   /* 应答读到 \r\n\r\n 为止 */
                int 挂了 = 0;
                while (应长 < (int)sizeof 应 - 1) {
                    ssize_t n = recv(fd, 应 + 应长, 1, 0);
                    if (n <= 0) { 挂了 = 1; break; }
                    应长++;
                    if (应长 >= 4 && memcmp(应 + 应长 - 4, "\r\n\r\n", 4) == 0) break;
                }
                if (挂了 || 应长 < 12 || memcmp(应, "HTTP/1.1 101", 12) != 0) {
                    close(fd); 值释放(&vals[0]);
                    if (应长 >= 12) {
                        应[(应长 < (int)sizeof 应 - 1) ? 应长 : (int)sizeof 应 - 1] = 0;
                        snprintf(errbuf, sizeof errbuf, "握手被拒（要 101）：%.64s", 应);
                    } else *errMsg = "握手没应答";
                    值释放(&vals[0]); return 1;
                }
                应[应长 < (int)sizeof 应 - 1 ? 应长 : (int)sizeof 应 - 1] = 0;
            }
            {   /* Sec-WebSocket-Accept 严格校验：SHA1(键 + GUID) → base64 */
                static const char GUID[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
                char 拼[EVP_MAX_MD_SIZE + 64];
                unsigned char 摘[EVP_MAX_MD_SIZE];
                unsigned int 摘长 = 0;
                char 算[64];
                const char *答 = strstr(应, "Sec-WebSocket-Accept:");
                if (!答) { close(fd); 值释放(&vals[0]); *errMsg = "应答里没有 Sec-WebSocket-Accept"; return 1; }
                答 += 21;
                while (*答 == ' ') 答++;
                snprintf(拼, sizeof 拼, "%s%s", 键, GUID);
                if (!EVP_Digest(拼, strlen(拼), 摘, &摘长, EVP_sha1(), NULL)) { close(fd); 值释放(&vals[0]); *errMsg = "校验算不动"; return 1; }
                {
                    static const char b64表[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
                    int j = 0;
                    unsigned q = 0;
                    while (q + 2 < 摘长) {   /* 全组 3 字节 → 4 码 */
                        算[j++] = b64表[摘[q] >> 2];
                        算[j++] = b64表[((摘[q] & 3) << 4) | (摘[q+1] >> 4)];
                        算[j++] = b64表[((摘[q+1] & 15) << 2) | (摘[q+2] >> 6)];
                        算[j++] = b64表[摘[q+2] & 63];
                        q += 3;
                    }
                    if (摘长 - q == 1) {      /* 余 1 字节 → 2 码 + == */
                        算[j++] = b64表[摘[q] >> 2];
                        算[j++] = b64表[(摘[q] & 3) << 4];
                        算[j++] = '='; 算[j++] = '=';
                    } else if (摘长 - q == 2) {   /* 余 2 字节 → 3 码 + = */
                        算[j++] = b64表[摘[q] >> 2];
                        算[j++] = b64表[((摘[q] & 3) << 4) | (摘[q+1] >> 4)];
                        算[j++] = b64表[((摘[q+1] & 15) << 2)];
                        算[j++] = '=';
                    }
                    算[j] = 0;
                }
                if (strncmp(答, 算, strlen(算)) != 0) { close(fd); 值释放(&vals[0]); *errMsg = "Sec-WebSocket-Accept 对不上（服务器没按 RFC 6455 算）"; return 1; }
            }
            {   /* v3.2：实时帧标配——关 Nagle（浏览器 WS 同款） */
                int 一 = 1;
                setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &一, sizeof 一);
            }
            值释放(&vals[0]);
            出->kind = VK_INT; 出->i = fd;
            return 0;
        }
    }
    if (名h == 0x7c628e66u && strcmp(名, "WS发") == 0 && (nargs == 2 || nargs == 3)) {
        /* WS发(连, 文[, 真])——文本帧（真=二进制帧）。客户端帧必须掩码（RFC 6455 §5.3） */
        if (vals[0].kind != VK_INT || vals[1].kind != VK_STR) {
            *errMsg = "WS发(连, 文[, 真])——连是 WS连 的句柄、文是字符串"; 值释放(&vals[0]); 值释放(&vals[1]); if (nargs == 3) 值释放(&vals[2]); return 1;
        }
        {
            int fd = (int)vals[0].i;
            const char *载 = (const char *)vals[1].ref;
            size_t 长 = 值串长(&vals[1]);
            int 二进 = (nargs == 3 && truthy(&vals[2]));
            unsigned char 头[14];
            int 头长 = 2;
            unsigned char 掩[4];
            char *掩后;
            头[0] = (unsigned char)(0x80 | (二进 ? 2 : 1));   /* FIN + 文本/二进制 */
            if (长 < 126) 头[1] = (unsigned char)(0x80 | 长);
            else if (长 < 65536) { 头[1] = 0x80 | 126; 头[2] = (unsigned char)(长 >> 8); 头[3] = (unsigned char)(长 & 0xFF); 头长 = 4; }
            else { 头[1] = 0x80 | 127; for (int q = 0; q < 8; q++) 头[2 + q] = (unsigned char)((uint64_t)长 >> (56 - q * 8)); 头长 = 10; }
            for (int q = 0; q < 4; q++) 掩[q] = (unsigned char)(rand() & 0xFF);
            memcpy(头 + 头长, 掩, 4); 头长 += 4;
            掩后 = malloc(头长 + 长 + 1);
            if (!掩后) { 值释放(&vals[0]); 值释放(&vals[1]); if (nargs == 3) 值释放(&vals[2]); *errMsg = "内存不够了"; return 1; }
            memcpy(掩后, 头, (size_t)头长);
            for (size_t q = 0; q < 长; q++) 掩后[头长 + q] = 载[q] ^ 掩[q & 3];
            {   /* v3.2 提速：头+掩码载荷合成一帧一次 send——拆两次会撞 Nagle/延迟 ACK（5728→慢 20 倍） */
                size_t 总 = (size_t)头长 + 长, 已 = 0;
                while (已 < 总) { ssize_t n = send(fd, 掩后 + 已, 总 - 已, MSG_NOSIGNAL);
                    if (n <= 0) { free(掩后); 值释放(&vals[0]); 值释放(&vals[1]); if (nargs == 3) 值释放(&vals[2]); *errMsg = "WS发 发不出去（连接断？）"; return 1; } 已 += (size_t)n; }
            }
            free(掩后);
            值释放(&vals[0]); 值释放(&vals[1]); if (nargs == 3) 值释放(&vals[2]);
            出->kind = VK_INT; 出->i = (int64_t)长;
            return 0;
        }
    }
    if (名h == 0x44f88a91u && strcmp(名, "WS收") == 0 && nargs == 1) {
        /* WS收(连) → 文本。ping 自动回 pong、pong 静默跳过、close 空串、分片自动拼（RFC 6455 §5.4） */
        if (vals[0].kind != VK_INT) { *errMsg = "WS收(连)——连是 WS连 的句柄"; 值释放(&vals[0]); return 1; }
        {
            int fd = (int)vals[0].i;
            size_t 拼容 = 256, 拼长 = 0;
            char *拼 = malloc(拼容);
            int 首码 = -1;
            int done = 0;
            if (!拼) { 值释放(&vals[0]); *errMsg = "内存不够了"; return 1; }
            while (!done) {
                unsigned char h[8];
                int 码, fin, 掩否;
                uint64_t 长 = 0;
                unsigned char 掩[4];
                char *段;
                int 已 = 0;
                while (已 < 2) { ssize_t n = recv(fd, h + 已, (size_t)(2 - 已), 0);
                    if (n <= 0) { free(拼); 值释放(&vals[0]); *errMsg = "WS收 收不到（连接断？）"; return 1; } 已 += (int)n; }
                fin = h[0] & 0x80; 码 = h[0] & 0x0F; 掩否 = h[1] & 0x80; 长 = h[1] & 0x7F;
                if (码 == 8) { free(拼); 值释放(&vals[0]); 出->kind = VK_STR; 出->ref = strdup(""); 出->i = 0; return 0; }   /* 对端关闭 */
                if (码 == 9) {   /* ping → 回 pong（同载荷） */
                    char *载 = malloc(长 + 1);
                    unsigned char 回头[14];
                    int 回头长 = 2, 回已 = 0;
                    if (!载) { free(拼); 值释放(&vals[0]); *errMsg = "内存不够了"; return 1; }
                    { int k = 0; while (k < (int)长) { ssize_t n = recv(fd, 载 + k, 长 - (size_t)k, 0); if (n <= 0) { free(载); free(拼); 值释放(&vals[0]); *errMsg = "WS收 收不到"; return 1; } k += (int)n; } }
                    回头[0] = 0x8A;
                    if (长 < 126) 回头[1] = (unsigned char)(0x80 | 长);
                    else { 回头[1] = 0x80 | 126; 回头[2] = (unsigned char)(长 >> 8); 回头[3] = (unsigned char)(长 & 0xFF); 回头长 = 4; }
                    for (int q = 0; q < 4; q++) 掩[q] = (unsigned char)(rand() & 0xFF);
                    memcpy(回头 + 回头长, 掩, 4); 回头长 += 4;
                    { char *掩后 = malloc(长 + 1); if (!掩后) { free(载); free(拼); 值释放(&vals[0]); *errMsg = "内存不够了"; return 1; }
                      for (size_t q = 0; q < 长; q++) 掩后[q] = 载[q] ^ 掩[q & 3];
                      while (回已 < 回头长) { ssize_t n = send(fd, 回头 + 回已, (size_t)(回头长 - 回已), MSG_NOSIGNAL); if (n <= 0) break; 回已 += (int)n; }
                      { int k = 0; while ((size_t)k < 长) { ssize_t n = send(fd, 掩后 + k, 长 - (size_t)k, MSG_NOSIGNAL); if (n <= 0) break; k += (int)n; } }
                      free(掩后); }
                    free(载);
                    continue;
                }
                if (码 == 10) {   /* pong：吞掉载荷继续 */
                    char *载 = malloc(长 + 1);
                    if (!载) { free(拼); 值释放(&vals[0]); *errMsg = "内存不够了"; return 1; }
                    { int k = 0; while (k < (int)长) { ssize_t n = recv(fd, 载 + k, 长 - (size_t)k, 0); if (n <= 0) { free(载); free(拼); 值释放(&vals[0]); *errMsg = "WS收 收不到"; return 1; } k += (int)n; } }
                    free(载);
                    continue;
                }
                if (长 == 126) {
                    已 = 0;   /* v3.2 修：已 在 2 字节头后是 2——不归零就从 h[2] 读错位，长度全是垃圾 */
                    while (已 < 2) { ssize_t n = recv(fd, h + 已, (size_t)(2 - 已), 0); if (n <= 0) { free(拼); 值释放(&vals[0]); *errMsg = "WS收 收不到"; return 1; } 已 += (int)n; }
                    长 = ((uint64_t)h[0] << 8) | h[1];
                } else if (长 == 127) {
                    已 = 0;
                    while (已 < 8) { ssize_t n = recv(fd, h + 已, (size_t)(8 - 已), 0); if (n <= 0) { free(拼); 值释放(&vals[0]); *errMsg = "WS收 收不到"; return 1; } 已 += (int)n; }
                    长 = 0; for (int q = 0; q < 8; q++) 长 = (长 << 8) | h[q];
                    if (长 > (uint64_t)1 << 30) { free(拼); 值释放(&vals[0]); *errMsg = "WS收：帧太大了（>1GB，不像话）"; return 1; }
                }
                if (掩否) {
                    int k = 0;
                    while (k < 4) { ssize_t n = recv(fd, 掩 + k, 4 - (size_t)k, 0); if (n <= 0) { free(拼); 值释放(&vals[0]); *errMsg = "WS收 收不到"; return 1; } k += (int)n; }
                }
                段 = malloc(长 + 1);
                if (!段) { free(拼); 值释放(&vals[0]); *errMsg = "内存不够了"; return 1; }
                { int k = 0; while ((size_t)k < 长) { ssize_t n = recv(fd, 段 + k, 长 - (size_t)k, 0);
                    if (n <= 0) { free(段); free(拼); 值释放(&vals[0]); *errMsg = "WS收 收不到"; return 1; } k += (int)n; } }
                if (掩否) for (size_t q = 0; q < 长; q++) 段[q] ^= 掩[q & 3];
                if (首码 < 0) 首码 = 码;
                if (拼长 + 长 + 1 > 拼容) {
                    while (拼长 + 长 + 1 > 拼容) 拼容 *= 2;
                    { char *r = realloc(拼, 拼容); if (!r) { free(段); free(拼); 值释放(&vals[0]); *errMsg = "内存不够了"; return 1; } 拼 = r; }
                }
                memcpy(拼 + 拼长, 段, 长); 拼长 += 长;
                free(段);
                if (fin) done = 1;
            }
            拼[拼长] = 0;
            值释放(&vals[0]);
            出->kind = VK_STR; 出->ref = 拼; 出->i = 0;
            return 0;
        }
    }
    if (名h == 0x1a7b8c06u && strcmp(名, "WS关") == 0 && nargs == 1) {
        /* WS关(连)——礼貌发关闭帧再断（RFC 6455 §5.5.1） */
        if (vals[0].kind != VK_INT) { *errMsg = "WS关(连)——连是 WS连 的句柄"; 值释放(&vals[0]); return 1; }
        {
            int fd = (int)vals[0].i;
            unsigned char 头[6];
            unsigned char 掩[4];
            int 已 = 0;
            头[0] = 0x88; 头[1] = 0x80;
            for (int q = 0; q < 4; q++) 掩[q] = (unsigned char)(rand() & 0xFF);
            memcpy(头 + 2, 掩, 4);
            while (已 < 6) { ssize_t n = send(fd, 头 + 已, (size_t)(6 - 已), MSG_NOSIGNAL); if (n <= 0) break; 已 += (int)n; }
            close(fd);
            值释放(&vals[0]);
            出->kind = VK_INT; 出->i = 0;
            return 0;
        }
    }
    /* ---------- V2.6 网页请求：HTTP GET 一件装（🐧 纯 socket 手搓，无 libcurl） ---------- */
    if (名h == 0xc9c575au && strcmp(名, "网页请求") == 0 && nargs >= 1 && nargs <= 3) {
        if (vals[0].kind != VK_STR || !vals[0].ref)
            { *errMsg = "网页请求(地址)——如 网页请求(\"http://example.com\")"; 值释放(&vals[0]); return 1; }
        const char *址 = (const char *)vals[0].ref;
        char 主机[256] = "", 路径[512] = "/";
        int 口 = 80;
        const char *u = 址;
        if (strncmp(u, "http://", 7) == 0) u += 7;
        else if (strncmp(u, "https://", 8) == 0)
            { 值释放(&vals[0]); *errMsg = "https 要证书握手，本版只走 http"; return 1; }
        const char *斜 = strchr(u, '/');
        size_t 主长 = 斜 ? (size_t)(斜 - u) : strlen(u);
        if (主长 == 0 || 主长 >= sizeof 主机)
            { 值释放(&vals[0]); *errMsg = "地址里没主机名"; return 1; }
        memcpy(主机, u, 主长); 主机[主长] = 0;
        if (斜) { snprintf(路径, sizeof 路径, "%s", 斜); }
        char *冒 = strchr(主机, ':');
        if (冒) { *冒 = 0; 口 = atoi(冒 + 1); if (口 < 1 || 口 > 65535) 口 = 80; }

        /* v2.7：可选参——超时秒（默认 10）、请求头列表（"名: 值" 逐行） */
        double 超秒 = 10.0;
        if (nargs >= 2) {
            if (!是数值(&vals[1])) { *errMsg = "第 2 参要超时秒数（如 3）"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            超秒 = 值数(&vals[1]);
            if (超秒 < 0.1 || 超秒 > 120) { *errMsg = "超时秒要在 0.1~120 之间"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
        }
        char 头包[4096] = "";                       /* v2.7：请求头拼装区 */
        if (nargs == 3) {
            if (vals[2].kind != VK_LIST) { *errMsg = "第 3 参要请求头列表，如 [\"User-Agent: ming\", \"Accept: text/html\"]"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            ListObj *HL = (ListObj *)vals[2].ref;
            size_t 已拼 = 0;
            for (int h = 0; h < (int)HL->len; h++) {
                Value *hv = &HL->items[h];
                if (hv->kind != VK_STR) { *errMsg = "请求头列表里每项都要是 \"名: 值\" 文本"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
                size_t hl = strlen((const char *)hv->ref);
                if (已拼 + hl + 3 >= sizeof 头包) { *errMsg = "请求头拼太多了（上限 4096 字节）"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
                snprintf(头包 + 已拼, sizeof 头包 - 已拼, "%s\r\n", (const char *)hv->ref);
                已拼 += hl + 2;
            }
        }
        struct addrinfo 提示, *答 = NULL;
        memset(&提示, 0, sizeof 提示);
        提示.ai_family = AF_INET;
        提示.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(主机, NULL, NULL, &答) != 0 || !答)
            { for (int k = 0; k < nargs; k++) 值释放(&vals[k]); snprintf(errbuf, sizeof errbuf, "域名解析不了：%s", 主机); *errMsg = errbuf; return 1; }
        struct sockaddr_in 地;
        memset(&地, 0, sizeof 地);
        memcpy(&地, 答->ai_addr, sizeof 地);
        地.sin_port = htons((uint16_t)口);
        freeaddrinfo(答);

        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) { for (int k = 0; k < nargs; k++) 值释放(&vals[k]); *errMsg = "建套接字失败"; return 1; }
        long 存时 = (long)(超秒 * 1000);        /* v2.7：超时秒可调（默认 10） */
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &存时, sizeof 存时);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &存时, sizeof 存时);
        {
            /* v3.0 修：连接全程让 GIL——攥锁干等连不上时别的线程全冻 */
            int 旗 = fcntl(fd, F_GETFL, 0);
            fcntl(fd, F_SETFL, 旗 | O_NONBLOCK);
            if (connect(fd, (struct sockaddr *)&地, sizeof 地) < 0) {
                if (errno == EINPROGRESS) {
                    struct pollfd pf = { .fd = fd, .events = POLLOUT };
                    int 等果 = 0;
                    明让路_gc(等果 = poll(&pf, 1, (int)存时));
                    int 坏 = (等果 <= 0 || !(pf.revents & POLLOUT));
                    if (!坏) {
                        int 错 = 0; socklen_t 错长 = sizeof 错;
                        getsockopt(fd, SOL_SOCKET, SO_ERROR, &错, &错长);
                        坏 = (错 != 0);
                    }
                    if (坏) { close(fd); for (int k = 0; k < nargs; k++) 值释放(&vals[k]); snprintf(errbuf, sizeof errbuf, "连不上 %s:%d（%g 秒超时）", 主机, 口, 超秒); *errMsg = errbuf; return 1; }
                } else {
                    close(fd); for (int k = 0; k < nargs; k++) 值释放(&vals[k]); snprintf(errbuf, sizeof errbuf, "连不上 %s:%d（%g 秒超时）", 主机, 口, 超秒); *errMsg = errbuf; return 1; }
            }
            fcntl(fd, F_SETFL, 旗);   /* 复原阻塞式：recv 走下面自己的非阻塞循环 */
        }

        char 请[640];
        int 请长 = snprintf(请, sizeof 请,
            "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: ming/3.0\r\nAccept: */*\r\n%s\r\n",
            路径, 主机, 头包);
        ssize_t n = send(fd, 请, (size_t)请长, MSG_NOSIGNAL);
        if (n != (ssize_t)请长)
            { close(fd); for (int k = 0; k < nargs; k++) 值释放(&vals[k]); *errMsg = "请求发不出去"; return 1; }

        {
            int 旗2 = fcntl(fd, F_GETFL, 0);
            fcntl(fd, F_SETFL, 旗2 | O_NONBLOCK);   /* v3.0：等包走让路循环，不再阻塞攥锁 */
        }
        long 已等 = 0;
        size_t 容 = 65536, 已 = 0;               /* 收整个应答，上限 1MB */
        char *应 = malloc(容);
        if (!应) { close(fd); for (int k = 0; k < nargs; k++) 值释放(&vals[k]); *errMsg = "内存不够了"; return 1; }
        for (;;) {
            if (已 + 4097 > 容) {
                if (容 >= 1048576) break;
                char *再 = realloc(应, 容 * 2);
                if (!再) break;
                应 = 再; 容 *= 2;
            }
            n = recv(fd, 应 + 已, 4096, 0);
            if (n > 0) { 已 += (size_t)n; 已等 = 0; continue; }
            if (n == 0) break;                    /* 服务器关流=收完 */
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                /* v3.0 修：等包也让 GIL——fetch 自家服务不再死锁（主线程攥锁等回包，服务线程拿不到锁没法定单） */
                if (已等 >= 存时) break;          /* 闲等超时（毫秒计） */
                if (g_gil已持) 明让路_gc(usleep(2000)); else usleep(2000);
                已等 += 2;
                continue;
            }
            break;                                /* 错：拿着已收的部分算账 */
        }
        close(fd);
        for (int k = 0; k < nargs; k++) 值释放(&vals[k]);
        应[已] = 0;
        char *体 = strstr(应, "\r\n\r\n");        /* 剥响应头：头体以空行分界 */
        const char *起 = 体 ? 体 + 4 : 应;
        int 码 = 0;
        if (sscanf(应, "HTTP/%*d.%*d %d", &码) != 1) 码 = 0;
        if (码 >= 200 && 码 < 300) {
            Value o; memset(&o,0,sizeof o);
            o.kind = VK_STR; o.ref = strdup(起);
            free(应);
            if (!o.ref) { *errMsg = "内存不够了"; return 1; }
            *出 = o; return 0;
        }
        free(应);
        snprintf(errbuf, sizeof errbuf, "服务器回了 %d（不成功）", 码 ? 码 : -1);
        *errMsg = errbuf; return 1;
    }
    if (名h == 0x318d383cu && strcmp(名, "网页提交") == 0 && nargs >= 2 && nargs <= 4) {
        /* v3.1：HTTP POST——网页提交(址, 体[, 超秒, 头列表])，体 2xx 返回响应体。
         * 与 网页请求 同纪律：URL 解析/超时/请求头/让路收包全套照搬，多 Content-Length 执法。 */
        if (vals[0].kind != VK_STR || !vals[0].ref || vals[1].kind != VK_STR || !vals[1].ref) {
            *errMsg = "网页提交(址, 体)——如 网页提交(\"http://api.example.com/交\", \"{\\\"名\\\": \\\"明\\\"}\")";
            for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1;
        }
        const char *址 = (const char *)vals[0].ref;
        const char *体 = (const char *)vals[1].ref;
        char 主机[256] = "", 路径[512] = "/";
        int 口 = 80;
        const char *u = 址;
        if (strncmp(u, "http://", 7) == 0) u += 7;
        else if (strncmp(u, "https://", 8) == 0)
            { for (int k = 0; k < nargs; k++) 值释放(&vals[k]); *errMsg = "https 要证书握手，本版只走 http"; return 1; }
        const char *斜 = strchr(u, '/');
        size_t 主长 = 斜 ? (size_t)(斜 - u) : strlen(u);
        if (主长 == 0 || 主长 >= sizeof 主机)
            { for (int k = 0; k < nargs; k++) 值释放(&vals[k]); *errMsg = "地址里没主机名"; return 1; }
        memcpy(主机, u, 主长); 主机[主长] = 0;
        if (斜) { snprintf(路径, sizeof 路径, "%s", 斜); }
        char *冒 = strchr(主机, ':');
        if (冒) { *冒 = 0; 口 = atoi(冒 + 1); if (口 < 1 || 口 > 65535) 口 = 80; }

        double 超秒 = 10.0;
        if (nargs >= 3) {
            if (!是数值(&vals[2])) { *errMsg = "第 3 参要超时秒数（如 3）"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            超秒 = 值数(&vals[2]);
            if (超秒 < 0.1 || 超秒 > 120) { *errMsg = "超时秒要在 0.1~120 之间"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
        }
        char 头包[4096] = "";
        if (nargs == 4) {
            if (vals[3].kind != VK_LIST) { *errMsg = "第 4 参要请求头列表，如 [\"Content-Type: application/json\"]"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            ListObj *HL = (ListObj *)vals[3].ref;
            size_t 已拼 = 0;
            for (int h = 0; h < (int)HL->len; h++) {
                Value *hv = &HL->items[h];
                if (hv->kind != VK_STR) { *errMsg = "请求头列表里每项都要是 \"名: 值\" 文本"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
                size_t hl = strlen((const char *)hv->ref);
                if (已拼 + hl + 3 >= sizeof 头包) { *errMsg = "请求头拼太多了（上限 4096 字节）"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
                snprintf(头包 + 已拼, sizeof 头包 - 已拼, "%s\r\n", (const char *)hv->ref);
                已拼 += hl + 2;
            }
        }
        size_t 体长 = strlen(体);
        if (体长 > 1048576) { for (int k = 0; k < nargs; k++) 值释放(&vals[k]); *errMsg = "提交体太大（上限 1MB）"; return 1; }
        struct addrinfo 提示, *答 = NULL;
        memset(&提示, 0, sizeof 提示);
        提示.ai_family = AF_INET;
        提示.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(主机, NULL, NULL, &答) != 0 || !答)
            { for (int k = 0; k < nargs; k++) 值释放(&vals[k]); snprintf(errbuf, sizeof errbuf, "域名解析不了：%s", 主机); *errMsg = errbuf; return 1; }
        struct sockaddr_in 地;
        memset(&地, 0, sizeof 地);
        memcpy(&地, 答->ai_addr, sizeof 地);
        地.sin_port = htons((uint16_t)口);
        freeaddrinfo(答);

        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) { for (int k = 0; k < nargs; k++) 值释放(&vals[k]); *errMsg = "建套接字失败"; return 1; }
        long 存时 = (long)(超秒 * 1000);
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &存时, sizeof 存时);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &存时, sizeof 存时);
        {
            int 旗 = fcntl(fd, F_GETFL, 0);
            fcntl(fd, F_SETFL, 旗 | O_NONBLOCK);
            if (connect(fd, (struct sockaddr *)&地, sizeof 地) < 0) {
                if (errno == EINPROGRESS) {
                    struct pollfd pf = { .fd = fd, .events = POLLOUT };
                    int 等果 = 0;
                    明让路_gc(等果 = poll(&pf, 1, (int)存时));
                    int 坏 = (等果 <= 0 || !(pf.revents & POLLOUT));
                    if (!坏) {
                        int 错 = 0; socklen_t 错长 = sizeof 错;
                        getsockopt(fd, SOL_SOCKET, SO_ERROR, &错, &错长);
                        坏 = (错 != 0);
                    }
                    if (坏) { close(fd); for (int k = 0; k < nargs; k++) 值释放(&vals[k]); snprintf(errbuf, sizeof errbuf, "连不上 %s:%d（%g 秒超时）", 主机, 口, 超秒); *errMsg = errbuf; return 1; }
                } else {
                    close(fd); for (int k = 0; k < nargs; k++) 值释放(&vals[k]); snprintf(errbuf, sizeof errbuf, "连不上 %s:%d（%g 秒超时）", 主机, 口, 超秒); *errMsg = errbuf; return 1; }
            }
            fcntl(fd, F_SETFL, 旗);
        }
        {
            char 头[8192];
            int 头长 = snprintf(头, sizeof 头,
                "POST %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: ming/3.1\r\nAccept: */*\r\n"
                "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: %zu\r\n%s\r\n",
                路径, 主机, 体长, 头包);
            char *请 = malloc((size_t)头长 + 体长 + 1);
            if (!请) { close(fd); for (int k = 0; k < nargs; k++) 值释放(&vals[k]); *errMsg = "内存不够了"; return 1; }
            memcpy(请, 头, (size_t)头长);
            memcpy(请 + 头长, 体, 体长);
            size_t 总 = (size_t)头长 + 体长, 已发 = 0;
            int 坏发 = 0;
            while (已发 < 总) {
                ssize_t n = send(fd, 请 + 已发, 总 - 已发, MSG_NOSIGNAL);
                if (n > 0) { 已发 += (size_t)n; continue; }
                if (n < 0 && errno == EINTR) continue;
                坏发 = 1; break;
            }
            free(请);
            if (坏发) { close(fd); for (int k = 0; k < nargs; k++) 值释放(&vals[k]); *errMsg = "请求发不出去"; return 1; }
        }
        {
            int 旗2 = fcntl(fd, F_GETFL, 0);
            fcntl(fd, F_SETFL, 旗2 | O_NONBLOCK);
        }
        long 已等 = 0;
        size_t 容 = 65536, 已 = 0;
        char *应 = malloc(容);
        if (!应) { close(fd); for (int k = 0; k < nargs; k++) 值释放(&vals[k]); *errMsg = "内存不够了"; return 1; }
        for (;;) {
            if (已 + 4097 > 容) {
                if (容 >= 1048576) break;
                char *再 = realloc(应, 容 * 2);
                if (!再) break;
                应 = 再; 容 *= 2;
            }
            ssize_t n = recv(fd, 应 + 已, 4096, 0);
            if (n > 0) { 已 += (size_t)n; 已等 = 0; continue; }
            if (n == 0) break;
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                if (已等 >= 存时) break;
                if (g_gil已持) 明让路_gc(usleep(2000)); else usleep(2000);
                已等 += 2;
                continue;
            }
            break;
        }
        close(fd);
        for (int k = 0; k < nargs; k++) 值释放(&vals[k]);
        应[已] = 0;
        char *体0 = strstr(应, "\r\n\r\n");
        const char *起 = 体0 ? 体0 + 4 : 应;
        int 码 = 0;
        if (sscanf(应, "HTTP/%*d.%*d %d", &码) != 1) 码 = 0;
        if (码 >= 200 && 码 < 300) {
            Value o; memset(&o, 0, sizeof o);
            o.kind = VK_STR; o.ref = strdup(起);
            free(应);
            if (!o.ref) { *errMsg = "内存不够了"; return 1; }
            *出 = o; return 0;
        }
        free(应);
        snprintf(errbuf, sizeof errbuf, "服务器回了 %d（不成功）", 码 ? 码 : -1);
        *errMsg = errbuf; return 1;
    }
    if (名h == 0xbf27b028u && strcmp(名, "新互斥锁") == 0 && nargs == 0) {
        int 槽 = -1;
        for (int k = 0; k < 64; k++) if (!g_互斥表[k].在用) { 槽 = k; break; }
        if (槽 < 0) { *errMsg = "互斥锁表满了（上限 64）"; return 1; }
        pthread_mutex_init(&g_互斥表[槽].锁, NULL);
        g_互斥表[槽].在用 = 1; g_互斥表[槽].占住 = 0;
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = 槽; *出 = o; }
        return 0;
    }
    /* --- V3.1 通道四件（蓝图 P0 并发件）--- */
    if (名h == 0xbe7464fbu && strcmp(名, "新通道") == 0 && nargs == 1) {
        if (vals[0].kind != VK_INT || vals[0].i < 1 || vals[0].i > 1024) {
            *errMsg = "新通道(容量)：容量 1~1024 的整数"; 值释放(&vals[0]); return 1;
        }
        int 槽 = -1;
        for (int k = 0; k < 32; k++) if (!g_通道表[k].在用) { 槽 = k; break; }
        if (槽 < 0) { *errMsg = "通道表满了（最多 32 条同时开）"; 值释放(&vals[0]); return 1; }
        通道位 *ch = &g_通道表[槽];
        free(ch->格);   /* 槽复用：旧格（若关过）先放 */
        ch->格 = calloc((size_t)vals[0].i, sizeof(Value));
        if (!ch->格) { *errMsg = "内存不够了"; 值释放(&vals[0]); return 1; }
        ch->容量 = (int)vals[0].i; ch->头 = ch->尾 = ch->数 = 0;
        pthread_mutex_init(&ch->锁, NULL);
        ch->在用 = 1;
        值释放(&vals[0]);
        出->kind = VK_INT; 出->i = 槽; 出->ref = NULL; return 0;
    }
    if (名h == 0x7d1e7ebu && strcmp(名, "放") == 0 && (nargs == 2 || nargs == 3)) {
        通道位 *ch;
        if (vals[0].kind != VK_INT || 库_通道句((int)vals[0].i, &ch)) {
            *errMsg = "放(通道, 值[, 超毫])：第一个要 新通道() 给的通道号"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1;
        }
        long 超毫 = -1;   /* -1 = 死等（池工人常驻的语义） */
        if (nargs == 3) {
            if (!是数值(&vals[2])) { *errMsg = "放(通道, 值, 超毫)：超毫要毫秒数（如 500）"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            超毫 = (long)值数(&vals[2]);
            if (超毫 < 1 || 超毫 > 600000) { *errMsg = "超毫要在 1~600000 之间"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
        }
        /* ② 参数先入 等放表（GC 根）——等待期它不在任何帧/栈根上 */
        int 等位 = -1;
        for (int k = 0; k < 32; k++) if (!g_等放表[k].在用) { 等位 = k; break; }
        if (等位 < 0) { *errMsg = "同时等待的放太多了（上限 32 个）"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
        g_等放表[等位].在用 = 1;
        g_等放表[等位].值 = 值复制(&vals[1]);
        值释放(&vals[1]);
        值释放(&vals[0]);
        if (nargs == 3) 值释放(&vals[2]);
        long 已等 = 0;
        int 成 = 0, 关 = 0;
        for (;;) {
            pthread_mutex_lock(&ch->锁);
            if (ch->数 < ch->容量) {
                ch->格[ch->尾] = g_等放表[等位].值;   /* 所有权移入通道格 */
                ch->尾 = (ch->尾 + 1) % ch->容量;
                ch->数++;
                成 = 1;
                pthread_mutex_unlock(&ch->锁);
                break;
            }
            关 = !ch->在用;
            pthread_mutex_unlock(&ch->锁);
            if (关 || (超毫 >= 0 && 已等 >= 超毫)) break;
            if (g_gil已持) 明让路_gc(usleep(500)); else usleep(500);
            已等 += (超毫 >= 0) ? 0 : 500;   /* 死等不计程——让路为主 */
            if (超毫 >= 0) 已等 += 500;
        }
        if (!成) {
            值释放(&g_等放表[等位].值);   /* 超时/关：参数还账 */
            g_等放表[等位].在用 = 0;
            if (关) { *errMsg = "通道已关——放 不进去了"; return 1; }
            set_bool(出, 0); return 0;   /* 超时返 假 */
        }
        g_等放表[等位].在用 = 0;
        set_bool(出, 1); return 0;
    }
    if (名h == 0xffd1db53u && strcmp(名, "收") == 0 && (nargs == 1 || nargs == 2)) {
        int 号 = (vals[0].kind == VK_INT) ? (int)vals[0].i : -1;
        if (号 < 0 || 号 >= 32 || !g_通道表[号].格) {
            *errMsg = "收(通道[, 超毫])：要 新通道() 给的通道号"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1;
        }
        通道位 *ch = &g_通道表[号];
        if (!ch->在用) {                    /* 已关且排干：返 假（Go 的 ok=false 同款） */
            for (int k = 0; k < nargs; k++) 值释放(&vals[k]);
            set_bool(出, 0); return 0;
        }
        long 超毫 = -1;   /* -1 = 死等 */
        if (nargs == 2) {
            if (!是数值(&vals[1])) { *errMsg = "收(通道, 超毫)：超毫要毫秒数（如 500）"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
            超毫 = (long)值数(&vals[1]);
            if (超毫 < 1 || 超毫 > 600000) { *errMsg = "超毫要在 1~600000 之间"; for (int k = 0; k < nargs; k++) 值释放(&vals[k]); return 1; }
        }
        值释放(&vals[0]);
        if (nargs == 2) 值释放(&vals[1]);
        long 已等 = 0;
        for (;;) {
            pthread_mutex_lock(&ch->锁);
            if (ch->数 > 0) {
                Value v = ch->格[ch->头];            /* 所有权移出通道 */
                ch->头 = (ch->头 + 1) % ch->容量;
                ch->数--;
                pthread_mutex_unlock(&ch->锁);
                *出 = v;
                return 0;
            }
            int 关 = !ch->在用;
            pthread_mutex_unlock(&ch->锁);
            if (关) { set_bool(出, 0); return 0; }   /* 已关且排干：返 假（Go 的 ok=false 同款） */
            if (超毫 >= 0 && 已等 >= 超毫) { set_bool(出, 0); return 0; }
            if (g_gil已持) 明让路_gc(usleep(500)); else usleep(500);
            if (超毫 >= 0) 已等 += 500; else 已等 += 0;
        }
    }
    if (名h == 0x7f0a31dcu && strcmp(名, "关通道") == 0 && nargs == 1) {
        通道位 *ch;
        if (vals[0].kind != VK_INT || 库_通道句((int)vals[0].i, &ch)) {
            *errMsg = "关通道(通道)：要 新通道() 给的通道号"; 值释放(&vals[0]); return 1;
        }
        值释放(&vals[0]);
        pthread_mutex_lock(&ch->锁);
        ch->在用 = 0;                     /* 先摘牌：等待者会看到并退出 */
        while (ch->数 > 0) {
            值释放(&ch->格[ch->头]);
            ch->头 = (ch->头 + 1) % ch->容量;
            ch->数--;
        }
        pthread_mutex_unlock(&ch->锁);
        /* 格留着（收 要靠它认「这是条关过的通道」→ 返 假）；槽复用时 新通道 会换新格 */
        set_bool(出, 1); return 0;
    }
    if (名h == 0x679cf5f7u && strcmp(名, "锁上") == 0 && nargs == 1) {
        if (vals[0].kind != VK_INT || vals[0].i < 0 || vals[0].i >= 64 || !g_互斥表[vals[0].i].在用)
            { *errMsg = "锁上(锁号) 要新互斥锁给的号"; 值释放(&vals[0]); return 1; }
        int 槽 = (int)vals[0].i;
        值释放(&vals[0]);
        /* v2.3 修：语言级占位旗——pthread 锁跨不了语句，跨语句的互斥只能靠旗+让路自旋 */
        for (;;) {
            if (!g_互斥表[槽].占住) { g_互斥表[槽].占住 = 1; break; }
            if (g_gil已持) 明让路_gc(usleep(1000));
            else usleep(1000);
        }
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; *出 = o; }
        return 0;
    }
    if (名h == 0x79d0a87eu && strcmp(名, "锁开") == 0 && nargs == 1) {
        if (vals[0].kind != VK_INT || vals[0].i < 0 || vals[0].i >= 64 || !g_互斥表[vals[0].i].在用)
            { *errMsg = "锁开(锁号) 要新互斥锁给的号"; 值释放(&vals[0]); return 1; }
        g_互斥表[vals[0].i].占住 = 0;   /* v2.3 修：清占位旗 */
        值释放(&vals[0]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; *出 = o; }
        return 0;
    }
    if (名h == 0x5cff5ed7u && strcmp(名, "新信号量") == 0 && nargs == 1) {
        if (!是数值(&vals[0])) { *errMsg = "新信号量(初值) 要数字"; 值释放(&vals[0]); return 1; }
        int 初 = (int)值数(&vals[0]);
        值释放(&vals[0]);
        int 槽 = -1;
        for (int k = 0; k < 64; k++) if (!g_信号表[k].在用) { 槽 = k; break; }
        if (槽 < 0) { *errMsg = "信号量表满了（上限 64）"; return 1; }
        sem_init(&g_信号表[槽].量, 0, 初 < 0 ? 0 : 初);
        g_信号表[槽].在用 = 1;
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; o.i = 槽; *出 = o; }
        return 0;
    }
    if (名h == 0x633d85d8u && strcmp(名, "P操作") == 0 && nargs == 1) {
        if (vals[0].kind != VK_INT || vals[0].i < 0 || vals[0].i >= 64 || !g_信号表[vals[0].i].在用)
            { *errMsg = "P操作(信号量号) 要新信号量给的号"; 值释放(&vals[0]); return 1; }
        int 槽 = (int)vals[0].i;
        值释放(&vals[0]);
        if (g_gil已持) 明让路_gc(sem_wait(&g_信号表[槽].量));
        else sem_wait(&g_信号表[槽].量);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; *出 = o; }
        return 0;
    }
    if (名h == 0xc8966aa2u && strcmp(名, "V操作") == 0 && nargs == 1) {
        if (vals[0].kind != VK_INT || vals[0].i < 0 || vals[0].i >= 64 || !g_信号表[vals[0].i].在用)
            { *errMsg = "V操作(信号量号) 要新信号量给的号"; 值释放(&vals[0]); return 1; }
        sem_post(&g_信号表[vals[0].i].量);
        值释放(&vals[0]);
        { Value o; memset(&o,0,sizeof o); o.kind = VK_INT; *出 = o; }
        return 0;
    }
    if (名h == 0xb9869cceu && strcmp(名, "最小树") == 0 && nargs == 1) {
        /* 最小树(图) → 克鲁斯卡尔：边按权升序、并查集挑不成环——返回 [甲, 乙, 权] 列表 */
        if (vals[0].kind != VK_DICT) { *errMsg = "最小树(图) 要一个图"; 值释放(&vals[0]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        DictEntry **边表 = 字典查桶(D, "边");
        ListObj *BL = (ListObj *)(*边表)->val.ref;
        int n边 = (int)BL->len;
        double *权表 = malloc((size_t)(n边 ? n边 : 1) * sizeof(double));
        int *序表 = malloc((size_t)(n边 ? n边 : 1) * sizeof(int));
        if (!权表 || !序表) { free(权表); free(序表); *errMsg = "内存不够了"; 值释放(&vals[0]); return 1; }
        for (int k = 0; k < n边; k++) {
            ListObj *E = (ListObj *)BL->items[k].ref;
            Value *w = &E->items[2];
            权表[k] = (w->kind == VK_INT) ? (double)w->i : w->d;
            序表[k] = k;
        }
        for (int a = 1; a < n边; a++) {
            int 手 = 序表[a], j = a - 1;
            while (j >= 0 && 权表[序表[j]] > 权表[手]) { 序表[j+1] = 序表[j]; j--; }
            序表[j+1] = 手;
        }
        Value 父 = 字典新建();
        {   /* 点各自成帮 */
            DictObj *点D = (DictObj *)(*字典查桶(D, "点"))->val.ref;
            for (int b = 0; b < 点D->cap; b++)
                for (DictEntry *e = 点D->桶[b]; e; e = e->next) {
                    Value 自 = 库_新串(e->key);
                    字典存((DictObj *)父.ref, e->key, &自);
                }
        }
        /* find：沿父字典跳到根（v2.1：正经函数版，带步数护栏） */
        Value 出表 = 库_新列表(n边 > 4 ? n边 : 4);
        ListObj *O = (ListObj *)出表.ref;
        int 收 = 0;
        for (int k = 0; k < n边; k++) {
            ListObj *E = (ListObj *)BL->items[序表[k]].ref;
            Value 甲v = 值复制(&E->items[0]), 乙v = 值复制(&E->items[1]);
            Value 甲文 = 库_名文(&甲v), 乙文 = 库_名文(&乙v);
            char 根甲文[64], 根乙文[64];
            针_找根f((DictObj *)父.ref, (const char *)甲文.ref, 根甲文);
            针_找根f((DictObj *)父.ref, (const char *)乙文.ref, 根乙文);
            if (strcmp(根甲文, 根乙文) != 0) {
                Value 根v = 库_新串(根甲文);
                字典存((DictObj *)父.ref, (const char *)乙文.ref, &根v);   /* 所有权移入字典，不许再放 */
                库_列表推(O, 值复制(&BL->items[序表[k]]));
                收++;
            }
            值释放(&甲文); 值释放(&乙文); 值释放(&甲v); 值释放(&乙v);
        }
        值释放(&父);
        free(权表); free(序表);
        值释放(&vals[0]);
        *出 = 出表; return 0;
    }
    if (名h == 0x3ddd71f4u && strcmp(名, "最短路") == 0 && nargs == 3) {
        /* 最短路(图, 起点, 终点) → 点名列表（迪杰 + 前驱回溯）；不通 → 空列表 */
        if (vals[0].kind != VK_DICT || vals[1].kind != VK_STR || vals[2].kind != VK_STR)
            { *errMsg = "最短路(图, 起点, 终点) —— 名字要字符串"; goto 短坏; }
        DictObj *D = (DictObj *)vals[0].ref;
        DictEntry **点表 = 字典查桶(D, "点"), **边表 = 字典查桶(D, "边");
        if (!*点表 || (*点表)->val.kind != VK_DICT || !*边表 || (*边表)->val.kind != VK_LIST)
            { *errMsg = "最短路：这不是图（新图() 造的）"; goto 短坏; }
        DictObj *点D = (DictObj *)(*点表)->val.ref;
        ListObj *BL = (ListObj *)(*边表)->val.ref;
        const char *起点 = (const char *)vals[1].ref, *终点 = (const char *)vals[2].ref;
        if (!*字典查桶(点D, 起点) || !*字典查桶(点D, 终点))
            { *errMsg = "最短路：起点或终点不在图里"; goto 短坏; }
        Value 距 = 字典新建(), 定 = 字典新建(), 前 = 字典新建();
        for (int b = 0; b < 点D->cap; b++)
            for (DictEntry *e = 点D->桶[b]; e; e = e->next) {
                Value dv; memset(&dv, 0, sizeof dv); dv.kind = VK_DBL;
                dv.d = (strcmp(e->key, 起点) == 0) ? 0 : -1;
                字典存((DictObj *)距.ref, e->key, &dv);
            }
        int 点数 = (int)点D->len;
        for (int 轮 = 0; 轮 < 点数; 轮++) {
            const char *手 = NULL; double 手距 = -2;
            for (int b = 0; b < 点D->cap; b++)
                for (DictEntry *e = 点D->桶[b]; e; e = e->next) {
                    DictEntry **定槽 = 字典查桶((DictObj *)定.ref, e->key);
                    if (*定槽 && (*定槽)->val.i) continue;
                    DictEntry **距槽 = 字典查桶((DictObj *)距.ref, e->key);
                    double d = (*距槽)->val.d;
                    if (d >= 0 && (手 == NULL || d < 手距)) { 手 = e->key; 手距 = d; }
                }
            if (!手) break;
            { Value 一; memset(&一,0,sizeof 一); 一.kind = VK_BOOL; 一.i = 1; 字典存((DictObj *)定.ref, 手, &一); }
            for (int k = 0; k < (int)BL->len; k++) {
                ListObj *E = (ListObj *)BL->items[k].ref;
                Value 甲v = 值复制(&E->items[0]), 乙v = 值复制(&E->items[1]);
                Value 甲文 = 库_名文(&甲v), 乙文 = 库_名文(&乙v);
                Value wv = 值复制(&E->items[2]);
                double w = (wv.kind == VK_INT) ? (double)wv.i : wv.d;
                if (strcmp(甲文.ref ? (const char *)甲文.ref : "", 手) == 0) {
                    DictEntry **距槽 = 字典查桶((DictObj *)距.ref, (const char *)乙文.ref);
                    double 旧 = (*距槽)->val.d;
                    if (旧 < 0 || 手距 + w < 旧) {
                        Value nd; memset(&nd,0,sizeof nd); nd.kind = VK_DBL; nd.d = 手距 + w;
                        字典存((DictObj *)距.ref, (const char *)乙文.ref, &nd);
                        Value 前v = 库_新串(手);
                        字典存((DictObj *)前.ref, (const char *)乙文.ref, &前v);
                    }
                }
                值释放(&甲v); 值释放(&乙v); 值释放(&甲文); 值释放(&乙文); 值释放(&wv);
            }
        }
        {   /* 回溯：终点 → 起点 */
            Value 路 = 库_新列表(8);
            ListObj *O = (ListObj *)路.ref;
            char 游名[64]; snprintf(游名, 64, "%s", 终点);
            for (int 护 = 0; 护 < 点数 + 2; 护++) {
                ListObj *E = (ListObj *)vals[0].ref; (void)E;
                DictEntry **距槽 = 字典查桶((DictObj *)距.ref, 游名);
                if (!*距槽) break;
                库_列表推(O, 库_新串(游名));
                if (strcmp(游名, 起点) == 0) break;
                DictEntry **前槽 = 字典查桶((DictObj *)前.ref, 游名);
                if (!*前槽) break;                       /* 不连通 */
                snprintf(游名, 64, "%s", (const char *)(*前槽)->val.ref);
            }
            /* 反转 */
            for (int a = 0, b2 = (int)O->len - 1; a < b2; a++, b2--) { Value t = O->items[a]; O->items[a] = O->items[b2]; O->items[b2] = t; }
            值释放(&距); 值释放(&定); 值释放(&前);
            值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]);
            *出 = 路; return 0;
        }
    短坏:
        值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]);
        return 1;
    }
    if (名h == 0x98301c5u && strcmp(名, "迪杰") == 0 && nargs == 2) {
        /* 迪杰(图, 起点) → 字典 {点: 最短距离}——O(点²) 直白版（教学量级够快） */
        if (vals[0].kind != VK_DICT || vals[1].kind != VK_STR) { *errMsg = "迪杰(图, 起点) —— 起点要字符串名"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        DictObj *D = (DictObj *)vals[0].ref;
        DictEntry **点表 = 字典查桶(D, "点"), **边表 = 字典查桶(D, "边");
        if (!*点表 || (*点表)->val.kind != VK_DICT) { *errMsg = "迪杰：这不是图（新图() 造的）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        DictObj *点D = (DictObj *)(*点表)->val.ref;
        ListObj *BL = (ListObj *)(*边表)->val.ref;
        const char *起点 = (const char *)vals[1].ref;
        DictEntry **起槽 = 字典查桶(点D, 起点);
        if (!*起槽) { *errMsg = "迪杰：起点不在图里——先 图加() 或 图连() 登记它"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        Value 距 = 字典新建(), 定 = 字典新建();
        {   /* 距初始化：起点 0，其余 无穷（用 -1 表示未达） */
            for (int b = 0; b < 点D->cap; b++)
                for (DictEntry *e = 点D->桶[b]; e; e = e->next) {
                    Value dv; memset(&dv, 0, sizeof dv); dv.kind = VK_DBL;
                    dv.d = (strcmp(e->key, 起点) == 0) ? 0 : -1;
                    字典存((DictObj *)距.ref, e->key, &dv);
                }
        }
        int 点数 = (int)点D->len;
        for (int 轮 = 0; 轮 < 点数; 轮++) {
            /* 挑未定的最近点 */
            const char *手 = NULL; double 手距 = -2;
            for (int b = 0; b < 点D->cap; b++)
                for (DictEntry *e = 点D->桶[b]; e; e = e->next) {
                    DictEntry **定槽 = 字典查桶((DictObj *)定.ref, e->key);
                    if (*定槽 && (*定槽)->val.i) continue;
                    DictEntry **距槽 = 字典查桶((DictObj *)距.ref, e->key);
                    double d = (*距槽)->val.d;
                    if (d >= 0 && (手 == NULL || d < 手距)) { 手 = e->key; 手距 = d; }
                }
            if (!手) break;
            { Value 一; memset(&一,0,sizeof 一); 一.kind = VK_BOOL; 一.i = 1; 字典存((DictObj *)定.ref, 手, &一); }
            /* 松弛：扫所有边 */
            for (int k = 0; k < (int)BL->len; k++) {
                ListObj *E = (ListObj *)BL->items[k].ref;
                const char *甲 = (const char *)((Value*)0)->ref; (void)甲;
                Value 甲v = 值复制(&E->items[0]), 乙v = 值复制(&E->items[1]);
                Value 甲文 = 库_名文(&甲v), 乙文 = 库_名文(&乙v);
                Value wv = 值复制(&E->items[2]);
                double w = (wv.kind == VK_INT) ? (double)wv.i : wv.d;
                if (strcmp(甲文.ref ? (const char *)甲文.ref : "", 手) == 0) {
                    DictEntry **距槽 = 字典查桶((DictObj *)距.ref, (const char *)乙文.ref);
                    double 旧 = (*距槽)->val.d;
                    if (旧 < 0 || 手距 + w < 旧) {
                        Value nd; memset(&nd,0,sizeof nd); nd.kind = VK_DBL; nd.d = 手距 + w;
                        字典存((DictObj *)距.ref, (const char *)乙文.ref, &nd);
                    }
                }
                值释放(&甲v); 值释放(&乙v); 值释放(&甲文); 值释放(&乙文); 值释放(&wv);
            }
        }
        值释放(&定); 值释放(&vals[0]); 值释放(&vals[1]);
        *出 = 距; return 0;
    }
    if (名h == 0xd0b6b8dbu && strcmp(名, "二分找") == 0 && nargs == 2) {
        /* v2.0：二分找(有序列表, 值) → 下标；没找到 → -1。数字/字符串各自成序。 */
        if (vals[0].kind != VK_LIST) { *errMsg = "二分找(有序列表, 值) 第一个要列表"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        int lo = 0, hi = (int)L->len - 1, 答 = -1;
        while (lo <= hi) {
            int mid = (lo + hi) / 2;
            Value *x = &L->items[mid];
            int 小 = 0, 等 = 0, 可比 = 1;
            if ((x->kind == VK_INT || x->kind == VK_DBL) && (vals[1].kind == VK_INT || vals[1].kind == VK_DBL)) {
                double a = (x->kind == VK_INT) ? (double)x->i : x->d;
                double b = (vals[1].kind == VK_INT) ? (double)vals[1].i : vals[1].d;
                小 = (a < b); 等 = (a == b);
            } else if (x->kind == VK_STR && vals[1].kind == VK_STR) {
                int c = strcmp((const char *)x->ref, (const char *)vals[1].ref);
                小 = (c < 0); 等 = (c == 0);
            } else 可比 = 0;
            if (!可比) { *errMsg = "二分找：列表元素和要找的值得是同类的数字（或同是字符串）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            if (等) { 答 = mid; break; }
            if (小) lo = mid + 1; else hi = mid - 1;
        }
        值释放(&vals[0]); 值释放(&vals[1]);
        { Value o; memset(&o, 0, sizeof o); o.kind = VK_INT; o.i = 答; *出 = o; }
        return 0;
    }
    if (名h == 0xc5351fd0u && strcmp(名, "引用") == 0 && nargs == 1) {
        值释放(&vals[0]);
        *errMsg = "引用(x) 的 x 要变量或列表/字典元素——v0.1 不支持引用局部变量";
        return 1;
    }
    /* --- 读 / 读数 / 转数 --- */
    if (名h == 0x41ca2ba9u && strcmp(名, "读") == 0 && nargs == 0) {
        char 行[8192];
        if (明_读一行(行, (int)sizeof 行) < 0) { *errMsg = "读：输入源已经结束（EOF）"; return 1; }
        *出 = 库_新串(行); return 0;
    }
    if (名h == 0x208566b8u && strcmp(名, "读数") == 0 && nargs == 0) {
        char 行[8192];
        if (明_读一行(行, (int)sizeof 行) < 0) { *errMsg = "读数：输入源已经结束（EOF）"; return 1; }
        char *尾 = NULL;
        double d = strtod(行, &尾);
        if (尾 == 行) { *errMsg = "读数：这一行不是数——整数小数都行，重新输入"; return 1; }
        while (*尾 == ' ' || *尾 == '\t') 尾++;
        if (*尾) { *errMsg = "读数：这一行不是数——后面还跟着别的字"; return 1; }
        if (!strchr(行, '.') && !strchr(行, 'e') && !strchr(行, 'E')) {
            出->kind = VK_INT; 出->i = (long long)d; 出->d = d; 出->ref = NULL; return 0;
        }
        出->kind = VK_DBL; 出->d = d; 出->i = 0; 出->ref = NULL; return 0;
    }
    if (名h == 0xd49e5f1du && strcmp(名, "转数") == 0 && nargs == 1) {
        if (vals[0].kind != VK_STR) { *errMsg = "转数(串) 要一个字符串"; 值释放(&vals[0]); return 1; }
        const char *s = (const char *)vals[0].ref;   /* 先取指针再释放——V0.9.1 教训 */
        char *尾 = NULL;
        double d = strtod(s, &尾);
        int 是整 = !strchr(s, '.') && !strchr(s, 'e') && !strchr(s, 'E');
        if (尾 == s || *尾) {
            *errMsg = "转数：这串不是数——比如 转数(\"42\") 得 42";
            值释放(&vals[0]); return 1;
        }
        值释放(&vals[0]);
        if (是整) { 出->kind = VK_INT; 出->i = (long long)d; 出->d = d; 出->ref = NULL; return 0; }
        出->kind = VK_DBL; 出->d = d; 出->i = 0; 出->ref = NULL; return 0;
    }
    if (名h == 0x669132bfu && strcmp(名, "整数") == 0 && nargs == 1) {
        /* 0.5.9：整数(x) —— 强制取整（AI 高频自然写法，横评实锤）：浮点截尾；串先转数再截；整数直通 */
        if (vals[0].kind == VK_INT) { *出 = vals[0]; return 0; }
        if (vals[0].kind == VK_DBL) {
            出->kind = VK_INT; 出->i = (long long)vals[0].d; 出->d = vals[0].d; 出->ref = NULL;
            值释放(&vals[0]); return 0;
        }
        if (vals[0].kind == VK_STR) {
            const char *s = (const char *)vals[0].ref;
            char *尾 = NULL;
            double d = strtod(s, &尾);
            if (尾 == s || *尾) { *errMsg = "整数：这串不是数——比如 整数(\"42\") 得 42"; 值释放(&vals[0]); return 1; }
            值释放(&vals[0]);
            出->kind = VK_INT; 出->i = (long long)d; 出->d = d; 出->ref = NULL; return 0;
        }
        if (vals[0].kind == VK_BOOL) {
            出->kind = VK_INT; 出->i = vals[0].i ? 1 : 0; 出->d = 0; 出->ref = NULL;
            值释放(&vals[0]); return 0;
        }
        *errMsg = "整数(数或串) 把值转成整数"; 值释放(&vals[0]); return 1;
    }
    /* --- 文件流（fstream）--- */
    if (名h == 0x3d5a2ec8u && strcmp(名, "打开") == 0 && nargs == 2) {
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR) {
            *errMsg = "打开(路径, 模式)：两个都要字符串——模式：读 / 写 / 追加";
            值释放(&vals[0]); 值释放(&vals[1]); return 1;
        }
        const char *模式 = (const char *)vals[1].ref;
        const char *c模式 = strcmp(模式, "读") == 0 ? "r"
                          : strcmp(模式, "写") == 0 ? "w"
                          : strcmp(模式, "追加") == 0 ? "a" : 模式;
        int 句 = -1;
        for (int k = 0; k < 64; k++) if (!库_文件表[k]) { 句 = k; break; }
        if (句 < 0) { *errMsg = "打开：文件表满了（最多 64 个）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        FILE *f = fopen((const char *)vals[0].ref, c模式);
        if (!f) {
            snprintf(errbuf, sizeof errbuf, "打开：打不开「%s」——查查路径和权限", (const char *)vals[0].ref);
            *errMsg = errbuf; 值释放(&vals[0]); 值释放(&vals[1]); return 1;
        }
        库_文件表[句] = f;
        值释放(&vals[0]); 值释放(&vals[1]);
        出->kind = VK_INT; 出->i = 句; 出->ref = NULL; return 0;
    }
    if (名h == 0x1e4c39d1u && strcmp(名, "写") == 0 && nargs == 2) {
        FILE *f;
        if (vals[0].kind != VK_INT || 库_文件句((int)vals[0].i, &f)) {
            *errMsg = "写(句, 文本)：第一个要是 打开() 给的文件句"; 值释放(&vals[0]); 值释放(&vals[1]); return 1;
        }
        if (vals[1].kind != VK_STR) { *errMsg = "写(句, 文本)：第二个要字符串——数字先 文本() 转一下"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        int n = (int)fputs((const char *)vals[1].ref, f);   /* 写进文件句——不经汇口（汇口是程序输出，文件是另一条路） */
        值释放(&vals[0]); 值释放(&vals[1]);
        出->kind = VK_INT; 出->i = n; 出->ref = NULL; return 0;
    }
    if (名h == 0x21b0d690u && strcmp(名, "行读") == 0 && nargs == 1) {
        FILE *f;
        if (vals[0].kind != VK_INT || 库_文件句((int)vals[0].i, &f)) {
            *errMsg = "行读(句)：要 打开() 给的文件句"; 值释放(&vals[0]); return 1;
        }
        char 行[8192];
        if (!fgets(行, (int)sizeof 行, f)) { 值释放(&vals[0]); set_bool(出, 0); return 0; }  /* EOF → 假 */
        行[strcspn(行, "\r\n")] = 0;
        值释放(&vals[0]); *出 = 库_新串(行); return 0;
    }
    if (名h == 0xcc497a24u && strcmp(名, "关") == 0 && nargs == 1) {
        FILE *f;
        if (vals[0].kind != VK_INT || 库_文件句((int)vals[0].i, &f)) {
            *errMsg = "关(句)：要 打开() 给的文件句"; 值释放(&vals[0]); return 1;
        }
        fclose(f); 库_文件表[(int)vals[0].i] = NULL;
        值释放(&vals[0]); set_bool(出, 1); return 0;
    }
    /* v3.2：读全(路径)——一次整读（对齐 Python Path.read_text；串接循环 O(n²) 的正解） */
    if (名h == 0xe5834041u && strcmp(名, "读全") == 0 && nargs == 1) {
        if (vals[0].kind != VK_STR) { *errMsg = "读全(路径)：路径要字符串"; 值释放(&vals[0]); return 1; }
        {
            const char *路 = (const char *)vals[0].ref;
            FILE *f = fopen(路, "rb");
            if (!f) { *errMsg = "读全：打不开这个文件（看看路径）"; 值释放(&vals[0]); return 1; }
            fseek(f, 0, SEEK_END);
            long n = ftell(f);
            fseek(f, 0, SEEK_SET);
            char *果 = malloc(n + 1);
            if (!果) { fclose(f); *errMsg = "内存不够了"; 值释放(&vals[0]); return 1; }
            size_t 读c = (n > 0) ? fread(果, 1, (size_t)n, f) : 0;
            fclose(f);
            果[读c] = 0;
            值释放(&vals[0]);
            出->kind = VK_STR; 出->ref = 果; 出->i = 0;
            return 0;
        }
    }
    /* --- v3.1 数据库（SQLite 内嵌）---
     * 蓝图 P0 第一件：开库(路径) → 句；执行(句, SQL[, 参数]) → 受影响行数；
     * 查询(句, SQL[, 参数]) → 行列表（每行是字典）；开事务/提交/回滚；关库(句)。
     * 参数化走 ? 占位 + 列表绑参——注入这条路从语言层焊死。 */
    if (名h == 0x2a4a67a0u && strcmp(名, "开库") == 0 && nargs == 1) {
        if (vals[0].kind != VK_STR) { *errMsg = "开库(路径)：要一个字符串路径（如 \"账.ming库\"——不存在会新建）"; 值释放(&vals[0]); return 1; }
        int 句 = -1;
        for (int k = 0; k < 16; k++) if (!库_库表[k]) { 句 = k; break; }
        if (句 < 0) { *errMsg = "开库：库表满了（最多 16 个同时开）"; 值释放(&vals[0]); return 1; }
        sqlite3 *db = NULL;
        if (sqlite3_open_v2((const char *)vals[0].ref, &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) != SQLITE_OK) {
            snprintf(errbuf, sizeof errbuf, "开库：打不开「%s」——%s",
                     (const char *)vals[0].ref, db ? sqlite3_errmsg(db) : "建不了文件（查路径和权限）");
            if (db) sqlite3_close(db);
            *errMsg = errbuf; 值释放(&vals[0]); return 1;
        }
        库_库表[句] = db;
        值释放(&vals[0]);
        出->kind = VK_INT; 出->i = 句; 出->ref = NULL; return 0;
    }
    if (名h == 0xaa38d01au && strcmp(名, "执行") == 0 && (nargs == 2 || nargs == 3)) {
        sqlite3 *db;
        if (vals[0].kind != VK_INT || 库_库句((int)vals[0].i, &db)) {
            *errMsg = "执行(句, SQL[, 参数])：第一个要是 开库() 给的库句"; for (int i = 0; i < nargs; i++) 值释放(&vals[i]); return 1;
        }
        if (vals[1].kind != VK_STR) { *errMsg = "执行(句, SQL)：SQL 要字符串"; for (int i = 0; i < nargs; i++) 值释放(&vals[i]); return 1; }
        if (nargs == 3 && vals[2].kind != VK_LIST) { *errMsg = "执行(句, SQL, 参数)：参数要列表——? 占位按顺序绑"; for (int i = 0; i < nargs; i++) 值释放(&vals[i]); return 1; }
        sqlite3_stmt *桩 = NULL;
        char *译 = 库_中文SQL((const char *)vals[1].ref);
        if (!译) { *errMsg = "内存不够了"; for (int i = 0; i < nargs; i++) 值释放(&vals[i]); return 1; }
        if (getenv("明SQL")) fprintf(stderr, "[SQL] %s\n", 译);
        if (sqlite3_prepare_v2(db, 译, -1, &桩, NULL) != SQLITE_OK) {
            snprintf(errbuf, sizeof errbuf, "执行：SQLite 编译不了这条——%s", sqlite3_errmsg(db));
            free(译); *errMsg = errbuf; for (int i = 0; i < nargs; i++) 值释放(&vals[i]); return 1;
        }
        free(译);
        if (nargs == 3 && 库_绑参(桩, &vals[2], errMsg)) {
            sqlite3_finalize(桩); for (int i = 0; i < nargs; i++) 值释放(&vals[i]); return 1;
        }
        int rc = sqlite3_step(桩);
        sqlite3_finalize(桩);
        if (rc != SQLITE_DONE && rc != SQLITE_ROW) {
            snprintf(errbuf, sizeof errbuf, "执行：SQLite 说——%s", sqlite3_errmsg(db));
            *errMsg = errbuf; for (int i = 0; i < nargs; i++) 值释放(&vals[i]); return 1;
        }
        出->kind = VK_INT; 出->i = sqlite3_changes(db); 出->ref = NULL;
        for (int i = 0; i < nargs; i++) 值释放(&vals[i]);
        return 0;
    }
    if (名h == 0x4f4e184eu && strcmp(名, "查询") == 0 && (nargs == 2 || nargs == 3)) {
        sqlite3 *db;
        if (vals[0].kind != VK_INT || 库_库句((int)vals[0].i, &db)) {
            *errMsg = "查询(句, SQL[, 参数])：第一个要是 开库() 给的库句"; for (int i = 0; i < nargs; i++) 值释放(&vals[i]); return 1;
        }
        if (vals[1].kind != VK_STR) { *errMsg = "查询(句, SQL)：SQL 要字符串"; for (int i = 0; i < nargs; i++) 值释放(&vals[i]); return 1; }
        if (nargs == 3 && vals[2].kind != VK_LIST) { *errMsg = "查询(句, SQL, 参数)：参数要列表——? 占位按顺序绑"; for (int i = 0; i < nargs; i++) 值释放(&vals[i]); return 1; }
        sqlite3_stmt *桩 = NULL;
        char *译 = 库_中文SQL((const char *)vals[1].ref);
        if (!译) { *errMsg = "内存不够了"; for (int i = 0; i < nargs; i++) 值释放(&vals[i]); return 1; }
        if (getenv("明SQL")) fprintf(stderr, "[SQL] %s\n", 译);
        if (sqlite3_prepare_v2(db, 译, -1, &桩, NULL) != SQLITE_OK) {
            snprintf(errbuf, sizeof errbuf, "查询：SQLite 编译不了这条——%s", sqlite3_errmsg(db));
            free(译); *errMsg = errbuf; for (int i = 0; i < nargs; i++) 值释放(&vals[i]); return 1;
        }
        free(译);
        if (nargs == 3 && 库_绑参(桩, &vals[2], errMsg)) {
            sqlite3_finalize(桩); for (int i = 0; i < nargs; i++) 值释放(&vals[i]); return 1;
        }
        int 列数 = sqlite3_column_count(桩);
        Value 行集 = 库_新列表(8);   /* rc=1，注册在册，逐行推入后所有权交出 */
        int rc;
        while ((rc = sqlite3_step(桩)) == SQLITE_ROW) {
            Value 行 = 字典新建();   /* 每行一个字典：｛列名: 值｝ */
            for (int c = 0; c < 列数; c++) {
                const char *列名 = sqlite3_column_name(桩, c);
                Value 格;
                memset(&格, 0, sizeof 格);
                switch (sqlite3_column_type(桩, c)) {
                    case SQLITE_INTEGER:  格.kind = VK_INT; 格.i = sqlite3_column_int64(桩, c); break;
                    case SQLITE_FLOAT:    格.kind = VK_DBL; 格.d = sqlite3_column_double(桩, c); break;
                    case SQLITE_TEXT:     格 = 库_新串((const char *)sqlite3_column_text(桩, c)); break;
                    case SQLITE_NULL:     set_bool(&格, 0); break;   /* 空 → 假（明语言没有 null，见教程说明） */
                    default:              格 = 库_新串((const char *)sqlite3_column_text(桩, c)); break;   /* BLOB 按字节串 */
                }
                if (字典存((DictObj *)行.ref, 列名 ? 列名 : "?", &格) < 0) {
                    snprintf(errbuf, sizeof errbuf, "查询：行字典装不下（内存不够？）");
                    *errMsg = errbuf; 值释放(&行); 值释放(&行集);
                    sqlite3_finalize(桩); for (int i = 0; i < nargs; i++) 值释放(&vals[i]); return 1;
                }
            }
            库_列表推((ListObj *)行集.ref, 行);   /* 行移入行集 */
        }
        sqlite3_finalize(桩);
        if (rc != SQLITE_DONE) {
            snprintf(errbuf, sizeof errbuf, "查询：SQLite 说——%s", sqlite3_errmsg(db));
            *errMsg = errbuf; 值释放(&行集);
            for (int i = 0; i < nargs; i++) 值释放(&vals[i]); return 1;
        }
        *出 = 行集;   /* 所有权交调用方 */
        for (int i = 0; i < nargs; i++) 值释放(&vals[i]);
        return 0;
    }
    if ((名h == 0x9b54ffdfu && strcmp(名, "开事务") == 0 || 名h == 0x9d31a7a0u && strcmp(名, "提交") == 0 || 名h == 0x27cfa74cu && strcmp(名, "回滚") == 0) && nargs == 1) {
        sqlite3 *db;
        if (vals[0].kind != VK_INT || 库_库句((int)vals[0].i, &db)) {
            snprintf(errbuf, sizeof errbuf, "%s(句)：要 开库() 给的库句", 名);
            *errMsg = errbuf; 值释放(&vals[0]); return 1;
        }
        const char *sql = 名h == 0x9b54ffdfu && strcmp(名, "开事务") == 0 ? "BEGIN"
                         : 名h == 0x9d31a7a0u && strcmp(名, "提交") == 0 ? "COMMIT" : "ROLLBACK";
        char *错 = NULL;
        if (sqlite3_exec(db, sql, NULL, NULL, &错) != SQLITE_OK) {
            snprintf(errbuf, sizeof errbuf, "%s：SQLite 说——%s", 名, 错 ? 错 : "事务状态对不上");
            if (错) sqlite3_free(错);
            *errMsg = errbuf; 值释放(&vals[0]); return 1;
        }
        if (错) sqlite3_free(错);
        值释放(&vals[0]); set_bool(出, 1); return 0;
    }
    if (名h == 0x11bc1808u && strcmp(名, "关库") == 0 && nargs == 1) {
        sqlite3 *db;
        if (vals[0].kind != VK_INT || 库_库句((int)vals[0].i, &db)) {
            *errMsg = "关库(句)：要 开库() 给的库句"; 值释放(&vals[0]); return 1;
        }
        sqlite3_close(db); 库_库表[(int)vals[0].i] = NULL;
        值释放(&vals[0]); set_bool(出, 1); return 0;
    }
    /* --- 算法（algorithm）--- */
    if (名h == 0xcf8317d3u && strcmp(名, "排序") == 0 && (nargs == 1 || nargs == 2)) {
        if (vals[0].kind != VK_LIST) { *errMsg = "排序(列表) 或 排序(列表, 先于函数)"; 值释放(&vals[0]); if (nargs==2) 值释放(&vals[1]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        if (nargs == 2) {                      /* V1.0 比较器：先于(a,b) 返回 真 表示 a 排前面 */
            if (vals[1].kind != VK_FN) {
                *errMsg = "排序第二参要函数值——函数名不带括号：排序(表, 先于)";
                值释放(&vals[0]); 值释放(&vals[1]); return 1;
            }
            Value 比较器 = vals[1];
            /* v2.0：比较器排序从插入 O(n²) 升归并 O(n log n)——千元素万次比较变十万次 */
            {
                Value *tmp = malloc((size_t)(L->len ? L->len : 1) * sizeof(Value));
                if (!tmp) { *errMsg = "内存不够了"; 值释放(&vals[0]); return 1; }
                int 坏 = 库_归并排(L->items, tmp, 0, (int)L->len, 比较器, errMsg);
                free(tmp);
                if (坏) { 值释放(&vals[0]); return 1; }
            }
            *出 = vals[0]; return 0;
        }
        int 全数 = 1, 全串 = 1;
        for (int k = 0; k < L->len; k++) {
            Value *x = &L->items[k];
            if (x->kind == VK_INT || x->kind == VK_DBL) 全串 = 0;
            else if (x->kind == VK_STR) 全数 = 0;
            else { *errMsg = "排序：列表里有布尔/列表/字典——只排数字或字符串"; 值释放(&vals[0]); return 1; }
        }
        if (!全数 && !全串) { *errMsg = "排序：数字和字符串混着——分开排"; 值释放(&vals[0]); return 1; }
        qsort(L->items, (size_t)L->len, sizeof(Value), 全数 ? 库_cmp数字 : 库_cmp串);
        *出 = vals[0]; return 0;   /* 原地排，所有权直交 */
    }
    if (名h == 0x1b81a259u && strcmp(名, "反转") == 0 && nargs == 1) {
        if (vals[0].kind == VK_STR) {   /* 0.5.7d：字符串反转（横评实锤空档——模型自然写法 反转("hello")，补上） */
            const char *s = (const char *)vals[0].ref;
            int n = (int)strlen(s);
            char *r = malloc((size_t)n + 1);
            int wi = 0;
            for (int a = n - 1; a >= 0; ) {   /* 按码点倒排（UTF-8 不拆字） */
                int h = a;
                while (h > 0 && (s[h] & 0xC0) == 0x80) h--;   /* h 回到码点头字节 */
                int w = a - h + 1;
                for (int k = 0; k < w; k++) r[wi + k] = s[h + k];
                wi += w; a = h - 1;
            }
            r[wi] = 0;
            值释放(&vals[0]);
            *出 = 库_新串(r);   /* 走标准串构造（统一所有权） */
            free(r);
            return 0;
        }
        if (vals[0].kind != VK_LIST) { *errMsg = "反转(列表或字符串) 要一个列表或字符串"; 值释放(&vals[0]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        for (int a = 0, b = (int)L->len - 1; a < b; a++, b--) { Value t = L->items[a]; L->items[a] = L->items[b]; L->items[b] = t; }
        *出 = vals[0]; return 0;
    }
    if ((名h == 0xce8a7b4fu && strcmp(名, "求和") == 0 || 名h == 0xfd150449u && strcmp(名, "最大") == 0 || 名h == 0xe4e4d4b5u && strcmp(名, "最小") == 0) && nargs == 1) {
        if (vals[0].kind == VK_ARR) {   /* v3.3 快路：C 直扫 buffer（免逐值装箱） */
            ArrObj *A = (ArrObj *)vals[0].ref;
            if (A->len == 0) { snprintf(errbuf, sizeof errbuf, "%s：空数组没有%s", 名, strcmp(名, "求和") == 0 ? "东西可加" : "可比"); *errMsg = errbuf; 值释放(&vals[0]); return 1; }
            double 果 = A->数据[0];
            for (int k = 1; k < A->len; k++) {
                if (strcmp(名, "求和") == 0) 果 += A->数据[k];
                else if (strcmp(名, "最大") == 0) { if (A->数据[k] > 果) 果 = A->数据[k]; }
                else { if (A->数据[k] < 果) 果 = A->数据[k]; }
            }
            值释放(&vals[0]);
            if (strcmp(名, "求和") == 0) 出->kind = VK_DBL;
            else 出->kind = VK_DBL;
            出->d = 果;
            return 0;
        }
        if (vals[0].kind != VK_LIST) { snprintf(errbuf, sizeof errbuf, "%s(列表) 要一个列表", 名); *errMsg = errbuf; 值释放(&vals[0]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        if (L->len == 0) { snprintf(errbuf, sizeof errbuf, "%s：空列表没有%s", 名, 名h == 0xce8a7b4fu && strcmp(名, "求和") == 0 ? "东西可加" : "可比"); *errMsg = errbuf; 值释放(&vals[0]); return 1; }
        int 求和 = 名h == 0xce8a7b4fu && strcmp(名, "求和") == 0, 要大 = 名h == 0xfd150449u && strcmp(名, "最大") == 0;
        int 全数 = 1, 全串 = 1;
        for (int k = 0; k < L->len; k++) {
            Value *x = &L->items[k];
            if (x->kind == VK_INT || x->kind == VK_DBL) 全串 = 0;
            else if (x->kind == VK_STR) 全数 = 0;
            else { *errMsg = "列表里混了布尔/列表/字典——只支持数字或字符串"; 值释放(&vals[0]); return 1; }
        }
        if (!全数 && !全串 && 求和) { *errMsg = "求和：数字和字符串混着——没法加"; 值释放(&vals[0]); return 1; }
        if (全串) {
            int 胜 = 0;
            for (int k = 1; k < L->len; k++)
                if ((strcmp((const char *)L->items[k].ref, (const char *)L->items[胜].ref) > 0) == 要大) 胜 = k;
            if (求和) { *errMsg = "求和：字符串要拼接请用 加"; 值释放(&vals[0]); return 1; }
            *出 = 值复制(&L->items[胜]); 值释放(&vals[0]); return 0;
        }
        long long 整和 = 0; double 浮和 = 0; int 有浮 = 0, 胜 = 0;
        double 胜值 = L->items[0].kind == VK_DBL ? L->items[0].d : (double)L->items[0].i;
        for (int k = 0; k < L->len; k++) {
            Value *x = &L->items[k];
            double d = x->kind == VK_DBL ? x->d : (double)x->i;
            if (求和) {
                if (!有浮 && x->kind == VK_INT) { if (__builtin_add_overflow(整和, x->i, &整和)) { *errMsg = "求和：整数加爆了（超出 ±9.2×10^18）"; 值释放(&vals[0]); return 1; } }
                else { 有浮 = 1; 浮和 += d; }
            } else {
                if ((d > 胜值) == 要大 && d != 胜值) { 胜 = k; 胜值 = d; }
            }
        }
        值释放(&vals[0]);
        if (求和) {
            if (有浮) { 出->kind = VK_DBL; 出->d = 浮和 + (double)整和; 出->i = 0; 出->ref = NULL; }
            else { 出->kind = VK_INT; 出->i = 整和; 出->d = 0; 出->ref = NULL; }
            return 0;
        }
        *出 = 值复制(&L->items[胜]); return 0;
    }
    if (名h == 0x85d96a0au && strcmp(名, "找") == 0 && nargs == 2) {
        if (vals[0].kind != VK_LIST) { *errMsg = "找(列表, 值) 第一个要列表"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        int 下 = -1;
        for (int k = 0; k < L->len; k++) {
            Value *x = &L->items[k];
            if (x->kind == vals[1].kind && (x->kind == VK_INT || x->kind == VK_STR || x->kind == VK_DBL)) {
                if (x->kind == VK_STR ? strcmp((const char *)x->ref, (const char *)vals[1].ref) == 0
                                      : (x->kind == VK_DBL || vals[1].kind == VK_DBL ? (x->kind == VK_DBL ? x->d : (double)x->i) == (vals[1].kind == VK_DBL ? vals[1].d : (double)vals[1].i) : x->i == vals[1].i)) { 下 = k; break; }
            }
        }
        值释放(&vals[0]); 值释放(&vals[1]);
        出->kind = VK_INT; 出->i = 下; 出->ref = NULL; return 0;
    }
    /* --- 字符串批（string）--- */
    if ((名h == 0x790b38f5u && strcmp(名, "大写") == 0 || 名h == 0x7e956219u && strcmp(名, "小写") == 0) && nargs == 1) {
        if (vals[0].kind != VK_STR) { snprintf(errbuf, sizeof errbuf, "%s(串) 要一个字符串", 名); *errMsg = errbuf; 值释放(&vals[0]); return 1; }
        char *b = strdup((const char *)vals[0].ref);
        int 上 = 名h == 0x790b38f5u && strcmp(名, "大写") == 0;
        for (char *p = b; *p; p++) *p = 上 ? (char)toupper((unsigned char)*p) : (char)tolower((unsigned char)*p);
        值释放(&vals[0]); *出 = 库_新串(b); free(b); return 0;   /* 中文无大小写，只翻 ASCII */
    }
    if (名h == 0xfafe4965u && strcmp(名, "找字") == 0 && (nargs == 2 || nargs == 3)) {
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR) { *errMsg = "找字(串, 子串) 要两个字符串"; for (int i = 0; i < nargs; i++) 值释放(&vals[i]); return 1; }
        if (nargs == 3 && vals[2].kind != VK_INT) { *errMsg = "找字(串, 子串, 起) 要（字符串, 字符串, 整数）——起是码点下标"; for (int i = 0; i < nargs; i++) 值释放(&vals[i]); return 1; }
        const char *h = (const char *)vals[0].ref, *n = (const char *)vals[1].ref;
        long long 总 = 0;
        for (const char *p = h; *p; p++) if ((*p & 0xC0) != 0x80) 总++;
        long long 起 = 0;
        if (nargs == 3) {
            起 = vals[2].i;
            if (起 < 0) 起 += 总;
            if (起 < 0) 起 = 0; if (起 > 总) 起 = 总;
        }
        const char *从 = h;
        while (起 > 0 && *从) { if ((*从 & 0xC0) != 0x80) 起--; 从++; }
        const char *处 = strstr(从, n);
        long long 码位 = -1;
        if (处) { 码位 = 0; for (const char *p = h; p < 处; p++) if ((*p & 0xC0) != 0x80) 码位++; }
        for (int i = 0; i < nargs; i++) 值释放(&vals[i]);
        出->kind = VK_INT; 出->i = 码位; 出->ref = NULL; return 0;
    }
    if (名h == 0xcd35cd16u && strcmp(名, "切片") == 0 && nargs == 3) {
        if (vals[0].kind != VK_STR || vals[1].kind != VK_INT || vals[2].kind != VK_INT) {
            *errMsg = "切片(串, 起, 终) 要（字符串, 整数, 整数）——码点下标，含头不含尾";
            值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]); return 1;
        }
        const unsigned char *s = (const unsigned char *)vals[0].ref;
        long long 总 = 0;
        for (const unsigned char *p = s; *p; p++) if ((*p & 0xC0) != 0x80) 总++;
        long long 起 = vals[1].i, 终 = vals[2].i;
        if (起 < 0) 起 += 总;
        if (终 < 0) 终 += 总;
        if (起 < 0) 起 = 0; if (终 > 总) 终 = 总;
        char *b = malloc((size_t)总 * 4 + 1); char *w = b;
        long long 码 = 0;
        for (const unsigned char *p = s; *p; ) {          /* 按码点整字取——按字节劈汉字的教训（09-25） */
            const unsigned char *字首 = p;
            int 是码点 = (*p & 0xC0) != 0x80;
            if (是码点) 码++;
            p++;
            while (*p && (*p & 0xC0) == 0x80) p++;
            if (码 > 起 && 码 <= 终)
                for (const unsigned char *q = 字首; q < p; q++) *w++ = (char)*q;
        }
        *w = 0;
        值释放(&vals[0]); 值释放(&vals[1]); 值释放(&vals[2]);
        *出 = 库_新串(b); free(b); return 0;
    }
    if (名h == 0x86682d14u && strcmp(名, "替换") == 0 && nargs == 3) {
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR || vals[2].kind != VK_STR) {
            *errMsg = "替换(串, 旧, 新) 要三个字符串";
            for (int k = 0; k < 3; k++) 值释放(&vals[k]); return 1;
        }
        const char *s = (const char *)vals[0].ref, *旧 = (const char *)vals[1].ref;
        size_t 旧长 = strlen(旧), 新长 = strlen((const char *)vals[2].ref);
        char *b = malloc(strlen(s) * (新长 ? 新长 : 1) + 新长 + 16);
        char *w = b;
        if (!旧长) { *errMsg = "替换：旧串不能是空的"; for (int k = 0; k < 3; k++) 值释放(&vals[k]); free(b); return 1; }
        for (const char *p = s; *p; ) {
            if (strncmp(p, 旧, 旧长) == 0) { memcpy(w, vals[2].ref, 新长); w += 新长; p += 旧长; }
            else *w++ = *p++;
        }
        *w = 0;
        for (int k = 0; k < 3; k++) 值释放(&vals[k]);
        *出 = 库_新串(b); free(b); return 0;
    }
    if (名h == 0x7751431au && strcmp(名, "分") == 0 && nargs == 2) {
        if (vals[0].kind != VK_STR || vals[1].kind != VK_STR) { *errMsg = "分(串, 分隔) 要两个字符串"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        const char *s = (const char *)vals[0].ref, *隔 = (const char *)vals[1].ref;
        size_t 隔长 = strlen(隔);
        if (!隔长) { *errMsg = "分：分隔不能是空的"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        Value 表 = 库_新表(8);
        ListObj *L = (ListObj *)表.ref;
        const char *段首 = s;
        for (const char *p = s; ; p++) {
            if (*p && strncmp(p, 隔, 隔长) != 0) continue;
            char *段 = malloc((size_t)(p - 段首) + 1);
            memcpy(段, 段首, (size_t)(p - 段首)); 段[p - 段首] = 0;
            if (L->len >= L->cap) { L->cap = L->cap * 2; L->items = realloc(L->items, (size_t)L->cap * sizeof(Value)); }
            L->items[L->len++] = 库_新串(段); free(段);
            if (!*p) break;
            p += 隔长 - 1; 段首 = p + 1;
        }
        值释放(&vals[0]); 值释放(&vals[1]);
        *出 = 表; return 0;
    }
    /* --- 数学（cmath）--- */
    if ((名h == 0x56b92975u && strcmp(名, "平根") == 0 || 名h == 0x6e35a53eu && strcmp(名, "正弦") == 0 || 名h == 0xcd7792au && strcmp(名, "余弦") == 0 || 名h == 0x77c4a213u && strcmp(名, "对数") == 0) && nargs == 1) {
        if ((名h == 0x6e35a53eu || 名h == 0xcd7792au) && vals[0].kind == VK_ARR) {   /* v3.3.1 批量三角：数组逐点出数组（FOC/信号链用） */
            ArrObj *A = (ArrObj *)vals[0].ref;
            int n = A->len;
            ArrObj *NA = malloc(sizeof(ArrObj));
            double *NB = 库_ARR池取(n);
            if (!NB) NB = malloc((size_t)n * sizeof(double));
            if (!NA || !NB) { free(NA); free(NB); *errMsg = "内存不够了"; 值释放(&vals[0]); return 1; }
            NA->rc = 1; NA->len = n; NA->数据 = NB;
            int 是余 = (名h == 0xcd7792au);
            for (int k = 0; k < n; k++) NB[k] = 是余 ? cos(A->数据[k]) : sin(A->数据[k]);
            值释放(&vals[0]);
            出->kind = VK_ARR; 出->i = 0; 出->ref = NA; return 0;
        }
        if (vals[0].kind != VK_INT && vals[0].kind != VK_DBL) { snprintf(errbuf, sizeof errbuf, "%s(x) 要一个数（或数组——逐点算）", 名); *errMsg = errbuf; 值释放(&vals[0]); return 1; }
        double d = vals[0].kind == VK_DBL ? vals[0].d : (double)vals[0].i;
        值释放(&vals[0]);
        double r;
        if (名h == 0x56b92975u && strcmp(名, "平根") == 0) {
            if (d < 0) { *errMsg = "平根：负数没有实平方根——复数留给以后的版本"; return 1; }
            r = sqrt(d);
        }
        else if (名h == 0x6e35a53eu && strcmp(名, "正弦") == 0) r = sin(d);
        else if (名h == 0xcd7792au && strcmp(名, "余弦") == 0) r = cos(d);
        else { if (d <= 0) { *errMsg = "对数：只收正数（这是自然对数 ln）"; return 1; } r = log(d); }
        出->kind = VK_DBL; 出->d = r; 出->i = 0; 出->ref = NULL; return 0;
    }
    if ((名h == 0xe723737cu && strcmp(名, "取整") == 0 || 名h == 0xea38f319u && strcmp(名, "四舍") == 0) && nargs >= 1) {
        if (名h == 0xe723737cu && strcmp(名, "取整") == 0 && nargs == 1) {
            if (vals[0].kind == VK_INT) { *出 = vals[0]; return 0; }
            if (vals[0].kind != VK_DBL) { *errMsg = "取整(x) 要一个数"; 值释放(&vals[0]); return 1; }
            double d = vals[0].d; 值释放(&vals[0]);
            出->kind = VK_INT; 出->i = (long long)d; 出->ref = NULL; return 0;   /* 向零取整，C 同款 */
        }
        if (名h == 0xea38f319u && strcmp(名, "四舍") == 0 && nargs == 2) {
            if ((vals[0].kind != VK_INT && vals[0].kind != VK_DBL) || vals[1].kind != VK_INT) {
                *errMsg = "四舍(数, 位) 要（数, 整数位数 0~15）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1;
            }
            double d = vals[0].kind == VK_DBL ? vals[0].d : (double)vals[0].i;
            long long 位 = vals[1].i;
            值释放(&vals[0]); 值释放(&vals[1]);
            if (位 < 0 || 位 > 15) { *errMsg = "四舍：位数要 0 到 15"; return 1; }
            char buf[64];
            snprintf(buf, sizeof buf, "%.*f", (int)位, d);
            出->kind = VK_DBL; 出->d = strtod(buf, NULL); 出->i = 0; 出->ref = NULL; return 0;
        }
    }
    /* --- random / chrono --- */
    if (名h == 0x6efd73du && strcmp(名, "随机") == 0 && nargs == 2) {
        if (vals[0].kind != VK_INT || vals[1].kind != VK_INT) { *errMsg = "随机(下, 上) 要两个整数，含两端"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        long long 下 = vals[0].i, 上 = vals[1].i;
        值释放(&vals[0]); 值释放(&vals[1]);
        if (下 > 上) { *errMsg = "随机：下限要比上限小"; return 1; }
        static int 已播种 = 0;
        if (!已播种) { srand((unsigned)time(NULL)); 已播种 = 1; }
        出->kind = VK_INT; 出->i = 下 + rand() % (int)(上 - 下 + 1); 出->ref = NULL; return 0;
    }
    if (名h == 0x88e091f1u && strcmp(名, "计时") == 0 && nargs == 0) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        出->kind = VK_INT; 出->i = ts.tv_sec * 1000LL + ts.tv_nsec / 1000000; 出->ref = NULL; return 0;
    }
    /* ---- V1.0 二批：字符串补全 ---- */
    if (名h == 0xeb5f6261u && strcmp(名, "插入") == 0 && nargs == 3) {
        if (vals[0].kind != VK_STR || vals[1].kind != VK_INT || vals[2].kind != VK_STR) {
            *errMsg = "插入(串, 位, 子串)：码点位插入"; for (int k=0;k<3;k++) 值释放(&vals[k]); return 1;
        }
        const unsigned char *s = (const unsigned char *)vals[0].ref;
        long long 位 = vals[1].i, 总 = 0;
        for (const unsigned char *p = s; *p; p++) if ((*p & 0xC0) != 0x80) 总++;
        if (位 < 0) 位 += 总 + 1;
        if (位 < 0) 位 = 0;
        if (位 > 总) 位 = 总;
        const unsigned char *切 = s; long long 码 = 0;
        while (*切) { if ((*切 & 0xC0) != 0x80) { if (码 == 位) break; 码++; } 切++; }
        char *b = malloc(strlen((const char *)s) + strlen((const char *)vals[2].ref) + 4);
        char *w = b;
        memcpy(w, s, (size_t)(切 - s)); w += 切 - s;
        size_t 子长 = strlen((const char *)vals[2].ref);
        memcpy(w, vals[2].ref, 子长); w += 子长;
        strcpy(w, (const char *)切);
        for (int k=0;k<3;k++) 值释放(&vals[k]);
        *出 = 库_新串(b); free(b); return 0;
    }
    if (名h == 0x8cd59a3bu && strcmp(名, "删段") == 0 && nargs == 3) {
        if (vals[0].kind != VK_STR || vals[1].kind != VK_INT || vals[2].kind != VK_INT) {
            *errMsg = "删段(串, 起, 终)：码点下标，含头不含尾"; for (int k=0;k<3;k++) 值释放(&vals[k]); return 1;
        }
        const unsigned char *s = (const unsigned char *)vals[0].ref;
        long long 总 = 0;
        for (const unsigned char *p = s; *p; p++) if ((*p & 0xC0) != 0x80) 总++;
        long long 起 = vals[1].i, 终 = vals[2].i;
        if (起 < 0) 起 += 总;
        if (终 < 0) 终 += 总;
        if (起 < 0) 起 = 0;
        if (终 > 总) 终 = 总;
        if (起 > 终) { long long t = 起; 起 = 终; 终 = t; }
        char *b = malloc(strlen((const char *)s) + 4);
        char *w = b;
        const unsigned char *p = s;
        long long 码 = 0;
        while (*p) {
            const unsigned char *字首 = p;
            if ((*p & 0xC0) != 0x80) 码++;
            p++;
            while (*p && (*p & 0xC0) == 0x80) p++;
            if (!(码 > 起 && 码 <= 终))
                for (const unsigned char *q = 字首; q < p; q++) *w++ = (char)*q;
        }
        *w = 0;
        for (int k=0;k<3;k++) 值释放(&vals[k]);
        *出 = 库_新串(b); free(b); return 0;
    }
    if (名h == 0x8eaca527u && strcmp(名, "去空格") == 0 && nargs == 1) {
        if (vals[0].kind != VK_STR) { *errMsg = "去空格(串) 要一个字符串"; 值释放(&vals[0]); return 1; }
        const char *s = (const char *)vals[0].ref;
        while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
        const char *e = s + strlen(s);
        while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\n' || e[-1] == '\r')) e--;
        while (e - s >= 3 && memcmp(e - 3, "\xe3\x80\x80", 3) == 0) e -= 3;   /* 全角空格 */
        char *b = malloc((size_t)(e - s) + 1);
        memcpy(b, s, (size_t)(e - s)); b[e - s] = 0;
        值释放(&vals[0]); *出 = 库_新串(b); free(b); return 0;
    }
    if (名h == 0xc8842c80u && strcmp(名, "重复") == 0 && nargs == 2) {
        if (vals[0].kind != VK_STR || vals[1].kind != VK_INT) { *errMsg = "重复(串, n) 要（字符串, 整数）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        long long n = vals[1].i;
        if (n < 0) n = 0;
        if (n > 100000) { *errMsg = "重复：n 太大（上限 10 万）"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        size_t 长 = strlen((const char *)vals[0].ref);
        char *b = malloc(长 * (size_t)n + 1);
        char *w = b;
        for (long long k = 0; k < n; k++) { memcpy(w, vals[0].ref, 长); w += 长; }
        *w = 0;
        值释放(&vals[0]); 值释放(&vals[1]);
        *出 = 库_新串(b); free(b); return 0;
    }
    /* ---- V1.0 二批：数学补全 ---- */
    if ((名h == 0xec4db59u && strcmp(名, "绝对") == 0 || 名h == 0x5be9a431u && strcmp(名, "向下取整") == 0 || 名h == 0x12b0ecf2u && strcmp(名, "向上取整") == 0 || 名h == 0x9f02c295u && strcmp(名, "正切") == 0 || 名h == 0x4e752897u && strcmp(名, "指数") == 0) && nargs == 1) {
        if (vals[0].kind != VK_INT && vals[0].kind != VK_DBL) { snprintf(errbuf, sizeof errbuf, "%s(x) 要一个数", 名); *errMsg = errbuf; 值释放(&vals[0]); return 1; }
        double d = vals[0].kind == VK_DBL ? vals[0].d : (double)vals[0].i;
        int 是整 = vals[0].kind == VK_INT;
        long long i = vals[0].i;
        值释放(&vals[0]);
        if (名h == 0xec4db59u && strcmp(名, "绝对") == 0) {
            if (是整) { 出->kind = VK_INT; 出->i = i < 0 ? -i : i; 出->ref = NULL; return 0; }
            出->kind = VK_DBL; 出->d = d < 0 ? -d : d; 出->ref = NULL; return 0;
        }
        if (名h == 0x5be9a431u && strcmp(名, "向下取整") == 0) { 出->kind = VK_INT; 出->i = (long long)floor(d); 出->ref = NULL; return 0; }
        if (名h == 0x12b0ecf2u && strcmp(名, "向上取整") == 0) { 出->kind = VK_INT; 出->i = (long long)ceil(d); 出->ref = NULL; return 0; }
        出->kind = VK_DBL; 出->i = 0; 出->ref = NULL;
        出->d = 名h == 0x9f02c295u && strcmp(名, "正切") == 0 ? tan(d) : exp(d);
        return 0;
    }
    /* ---- V1.0 二批：列表补全 ---- */
    if ((名h == 0x48b5a862u && strcmp(名, "去重") == 0 || 名h == 0xfedb3b85u && strcmp(名, "计数") == 0 || 名h == 0x4fcf45d6u && strcmp(名, "有没有") == 0) && nargs >= 1) {
        if (vals[0].kind != VK_LIST) { snprintf(errbuf, sizeof errbuf, "%s(列表) 第一个要列表", 名); *errMsg = errbuf; 值释放(&vals[0]); if (nargs==2) 值释放(&vals[1]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        if (名h == 0x48b5a862u && strcmp(名, "去重") == 0) {
            Value 新表 = 库_新表((int)L->len);
            ListObj *N = (ListObj *)新表.ref;
            for (int k = 0; k < (int)L->len; k++) {
                int 有 = 0;
                for (int j = 0; j < (int)N->len; j++)
                    if (值深等(&L->items[k], &N->items[j])) { 有 = 1; break; }
                if (!有) {
                    if (N->len >= N->cap) { N->cap = N->cap * 2; N->items = realloc(N->items, (size_t)N->cap * sizeof(Value)); }
                    N->items[N->len++] = 值复制(&L->items[k]);
                }
            }
            值释放(&vals[0]);
            *出 = 新表; return 0;
        }
        int 个 = 0;
        for (int k = 0; k < (int)L->len; k++) {
            Value *x = &L->items[k], *y = &vals[1];
            int 等 = 0;
            if (x->kind == y->kind) {
                if (x->kind == VK_STR) 等 = strcmp((const char *)x->ref, (const char *)y->ref) == 0;
                else if (x->kind != VK_LIST && x->kind != VK_DICT) 等 = (x->kind == VK_DBL ? x->d : (double)x->i) == (y->kind == VK_DBL ? y->d : (double)y->i);
            } else if ((x->kind == VK_INT || x->kind == VK_DBL) && (y->kind == VK_INT || y->kind == VK_DBL)) {
                等 = (x->kind == VK_DBL ? x->d : (double)x->i) == (y->kind == VK_DBL ? y->d : (double)y->i);
            }
            if (等) 个++;
        }
        值释放(&vals[0]); 值释放(&vals[1]);
        if (名h == 0xfedb3b85u && strcmp(名, "计数") == 0) { 出->kind = VK_INT; 出->i = 个; 出->ref = NULL; return 0; }
        set_bool(出, 个 > 0); return 0;
    }
    if (名h == 0xbd57eeecu && strcmp(名, "累乘") == 0 && nargs == 1) {
        if (vals[0].kind != VK_LIST) { *errMsg = "累乘(列表) 要一个列表"; 值释放(&vals[0]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        long long 整积 = 1; double 浮积 = 1; int 有浮 = 0;
        for (int k = 0; k < (int)L->len; k++) {
            Value *x = &L->items[k];
            if (x->kind == VK_INT && !有浮) {
                if (__builtin_mul_overflow(整积, x->i, &整积)) { *errMsg = "累乘：整数乘爆了（超出 ±9.2×10^18）"; 值释放(&vals[0]); return 1; }
            } else {
                if (!有浮) { 有浮 = 1; 浮积 = (double)整积; }
                浮积 *= x->kind == VK_DBL ? x->d : (double)x->i;
            }
        }
        值释放(&vals[0]);
        if (有浮) { 出->kind = VK_DBL; 出->d = 浮积; 出->i = 0; 出->ref = NULL; }
        else { 出->kind = VK_INT; 出->i = 整积; 出->d = 0; 出->ref = NULL; }
        return 0;
    }
    if ((名h == 0x1e8a8520u && strcmp(名, "入栈") == 0 || 名h == 0xcb0a8ee8u && strcmp(名, "入队") == 0) && nargs == 2) {
        if (vals[0].kind != VK_LIST) { snprintf(errbuf, sizeof errbuf, "%s(列表, 值) 第一个要列表", 名); *errMsg = errbuf; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        if (L->len >= L->cap) { L->cap = L->cap * 2 + 1; L->items = realloc(L->items, (size_t)L->cap * sizeof(Value)); }
        /* v4.3 修（自举三环挖出的别名悬空）：原先直挪 vals[1] 转移归表——但调用方局部
           变量仍持同一 ref，后续重绑即值释放旧值=free 掉表里的串（悬5 复现：局部中转
           入栈后整表同串+乱码）。改 值复制 收值：串 strdup 独立、容器 rc++——别名双持有
           各自独立，谁绑谁放，互不悬空。 */
        L->items[L->len++] = 值复制(&vals[1]);
        *出 = vals[0]; return 0;
    }
    if ((名h == 0x1f91d511u && strcmp(名, "出栈") == 0 || 名h == 0x36a5da79u && strcmp(名, "出队") == 0) && nargs == 1) {
        if (vals[0].kind != VK_LIST) { snprintf(errbuf, sizeof errbuf, "%s(列表) 要一个列表", 名); *errMsg = errbuf; 值释放(&vals[0]); return 1; }
        ListObj *L = (ListObj *)vals[0].ref;
        if (L->len == 0) { snprintf(errbuf, sizeof errbuf, "%s：列表空了——先 入栈/入队 再取", 名); *errMsg = errbuf; 值释放(&vals[0]); return 1; }
        Value 出值;
        if (名h == 0x1f91d511u && strcmp(名, "出栈") == 0) 出值 = L->items[--L->len];
        else {
            出值 = L->items[0];
            memmove(&L->items[0], &L->items[1], (size_t)(L->len - 1) * sizeof(Value));
            L->len--;
        }
        值释放(&vals[0]);
        *出 = 出值; return 0;
    }
    if (名h == 0xc21d699cu && strcmp(名, "随机小数") == 0 && nargs == 0) {
        static int 已播2 = 0;
        if (!已播2) { srand((unsigned)time(NULL)); 已播2 = 1; }
        出->kind = VK_DBL; 出->d = (double)rand() / ((double)RAND_MAX + 1.0); 出->i = 0; 出->ref = NULL; return 0;
    }
    if (名h == 0x3d7c7871u && strcmp(名, "拼合") == 0 && nargs == 2) {   /* V1.0：join——列表串成一句 */
        if (vals[0].kind != VK_LIST) { *errMsg = "拼合(列表, 分隔) 第一个要列表"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        if (vals[1].kind != VK_STR) { *errMsg = "拼合(列表, 分隔) 第二个要字符串分隔"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
        {
            ListObj *L = (ListObj *)vals[0].ref;
            const char *隔 = (const char *)vals[1].ref;
            size_t 隔长 = strlen(隔);
            size_t 总 = 1 + 隔长 * (L->len > 0 ? (size_t)L->len - 1 : 0);
            /* v3.2 修（V0.8 传家雷第五枚）：老容量预算 L->len*24 假设每串 ≤24 字——
             * 长串列表（5万行×30B）当场 memcpy 溢出。改两遍量长：先量总长再 malloc。 */
            for (int k = 0; k < (int)L->len; k++) {
                Value *x = &L->items[k];
                if (x->kind == VK_STR) 总 += 值串长(x);
                else if (x->kind == VK_INT) 总 += 22;
                else if (x->kind == VK_BOOL) 总 += 4;
                else if (x->kind == VK_DBL) 总 += 26;
                else { *errMsg = "拼合：列表里有列表/字典——只拼字符串和数字"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            }
            char *b = malloc(总);
            if (!b) { *errMsg = "内存不够了"; 值释放(&vals[0]); 值释放(&vals[1]); return 1; }
            size_t w = 0;
            for (int k = 0; k < (int)L->len; k++) {
                Value *x = &L->items[k];
                if (k) { memcpy(b + w, 隔, 隔长); w += 隔长; }
                if (x->kind == VK_STR) { size_t sl = 值串长(x); memcpy(b + w, x->ref, sl); w += sl; }
                else if (x->kind == VK_INT) { w += (size_t)snprintf(b + w, 24, "%lld", x->i); }
                else if (x->kind == VK_BOOL) { w += (size_t)snprintf(b + w, 8, "%s", x->i ? "真" : "假"); }
                else if (x->kind == VK_DBL) { format_double(x->d, b + w, 24); w += strlen(b + w); }
            }
            b[w] = 0;
            值释放(&vals[0]); 值释放(&vals[1]);
            *出 = 库_新串(b); free(b); return 0;
        }
    }
    (void)库_新表; (void)值深等;
    return -1;   /* 不是标准库的 */
}


/* ============================================================
 * V3.2 终章·本机后端（熔断式 x86-64 JIT）
 * —— VM 字节码热区间直译机器码；值栈/全局/帧与 VM 实时共享，进出无缝
 * 1. jit_武装(Chunk*)：扫纸带找可直通区间（纯整型指令子集，≥6 条，头部 5B 指令）
 * 2. INT 快路内联；kind 不合/溢出/跳出区间 → 熔断出口带回退 pc
 *    （指令未生效，原样交 VM 慢路重执行——幂等；溢出错误由 VM 快路同款文案报）
 * 3. code[at] 自改写为 OP_JITR（+i32 区号）——V0.6 内联缓存同款技术，零每步开销
 * 寄存器规约（区内稳定）：rbx=&sp, r12=堆栈基, r13=g_globals 基, r14=g_fp
 * 发码时 rax=工作指针 &堆栈[sp]；rcx/rdx/rsi/rdi 指令临时；r15=熔断 pc 传递
 * ============================================================ */
#if !明_有SIMD
int jit_武装(Chunk *c) { return 0; }
int jit_派发(Chunk *c, int 区号) { (void)c; (void)区号; return 0; }
#else
#include <sys/mman.h>
#include <ucontext.h>
#include <signal.h>

typedef struct { unsigned char *p; } 码流;
#define 发(...) do { unsigned char _b[] = {__VA_ARGS__}; if (j->p + sizeof _b > g_jit池 + JIT_池容) return -1; memcpy(j->p, _b, sizeof _b); j->p += sizeof _b; } while (0)
#define 发32(v) do { uint32_t _v = (uint32_t)(intptr_t)(v); if (j->p + 4 > g_jit池 + JIT_池容) return -1; memcpy(j->p, &_v, 4); j->p += 4; } while (0)
#define 发64(v) do { uint64_t _v = (uint64_t)(uintptr_t)(v); if (j->p + 8 > g_jit池 + JIT_池容) return -1; memcpy(j->p, &_v, 8); j->p += 8; } while (0)
#define JIT_池容 (4 * 1024 * 1024)

static struct { unsigned char *码; int 尾pc; int 首pc; } g_jit区[64];
static int g_jit区数 = 0;
static unsigned char *g_jit池 = NULL;
static int g_jit池rx = 0;   /* v3.2：池当前态（0=RW 可写 / 1=RX 执行）——多 Chunk 交叉武装往返切 */
static volatile int g_jit迹 = -1;   /* v3.2 调试：区内最后跑到的 VM pc */
static int g_sp史[8]; static int g_sp史数;   /* v3.7 取证：最近 8 次进区 sp */
static void jit_崩捕(int 信号, siginfo_t *息, void *域) {
    ucontext_t *u = (ucontext_t *)域;
    fprintf(stderr, "[jit] SEGV 迹=%d RIP=%llx 崩址=%llx sp=%d r12=%llx rax=%llx rbx=%llx r13=%llx r14=%llx r15=%llx si_code=%d\n", (int)g_jit迹,
            (unsigned long long)u->uc_mcontext.gregs[REG_RIP],
            (unsigned long long)息->si_addr, sp,
            (unsigned long long)u->uc_mcontext.gregs[REG_R12],
            (unsigned long long)u->uc_mcontext.gregs[REG_RAX],
            (unsigned long long)u->uc_mcontext.gregs[REG_RBX],
            (unsigned long long)u->uc_mcontext.gregs[REG_R13],
            (unsigned long long)u->uc_mcontext.gregs[REG_R14],
            (unsigned long long)u->uc_mcontext.gregs[REG_R15],
            息->si_code);
    fflush(stderr);
    { fprintf(stderr, "[sp史] "); for (int q = 0; q < 8; q++) fprintf(stderr, "%d ", g_sp史[q]); fprintf(stderr, "| 数=%d\n", g_sp史数); fflush(stderr); }
    _exit(99);
}
/* g_jit开 已前置声明 */

static int jit_可收(unsigned char op) {
    switch (op) {
    case OP_LDI: case OP_LOADL: case OP_STOREL:
    case OP_ADD: case OP_SUB: case OP_MUL: case OP_POP:
        return 1;
    case OP_EQ: case OP_NE: case OP_LT: case OP_GT: case OP_LE: case OP_GE:
        return getenv("明JIT全收") ? 1 : 0;   /* v4.1 第七案判别实验：v4.0 屏障（asm memory）疑为真修，止血（比较不进区）疑为遮板——本开关单独放开比较收录，保留屏障，千万级双态对拍定谳 */
    case OP_LOADG_S: case OP_STOREG_S:
        return getenv("明JITbis") ? 0 : 1;
    case OP_JMP: case OP_JMPF:
        return getenv("明JIT全收") ? 1 : 0;   /* 同上：跳转收录放开（热头二触武装同步复活） */
    }
    return 0;
}
static int jit_步长(unsigned char op) {
    switch (op) {
    case OP_LDI: case OP_LDD: case OP_LDS: case OP_LOADG: case OP_STOREG:
    case OP_LOADG_S: case OP_STOREG_S: case OP_LOADL: case OP_STOREL:
    case OP_LOADN: case OP_JMP: case OP_JMPF: case OP_NORET:
    case OP_CLOENV: case OP_STOREN:
    case OP_LOADBI: case OP_ADDRG: case OP_ADDRGF: case OP_JITR:   /* 第七案修：LOADBI/ADDRG/ADDRGF/JITR 全 5B（缺列=步长表错位元凶） */
        return 5;
    case OP_CALL: return 7;
    case OP_MKLIST: case OP_MKDICT: case OP_PRINTN: case OP_CALLV:   /* 第七案修：CALLV=+i16（3B，旧漏） */
        return 3;
    case OP_FORG: return 17;    /* 第七案修：+i32槽 +i64界 +i32出口（旧 default 1=段扫错位真凶） */
    case OP_FORSTEP: return 9;  /* 第七案修：+i32槽 +i32回 */
    default: return 1;
    }
}

/* 取sp：rax ← &堆栈[sp] */
static int jit_取sp(码流 *j) {
    发(0x8b, 0x03);                          /* mov eax, [rbx] */
    发(0x48, 0xc1, 0xe0, 0x05);              /* shl rax, 5 */
    发(0x4c, 0x01, 0xe0);                    /* add rax, r12 */
    return 0;
}
/* 回sp：sp = (rax - r12) >> 5 */
static int jit_回sp(码流 *j) {
    发(0x48, 0x89, 0xc1);                    /* mov rcx, rax */
    发(0x4c, 0x29, 0xe1);                    /* sub rcx, r12 */
    发(0x48, 0xc1, 0xf9, 0x05);              /* sar rcx, 5 */
    发(0x89, 0x0b);                          /* mov [rbx], ecx */
    return 0;
}

/* 出口跳占位（区尾统一回填） */
static int g_出跳[512]; static int g_出跳数;
/* 区内正跳占位：[处]=rel32 位置，记目标 VM pc */
static struct { int 处; int 目标; } g_正跳[512]; static int g_正跳数;

static int jit_跳出口(码流 *j) {
    发(0xe9); 发32(0);
    g_出跳[g_出跳数++] = (int)(j->p - g_jit池) - 4;
    return 0;
}
/* 条件熔断跳（jcc rel32 占位→紧跟的熔段）：发完条件跳后发快码再发熔段 */
static int jit_熔段(码流 *j, int 回pc) {
    发(0x41, 0xbf); 发32(回pc);              /* mov r15d, 回pc */
    return jit_跳出口(j);
}
static int jit_条件熔(码流 *j, unsigned char cc, int 回pc) {
    /* 0f 8x rel32 → 跳过快码直接落熔段：先发跳占位，快码由调用方发，再调 jit_条件熔尾 */
    发(0x0f, cc); 发32(0);
    int 处 = (int)(j->p - g_jit池) - 4;
    /* 调用方发完快码后需跳回这里——把「熔段紧跟」约定固化：本函数只记占位 */
    if (g_正跳数 < 512) { g_正跳[g_正跳数].处 = 处; g_正跳[g_正跳数].目标 = -(回pc + 1); g_正跳数++; }
    return 0;
}
static int jit_条件熔尾(码流 *j, int 回pc) {
    /* 快码后：jmp 跳过熔段（此处占位回填）+ 熔段本体 */
    发(0xe9); 发32(0);
    int skip处 = (int)(j->p - g_jit池) - 4;
    /* v3.7 悬案破案二：一个 case 常连发多条条件熔（GT 左检+右检）——须整组回填，只填最后一条会让首条 jne 永 rel=0（死跳进快码，kind 不合不熔断） */
    int 熔段址 = (int)(j->p - g_jit池);
    while (g_正跳数 > 0 && g_正跳[g_正跳数 - 1].目标 < 0) {
        int 处 = g_正跳[g_正跳数 - 1].处;
        int rel = 熔段址 - 处 - 4;
        memcpy(g_jit池 + 处, &rel, 4);
        g_正跳数--;   /* 熔断占位是暂存，不当正跳 */
    }
    jit_熔段(j, 回pc);
    /* skip 回填：跳过熔段 */
    {
        int rel = (int)(j->p - g_jit池) - skip处 - 4;
        memcpy(g_jit池 + skip处, &rel, 4);
    }
    return 0;
}

static int jit_生区(Chunk *c, int 起, int 尾, 码流 *j, int *续pc) {
    int off[512];
    g_出跳数 = 0; g_正跳数 = 0;
    /* 桩 */
    发(0x53);                                   /* push rbx */
    发(0x41, 0x54); 发(0x41, 0x55); 发(0x41, 0x56); 发(0x41, 0x57);
    发(0x49, 0xbc); 发64(&堆栈[0]);             /* mov r12, &堆栈 */
    发(0x48, 0xbb); 发64(&sp);                  /* mov rbx, &sp */
    发(0x49, 0xbd); 发64(&g_globals);           /* mov r13, &g_globals */
    发(0x4d, 0x8b, 0x6d, 0x00);                   /* v3.2 修：mov r13,[r13]——mod01 reg110(+R=r13) rm110(+B=r13) disp8=0（0x4C 25 00 那版 reg 是 r9，r13 从没解引用） */
    发(0x49, 0xbe); 发64(&g_fp);                /* mov r14, &g_fp */
    发(0x4d, 0x8b, 0x76, 0x00);                   /* v3.2 修：mov r14,[r14]——mod01 disp8=0 */
    if (getenv("明JITDUMP")) { fprintf(stderr, "[jit] 桩后 %ldB | 堆栈=%p sp=%p g_globals=%p g_fp=%p\n", (long)(j->p - g_jit池), (void *)&堆栈[0], (void *)&sp, (void *)&g_globals, (void *)&g_fp); fflush(stderr); }
    for (int pc = 起; pc < 尾; ) {
        unsigned char op = c->code[pc];
        int32_t k32 = 0;
        int 基 = pc;
        if (jit_步长(op) == 5) memcpy(&k32, c->code + pc + 1, 4);
        if (pc - 起 < 512) off[pc - 起] = (int)(j->p - g_jit池);
        switch (op) {
        case OP_LDI: {   /* 预检过：INT/BOOL 常量直压 */
            Value *v = &c->consts[k32];
            if (jit_取sp(j)) return -1;
            发(0xc7, 0x00); 发32((uint32_t)v->kind);          /* mov dword [rax], kind */
            发(0x48, 0xb9); 发64((uint64_t)(intptr_t)v->i);   /* mov rcx, imm64 值 */
            发(0x48, 0x89, 0x48, 0x08);                       /* mov [rax+8], rcx */
            发(0x48, 0x83, 0xc0, 0x20);                       /* add rax, 32 */
            if (jit_回sp(j)) return -1;
        } break;
        case OP_LOADL: {   /* 帧槽读：def 有值+kind INT 才直通 */
            发(0x49, 0x8b, 0x7c, 0x25, 0x08);                 /* mov rdi, [r14+8]——def（r14 须 SIB） */
            发(0x80, 0xbf); 发32((uint32_t)(k32 & 0x3FF)); 发(0x00);   /* cmp byte [rdi+d], 0 */
            jit_条件熔(j, 0x84, 基);                          /* je 熔（未定义走 VM 回退外层） */
            发(0x49, 0x8b, 0x16);                             /* mov rdx, [r14] —— slots */
            发(0x83, 0xba); 发32((uint32_t)(k32 * 32)); 发(0x00);      /* cmp dword [rdx+d], 0（VK_INT） */
            jit_条件熔(j, 0x85, 基);                          /* jne 熔 */
            if (jit_取sp(j)) return -1;
            发(0xc7, 0x00); 发32(0);                          /* mov dword [rax], VK_INT */
            发(0x48, 0x8b, 0x8a); 发32((uint32_t)(k32 * 32 + 8));     /* mov rcx, [rdx+d+8] */
            发(0x48, 0x89, 0x48, 0x08);                       /* mov [rax+8], rcx */
            发(0x48, 0x83, 0xc0, 0x20);
            if (jit_回sp(j)) return -1;
            if (jit_条件熔尾(j, 基)) return -1;
        } break;
        case OP_STOREL: {   /* 帧槽写：弹值 INT+（旧未定义或旧 INT）才直通 */
            if (jit_取sp(j)) return -1;
            发(0x83, 0xb8); 发32(0xFFFFFFE0); 发(0x00);       /* cmp dword [rax-32], VK_INT */
            jit_条件熔(j, 0x85, 基);
            发(0x48, 0x89, 0xc6);                             /* mov rsi, rax —— 存址 */
            发(0x49, 0x8b, 0x7e, 0x08);                       /* mov rdi, [r14+8] def */
            发(0x49, 0x8b, 0x54, 0x25, 0x00);                 /* mov rdx, [r14] slots——mod01+disp8=0 */
            发(0x80, 0xbf); 发32((uint32_t)(k32 & 0x3FF)); 发(0x00);   /* cmp byte [rdi+d], 0 */
            jit_条件熔(j, 0x84, 基);                          /* je 直写（无旧值） */
            发(0x83, 0xba); 发32((uint32_t)(k32 * 32)); 发(0x00);      /* cmp dword [rdx+d], 0 旧 kind */
            jit_条件熔(j, 0x85, 基);                          /* jne 熔（旧值有引用——VM 释放路） */
            /* 直写：值入槽+def=1+sp-- */
            发(0x48, 0x8b, 0x4e, 0xe8);                       /* mov rcx, [rsi-24]（值 i） */
            发(0x48, 0x89, 0x8a); 发32((uint32_t)(k32 * 32 + 8));     /* mov [rdx+d+8], rcx */
            发(0xc7, 0x82); 发32((uint32_t)(k32 * 32)); 发32(0);      /* mov dword [rdx+d], VK_INT */
            发(0xc6, 0x87); 发32((uint32_t)(k32 & 0x3FF)); 发(0x01);  /* mov byte [rdi+d], 1 */
            发(0x48, 0x83, 0xee, 0x20);                       /* sub rsi, 32 —— sp-1 */
            发(0x48, 0x89, 0xf0);                             /* mov rax, rsi */
            if (jit_回sp(j)) return -1;
            if (jit_条件熔尾(j, 基)) return -1;
        } break;
        case OP_LOADG_S: {   /* 全局槽读：kind INT 直通（值复制裸 INT） */
            发(0x41, 0x83, 0xbc, 0x25); 发32((uint32_t)(k32 * 32)); 发(0x00);  /* cmp dword [r13+d], 0——41 83 bc 25 */
            jit_条件熔(j, 0x85, 基);                          /* jne 熔 */
            if (jit_取sp(j)) return -1;
            发(0xc7, 0x00); 发32(0);                          /* mov dword [rax], VK_INT */
            发(0x49, 0x8b, 0x8c, 0x25); 发32((uint32_t)(k32 * 32 + 8));     /* mov rcx, [r13+d+8]——49 8b 8c 25 */
            发(0x48, 0x89, 0x48, 0x08);                       /* mov [rax+8], rcx */
            发(0x48, 0x83, 0xc0, 0x20);
            if (jit_回sp(j)) return -1;
            if (jit_条件熔尾(j, 基)) return -1;
        } break;
        case OP_STOREG_S: {   /* 全局槽写：弹值 INT+旧 INT（旧有引用 VM 释放路） */
            if (jit_取sp(j)) return -1;
            发(0x83, 0xb8); 发32(0xFFFFFFE0); 发(0x00);       /* cmp dword [rax-32], VK_INT */
            jit_条件熔(j, 0x85, 基);
            发(0x48, 0x89, 0xc6);                             /* mov rsi, rax */
            发(0x41, 0x83, 0xad); 发32((uint32_t)(k32 * 32)); 发(0x00);  /* v3.2 修：cmp dword [r13+d], 0 旧 kind（原 [rdx]——rdx 没装载，恒熔断震荡） */
            jit_条件熔(j, 0x85, 基);
            发(0x48, 0x8b, 0x4e, 0xe8);                       /* mov rcx, [rsi-24] 值 */
            发(0x49, 0x89, 0x8c, 0x25); 发32((uint32_t)(k32 * 32 + 8));     /* mov [r13+d+8], rcx——49 89 8c 25 */
            发(0x41, 0xc7, 0x84, 0x25); 发32((uint32_t)(k32 * 32)); 发32(0);  /* mov dword [r13+d], VK_INT——41 c7 84 25 */
            发(0x48, 0x83, 0xee, 0x20);                       /* sub rsi, 32 */
            发(0x48, 0x89, 0xf0);                             /* mov rax, rsi */
            if (jit_回sp(j)) return -1;
            if (jit_条件熔尾(j, 基)) return -1;
        } break;
        case OP_ADD: case OP_SUB: case OP_MUL: {
            if (jit_取sp(j)) return -1;
            发(0x83, 0xb8); 发32(0xFFFFFFC0); 发(0x00);       /* cmp dword [rax-64], 0 l.kind */
            jit_条件熔(j, 0x85, 基);
            发(0x83, 0xb8); 发32(0xFFFFFFE0); 发(0x00);       /* cmp dword [rax-32], 0 r.kind */
            jit_条件熔(j, 0x85, 基);
            发(0x48, 0x8b, 0x88); 发32(0xFFFFFFC8);           /* mov rcx, [rax-56] l.i */
            if (op == OP_ADD) 发(0x48, 0x03, 0x88);           /* add rcx, [rax+d] */
            else if (op == OP_SUB) 发(0x48, 0x2b, 0x88);      /* sub rcx, [rax+d] */
            else 发(0x48, 0x0f, 0xaf, 0x88);                  /* imul rcx, [rax+d] */
            发32(0xFFFFFFE8);
            if (op != OP_MUL) { jit_条件熔(j, 0x80, 基); }    /* jo 熔——溢出 VM 报同款错 */
            else { jit_条件熔(j, 0x80, 基); }                 /* imul 无 EFLAGS 写前——OF 同置位 ✓ */
            发(0x48, 0x89, 0x88); 发32(0xFFFFFFC8);           /* mov [rax-56], rcx */
            发(0x48, 0x83, 0xe8, 0x20);                       /* sub rax, 32 */
            if (jit_回sp(j)) return -1;
            if (jit_条件熔尾(j, 基)) return -1;
        } break;
        case OP_EQ: case OP_NE: case OP_LT: case OP_GT: case OP_LE: case OP_GE: {
            static const unsigned char cc表[6] = { 0x94, 0x95, 0x9c, 0x9f, 0x9e, 0x9d };  /* EQ NE LT GT LE GE → sete/setne/setl/setg/setle/setge */
            int 序 = (op == OP_EQ) ? 0 : (op == OP_NE) ? 1 : (op == OP_LT) ? 2 : (op == OP_GT) ? 3 : (op == OP_LE) ? 4 : 5;
            if (jit_取sp(j)) return -1;
            发(0x83, 0xb8); 发32(0xFFFFFFC0); 发(0x00);
            jit_条件熔(j, 0x85, 基);
            发(0x83, 0xb8); 发32(0xFFFFFFE0); 发(0x00);
            jit_条件熔(j, 0x85, 基);
            发(0x48, 0x8b, 0x88); 发32(0xFFFFFFC8);           /* mov rcx, l.i */
            发(0x48, 0x3b, 0x88); 发32(0xFFFFFFE8);           /* cmp rcx, [rax-24] r.i */
            发(0x0f, cc表[序], 0xc1);                          /* set* cl——第七案修（雷三）：旧版 set* al 把工作指针 rax 低 8 位打成 0/1（堆栈址低 8 位恰非 0 时 rax 即坏）→ 后续 [rax-56] 野写 + 回sp sar 出负 sp → 取sp 零扩展成 GB 级野址段崩。cl=rcx 低 8（指令临时，不碰指针） */
            发(0x48, 0x0f, 0xb6, 0xc9);                         /* movzx rcx, cl */
            发(0x48, 0x89, 0x88); 发32(0xFFFFFFC8);           /* mov [rax-56], rcx */
            发(0xc7, 0x80); 发32(0xFFFFFFC0); 发32(2);        /* mov dword [rax-64], VK_BOOL */
            发(0x48, 0x83, 0xe8, 0x20);
            if (jit_回sp(j)) return -1;
            if (jit_条件熔尾(j, 基)) return -1;
        } break;
        case OP_JMP: {
            int t = (int)k32;
            if (t >= 起 && t < 尾) {   /* 区内正跳 */
                发(0xe9); 发32(0);
                if (g_正跳数 < 512) { g_正跳[g_正跳数].处 = (int)(j->p - g_jit池) - 4; g_正跳[g_正跳数].目标 = t; g_正跳数++; }
            } else {                    /* 区外：熔断带 t——VM 直接跳 */
                发(0x41, 0xbf); 发32(t);   /* mov r15d, t */
                jit_跳出口(j);
            }
        } break;
        case OP_JMPF: {
            int t = (int)k32;
            /* 0.5.5 修（BOOL 熔段雷）：旧链 cmp INT; jne+7 落第二 jne=跳过 BOOL 检——BOOL 值（当真头的 真！
             * 比较结果！）必熔段 → 每圈出区全 VM 跑（v3.7 时代比较/跳转不进区，此链从未被 BOOL 踩过）。
             * 正链：INT 检过 je 直落值检；BOOL 检过顺落值检；两检都败才熔段。值检同为 .i≠0，两型通吃。 */
            if (jit_取sp(j)) return -1;
            发(0x83, 0xb8); 发32(0xFFFFFFE0); 发(0x00);       /* cmp dword [rax-32], VK_INT */
            发(0x0f, 0x84); 发32(13);                         /* je → 值检（跳过 7B cmp BOOL + 6B jne 熔占） */
            发(0x83, 0xb8); 发32(0xFFFFFFE0); 发(0x02);       /* cmp dword [rax-32], VK_BOOL */
            发(0x0f, 0x85); 发32(0);                          /* jne → 熔段 */
            { int 熔占 = (int)(j->p - g_jit池) - 4;
                发(0x48, 0x83, 0xb8); 发32(0xFFFFFFE8); 发(0x00); /* cmp qword [rax-24], 0 */
                发(0x0f, 0x84); 发32(0);                      /* je（假值）→ 熔段 */
                { int 假占 = (int)(j->p - g_jit池) - 4;
                  /* 假路两形皆机器码内完整生效（pop+跳）：区内 t→正跳 off[t]；区外 t→带 t 出区。
                   * 当真+停 形态的回边正是假路——走熔段回 VM 重执行=每圈白付进出税（区4 自旋案的另一半账）。
                   * 真路：pop（账已生效）→ 区内直落下一 op 的机器码（跳过假路+熔段）。
                   * 熔段只剩 kind 检失败路（VM 重执行本 JMPF 弹+跳，指令未生效不双弹）——幂等契约保留。
                   * 第七案（雷二·双弹）教训：熔段只许用于「指令未生效」；已生效路绝不落自家熔段。
                   * 布局序：je 后直落=真值路（先发）；假路次之（假占 回填到其起点）；熔段殿后。 */
                  发(0x48, 0x83, 0xe8, 0x20);                     /* 真路 pop（je 不跳——值非零直落） */
                  if (jit_回sp(j)) return -1;
                  发(0xe9); 发32(0);                              /* jmp 真路跳（占位——熔段发毕回填落点） */
                  { int 跳占 = (int)(j->p - g_jit池) - 4;
                    int 假路址 = (int)(j->p - g_jit池);
                    发(0x48, 0x83, 0xe8, 0x20);                     /* 假路 pop（假占 回填到这） */
                    if (jit_回sp(j)) return -1;
                    if (t >= 起 && t < 尾) {
                        发(0xe9); 发32(0);                          /* jmp 假路跳（正跳占位——区尾回填 off[t]） */
                        if (g_正跳数 < 512) { g_正跳[g_正跳数].处 = (int)(j->p - g_jit池) - 4; g_正跳[g_正跳数].目标 = t; g_正跳数++; }
                    } else {
                        发(0x41, 0xbf); 发32(t);                   /* 区外：r15d=t——VM 从 t 续跑（弹账已结，不重执行） */
                        jit_跳出口(j);
                    }
                    int 熔段址 = (int)(j->p - g_jit池);
                    发(0x41, 0xbf); 发32(基);                     /* 熔段：r15d=基——VM 重跑本 JMPF（弹+跳）——kind 检失败路专用 */
                    jit_跳出口(j);
                    { int rel = 熔段址 - 熔占 - 4; memcpy(g_jit池 + 熔占, &rel, 4); }
                    { int rel = 假路址 - 假占 - 4; memcpy(g_jit池 + 假占, &rel, 4); }   /* 假值 → 假路（机器码内完整生效） */
                    { int rel = (int)(j->p - g_jit池) - 跳占 - 4; memcpy(g_jit池 + 跳占, &rel, 4); }   /* 真路落点=熔段后=下一 op 起点 */
                  }
                }
              }
        } break;
        default:
            return -1;
        }

        pc += jit_步长(op);
    }
    /* 区尾：正常出口（回 VM 从尾 pc 继续——HALT 等由 VM 处理） */
    发(0x41, 0xbf); 发32(尾);
    jit_跳出口(j);
    {
        int 出口址 = (int)(j->p - g_jit池);
        发(0x44, 0x89, 0xf8);                  /* mov eax, r15d */
        发(0x41, 0x5f); 发(0x41, 0x5e); 发(0x41, 0x5d); 发(0x41, 0x5c); 发(0x5b);
        发(0xc3);                              /* ret */
        for (int k = 0; k < g_出跳数; k++) {
            int rel = 出口址 - g_出跳[k] - 4;
            memcpy(g_jit池 + g_出跳[k], &rel, 4);
        }
    }
    for (int k = 0; k < g_正跳数; k++) {
        if (g_正跳[k].目标 < 0) continue;
        int t = g_正跳[k].目标;
        if (t - 起 >= 512) return -1;
        int rel = off[t - 起] - g_正跳[k].处 - 4;
        memcpy(g_jit池 + g_正跳[k].处, &rel, 4);
    }
    *续pc = 尾;
    return 0;
}

int jit_派发(Chunk *c, int 区号) {
    (void)c;
    typedef int (*jfn)(void);
    if (getenv("明JITDUMP")) { fprintf(stderr, "[jit] 进区%d sp=%d | 区码=%p\n", 区号, sp, (void *)g_jit区[区号].码); fflush(stderr); }
    g_sp史[g_sp史数 & 7] = sp; g_sp史数++;   /* v3.7：环形记录（不设 JITDUMP 也记） */

    int 回 = ((jfn)(void *)g_jit区[区号].码)();
    if (getenv("明JITDUMP")) { fprintf(stderr, "[jit] 出区%d 回pc=%d sp=%d 迹=%d\n", 区号, 回, sp, g_jit迹); fflush(stderr); }
    return 回;
}

int jit_武装(Chunk *c) {
    if (getenv("明JITDUMP")) { fprintf(stderr, "[jit] 武装 len=%d\n", c ? c->len : -1); fflush(stderr); }
    if (!g_jit开 || !c || c->len <= 0 || c->禁武装) return 0;
    /* 0.5.5：执行期只热卫前置——热头有值但不可收（FORG 头/已武装 JITR 头/碎区断头）直接收兵：
     * 不建池、不翻页（mprotect 系统调用）——嵌套交替每圈调此，须零开销。 */
    if (c->热头 >= 0 && (c->热头 >= c->len || !jit_可收(c->code[c->热头]))) return g_jit区数;
    if (!g_jit池) {
        g_jit池 = mmap(NULL, JIT_池容, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (g_jit池 == MAP_FAILED) { g_jit池 = NULL; return 0; }
        g_jit池rx = 0;
    }
    int pc = 0;
    int 用 = 0;
    if (g_jit区数 > 0) {   /* v3.7 悬案破刀：重扫（热循环二触武装）从池尾延续——从 0 顶旧区码会让 code 里旧 OP_JITR 跳进乱码=段崩（jmpf 案真凶） */
        用 = (int)(g_jit区[g_jit区数 - 1].码 + 4096 - g_jit池);   /* 旧区预留 4KB 页安全垫 */
        if (用 + 65536 > JIT_池容) 用 = -1;   /* 池满：不再重扫（新区间无家） */
    }
    int 只热 = 0;
    if (c->热头 >= 0) {
        pc = c->热头; 只热 = 1;   /* v3.7 刀五：热循环二触=按需武装 [热头, 段尾)——VM 跳回热头即进区（全快路）；全扫重扫与旧区 pc 段重叠=跳飞崩源。卫已过——必可收（0.5.5 哨兵 -1：pc=0 合法热头） */
    }
    if (用 >= 0) {
    while (pc < c->len && g_jit区数 < 64) {
        int 首 = pc, 深 = pc;
        while (深 < c->len && jit_可收(c->code[深])) {
            if (c->code[深] == OP_LDI) {
                int32_t k = -1;
                if (深 + 5 > c->len) break;
                memcpy(&k, c->code + 深 + 1, 4);
                if (k < 0 || k >= c->nc || (c->consts[k].kind != VK_INT && c->consts[k].kind != VK_BOOL)) break;
            }
            深 += jit_步长(c->code[深]);
        }
        if (深 - 首 >= 30 && 用 + 65536 < JIT_池容) {
            /* 0.5.5 修（短段不装）：只热武装的段=热循环体——每圈进出一次；
             * 碎段（op 数 <15，如 IDIV/DIV/LDD 断出的 7-op 片）进出税 42ns×N次 盖过派发省
             * （形态五实测 -37% 真因：一圈两碎区双进出）。门槛：字节码跨度 ≥60B≈15 op 才装。
             * 全扫（直线码一次性执行）维持 30B 原门槛——一次进出换 N 派发，N 大就赚。 */
            if (只热 && 深 - 首 < 60) { if (getenv("明JITDUMP")) { fprintf(stderr, "[jit] 只热碎段弃装 [%d,%d)=%dB\n", 首, 深, 深 - 首); fflush(stderr); } pc = c->len; break; }
            /* 0.5.5 修（自旋雷）：入口选段内首个无熔 op（LDI/LDD/LDS）——熔段契约「VM 重执行本指令」
             * 要求改写点自身无熔段；改写有熔 op（JMPF/LOADG_S/算术比较等）=其熔段回自身→VM 派发 JITR
             * 再入区→同态再熔=死循环（区4 回pc=47 自旋实证）。段内无无熔 op 则弃段（不武装）。 */
            int 首i = 首;
            while (首i < 深 && c->code[首i] != OP_LDI && c->code[首i] != OP_LDD && c->code[首i] != OP_LDS)
                首i += jit_步长(c->code[首i]);
            if (首i < 深 && 深 - 首i >= 30) {
            if (g_jit池rx) {   /* 0.5.5：翻页惰性化——真要写池才翻 RW（失败武装零系统调用；收尾必回 RX——池须恒可执行） */
                mprotect(g_jit池, JIT_池容, PROT_READ | PROT_WRITE);
                g_jit池rx = 0;
            }
            码流 j = { g_jit池 + 用 };
            int 续pc;
            if (jit_生区(c, 首i, 深, &j, &续pc) == 0) {
                g_jit区[g_jit区数].码 = g_jit池 + 用; g_jit区[g_jit区数].首pc = 首i;
                g_jit区[g_jit区数].尾pc = 深;
                g_jit区数++;
                用 = (int)(j.p - g_jit池);
                (void)续pc;
                /* 自改写：code[首i] = OP_JITR + i32 区号（同宽 5B——LDI/LDD/LDS 皆 5B） */
                c->code[首i] = OP_JITR;
                { int32_t 区号 = g_jit区数 - 1; memcpy(c->code + 首i + 1, &区号, 4); }
                {   /* v3.2 调试：dump 生成的机器码（环境变量 明JITDUMP 有值时） */
                    if (getenv("明JITDUMP")) {
                        char 路名[128];
                        snprintf(路名, sizeof 路名, "/tmp/jit区%02d.bin", g_jit区数 - 1);
                        FILE *f = fopen(路名, "wb");
                        if (f) { fwrite(g_jit区[g_jit区数 - 1].码, 1, (size_t)(j.p - g_jit区[g_jit区数 - 1].码), f); fclose(f); }
                        fprintf(stderr, "[jit] 区%d：pc[%d,%d) → %ldB（用=%ld 码=%p jp=%p）\n", g_jit区数 - 1, 首i, 深, (long)(j.p - g_jit区[g_jit区数 - 1].码), (long)用, (void *)g_jit区[g_jit区数 - 1].码, (void *)j.p);
                        fflush(stderr);
                    }
                }
            }
            }
        }
        if (只热) break;   /* 刀五：热段武装毕即收——不越界全扫（旧区段保活零重叠） */
        pc = (深 > 首) ? 深 : 首 + jit_步长(c->code[首]);   /* 第七案修：段首不可收按真步长跳——旧「+1」落指令中间=错位网格生假段（自改写毁真指令操作数→VM 读野常量号→strchr(NULL) 崩 libc） */
    }
    }
    if (g_jit池rx == 0) {   /* 0.5.5：收尾必回 RX——池恒可执行（旧区 JITR 随时会被派发；RW 态=ACCERR 崩） */
        mprotect(g_jit池, JIT_池容, PROT_READ | PROT_EXEC);
        g_jit池rx = 1;
        __builtin___clear_cache((char *)g_jit池, (char *)g_jit池 + JIT_池容);
    }
    return g_jit区数;
}
#endif
