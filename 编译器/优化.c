/* 优化.c —— V5.0（10-18）：字节码中端第一刀（SSA 之门前哨）
 * 三 pass（函数级/块级保守）：
 *   pass1 立即数折叠：LDI a; LDI b; <算> → LDI (a ▲ b)（死码连带消）
 *   pass2 死码消除：压立即数后紧跟 POP（无值用的表达式语句）成对消
 *   pass3 跳转压平：JMP 目标也是 JMP → 直跳最终目标
 * 删码后按 jit_步长 同表重定位全部跳转。改写 Chunk 原位（len 收缩）。
 * 触发：编译顶层/编译函数体产出后自动过管线（默认开，明优化关=0 可关）。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "明.h"

/* 0.6.7 修雷配套：折叠产物换常量表下标（本体在 虚拟机.c，static——这两个外放门转接） */
int 明_常量数(Chunk *c, long long i);
int 明_常量真假(Chunk *c, int b);

/* 指令步长（与 VM jit_步长 同表——重定位的唯一真源） */
static int 步长(unsigned char op) {
    switch (op) {
    case OP_LDI: case OP_LDD: case OP_LDS: case OP_LOADG: case OP_STOREG:
    case OP_LOADG_S: case OP_STOREG_S: case OP_LOADL: case OP_STOREL:
    case OP_LOADN: case OP_JMP: case OP_JMPF: case OP_NORET:
    case OP_CLOENV:
    case OP_LOADBI: case OP_ADDRG: case OP_ADDRGF: case OP_JITR: case OP_STOREN:   /* 第七案修：五件全 5B（旧漏——错位重定位元凶） */
        return 5;
    case OP_CALL:
        return 7;
    case OP_MKLIST: case OP_MKDICT: case OP_PRINTN: case OP_CALLV:
        return 3;
    case OP_FORG:
        return 17;   /* 第七案修：+i32槽 +i64界 +i32出口 */
    case OP_FORSTEP:
        return 9;    /* 第七案修：+i32槽 +i32回 */
    default:
        return 1;
    }
}

static int 可折叠算(unsigned char op) {   /* 纯整数双目（不碰比较/逻辑——真假语义留给 VM 同款） */
    return op == OP_ADD || op == OP_SUB || op == OP_MUL;
}

static int 可折叠比(unsigned char op) {   /* 0.5.2：整数比较（同款保守口径） */
    return op == OP_EQ || op == OP_NE || op == OP_LT || op == OP_GT || op == OP_LE || op == OP_GE;
}

/* 一次扫描完成三 pass + 压缩重写 */
void 明_优化(Chunk *c) {
    if (!c || !c->code || c->len <= 0) return;
    unsigned char *码 = c->code;
    int *行 = c->lines;
    int n = c->len;

    unsigned char *新码 = malloc((size_t)n);
    int *新行 = malloc((size_t)n * sizeof(int));
    if (!新码 || !新行) { free(新码); free(新行); return; }
    int 新n = 0;

    /* 线性扫（块级保守：不跨 JMP/JMPF/CALL 边界做折叠——控制流汇合点不定值） */
    int p = 0;
    int 基 = -1;   /* 本段起点（折叠窗口的边界） */
    while (p < n) {
        unsigned char op = 码[p];
        int s = 步长(op);
        /* pass1：LDI a; LDI b; ADD/SUB/MUL → LDI (a▲b) */
        if (op == OP_LDI && p + 10 <= n &&
            码[p + 5] == OP_LDI && p + 11 <= n &&
            可折叠算(码[p + 10]) && 基 >= 0) {
            int32_t ia, ib; memcpy(&ia, 码 + p + 1, 4); memcpy(&ib, 码 + p + 6, 4);
            if (ia < 0 || ia >= c->nc || ib < 0 || ib >= c->nc) goto 原样;   /* 下标不合法：不折 */
            Value *va = &c->consts[ia], *vb = &c->consts[ib];
            if (va->kind != VK_INT || vb->kind != VK_INT) goto 原样;      /* 只折整数（保守口径不变） */
            int32_t a = (int32_t)va->i, b = (int32_t)vb->i;
            unsigned char 算 = 码[p + 10];
            int32_t 果 = (算 == OP_ADD) ? a + b : (算 == OP_SUB) ? a - b : a * b;
            /* 溢出保守：跳过（UB 不碰） */
            if (!((算 == OP_ADD && ((b > 0 && 果 < a) || (b < 0 && 果 > a))) ||
                  (算 == OP_MUL && a != 0 && 果 / a != b))) {
            int 下标 = 明_常量数(c, 果);   /* 0.6.7 修雷：折叠产物必须换常量表下标（原先直写值=乱指常量表——错编译） */
            if (下标 < 0) goto 原样;          /* 常量池满：放弃折叠，保正确 */
            新码[新n] = OP_LDI; memcpy(新码 + 新n + 1, &下标, 4);
                新行[新n] = 行[p];
                新n += 5;
                p += 11;
                /* 折叠产物若是死值（紧跟 POP）：pass2 兜在下一轮消 */
                continue;
            }
        }
        /* pass2：LDI k; POP → 全消（无值用的常量表达式语句） */
        if (op == OP_LDI && p + 6 <= n && 码[p + 5] == OP_POP) {
            p += 6;
            continue;
        }
        /* pass4（0.5.2）：比较折叠——LDI a; LDI b; EQ/NE/LT/GT/LE/GE → LDI 真/假 */
        if (op == OP_LDI && p + 10 <= n &&
            码[p + 5] == OP_LDI && p + 11 <= n &&
            可折叠比(码[p + 10]) && 基 >= 0) {
            int32_t ia, ib; memcpy(&ia, 码 + p + 1, 4); memcpy(&ib, 码 + p + 6, 4);
            if (ia < 0 || ia >= c->nc || ib < 0 || ib >= c->nc) goto 原样;   /* 下标不合法：不折 */
            Value *va = &c->consts[ia], *vb = &c->consts[ib];
            if (va->kind != VK_INT || vb->kind != VK_INT) goto 原样;      /* 只折整数（保守口径不变） */
            int32_t a = (int32_t)va->i, b = (int32_t)vb->i;
            unsigned char 算 = 码[p + 10];
            int 果 = (算 == OP_EQ) ? (a == b) : (算 == OP_NE) ? (a != b) :
                     (算 == OP_LT) ? (a <  b) : (算 == OP_GT) ? (a >  b) :
                     (算 == OP_LE) ? (a <= b) : (a >= b);
            新码[新n] = OP_LDI;             if (getenv("明跟折叠")) fprintf(stderr, "[比折叠] p=%d a=%d b=%d 算=%d 果=%d\n", p, a, b, 算, 果);
            int 下标 = 明_常量真假(c, 果);   /* 0.6.7 修雷：同 pass1——真假常量下标 */
            if (下标 < 0) goto 原样;
            新码[新n] = OP_LDI; memcpy(新码 + 新n + 1, &下标, 4);
            新行[新n] = 行[p];
            新n += 5;
            p += 11;
            continue;
        }
        /* pass5（0.5.2）：代数恒等——栈顶恒等元直接消（x+0/x-0/x*1/x/1；0+x 的 0 在栈底不判——保守） */
        if (op == OP_LDI && p + 6 <= n &&
            (码[p + 5] == OP_ADD || 码[p + 5] == OP_SUB || 码[p + 5] == OP_MUL || 码[p + 5] == OP_DIV)) {
            int32_t a;
            memcpy(&a, 码 + p + 1, 4);
            if ((a == 0 && (码[p + 5] == OP_ADD || 码[p + 5] == OP_SUB)) ||
                (a == 1 && (码[p + 5] == OP_MUL || 码[p + 5] == OP_DIV))) {
                p += 6;
                continue;
            }
        }
原样:   /* 放弃折叠/无需处理——原样复制 */
        memcpy(新码 + 新n, 码 + p, (size_t)s);
        memcpy(新行 + 新n, 行 + p, (size_t)s * sizeof(int));
        if (op == OP_JMP || op == OP_JMPF || op == OP_CALL || op == OP_JITR)
            基 = -1;   /* 控制流汇合/调用——折叠窗口重置 */
        else if (基 < 0)
            基 = 新n;
        新n += s;
        p += s;
    }

    /* 重定位映射：旧位→新位（线性同序收缩——逐指令步进建表） */
    int *映 = malloc((size_t)(n + 1) * sizeof(int));
    if (!映) { free(新码); free(新行); return; }
    { int 旧p = 0, 新p = 0;
      while (旧p < n) {
          (void)0;
          映[旧p] = 新p;
          旧p += 步长(码[旧p]);
          新p += (新p < 新n) ? 步长(新码[新p]) : 1;
      }
      映[n] = 新n;
    }

    /* 跳转目标改写：新码里的 JMP/JMPF/CALL 目标按映换 + pass3 压平 */
    { int q = 0;
      while (q < 新n) {
          unsigned char op = 新码[q];
          int s = 步长(op);
          if (op == OP_JMP || op == OP_JMPF) {
              int32_t t;
              memcpy(&t, 新码 + q + 1, 4);
              if (t >= 0 && t <= n) {
                  int nt = 映[t];
                  /* pass3 压平：目标（新码处）也是 JMP → 跟到最终（链上限 8 防环） */
                  int 深追 = 0;
                  while (nt + 5 <= 新n && 新码[nt] == OP_JMP && 深追 < 8) {
                      int32_t t2;
                      memcpy(&t2, 新码 + nt + 1, 4);
                      if (t2 < 0 || t2 > n) break;
                      int nt2 = 映[t2];
                      if (nt2 <= nt && nt2 != 0) break;   /* 回跳（循环）不追 */
                      nt = nt2;
                      深追++;
                  }
                  int32_t w = (int32_t)nt;
                  memcpy(新码 + q + 1, &w, 4);
              }
          }
          if (op == OP_JMP || op == OP_JMPF || op == OP_CALL || op == OP_JITR)
              ;   /* 汇合点已记 */
          q += s;
      }
    }

    /* 回写 Chunk（原位收缩——const 缓冲不动） */
    memcpy(码, 新码, (size_t)新n);
    memcpy(行, 新行, (size_t)新n * sizeof(int));
    c->len = 新n;
    free(新码); free(新行); free(映);
}
