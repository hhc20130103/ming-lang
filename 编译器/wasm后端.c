/* wasm后端.c —— V0.9 第四站分店：语法树 → WebAssembly 文本格式（WAT）。
 *
 * 为什么不用 emcc：emcc 是"把 C 程序搬进浏览器"的工具，明不是 C 程序——
 * 明有自己的语法树，直接从树上发 WASM 指令，一条路到底（垂直集成的 AOT 编译）。
 *
 * V0.9 范围（诚实声明，写入教程）：
 *   收：全部数值（浮点登场！f64 统一表示，整数精确到 ±2^53）、
 *       字符串（字面量/拼接/比较/长度/文本——NaN-装箱 i64 + 线性内存）、
 *       函数（定义/调用/递归/返回——参数返回值全 i64 装箱）、
 *       变量、若（单行式/块）、否则若链、当/直到、停/跳过、打印、
 *       且/或者（真短路，语义跟 VM 逐字一致）、内建 阶乘/长度/文本。
 *   不收（中文报错指行指因）：列表、字典、遍历、下标、追加/有键/删除/键集。
 *
 * 数值表示（D19/D20/D21 决策，见 README）：
 *   一切值 = i64。数 = f64 位型原样装箱（f64.reinterpret_i64）；
 *   串 = QNaN 模式 0x7FF84000_00000000 | ptr32，线性内存布局 [len:4][utf8 字节]；
 *   真/假 = 0x7FF88000_00000000 | 0/1。
 *   普通运算产生的 NaN 是 0x7FF8_00000000（载荷位 46/47 为 0），与串/假箱永不撞型。
 *
 * 语义差异（如实告知，写入教程）：
 *   1. WASM 版整数精确到 ±2^53（VM 是 ±2^63，超了照样能算，只是尾部不精确）；
 *   2. 加减乘溢出不报错、出无穷大（VM 报错停机）；无穷大照单全收；
 *   3. 函数允许先调用后定义（全文件先收集再出码）；VM 是先定义后调用；
 *   4. 函数走完没返回 = 陷阱停机（≈VM 的运行期报错，殊途同归）。
 *
 * 产出：xxx.wat（WAT 文本）。node 运行wasm.mjs xxx.wat 汇编成 .wasm 并执行。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "明.h"

#define wasm_变量上限 4096
#define wasm_函数上限 256
#define wasm_参数上限 16
#define wasm_内存首址 1024          /* 字符串数据段起点（前 1KB 留白） */

/* ---------- 值箱子常量（WAT 里逐字生成，这里给注释背书） ----------
 * STR 箱 = 0x7FF8400000000000 | ptr   （isstr: (v & 0x7FFFC00000000000) == 箱头）
 * 布尔箱 = 0x7FF8800000000000 | 0/1
 * 数     = f64 位型（isnum = 非串非布尔；运算 NaN 载荷位 46/47 恒 0，不撞型） */

typedef struct {
    char *name;
    int   nparam;
    char *params[wasm_参数上限];   /* 拷贝进来（W函数自持一份） */
    Node *body;               /* ND_DEF：arg=函数体（ND_BLOCK 或单表达式） */
    int   blockform;
} W函数;

static char  *g_名字[wasm_变量上限];     /* 全局变量（顶层赋过值的） */
static int    g_n名 = 0;
static W函数  g_函数[wasm_函数上限];
static int    g_n函数 = 0;
static FILE  *g_out;
static int    g_缩进;
static int    g_环计数, g_环栈[64], g_环深;
static int    g_errLine;
static const char *g_errMsg;

/* 数据段：字符串字面量 → 内存地址 */
static char  *g_串[wasm_变量上限];
static int    g_串址[wasm_变量上限];
static int    g_n串 = 0;
static int    g_堆顶;                    /* 字面量放完后的堆顶（$heap 初值） */

/* 函数内局部作用域 */
static char  *f_局部[256];
static int    f_n局部 = 0;
static int    f_在函数 = 0;

static void 印(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    for (int i = 0; i < g_缩进; i++) fputc(' ', g_out);
    vfprintf(g_out, fmt, ap);
    fputc('\n', g_out);
    va_end(ap);
}

static int 找名(const char *name) {
    for (int k = 0; k < g_n名; k++)
        if (strcmp(g_名字[k], name) == 0) return k;
    return -1;
}
static int 登名(const char *name) {
    if (g_n名 >= wasm_变量上限) return -1;
    g_名字[g_n名] = strdup(name);
    if (!g_名字[g_n名]) return -1;
    return g_n名++;
}
static int 找函数(const char *name) {
    for (int k = 0; k < g_n函数; k++)
        if (strcmp(g_函数[k].name, name) == 0) return k;
    return -1;
}

static int fail(const Node *n, const char *msg) {
    if (!g_errMsg) { g_errMsg = msg; g_errLine = n->line; }
    return 1;
}

/* ---------- 第一遍：收顶层全局名（ND_DEF 子树不算——函数内赋值是局部） ---------- */
static void 收名遍(const Node *n) {
    if (!n) return;
    if (n->type == ND_DEF) return;            /* 函数体内不进全局名册 */
    if (n->type == ND_SET && 找名(n->name) < 0) 登名(n->name);
    收名遍(n->lhs); 收名遍(n->rhs); 收名遍(n->arg);
    for (Node *a = n->next; a; a = a->next) 收名遍(a);
    for (Node *a = n->chain; a; a = a->chain) 收名遍(a);
}

/* 第二遍：收函数定义（全文件——先调用后定义由此成立） */
static void 收函数遍(const Node *n) {
    if (!n) return;
    if (n->type == ND_DEF) {
        if (g_n函数 < wasm_函数上限) {
            W函数 *f = &g_函数[g_n函数];
            f->name = n->name;
            f->nparam = n->nparam;
            for (int k = 0; k < n->nparam && k < wasm_参数上限; k++)
                f->params[k] = n->params[k];
            f->body = n->arg;
            f->blockform = n->blockform;
            g_n函数++;
        }
        return;                                /* 函数不嵌套（编译期执法，跟 VM 同款） */
    }
    收函数遍(n->lhs); 收函数遍(n->rhs); 收函数遍(n->arg);
    for (Node *a = n->next; a; a = a->next) 收函数遍(a);
    for (Node *a = n->chain; a; a = a->chain) 收函数遍(a);
}

/* ---------- 字符串字面量 → 数据段 ---------- */
static int 登串(const char *s) {
    for (int k = 0; k < g_n串; k++)
        if (strcmp(g_串[k], s) == 0) return g_串址[k];
    if (g_n串 >= wasm_变量上限) return -1;
    
    int addr = (g_n串 == 0) ? wasm_内存首址 : g_串址[g_n串-1] + 4 + (int)strlen(g_串[g_n串-1]);
    addr = (addr + 3) & ~3;                    /* 4 字节对齐 */
    g_串[g_n串] = strdup(s);
    if (!g_串[g_n串]) return -1;
    g_串址[g_n串] = addr;
    g_n串++;
    return addr;
}

static void 发数据段(void) {
    if (g_n串 == 0) return;
    fprintf(g_out, "  ;; ── 字符串字面量（[len:4][utf8] 布局）──\n");
    for (int k = 0; k < g_n串; k++) {
        fprintf(g_out, "  (data (i32.const %d) \"", g_串址[k]);
        unsigned char len4[4] = { (unsigned char)(strlen(g_串[k]) & 0xff),
                                  (unsigned char)(((unsigned long)strlen(g_串[k]) >> 8) & 0xff),
                                  (unsigned char)(((unsigned long)strlen(g_串[k]) >> 16) & 0xff),
                                  (unsigned char)(((unsigned long)strlen(g_串[k]) >> 24) & 0xff) };
        for (int b = 0; b < 4; b++)
            fprintf(g_out, "\\%02x", len4[b]);
        for (const unsigned char *p = (const unsigned char *)g_串[k]; *p; p++) {
            if (*p == '"')  fprintf(g_out, "\\22");
            else if (*p == '\\') fprintf(g_out, "\\5c");
            else if (*p >= 0x20 && *p < 0x7f) fputc(*p, g_out);
            else fprintf(g_out, "\\%02x", *p);
        }
        fprintf(g_out, "\")  ;; \"%s\"\n", g_串[k]);
    }
}

/* ---------- 助手函数（每个模块固定生成）——类型分派在 WAT 里，不在宿主里 ---------- */
static void 发助手(void) {
    g_缩进 = 2;
    印("(func $istr (param $v i64) (result i32)");
    印("  (i64.eq (i64.and (local.get $v) (i64.const 0x7FFFC00000000000))");
    印("          (i64.const 0x7FF8400000000000)))");
    印("(func $isb (param $v i64) (result i32)");
    印("  (i64.eq (i64.and (local.get $v) (i64.const 0x7FFFC00000000000))");
    印("          (i64.const 0x7FF8800000000000)))");
    印("(func $boxb (param $b i32) (result i64)  ;; 0/1 → 假/真 箱");
    印("  (i64.or (i64.const 0x7FF8800000000000) (i64.extend_i32_u (local.get $b))))");
    印("(func $norm (param $v i64) (result i64)   ;; 交值归一成 真/假（跟 VM 同款）");
    印("  (call $boxb (call $tru (local.get $v))))");
    g_缩进 = 0;
}

/* ---------- 名字解析：函数内=局部优先，读可回落全局（跟 VM 局部槽制一致） ---------- */
static int 找局部(const char *name) {
    if (!f_在函数) return -1;
    for (int k = 0; k < f_n局部; k++)
        if (strcmp(f_局部[k], name) == 0) return k;
    return -1;
}
static int 登局部(const char *name) {
    if (f_n局部 >= 256) return -1;
    f_局部[f_n局部] = strdup(name);
    if (!f_局部[f_n局部]) return -1;
    return f_n局部++;
}

/* ---------- 表达式：产一段求 i64 箱子的 WAT ---------- */
static int 发表达式(const Node *n) {
    switch (n->type) {
    case ND_NUM:
        if (n->isBool) { 印("(call $boxb (i32.const %d))", (int)n->inum); return 0; }
        if (n->isInt) 印("(f64.const %lld)", n->inum);
        else 印("(f64.const %.17g)", n->num);
        印("(i64.reinterpret_f64)");
        return 0;
    case ND_STR: {
        int addr = 登串(n->name);
        if (addr < 0) return fail(n, "字符串字面量太多了（WASM 版上限 4096）");
        印("(i64.or (i64.const 0x7FF8400000000000) (i64.const %d))", addr);
        return 0;
    }
    case ND_VAR: {
        int l = 找局部(n->name);
        if (l >= 0) { 印("(local.get $l%d)", l); return 0; }
        int s = 找名(n->name);
        if (s < 0) return fail(n, "变量还没赋值就要用——先 x = 0 再说");
        印("(global.get $v%d)", s);
        return 0;
    }
    case ND_SET: {
        int l = 找局部(n->name);
        if (l >= 0) {
            if (发表达式(n->lhs)) return 1;
            印("(local.set $l%d)", l);
            印("(local.get $l%d)", l);       /* 赋值是表达式，交值（跟 VM 手感一致） */
            return 0;
        }
        int s = 找名(n->name);
        if (s < 0) {
            if (f_在函数) {                  /* 函数内新名字 = 新局部（跟 VM 局部槽制一致） */
                l = 登局部(n->name);
                if (l < 0) return fail(n, "函数里局部变量太多了（上限 256）");
                if (发表达式(n->lhs)) return 1;
                印("(local.set $l%d)", l);
                印("(local.get $l%d)", l);
                return 0;
            }
            s = 登名(n->name);
            if (s < 0) return fail(n, "变量太多了（WASM 版上限 4096）");
        }
        if (发表达式(n->lhs)) return 1;
        印("(global.set $v%d)", s);
        印("(global.get $v%d)", s);
        return 0;
    }
    case ND_NEG:
        if (发表达式(n->lhs)) return 1;
        印("(i64.reinterpret_f64 (f64.neg (f64.reinterpret_i64)))");
        return 0;
    case ND_BIN: {
        if (n->op == TK_AND) {              /* 且：左假右不算——block/br_if 裸写法（折叠式若再踩坑） */
            if (发表达式(n->lhs)) return 1;
            印("(local.set $t)");            /* $main 与函数都备了临时 $t */
            印("(block (result i64)");
            g_缩进 += 2;
            印("  (call $boxb (i32.const 0))");  /* 备好假箱 */
            印("  (call $tru (local.get $t))");
            印("  i32.eqz");
            印("  br_if 0");                     /* 左假（取反后真）→ 带假箱出块，右不算 */
            印("  drop");
            if (发表达式(n->rhs)) return 1;
            印("  (call $norm)");
            g_缩进 -= 2;
            印(")");
            return 0;
        }
        if (n->op == TK_OR) {               /* 或者：左真右不算（V0.8 抓的短路老虫，这里天生短路） */
            if (发表达式(n->lhs)) return 1;
            印("(local.set $t)");
            印("(block (result i64)");
            g_缩进 += 2;
            印("  (call $boxb (i32.const 1))");  /* 备好真箱 */
            印("  (call $tru (local.get $t))");
            印("  br_if 0");                     /* 左真 → 带真箱出块，右不算 */
            印("  drop");
            if (发表达式(n->rhs)) return 1;
            印("  (call $norm)");
            g_缩进 -= 2;
            印(")");
            return 0;
        }
        if (n->op == TK_POW) {              /* 幂：宿主 import（WAT 没有幂指令） */
            if (发表达式(n->lhs)) return 1;
            印("(f64.reinterpret_i64)");
            if (发表达式(n->rhs)) return 1;
            印("(f64.reinterpret_i64)");
            印("call $powf");
            印("i64.reinterpret_f64");
            return 0;
        }
        if (n->op == TK_ADD) {
            if (发表达式(n->lhs)) return 1;
            if (发表达式(n->rhs)) return 1;
            印("(call $add)");
            return 0;
        }
        {
            const char *w = NULL;
            int needs_helpers = 0;
            switch (n->op) {
            case TK_SUB: w = "f64.sub"; break;
            case TK_MUL: w = "f64.mul"; break;
            case TK_DIV: w = "f64.div"; break;
            case TK_EQ: case TK_NE: case TK_LT: case TK_GT:
            case TK_LE: case TK_GE: needs_helpers = 1; break;
            case TK_IDIV: case TK_MOD: needs_helpers = 2; break;
            default: return fail(n, "这个运算符 WASM 版还不认");
            }
            if (needs_helpers == 0) {       /* 纯 f64 双目：转换紧跟操作数（栈是后进先出，晚转会把别人的结果弹掉） */
                if (发表达式(n->lhs)) return 1;
                印("(f64.reinterpret_i64)");
                if (发表达式(n->rhs)) return 1;
                印("(f64.reinterpret_i64)");
                印("%s", w);
                印("i64.reinterpret_f64");
                return 0;
            }
            if (needs_helpers == 1) {       /* 比较：$eq/$ne 直发，其余过 $cmp */
                if (n->op == TK_EQ || n->op == TK_NE) {
                    if (发表达式(n->lhs)) return 1;
                    if (发表达式(n->rhs)) return 1;
                    印("(call $%s)", (n->op == TK_EQ) ? "eq" : "ne");
                    return 0;
                }
                if (发表达式(n->lhs)) return 1;
                if (发表达式(n->rhs)) return 1;
                印("(call $cmp)");
                {
                    const char *t = (n->op == TK_LT) ? "i32.lt_s"
                                  : (n->op == TK_GT) ? "i32.gt_s"
                                  : (n->op == TK_LE) ? "i32.le_s" : "i32.ge_s";
                    印("(call $boxb (%s (i32.const 0)))", t);
                }
                return 0;
            }
            /* 整除/模：执法后 i64 整除（符号语义跟 C/VM 一致：商向零、余随被除数） */
            if (发表达式(n->lhs)) return 1;
            if (发表达式(n->rhs)) return 1;
            印("(call $idivmod (i32.const %d))", (n->op == TK_IDIV) ? 0 : 1);
            return 0;
        }
    }
    case ND_CALL: {                         /* 参数链挂在 next（V0.8 血泪 11 的表亲） */
        const char *fn = n->name;
        int nargs = 0;
        for (Node *a = n->chain; a; a = a->next) nargs++;   /* chain 起头 next 兄弟 */

        if (strcmp(fn, "长度") == 0 && nargs == 1) {
            if (发表达式(n->chain)) return 1;
            印("(call $strlenbox)");
            return 0;
        }
        if (strcmp(fn, "文本") == 0 && nargs == 1) {
            if (发表达式(n->chain)) return 1;
            印("(call $text)");
            return 0;
        }
        if (strcmp(fn, "阶乘") == 0 && nargs == 1) {
            if (发表达式(n->chain)) return 1;
            印("(call $fact)");
            return 0;
        }
        int fi = 找函数(fn);
        if (fi < 0) {
            /* V1.0：标准库在 WASM 侧——编译期诚实拦截，指路终端版（不埋运行期哑弹） */
            if (strcmp(fn, "读") == 0 || strcmp(fn, "读数") == 0 ||
                strcmp(fn, "打开") == 0 || strcmp(fn, "写") == 0 || strcmp(fn, "行读") == 0 || strcmp(fn, "关") == 0) {
                static char emsg3[200];
                snprintf(emsg3, sizeof emsg3,
                    "%s 是标准库的输入输出分册——浏览器里没有键盘和文件，这条路只在终端版（./明）走得通", fn);
                return fail(n, emsg3);
            }
            if (明_标准库认(fn, nargs)) {
                static char emsg4[200];
                snprintf(emsg4, sizeof emsg4,
                    "%s 是标准库分册——WASM 出口暂收 阶乘/长度/文本，其余回终端版跑：./明 文件.ming", fn);
                return fail(n, emsg4);
            }
            static char emsg2[160]; snprintf(emsg2, sizeof emsg2, "没有叫“%s”的函数——WASM 版内建只有 阶乘/长度/文本", fn); return fail(n, emsg2);
        }
        if (nargs != g_函数[fi].nparam) {
            static char emsg[128];
            snprintf(emsg, sizeof emsg, "函数 %s 要 %d 个参数，给了 %d 个", fn, g_函数[fi].nparam, nargs);
            return fail(n, emsg);
        }
        for (Node *a = n->chain; a; a = a->next)
            if (发表达式(a)) return 1;
        印("(call $f%d)", fi);
        return 0;
    }
    case ND_IF: {                           /* 单行式 若…则…否则…：表达式带值 */
        if (发表达式(n->lhs)) return 1;
        印("(call $tru)");
        印("if (result i64)");
        g_缩进 += 2;
        if (发表达式(n->rhs)) return 1;
        印("else");
        if (发表达式(n->arg)) return 1;
        g_缩进 -= 2;
        印("end");
        return 0;
    }
    default:
        return fail(n, "这句 WASM 后端 V0.9 还不收——列表/字典不在版图，数值/字符串/函数都可以");
    }
}

static int 发链环(const Node *c);

/* ---------- 语句：产一串 WAT（无值） ---------- */
static int 发语句(const Node *n) {
    switch (n->type) {
    case ND_SET:
    case ND_CALL:
    case ND_NUM:                        /* 裸表达式语句（如 (1加2)乘4 / 赋值）：求值后弃值 */
    case ND_STR:
    case ND_VAR:
    case ND_BIN:
    case ND_NEG:
    case ND_IF:
        if (n->type == ND_NUM && n->isBool) return 0;   /* 裸 真/假 无所谓 */
        if (发表达式(n)) return 1;
        印("drop");
        return 0;
    case ND_PRINT: {                    /* 打印 表达式：交宿主 import（按箱子分派格式） */
        /* V1.0.1：多参（chain 链）逐个交宿主打印——wasm 宿主逐值换行，与终端的空格连接有差异，演示场景无碍 */
        if (发表达式(n->lhs)) return 1;
        印("(call $print)");
        for (const Node *a = n->chain; a; a = a->next) {
            if (发表达式(a)) return 1;
            印("(call $print)");
        }
        return 0;
    }
    case ND_RET:
        if (发表达式(n->lhs)) return 1;
        印("return");
        return 0;
    case ND_IFS: {                      /* 块式 若 / 否则若链 / 否则：每环一个 if，各配一个 end */
        if (发链环(n)) return 1;
        return 0;
    }
    case ND_WHILE:                      /* 当 条件：块体 */
    case ND_UNTIL: {                    /* 直到 条件：块体（条件取反） */
        int 环 = g_环计数++;
        if (g_环深 >= 64) return fail(n, "循环嵌套太深（上限 64 层）");
        g_环栈[g_环深++] = 环;
        印("(block $exit%d", 环);
        g_缩进 += 2;
        印("(loop $loop%d", 环);
        g_缩进 += 2;
        if (发表达式(n->lhs)) return 1;
        印("(call $tru)");
        if (n->type == ND_WHILE) 印("i32.eqz");   /* 当：条件假才继续；直到：条件真就出 */
        印("br_if $exit%d", 环);
        {
            const Node *body = n->rhs;
            if (body->type == ND_BLOCK) {
                for (const Node *st = body->lhs; st; st = st->chain)
                    if (发语句(st)) return 1;
            } else if (发语句(body)) return 1;
        }
        印("br $loop%d", 环);
        g_缩进 -= 2;
        印("))");
        g_环深--;
        return 0;
    }
    case ND_BREAK:
        if (g_环深 == 0) return fail(n, "停 只能写在循环里");
        印("br $出%d", g_环栈[g_环深-1]);
        return 0;
    case ND_CONTINUE:
        if (g_环深 == 0) return fail(n, "跳过 只能写在循环里");
        印("br $环%d", g_环栈[g_环深-1]);
        return 0;
    case ND_DEF:
        return 0;                       /* 定义在收函数遍已处理，主体不重发 */
    case ND_FOREACH:
        return fail(n, "遍历 要配合列表/字典——WASM 版 V0.9 不收，VM 版全支持");
    case ND_SETIDX:
        return fail(n, "下标赋值 要配合列表/字典——WASM 版 V0.9 不收，VM 版全支持");
    default:
        return fail(n, "这句 WASM 后端 V0.9 还不收——数值/字符串/函数/控制流都可以");
    }
}

/* ---------- 函数定义 → (func $fN ...) ---------- */
static int 收局部名(const Node *n, int nparam, char **params) {
    if (!n) return 0;
    if (n->type == ND_SET || n->type == ND_SETIDX) {
        const char *nm = n->name;
        int 已有 = 0;
        for (int k = 0; k < f_n局部 && !已有; k++)
            if (strcmp(f_局部[k], nm) == 0) 已有 = 1;
        for (int k = 0; k < nparam && !已有; k++)
            if (strcmp(params[k], nm) == 0) 已有 = 1;
        if (!已有 && f_n局部 < 256) {
            f_局部[f_n局部] = strdup(nm);
            if (f_局部[f_n局部]) f_n局部++;
        }
    }
    收局部名(n->lhs, nparam, params);
    收局部名(n->rhs, nparam, params);
    收局部名(n->arg, nparam, params);
    for (Node *a = n->next; a; a = a->next) 收局部名(a, nparam, params);
    for (Node *a = n->chain; a; a = a->chain) 收局部名(a, nparam, params);
    return 0;
}

static int 发函数(int fi) {
    W函数 *f = &g_函数[fi];
    f_在函数 = 1;
    f_n局部 = 0;
    /* 局部名册：参数先入座（顺序即槽号），再收函数体里的赋值名 */
    for (int k = 0; k < f->nparam; k++) {
        if (f_n局部 >= 256) return fail((const Node *)f->body, "参数太多了（WASM 版上限 256）");
        f_局部[f_n局部] = strdup(f->params[k]);
        if (!f_局部[f_n局部]) return fail((const Node *)f->body, "内存不够了");
        f_n局部++;
    }
    收局部名(f->body, f->nparam, f->params);
    印("  (func $f%d", fi);
    for (int k = 0; k < f->nparam; k++) 印("    (param $l%d i64)  ;; param", k, f->params[k]);
    印("    (result i64)  ;; function");
    for (int k = f->nparam; k < f_n局部; k++) 印("    (local $l%d i64)  ;; local", k);
    印("    (local $t i64)");
    g_缩进 = 4;
    if (f->blockform) {
        const Node *body = f->body;
        for (const Node *st = body->lhs; st; st = st->chain)
            if (发语句(st)) return 1;
        /* 走完没返回 → 栈空出函数 = 陷阱（跟 VM 运行期报错对应，宿主翻译成人话） */
    } else {
        if (发表达式(f->body)) return 1;
        印("return");
    }
    g_缩进 = 0;
    印("  )");
    f_在函数 = 0;
    return 0;
}

/* ---------- 若链环：每环一个 if、各配一个 end（否则若 = else 里套下一环） ---------- */
static int 发块体(const Node *body) {
    if (body->type == ND_BLOCK) {
        for (const Node *st = body->lhs; st; st = st->chain)
            if (发语句(st)) return 1;
        return 0;
    }
    return 发语句(body);
}
static int 发链环(const Node *c) {
    if (发表达式(c->lhs)) return 1;
    印("(call $tru)");
    印("if");
    g_缩进 += 2;
    if (发块体(c->rhs)) return 1;
    g_缩进 -= 2;
    if (c->arg && c->arg->type == ND_IFS) {
        印("else");
        g_缩进 += 2;
        if (发链环(c->arg)) return 1;    /* 否则若：下一环整体挂进 else */
        g_缩进 -= 2;
    } else if (c->arg) {
        印("else");
        g_缩进 += 2;
        if (发块体(c->arg)) return 1;
        g_缩进 -= 2;
    }
    印("end");
    return 0;
}

/* ---------- 第三批助手：整除/模、串长度、阶乘、非 等 ---------- */
static void 发助手2(void) {
    g_缩进 = 2;
    印("(func $tru (param $v i64) (result i32)   ;; truthy：空串假非空真、非零即真（跟 VM 逐字一致）");
    印("  (local $r i32) (local $s i32)");
    印("  (local.set $r (i32.const 0))");
    印("  (local.set $s (call $istr (local.get $v)))");
    印("  (local.get $s)");
    印("  (if");
    印("    (then");
    印("      (local.set $r (i32.gt_u (i32.load (i32.wrap_i64 (i64.and (local.get $v) (i64.const 0xFFFFFFFF)))) (i32.const 0)))");
    印("    )");
    印("    (else");
    印("      (local.set $s (call $isb (local.get $v)))");
    印("      (local.get $s)");
    印("      (if");
    印("        (then (local.set $r (i32.wrap_i64 (i64.and (local.get $v) (i64.const 1)))))");
    印("        (else (local.set $r (f64.ne (f64.reinterpret_i64 (local.get $v)) (f64.const 0))))");
    印("      )");
    印("    )");
    印("  )");
    印("  (local.get $r)");
    印(")");
    印("(func $integral (param $x f64) (result i32)   ;; |x|<2^53 且 x==trunc(x)");
    印("  (i32.and (f64.lt (f64.abs (local.get $x)) (f64.const 9007199254740992)) (f64.eq (local.get $x) (f64.trunc (local.get $x))))");
    印(")");
    印("(func $isint (param $v i64) (result i32)   ;; is-int");
    印("  (if (result i32) (call $isb (local.get $v))");
    印("    (then (i32.const 0))");
    印("    (else (call $integral (f64.reinterpret_i64 (local.get $v))))))");
    印("(func $add (param $a i64) (param $b i64) (result i64)   ;; 串+串=拼接 数+数=f64.add 混搭=陷阱");
    印("  (local $sa i32) (local $sb i32)");
    印("  (local.set $sa (call $istr (local.get $a)))");
    印("  (local.set $sb (call $istr (local.get $b)))");
    印("  (local.get $sa) (local.get $sb) (i32.and)");
    印("  (if");
    印("    (then (return (call $concat (local.get $a) (local.get $b))))");
    印("  )");
    印("  (local.get $sa) (i32.eqz) (local.get $sb) (i32.eqz) (i32.and)");
    印("  (if");
    印("    (then (return (i64.reinterpret_f64 (f64.add (f64.reinterpret_i64 (local.get $a)) (f64.reinterpret_i64 (local.get $b))))))");
    印("  )");
    印("  unreachable");
    印(")");
    印("(func $eq (param $a i64) (param $b i64) (result i64)   ;; 深等：串比内容 布尔比箱 数比值 混搭=假");
    印("  (local $sa i32) (local $sb i32) (local $ba i32) (local $bb i32)");
    印("  (local.set $sa (call $istr (local.get $a)))");
    印("  (local.set $sb (call $istr (local.get $b)))");
    印("  (local.set $ba (call $isb (local.get $a)))");
    印("  (local.set $bb (call $isb (local.get $b)))");
    印("  (local.get $sa) (local.get $sb) (i32.and)");
    印("  (if");
    印("    (then (return (call $boxb (i32.eqz (call $scmp (local.get $a) (local.get $b))))))");
    印("  )");
    印("  (local.get $ba) (local.get $bb) (i32.and)");
    印("  (if");
    印("    (then (return (call $boxb (i64.eq (local.get $a) (local.get $b)))))");
    印("  )");
    印("  (local.get $sa) (local.get $sb) (i32.or)");
    印("  (if (then (return (call $boxb (i32.const 0)))))");
    印("  (local.get $ba) (local.get $bb) (i32.or)");
    印("  (if (then (return (call $boxb (i32.const 0)))))");
    印("  (return (call $boxb (f64.eq (f64.reinterpret_i64 (local.get $a)) (f64.reinterpret_i64 (local.get $b)))))");
    印(")");
    印("(func $cmp (param $a i64) (param $b i64) (result i32)   ;; -1/0/1 串=strcmp序 混搭=陷阱");
    印("  (local $sa i32) (local $sb i32) (local $x f64) (local $y f64)");
    印("  (local.set $sa (call $istr (local.get $a)))");
    印("  (local.set $sb (call $istr (local.get $b)))");
    印("  (local.set $x (f64.reinterpret_i64 (local.get $a)))");
    印("  (local.set $y (f64.reinterpret_i64 (local.get $b)))");
    印("  (local.get $sa) (local.get $sb) (i32.and)");
    印("  (if");
    印("    (then (return (call $scmp (local.get $a) (local.get $b))))");
    印("  )");
    印("  (local.get $sa) (local.get $sb) (i32.or)");
    印("  (if (then unreachable))");
    印("  (if (f64.lt (local.get $x) (local.get $y))");
    印("    (then (i32.const -1) (return))");
    印("  )");
    印("  (if (f64.gt (local.get $x) (local.get $y))");
    印("    (then (i32.const 1) (return))");
    印("  )");
    印("  (i32.const 0)");
    印(")");
    印("(func $idivmod (param $a i64) (param $b i64) (param $mode i32) (result i64)   ;; 整除=0 / 模=1（执法后 i64 整算，符号跟 C/VM 同款）");
    印("  (local $x f64) (local $y f64)");
    印("  (local.set $x (f64.reinterpret_i64 (local.get $a)))");
    印("  (local.set $y (f64.reinterpret_i64 (local.get $b)))");
    印("  (if (call $isb (local.get $a)) (then unreachable))");
    印("  (if (call $isb (local.get $b)) (then unreachable))");
    印("  (if (i32.eqz (call $integral (local.get $x))) (then unreachable))   ;; 整除只对整数（跟 VM 同条款）");
    印("  (if (i32.eqz (call $integral (local.get $y))) (then unreachable))");
    印("  (if (f64.eq (local.get $y) (f64.const 0)) (then unreachable))       ;; 除数0 → 陷阱（宿主报人话）");
    印("  (local.get $mode)");
    印("  (if");
    印("    (then (return (i64.reinterpret_f64 (f64.convert_i64_s (i64.rem_s (i64.trunc_sat_f64_s (local.get $x)) (i64.trunc_sat_f64_s (local.get $y)))))))");
    印("    (else (return (i64.reinterpret_f64 (f64.convert_i64_s (i64.div_s (i64.trunc_sat_f64_s (local.get $x)) (i64.trunc_sat_f64_s (local.get $y)))))))");
    印("  )");
    印("  unreachable");
    印(")");
    印("(func $charlen (param $ptr i32) (result i32)   ;; UTF-8 codepoint count (VM parity)");
    印("  (local $len i32) (local $k i32) (local $n i32)");
    印("  (local.set $len (i32.load (local.get $ptr)))");
    印("  (block");
    印("    (loop");
    印("      (br_if 1 (i32.ge_u (local.get $k) (local.get $len)))");
    印("      (if (i32.ne (i32.and (i32.load8_u (i32.add (i32.add (local.get $ptr) (i32.const 4)) (local.get $k))) (i32.const 0xC0)) (i32.const 0x80))");
    印("        (then (local.set $n (i32.add (local.get $n) (i32.const 1)))))");
    印("      (local.set $k (i32.add (local.get $k) (i32.const 1)))");
    印("      (br 0)");
    印("    )");
    印("  )");
    印("  (local.get $n))");
    印("(func $strlenbox (param $v i64) (result i64)   ;; char count (VM parity)");
    印("  (if (i32.eqz (call $istr (local.get $v))) (then unreachable))");
    印("  (i64.reinterpret_f64 (f64.convert_i32_u");
    印("    (call $charlen (i32.wrap_i64 (i64.and (local.get $v) (i64.const 0xFFFFFFFF)))))))");
    印("(func $fact (param $v i64) (result i64)   ;; 阶乘(n)：1≤n≤20（跟 VM 同条款）");
    印("  (local $n i64) (local $acc i64)");
    印("  (if (i32.eqz (call $isint (local.get $v))) (then unreachable))");
    印("  (local.set $n (i64.trunc_sat_f64_s (f64.reinterpret_i64 (local.get $v))))");
    印("  (if (i64.lt_s (local.get $n) (i64.const 1)) (then unreachable))");
    印("  (if (i64.gt_s (local.get $n) (i64.const 20)) (then unreachable))");
    印("  (local.set $acc (i64.const 1))");
    印("  (block");
    印("    (loop");
    印("      (br_if 1 (i64.lt_s (local.get $n) (i64.const 2)))");
    印("      (local.set $acc (i64.mul (local.get $acc) (local.get $n)))");
    印("      (local.set $n (i64.sub (local.get $n) (i64.const 1)))");
    印("      (br 0)");
    印("    )");
    印("  )");
    印("  (i64.reinterpret_f64 (f64.convert_i64_s (local.get $acc)))");
    印(")");
    印("(func $ne (param $a i64) (param $b i64) (result i64)   ;; 非(深等)");
    印("  (call $boxb (i32.eqz (i32.wrap_i64 (i64.and (call $eq (local.get $a) (local.get $b)) (i64.const 1))))))");
    g_缩进 = 0;
}

/* ---------- 预登记字符串字面量（数据段要先定位，$heap 才有初值） ---------- */
static void 预登记串遍(const Node *n) {
    if (!n) return;
    if (n->type == ND_STR) 登串(n->name);
    预登记串遍(n->lhs); 预登记串遍(n->rhs); 预登记串遍(n->arg);
    for (Node *a = n->next; a; a = a->next) 预登记串遍(a);
    for (Node *a = n->chain; a; a = a->chain) 预登记串遍(a);
}

/* 消毒：wabt 词法器对个别多字节字符（如「上」）会炸——注释区非 ASCII 一律变 '?'。
 * 字符串字面量在数据段里已全部 \xx 转义，不在消毒范围（按引号状态判断）。 */
static void 消毒注释(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)n + 1);
    if (!buf) { fclose(f); return; }
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) { free(buf); fclose(f); return; }
    fclose(f);
    int inq = 0;
    for (long k = 0; k < n; k++) {
        if (buf[k] == '"') inq = !inq;
        else if (!inq && (unsigned char)buf[k] >= 0x80) buf[k] = '?';
    }
    f = fopen(path, "wb");
    if (f) { fwrite(buf, 1, (size_t)n, f); fclose(f); }
    free(buf);
}

/* ---------- 出口：整棵树 → xxx.wat ---------- */
int wasm导出(const Node *prog, const char *outpath, int *errLine, const char **errMsg) {
    g_out = fopen(outpath, "w");
    if (!g_out) { *errMsg = "写不了 .wat 文件"; *errLine = 0; return 1; }
    g_errMsg = NULL; g_errLine = 0;
    g_n名 = 0; g_n函数 = 0; g_环计数 = 0; g_环深 = 0;

    for (const Node *st = prog->lhs; st; st = st->chain) {
        收名遍(st);
        收函数遍(st);
    }
    for (const Node *st = prog->lhs; st; st = st->chain) 预登记串遍(st);
    g_堆顶 = wasm_内存首址;
    for (int k = 0; k < g_n串; k++) {
        int 尾 = g_串址[k] + 4 + (int)strlen(g_串[k]);
        if (尾 > g_堆顶) g_堆顶 = 尾;
    }
    g_堆顶 = (g_堆顶 + 3) & ~3;

    fprintf(g_out, "(module\n");
    fprintf(g_out, "  ;; 明语言 V1.0 —— 中文思维直达的系统级语言 · WASM 后端（浮点/字符串/函数）\n");
    fprintf(g_out, "  (import \"ming\" \"print\" (func $print (param i64)))\n");
    fprintf(g_out, "  (import \"ming\" \"concat\" (func $concat (param i64 i64) (result i64)))\n");
    fprintf(g_out, "  (import \"ming\" \"scmp\" (func $scmp (param i64 i64) (result i32)))\n");
    fprintf(g_out, "  (import \"ming\" \"text\" (func $text (param i64) (result i64)))\n");
    fprintf(g_out, "  (import \"ming\" \"powf\" (func $powf (param f64 f64) (result f64)))\n");
    fprintf(g_out, "  (import \"ming\" \"mem\" (memory 1))\n");
    fprintf(g_out, "  (import \"ming\" \"heap\" (global $heap (mut i32)))  ;; 宿主拼接堆顶\n");
    for (int k = 0; k < g_n名; k++)
        fprintf(g_out, "  (global $v%d (mut i64) (i64.const 0))  ;; %s\n", k, g_名字[k]);

    发助手();
    发助手2();

    fprintf(g_out, "  (func $main (local $t i64)\n");
    g_缩进 = 4;
    for (const Node *st = prog->lhs; st; st = st->chain)
        if (发语句(st)) goto 出错;
    g_缩进 = 0;
    fprintf(g_out, "  )\n");
    fprintf(g_out, "  (start $main)\n");
    for (int fi = 0; fi < g_n函数; fi++)
        if (发函数(fi)) goto 出错;
    发数据段();
    {   /* 堆顶指针放内存 8 号位（宿主 start 段执行中要读，不能等导出） */
        fprintf(g_out, "  (data (i32.const 8) \"\\%02x\\%02x\\%02x\\%02x\")  ;; heap init\n",
                g_堆顶 & 0xff, (g_堆顶 >> 8) & 0xff, (g_堆顶 >> 16) & 0xff, (g_堆顶 >> 24) & 0xff);
    }
    fprintf(g_out, ")\n");
    fclose(g_out);
    消毒注释(outpath);
    *errMsg = NULL; *errLine = 0;
    return 0;

出错:
    fclose(g_out);
    *errMsg = g_errMsg;
    *errLine = g_errLine;
    return 1;
}

void wasm清空(void) {
    for (int k = 0; k < g_n名; k++) free(g_名字[k]);
    g_n名 = 0;
    for (int k = 0; k < g_n串; k++) free(g_串[k]);
    g_n串 = 0;
    for (int k = 0; k < g_n函数; k++) {
        /* params/body 所有权在语法树那边，这里只清后端自有的局部名册 */
        for (int j = 0; j < f_n局部; j++) free(f_局部[j]);
        f_n局部 = 0;
    }
}
