/* 后端.c —— V5.0（重做·补件夜）：C 后端（cfront 路线）+ 明值运行时
 * 明源 AST → C99（中文标识符直出）+ 自带明值运行时 → 系统 gcc → 独立 ELF。
 * 明值 = {型, 数(double), 串(char*), 列(列*), 典(典*)}——动态分派（对拍真机语义）。
 * 首版值域：数（53 位精度）/串/数值列表/数值字典。拒收：嵌套函数（闭包）。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "明.h"

/* ---------- 名字改写：全局 g_ / 函数 F_ / 局部 v_ ---------- */
static void 汇名(char *buf, int cap, const char *前, const Node *n) {
    snprintf(buf, (size_t)cap, "%s%s", 前, n->name ? n->name : "无名");
}

/* ---------- 名册（赋值名收集） ---------- */
typedef struct { char 名[96][128]; int n; } 名册;
static 名册 g_函名集;   /* 顶层函数名集（ND_CALL：直调 vs 闭调用分派） */
static int 名册有(名册 *r, const char *s) {
    for (int k = 0; k < r->n; k++) if (strcmp(r->名[k], s) == 0) return 1;
    return 0;
}
static void 名册收(名册 *r, const char *s) {
    if (r->n >= 96 || 名册有(r, s)) return;
    snprintf(r->名[r->n++], 128, "%s", s);
}
/* 0.5 可变捕获写路由：赋值名∈外层可见名 → 不进内局部（路由 env 写穿）。
 * 与 VM 三路（局部/外名/新名）语义一致：新名=内局部，外名=捕获写。 */
static void 收赋值名外排(const Node *n, 名册 *r, const 名册 *外) {
    if (!n) return;
    switch (n->type) {
    case ND_SET:
        if (!名册有((名册 *)外, n->name)) 名册收(r, n->name);
        收赋值名外排(n->lhs, r, 外); break;
    case ND_SETIDX: 收赋值名外排(n->lhs, r, 外); 收赋值名外排(n->rhs, r, 外); break;
    case ND_BIN: case ND_NEG: 收赋值名外排(n->lhs, r, 外); 收赋值名外排(n->rhs, r, 外); break;
    case ND_IF: 收赋值名外排(n->lhs, r, 外); 收赋值名外排(n->rhs, r, 外); 收赋值名外排(n->arg, r, 外); break;
    case ND_CALL: for (const Node *a = n->chain; a; a = a->next) 收赋值名外排(a, r, 外); break;
    case ND_BLOCK: for (const Node *st = n->lhs; st; st = st->chain) 收赋值名外排(st, r, 外); break;
    case ND_IFS: 收赋值名外排(n->lhs, r, 外); 收赋值名外排(n->rhs, r, 外); 收赋值名外排(n->arg, r, 外); break;
    default:
        if (n->type == ND_FOREACH && n->name) {
            if (!名册有((名册 *)外, n->name)) 名册收(r, n->name);
        }
        收赋值名外排(n->lhs, r, 外); 收赋值名外排(n->rhs, r, 外); 收赋值名外排(n->arg, r, 外);
        if (n->type == ND_CALL) for (const Node *a = n->arg; a; a = a->next) 收赋值名外排(a, r, 外);
        break;
    }
}

static void 收赋值名(const Node *n, 名册 *r) {
    if (!n) return;
    switch (n->type) {
    case ND_SET: 名册收(r, n->name); 收赋值名(n->lhs, r); break;
    case ND_SETIDX: 收赋值名(n->lhs, r); 收赋值名(n->rhs, r); break;
    case ND_BIN: case ND_NEG: 收赋值名(n->lhs, r); 收赋值名(n->rhs, r); break;
    case ND_IF: 收赋值名(n->lhs, r); 收赋值名(n->rhs, r); 收赋值名(n->arg, r); break;
    case ND_CALL: for (const Node *a = n->chain; a; a = a->next) 收赋值名(a, r); break;
    case ND_BLOCK: for (const Node *st = n->lhs; st; st = st->chain) 收赋值名(st, r); break;
    case ND_IFS: 收赋值名(n->lhs, r); 收赋值名(n->rhs, r); 收赋值名(n->arg, r); break;
    case ND_WHILE: case ND_UNTIL: case ND_FOREACH:
        收赋值名(n->lhs, r); 收赋值名(n->rhs, r); 收赋值名(n->arg, r);
        if (n->type == ND_FOREACH && n->name) 名册收(r, n->name);   /* 遍历变量也是赋值名 */
        break;
    case ND_RET: 收赋值名(n->lhs, r); break;
    case ND_PRINT: 收赋值名(n->lhs, r); break;
    case ND_LIST: case ND_DICT:
        for (const Node *a = n->arg; a; a = a->next) 收赋值名(a, r); break;
    case ND_DEF: 收赋值名(n->arg, r); break;
    default: break;
    }
}

static int 语句块(FILE *f, const Node *blk, int 深, const 名册 *局部, const 名册 *捕获, int *errLine);

static void 收深层名册(const Node *blk, 名册 *册);

/* ---------- 引用名收集（闭包捕获分析：内函数体里用了哪些名字） ---------- */
static void 收引用名(const Node *n, 名册 *r) {
    if (!n) return;
    switch (n->type) {
    case ND_VAR: 名册收(r, n->name); break;
    case ND_SET: 名册收(r, n->name); 收引用名(n->lhs, r); break;
    case ND_SETIDX: 收引用名(n->lhs, r); 收引用名(n->rhs, r); break;
    case ND_BIN: case ND_NEG: 收引用名(n->lhs, r); 收引用名(n->rhs, r); break;
    case ND_IF: 收引用名(n->lhs, r); 收引用名(n->rhs, r); 收引用名(n->arg, r); break;
    case ND_CALL: for (const Node *a = n->chain; a; a = a->next) 收引用名(a, r); break;
    case ND_INDEX: 收引用名(n->lhs, r); 收引用名(n->rhs, r); break;
    case ND_LIST: case ND_DICT:
        for (const Node *a = n->arg; a; a = a->next) 收引用名(a, r); break;
    case ND_BLOCK: for (const Node *st = n->lhs; st; st = st->chain) 收引用名(st, r); break;
    case ND_IFS: case ND_WHILE: case ND_UNTIL: case ND_FOREACH:
        收引用名(n->lhs, r); 收引用名(n->rhs, r); 收引用名(n->arg, r);
        if (n->type == ND_FOREACH && n->name) 名册收(r, n->name);
        break;
    case ND_RET: 收引用名(n->lhs, r); break;
    case ND_PRINT: 收引用名(n->lhs, r); break;
    case ND_DEF:   /* 内函数体整体也收集（捕获=用即收——含嵌套引用） */
        for (int k = 0; k < n->nparam; k++) 名册收(r, n->params[k]);
        收引用名(n->arg, r); break;
    default: break;
    }
}

/* ---------- 表达式发射（明值口径） ---------- */
static int 表达(FILE *f, const Node *n, int 深, const 名册 *局部, const 名册 *捕获, int *errLine);

static int 表达二元(FILE *f, const Node *n, const char *函, int 深, const 名册 *局部, const 名册 *捕获, int *errLine) {
    fprintf(f, "明_%s(", 函);
    if (表达(f, n->lhs, 深, 局部, 捕获, errLine)) return 1;
    fputs(", ", f);
    if (表达(f, n->rhs, 深, 局部, 捕获, errLine)) return 1;
    fputs(")", f);
    return 0;
}

static int 表达(FILE *f, const Node *n, int 深, const 名册 *局部, const 名册 *捕获, int *errLine) {
    char buf[192];
    if (!n) { *errLine = 0; return 1; }
    switch (n->type) {
    case ND_NUM:
        if (n->isBool) fprintf(f, "明_真值(%d)", n->num ? 1 : 0);
        else if (n->isInt) fprintf(f, "明_数(%lld.0)", (long long)n->inum);
        else fprintf(f, "明_数(%.17g)", n->num);
        return 0;
    case ND_STR:
        fprintf(f, "明_串(\"");
        {   /* 转义：\ 和 " */
            for (const char *p = n->name; p && *p; p++) {
                if (*p == '\\' || *p == '"') fputc('\\', f);
                fputc(*p, f);
            }
        }
        fputs("\")", f);
        return 0;
    case ND_CALLEX: {   /* 0.5 链调：callee 求值→闭值→明_调（内联嵌套——括号序安全） */
        { int argc = 0;
          for (const Node *a = n->chain; a; a = a->next) argc++;
          if (argc > 3) { *errLine = n->line; return 1; }
          fprintf(f, "明_调(");
          if (表达(f, n->arg, 深, 局部, 捕获, errLine)) return 1;
          int k = 0;
          for (const Node *a = n->chain; a; a = a->next) { fputs(", ", f); if (表达(f, a, 深, 局部, 捕获, errLine)) return 1; k++; }
          for (; k < 3; k++) fputs(", 明_数(0.0)", f);
          fputs(")", f); }
        return 0;
    }
    case ND_VAR:
        if (捕获 && 名册有((名册 *)捕获, n->name)) { fprintf(f, "e->cap_%s", n->name); return 0; }
        汇名(buf, sizeof buf, 名册有((名册 *)局部, n->name) ? "v_" : "g_", n);
        fputs(buf, f);
        return 0;
    case ND_SET:
        if (捕获 && 名册有((名册 *)捕获, n->name)) { fprintf(f, "(e->cap_%s = ", n->name); if (表达(f, n->lhs, 深, 局部, 捕获, errLine)) return 1; fputs(")", f); return 0; }
        汇名(buf, sizeof buf, 名册有((名册 *)局部, n->name) ? "v_" : "g_", n);
        fprintf(f, "(%s = ", buf);
        if (表达(f, n->lhs, 深, 局部, 捕获, errLine)) return 1;
        fputs(")", f);
        return 0;
    case ND_NEG:
        if (n->op == TK_NOT) { fputs("明_非(", f); if (表达(f, n->lhs, 深, 局部, 捕获, errLine)) return 1; fputs(")", f); return 0; }
        fputs("明_负(", f);
        if (表达(f, n->lhs, 深, 局部, 捕获, errLine)) return 1;
        fputs(")", f);
        return 0;
    case ND_BIN:
        switch (n->op) {
        case TK_ADD: return 表达二元(f, n, "加", 深, 局部, 捕获, errLine);
        case TK_SUB: return 表达二元(f, n, "减", 深, 局部, 捕获, errLine);
        case TK_MUL: return 表达二元(f, n, "乘", 深, 局部, 捕获, errLine);
        case TK_DIV: return 表达二元(f, n, "除", 深, 局部, 捕获, errLine);
        case TK_IDIV: return 表达二元(f, n, "整除", 深, 局部, 捕获, errLine);
        case TK_MOD: return 表达二元(f, n, "模", 深, 局部, 捕获, errLine);
        case TK_POW: return 表达二元(f, n, "幂", 深, 局部, 捕获, errLine);
        case TK_EQ: return 表达二元(f, n, "等", 深, 局部, 捕获, errLine);
        case TK_NE: return 表达二元(f, n, "不等", 深, 局部, 捕获, errLine);
        case TK_LT: return 表达二元(f, n, "小", 深, 局部, 捕获, errLine);
        case TK_GT: return 表达二元(f, n, "大", 深, 局部, 捕获, errLine);
        case TK_LE: return 表达二元(f, n, "小等", 深, 局部, 捕获, errLine);
        case TK_GE: return 表达二元(f, n, "大等", 深, 局部, 捕获, errLine);
        case TK_AND: return 表达二元(f, n, "且", 深, 局部, 捕获, errLine);
        case TK_OR: return 表达二元(f, n, "或", 深, 局部, 捕获, errLine);
        default: *errLine = n->line; return 1;
        }
    case ND_IF:
        fputs("明_若选(", f);
        if (表达(f, n->lhs, 深, 局部, 捕获, errLine)) return 1;
        fputs(", ", f);
        if (表达(f, n->rhs, 深, 局部, 捕获, errLine)) return 1;
        fputs(", ", f);
        if (表达(f, n->arg, 深, 局部, 捕获, errLine)) return 1;
        fputs(")", f);
        return 0;
    case ND_LIST: {   /* GCC 语句表达式：建列逐推（明值变参不可行） */
        fputs("({ 明列 *_L = 明_新列(8); ", f);
        for (const Node *a = n->arg; a; a = a->next) {
            fputs("明_列推(_L, 明_取数(", f);
            if (表达(f, a, 深, 局部, 捕获, errLine)) return 1;
            fputs(")); ", f);
        }
        fputs("明_列值(_L); })", f);
        return 0;
    }
    case ND_DICT: {   /* 键=串 值=数（首版数值典） */
        fputs("({ 明典 *_D = malloc(sizeof(明典)); _D->n = 0; _D->键 = 0; _D->值 = 0; ", f);
        { const Node *a = n->arg;
          while (a) {
              fputs("明_典置(_D, ", f);
              if (表达(f, a, 深, 局部, 捕获, errLine)) return 1;
              fputs(", 明_取数(", f);
              if (a->next) { if (表达(f, a->next, 深, 局部, 捕获, errLine)) return 1; }
              else fputs("0.0", f);
              fputs(")); ", f);
              a = a->next ? a->next->next : 0;
          } }
        fputs("明_典值(_D); })", f);
        return 0;
    }
    case ND_INDEX:
        fputs("明_取(", f);
        if (表达(f, n->lhs, 深, 局部, 捕获, errLine)) return 1;
        fputs(", ", f);
        if (表达(f, n->rhs, 深, 局部, 捕获, errLine)) return 1;
        fputs(")", f);
        return 0;
    case ND_CALL: {
        /* 内建分派（运行时直翻） */
        if (strcmp(n->name, "打印") == 0) {
            int 数 = 0;
            for (const Node *a = n->chain; a; a = a->next) 数++;
            if (数 == 1) {
                fputs("明_打(", f);
                for (const Node *a = n->chain; a; a = a->next)
                    if (表达(f, a, 深, 局部, 捕获, errLine)) return 1;
                fputs(")", f);
                return 0;
            }
            *errLine = n->line; return 1;   /* 多参打印下一环 */
        }
        if (strcmp(n->name, "长度") == 0 || strcmp(n->name, "入栈") == 0 || strcmp(n->name, "出栈") == 0) {
            fprintf(f, "明_%s(", n->name);
            for (const Node *a = n->chain; a; a = a->next) { if (a != n->chain) fputs(", ", f); if (表达(f, a, 深, 局部, 捕获, errLine)) return 1; }
            fputs(")", f);
            return 0;
        }
        if (名册有(&g_函名集, n->name)) {   /* 顶层函数：F_ 直调 */
            char fb[192];
            snprintf(fb, sizeof fb, "F_%s", n->name);
            fprintf(f, "%s(", fb);
            int 数 = 0;
            for (const Node *a = n->chain; a; a = a->next) { if (数 > 0) fputs(", ", f); if (表达(f, a, 深, 局部, 捕获, errLine)) return 1; 数++; }
            fputs(")", f);
            return 0;
        }
        /* 变量装函数值（闭包/函数值调用——真机 V1.0「函数当值」+V4.8 逃逸形） */
        { int argc = 0;
          for (const Node *a = n->chain; a; a = a->next) argc++;
          if (argc > 3) { *errLine = n->line; return 1; }   /* 闭调用三参上限（下一环扩） */
          char nb[192];
          汇名(nb, sizeof nb, 名册有((名册 *)局部, n->name) ? "v_" : "g_", n);
          fprintf(f, "明_调(%s", nb);
          int k = 0;
          for (const Node *a = n->chain; a; a = a->next) { fputs(", ", f); if (表达(f, a, 深, 局部, 捕获, errLine)) return 1; k++; }
          for (; k < 3; k++) fputs(", 明_数(0.0)", f);   /* 哑参补齐三满填 */
          fputs(")", f); }
        return 0;
    }
    default:
        *errLine = n->line;
        return 1;   /* 嵌套函数（ND_DEF 块内）等：下一环 */
    }
}

/* ---------- 语句发射 ---------- */
static const char *g_当前外函名 = "";   /* V5.0 补件夜二：块内 ND_DEF 发射要知道外函数名 */

static int 语句(FILE *f, const Node *st, int 深, const 名册 *局部, const 名册 *捕获, int *errLine) {
    char 缩[64];
    int k;
    for (k = 0; k < 深 * 4 && k < 60; k++) 缩[k] = ' ';
    缩[k] = 0;
    switch (st->type) {
    case ND_SET:
        fputs(缩, f);
        if (表达(f, st, 深, 局部, 捕获, errLine)) return 1;
        fputs(";\n", f);
        return 0;
    case ND_SETIDX: {   /* a[i] = v：lhs=ND_INDEX（容, 标），rhs=值 */
        fputs(缩, f);
        fputs("明_存(", f);
        if (表达(f, st->lhs->lhs, 深, 局部, 捕获, errLine)) return 1;
        fputs(", ", f);
        if (表达(f, st->lhs->rhs, 深, 局部, 捕获, errLine)) return 1;
        fputs(", ", f);
        if (表达(f, st->rhs, 深, 局部, 捕获, errLine)) return 1;
        fputs(");\n", f);
        return 0;
    }
    case ND_PRINT:
        fputs(缩, f);
        fputs("明_打(", f);
        if (表达(f, st->lhs, 深, 局部, 捕获, errLine)) return 1;
        fputs(");\n", f);
        return 0;
    case ND_RET: {   /* 语法侧 ND_RET 挂 lhs（v2.9 教训同源——字段对齐） */
        fputs(缩, f);
        if (st->lhs) {
            fputs("return 明_退(", f);
            if (表达(f, st->lhs, 深, 局部, 捕获, errLine)) return 1;
            fputs(");\n", f);
        } else fputs("return 明_数(0.0);\n", f);
        return 0; }
    case ND_BREAK: fprintf(f, "%sbreak;\n", 缩); return 0;
    case ND_CONTINUE: fprintf(f, "%scontinue;\n", 缩); return 0;
    case ND_IFS:
        fputs(缩, f); fputs("if (明_真(", f);
        if (表达(f, st->lhs, 深, 局部, 捕获, errLine)) return 1;
        fputs(")) {\n", f);
        if (语句块(f, st->rhs, 深 + 1, 局部, 捕获, errLine)) return 1;
        if (st->arg) {
            fprintf(f, "%s} else {\n", 缩);
            if (语句块(f, st->arg, 深 + 1, 局部, 捕获, errLine)) return 1;
        }
        fprintf(f, "%s}\n", 缩);
        return 0;
    case ND_WHILE:
        fputs(缩, f); fputs("while (明_真(", f);
        if (表达(f, st->lhs, 深, 局部, 捕获, errLine)) return 1;
        fputs(")) {\n", f);
        if (语句块(f, st->rhs, 深 + 1, 局部, 捕获, errLine)) return 1;
        fprintf(f, "%s}\n", 缩);
        return 0;
    case ND_UNTIL:
        fputs(缩, f); fputs("do {\n", f);
        if (语句块(f, st->rhs, 深 + 1, 局部, 捕获, errLine)) return 1;
        fputs(缩, f); fputs("} while (!明_真(", f);
        if (表达(f, st->lhs, 深, 局部, 捕获, errLine)) return 1;
        fputs("));\n", f);
        return 0;
    case ND_DEF: {   /* 块内函数定义：构造 env 快照（值复制）+ 闭包值存局部（与真机 V4.8 同源） */
        /* env typedef 已由外层函体先行发射——此处只构造+装闭 */
        const char *外名 = g_当前外函名;   /* 函体进入时设——块内定义借文件级指针 */
        fputs(缩, f);
        fprintf(f, "struct 环_%s_%s *_e_%s = malloc(sizeof(struct 环_%s_%s));\n", 外名, st->name, st->name, 外名, st->name);
        {   名册 捕获; memset(&捕获, 0, sizeof 捕获);
            名册 内局部; memset(&内局部, 0, sizeof 内局部);
            for (int k = 0; k < st->nparam; k++) 名册收(&内局部, st->params[k]);
            收赋值名外排(st->arg, &内局部, 局部);
            {   if (st->arg && st->arg->type == ND_BLOCK)
                    for (const Node *ss = st->arg->lhs; ss; ss = ss->chain)
                        if (ss->type == ND_DEF && ss->blockform != 2) 名册收(&内局部, ss->name);
            }
            收引用名(st->arg, &捕获);
            名册 深层; memset(&深层, 0, sizeof 深层);
            收深层名册(st->arg, &深层);
            for (int k = 0; k < 捕获.n; k++) {
                if (名册有(&内局部, 捕获.名[k]) || 名册有(&深层, 捕获.名[k])) continue;
                char cb[192];
                if (名册有((名册 *)局部, 捕获.名[k]))
                    snprintf(cb, sizeof cb, "v_%s", 捕获.名[k]);
                else if (名册有(&捕获, 捕获.名[k]))   /* V5.0 多层：本层 env 捕获（跨层链） */
                    snprintf(cb, sizeof cb, "e->cap_%s", 捕获.名[k]);
                else
                    snprintf(cb, sizeof cb, "g_%s", 捕获.名[k]);
                fprintf(f, "%s_e_%s->cap_%s = %s;\n", 缩, st->name, 捕获.名[k], cb);
            } }
        fputs(缩, f);
        fprintf(f, "明闭 *_c_%s = malloc(sizeof(明闭));\n", st->name);
        fprintf(f, "%s_c_%s->函 = F_%s_%s; _c_%s->env = _e_%s;\n", 缩, st->name, 外名, st->name, st->name, st->name);
        fprintf(f, "%sv_%s = 明_闭值(_c_%s);\n", 缩, st->name, st->name);
        return 0;
    }
    case ND_FOREACH: {   /* 遍历 x 于 列表：name=变量, lhs=列表, arg=体 */
        fputs(缩, f); fputs("{\n", f);
        fprintf(f, "%s    明值 _遍容 = ", 缩);
        if (表达(f, st->lhs, 深, 局部, 捕获, errLine)) return 1;
        fputs(";\n", f);
        fprintf(f, "%s    明列 *_遍源 = _遍容.列;\n", 缩);
        fprintf(f, "%s    long long _遍号;\n", 缩);
        char 汇[192]; 汇名(汇, sizeof 汇, 名册有((名册 *)局部, st->name) ? "v_" : "g_", st);
        fprintf(f, "%s    for (_遍号 = 0; _遍源 && _遍号 < _遍源->长; _遍号++) {\n", 缩);
        fprintf(f, "%s        %s = 明_数(_遍源->数[_遍号]);\n", 缩, 汇);
        if (语句块(f, st->arg, 深 + 2, 局部, 捕获, errLine)) return 1;
        fprintf(f, "%s    }\n%s}\n", 缩, 缩);
        return 0;
    }
    default: /* 裸表达式语句（含 ND_INDEX 取——单 emit） */
        fputs(缩, f);
        if (表达(f, st, 深, 局部, 捕获, errLine)) return 1;
        fputs(";\n", f);
        return 0;
    }
}

static int 语句块(FILE *f, const Node *blk, int 深, const 名册 *局部, const 名册 *捕获, int *errLine) {
    if (!blk) return 0;
    if (blk->type == ND_BLOCK) {
        for (const Node *st = blk->lhs; st; st = st->chain)
            if (语句(f, st, 深, 局部, 捕获, errLine)) return 1;
        return 0;
    }
    return 语句(f, blk, 深, 局部, 捕获, errLine);
}

/* ---------- V5.0 多层：深层名册（体内嵌套 def 的函数名+其参数+其体赋值名，递归）——
 * 净捕获过滤用：孙层参数/孙层函数名不是本层捕获 ---------- */
static void 收深层名册(const Node *blk, 名册 *册) {
    if (!blk || blk->type != ND_BLOCK) return;
    for (const Node *st = blk->lhs; st; st = st->chain) {
        if (st->type == ND_DEF && st->blockform != 2) {
            名册收(册, st->name);
            for (int k = 0; k < st->nparam; k++) 名册收(册, st->params[k]);
            收深层名册(st->arg, 册);
            { 名册 孙赋; memset(&孙赋, 0, sizeof 孙赋); 收赋值名(st->arg, &孙赋);
              for (int k = 0; k < 孙赋.n; k++) 名册收(册, 孙赋.名[k]); }
        }
    }
}

/* ---------- V5.0 多层：嵌套 typedef 递归发射（环_外_内_孙……逐层链名） ---------- */
static void 发嵌套typedef(FILE *f, const Node *def, const char *外全名, const 名册 *局部) {
    if (!def->arg || def->arg->type != ND_BLOCK) return;
    for (const Node *st = def->arg->lhs; st; st = st->chain) {
        if (st->type != ND_DEF || st->blockform == 2) continue;
        名册 捕获; memset(&捕获, 0, sizeof 捕获);
        名册 内局部; memset(&内局部, 0, sizeof 内局部);
        for (int k = 0; k < st->nparam; k++) 名册收(&内局部, st->params[k]);
        收赋值名外排(st->arg, &内局部, 局部);
        收引用名(st->arg, &捕获);
        fprintf(f, "struct 环_%s_%s { ", 外全名, st->name);
        int 首 = 1;
        for (int k = 0; k < 捕获.n; k++) {
            if (名册有(&内局部, 捕获.名[k])) continue;
            fprintf(f, "%s明值 cap_%s;", 首 ? "" : " ", 捕获.名[k]);
            首 = 0;
        }
        fprintf(f, " };\n");
        fprintf(f, "static 明值 F_%s_%s(void *_env, 明值 _甲参, 明值 _乙参, 明值 _丙参);\n", 外全名, st->name);
        { char 孙孙外名[256]; snprintf(孙孙外名, sizeof 孙孙外名, "%s_%s", 外全名, st->name);
          发嵌套typedef(f, st, 孙孙外名, &内局部); }
    }
}

/* ---------- 内函数体（嵌套函数→顶层静态函数+env 快照） ---------- */
static int 内函体(FILE *f, const Node *def, const char *外名, const 名册 *外局部, int *errLine) {
    名册 捕获; memset(&捕获, 0, sizeof 捕获);
    名册 内局部; memset(&内局部, 0, sizeof 内局部);
    for (int k = 0; k < def->nparam; k++) 名册收(&内局部, def->params[k]);
    收赋值名外排(def->arg, &内局部, 外局部);
    {   /* V5.0 多层：体内 def 名=本层局部闭包值 */
        if (def->arg && def->arg->type == ND_BLOCK)
            for (const Node *st = def->arg->lhs; st; st = st->chain)
                if (st->type == ND_DEF && st->blockform != 2) 名册收(&内局部, st->name);
    }
    收引用名(def->arg, &捕获);
    名册 深层; memset(&深层, 0, sizeof 深层);
    收深层名册(def->arg, &深层);   /* 孙层参数/孙 def 名/孙赋值名——不属本层捕获 */
    名册 净捕获; memset(&净捕获, 0, sizeof 净捕获);
    for (int k = 0; k < 捕获.n; k++)
        if (!名册有(&内局部, 捕获.名[k]) && !名册有(&深层, 捕获.名[k])) 名册收(&净捕获, 捕获.名[k]);
    /* typedef env（文件级——调用方先发）这里只发函数体 */
    { static char 全名[256]; snprintf(全名, sizeof 全名, "%s_%s", 外名, def->name); g_当前外函名 = 全名; }
    fprintf(f, "static 明值 F_%s_%s(void *_env, 明值 _甲参, 明值 _乙参, 明值 _丙参) {\n", 外名, def->name);
    fprintf(f, "    struct 环_%s_%s *e = (void *)_env;\n", 外名, def->name);
    for (int k = 0; k < def->nparam; k++)
        fprintf(f, "    明值 v_%s = %s;\n", def->params[k],
                k == 0 ? "_甲参" : k == 1 ? "_乙参" : "_丙参");
    for (int k = def->nparam; k < 内局部.n; k++)
        fprintf(f, "    明值 v_%s = 明_数(0.0);\n", 内局部.名[k]);
    if (def->arg && def->arg->type == ND_BLOCK) {
        if (语句块(f, def->arg, 1, &内局部, &净捕获, errLine)) return 1;
        fputs("    return 明_数(0.0);\n}\n\n", f);
    } else {
        fputs("    return ", f);
        if (表达(f, def->arg, 1, &内局部, &净捕获, errLine)) return 1;
        fputs(";\n}\n\n", f);
    }
    (void)外局部;
    /* V5.0 多层：F 已闭合——孙层函数体文件级递归（此时 g_当前外函名 已被孙层前的本层链名管理） */
    if (def->arg && def->arg->type == ND_BLOCK) {
        char 孙外名[256]; snprintf(孙外名, sizeof 孙外名, "%s_%s", 外名, def->name);
        for (const Node *st = def->arg->lhs; st; st = st->chain)
            if (st->type == ND_DEF && st->blockform != 2)
                if (内函体(f, st, 孙外名, &内局部, errLine)) return 1;
    }
    return 0;
}

/* ---------- 函数体 ---------- */
static int 函体(FILE *f, const Node *def, int *errLine) {
    名册 局部; memset(&局部, 0, sizeof 局部);
    for (int k = 0; k < def->nparam; k++) 名册收(&局部, def->params[k]);
    收赋值名(def->arg, &局部);
    { static char 全外名[256]; snprintf(全外名, sizeof 全外名, "%s", def->name); g_当前外函名 = 全外名; }
    /* 嵌套函数（一层）：先发 env typedef + 内函数体（文件级） */
    if (def->arg && def->arg->type == ND_BLOCK) {
        for (const Node *st = def->arg->lhs; st; st = st->chain) {
            if (st->type == ND_DEF && st->blockform != 2) {
                名册 捕获; memset(&捕获, 0, sizeof 捕获);
                名册 内局部; memset(&内局部, 0, sizeof 内局部);
                for (int k = 0; k < st->nparam; k++) 名册收(&内局部, st->params[k]);
                收赋值名外排(st->arg, &内局部, &局部);
                {   if (st->arg && st->arg->type == ND_BLOCK)
                        for (const Node *ss = st->arg->lhs; ss; ss = ss->chain)
                            if (ss->type == ND_DEF && ss->blockform != 2) 名册收(&内局部, ss->name);
                }
                收引用名(st->arg, &捕获);
                名册 深层; memset(&深层, 0, sizeof 深层);
                收深层名册(st->arg, &深层);
                fprintf(f, "struct 环_%s_%s { ", def->name, st->name);
                int 首 = 1;
                for (int k = 0; k < 捕获.n; k++) {
                    if (名册有(&内局部, 捕获.名[k]) || 名册有(&深层, 捕获.名[k])) continue;
                    fprintf(f, "%s明值 cap_%s;", 首 ? "" : " ", 捕获.名[k]);
                    首 = 0;
                }
                fprintf(f, " };\n");
                名册收(&局部, st->name);   /* 内函数名=外函数局部闭包值 */
                { char 孙外名[256]; snprintf(孙外名, sizeof 孙外名, "%s_%s", def->name, st->name);
                  发嵌套typedef(f, st, 孙外名, &内局部); }
            }
        }
        for (const Node *st = def->arg->lhs; st; st = st->chain)
            if (st->type == ND_DEF && st->blockform != 2) {
                if (内函体(f, st, def->name, &局部, errLine)) return 1;
            }
    }

    { static char 复外名[256]; snprintf(复外名, sizeof 复外名, "%s", def->name); g_当前外函名 = 复外名; }   /* V5.0 多层：内函体先行发射会污染全局外名——发本层函数体前复位 */
    fprintf(f, "static 明值 F_%s(", def->name);
    for (int k = 0; k < def->nparam; k++) {
        if (k > 0) fputs(", ", f);
        fprintf(f, "明值 v_%s", def->params[k]);
    }
    if (def->nparam == 0) fputs("void", f);
    fputs(") {\n", f);
    for (int k = def->nparam; k < 局部.n; k++)
        fprintf(f, "    明值 v_%s = 明_数(0.0);\n", 局部.名[k]);
    if (def->arg && def->arg->type == ND_BLOCK) {
        if (语句块(f, def->arg, 1, &局部, NULL, errLine)) return 1;
        fputs("    return 明_数(0.0);\n}\n\n", f);
    } else {
        fputs("    return ", f);
        if (表达(f, def->arg, 1, &局部, NULL, errLine)) return 1;
        fputs(";\n}\n\n", f);
    }
    return 0;
}

/* ---------- 明值运行时（生成文件头自带的库） ---------- */
static const char *运行时 = R"C0(
/* ===== 明值运行时（C 后端自带） ===== */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
typedef struct { double *数; long long 长, 容; } 明列;
typedef struct { char **键; double *值; long long n; } 明典;
typedef struct 明闭 明闭;
typedef struct { int 型; double 数; char *串; 明列 *列; 明典 *典; 明闭 *闭; } 明值;   /* 0数 1串 2列 3典 4闭 */
struct 明闭 {   /* V5.0 补件夜二：嵌套函数闭包（环境快照=值复制，与真机 V4.8 同源语义） */
    明值 (*函)(void *env, 明值 甲参, 明值 乙参, 明值 丙参);   /* 统一三参满填（少参哑填——argc>3 下一环） */
    void *env;
};
static 明值 明_闭值(明闭 *c) { 明值 v; v.型=4; v.闭=c; v.数=0; v.串=0; v.列=0; v.典=0; return v; }
static 明值 明_调(明值 闭, 明值 甲, 明值 乙, 明值 丙) { return 闭.闭->函(闭.闭->env, 甲, 乙, 丙); }
static 明值 明_数(double x) { 明值 v; v.型=0; v.数=x; v.串=0; v.列=0; v.典=0; v.闭=0; return v; }
static 明值 明_串(const char *s) { 明值 v; v.型=1; v.串=strdup(s?s:""); v.数=0; v.列=0; v.典=0; v.闭=0; return v; }
static 明值 明_真值(int b) { return 明_数(b?1.0:0.0); }
static 明列 *明_新列(long long 容) { 明列 *L=malloc(sizeof(明列)); L->长=0; L->容=容>0?容:8; L->数=calloc((size_t)L->容,sizeof(double)); return L; }
static 明值 明_列值(明列 *L) { 明值 v; v.型=2; v.列=L; v.数=0; v.串=0; v.典=0; v.闭=0; return v; }
static void 明_列推(明列 *L, double x) { if (L->长>=L->容) { L->容*=2; L->数=realloc(L->数,(size_t)L->容*sizeof(double)); } L->数[L->长++]=x; }
static 明值 明_典值(明典 *D) { 明值 v; v.型=3; v.典=D; v.数=0; v.串=0; v.列=0; v.闭=0; return v; }
static int 明_真(明值 v) {
    if (v.型==0) return v.数 != 0.0;
    if (v.型==1) return v.串 && v.串[0];
    if (v.型==2) return v.列 && v.列->长 > 0;
    if (v.型==3) return v.典 && v.典->n > 0;
    if (v.型==4) return 1;
    return 0;
}
static void 明_打(明值 v) {
    if (v.型==1) printf("%s\n", v.串 ? v.串 : "");
    else if (v.型==2) { printf("["); for (long long k=0;k<v.列->长;k++) printf("%s%.15g", k?", ":"", v.列->数[k]); printf("]\n"); }
    else if (v.型==3) { printf("{"); for (long long k=0;k<v.典->n;k++) printf("%s\"%s\": %.15g", k?", ":"", v.典->键[k], v.典->值[k]); printf("}\n"); }
    else if (v.型==4) printf("<闭包>\n");
    else printf("%.15g\n", v.数);
}
static double 明_取数(明值 v) { if (v.型==0) return v.数; if (v.型==1) return atof(v.串); return 0; }
static 明值 明_加(明值 a, 明值 b) {
    if (a.型==1 && b.型==1) { char *s=malloc(strlen(a.串)+strlen(b.串)+1); strcpy(s,a.串); strcat(s,b.串); 明值 v=明_串(s); free(s); return v; }
    if (a.型==1 && b.型==0) { char t[32]; snprintf(t,sizeof t,"%.15g",b.数); char *s=malloc(strlen(a.串)+32); strcpy(s,a.串); strcat(s,t); 明值 v=明_串(s); free(s); return v; }
    return 明_数(明_取数(a) + 明_取数(b));
}
static 明值 明_减(明值 a, 明值 b) { return 明_数(明_取数(a) - 明_取数(b)); }
static 明值 明_乘(明值 a, 明值 b) { return 明_数(明_取数(a) * 明_取数(b)); }
static 明值 明_除(明值 a, 明值 b) { return 明_数(明_取数(a) / 明_取数(b)); }
static 明值 明_整除(明值 a, 明值 b) { return 明_数(floor(明_取数(a) / 明_取数(b))); }
static 明值 明_模(明值 a, 明值 b) { return 明_数(fmod(明_取数(a), 明_取数(b))); }
static 明值 明_幂(明值 a, 明值 b) { return 明_数(pow(明_取数(a), 明_取数(b))); }
static 明值 明_负(明值 a) { return 明_数(-明_取数(a)); }
static 明值 明_非(明值 a) { return 明_真值(!明_真(a)); }
static 明值 明_等(明值 a, 明值 b) {
    if (a.型==1 && b.型==1) return 明_真值(strcmp(a.串,b.串)==0);
    return 明_真值(明_取数(a) == 明_取数(b));
}
static 明值 明_不等(明值 a, 明值 b) { return 明_真值(!明_真(明_等(a,b))); }
static 明值 明_小(明值 a, 明值 b) {
    if (a.型==1 && b.型==1) return 明_真值(strcmp(a.串,b.串)<0);
    return 明_真值(明_取数(a) < 明_取数(b));
}
static 明值 明_大(明值 a, 明值 b) { return 明_真值(明_取数(a) > 明_取数(b)); }
static 明值 明_小等(明值 a, 明值 b) { return 明_真值(!明_真(明_大(a,b))); }
static 明值 明_大等(明值 a, 明值 b) { return 明_真值(!明_真(明_小(a,b))); }
static 明值 明_且(明值 a, 明值 b) { return 明_真值(明_真(a) && 明_真(b)); }
static 明值 明_或(明值 a, 明值 b) { return 明_真值(明_真(a) || 明_真(b)); }
#define 明_若选(c, a, b) (明_真(c) ? (a) : (b))   /* 宏=惰性!!（函数版参数急切求值——递归基例失效即栈溢出） */
static 明值 明_退(明值 v) { return v; }
static 明值 明_长度(明值 v) {
    if (v.型==1) {   /* UTF-8 码点数（真机按字符不按字节） */
        long long n = 0;
        for (const unsigned char *p = (const unsigned char *)v.串; *p; p++)
            if ((*p & 0xC0) != 0x80) n++;
        return 明_数((double)n);
    }
    if (v.型==2) return 明_数((double)v.列->长);
    return 明_数(0.0);
}
static 明值 明_取(明值 容, 明值 标) {
    if (容.型==2) return 明_数(容.列->数[(long long)标.数]);
    if (容.型==3) { for (long long k=0;k<容.典->n;k++) if (strcmp(容.典->键[k],标.串)==0) return 明_数(容.典->值[k]); return 明_数(0.0); }
    if (容.型==1) { long long i=(long long)标.数; return 明_数(容.串[i]>=0?atof(容.串+i):0.0); }
    return 明_数(0.0);
}
static 明值 明_存(明值 容, 明值 标, 明值 值) {
    if (容.型==2) { 明列 *L=容.列; long long i=(long long)标.数; if (i>=0 && i<L->长) L->数[i]=明_取数(值); return 值; }
    return 值;
}
static 明值 明_入栈(明值 容, 明值 值) { if (容.型==2) 明_列推(容.列, 明_取数(值)); return 值; }
static void 明_典置(明典 *D, 明值 键, double 值) {
    for (long long k=0;k<D->n;k++) if (strcmp(D->键[k], 键.串?键.串:"")==0) { D->值[k]=值; return; }
    D->键 = realloc(D->键, (size_t)(D->n+1)*sizeof(char*));
    D->值 = realloc(D->值, (size_t)(D->n+1)*sizeof(double));
    D->键[D->n] = strdup(键.串?键.串:""); D->值[D->n] = 值; D->n++;
}
static 明值 明_出栈(明值 容) { if (容.型==2 && 容.列->长>0) return 明_数(容.列->数[--容.列->长]); return 明_数(0.0); }
)C0";

/* ---------- 总导出 ---------- */
int c导出(const Node *prog, const char *c路径, int *errLine, const char **errMsg) {
    FILE *f = fopen(c路径, "w");
    if (!f) { *errMsg = "C 后端：打不开输出文件"; return 1; }
    g_函名集.n = 0;   /* 单次进程单导出——清残留 */
    fputs("/* 由 明语言 C 后端 生成（V5.0 重做·补件夜）——可独立编译运行 */\n", f);
    fputs(运行时, f);
    fputs("\n/* ===== 程序 ===== */\n", f);
    名册 全局; memset(&全局, 0, sizeof 全局);
    for (const Node *st = prog->lhs; st; st = st->chain) {
        if (st->type == ND_DEF) continue;
        收赋值名(st, &全局);
    }
    for (int k = 0; k < 全局.n; k++)
        fprintf(f, "static 明值 g_%s = {0, 0, 0, 0, 0};\n", 全局.名[k]);
    if (全局.n) fputc('\n', f);
    名册 空; memset(&空, 0, sizeof 空);
    for (const Node *st = prog->lhs; st; st = st->chain)
        if (st->type == ND_DEF) {
            名册收(&g_函名集, st->name);   /* ND_CALL 直调分派册 */
            fprintf(f, "static 明值 F_%s(", st->name);
            for (int k = 0; k < st->nparam; k++)
                fprintf(f, "%s明值", k ? ", " : "");
            if (st->nparam == 0) fputs("void", f);
            fputs(");\n", f);
        }
    fputc('\n', f);
    for (const Node *st = prog->lhs; st; st = st->chain)
        if (st->type == ND_DEF && 函体(f, st, errLine)) {
            fclose(f);
            *errMsg = "C 后端拒收：嵌套函数（闭包）下一环；列表元素限数值";
            return 1;
        }
    fputs("int main(void) {\n", f);
    for (const Node *st = prog->lhs; st; st = st->chain) {
        if (st->type == ND_DEF) continue;
        if (语句块(f, st, 1, &空, NULL, errLine)) {
            fclose(f);
            *errMsg = "C 后端拒收：嵌套函数（闭包）下一环；列表元素限数值";
            return 1;
        }
    }
    fputs("    return 0;\n}\n", f);
    fclose(f);
    return 0;
}
