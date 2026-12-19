/* 语法.c —— 第二站：令牌流 → 语法树（AST）。V0.3：语句块版。
 *
 * 文法（优先级从低到高）：
 *   程序    := 语句*                          （到 EOF/DEDENT/软尾为止）
 *   语句    := 返回 表达式 | 函数定义 | 赋值 | 若语句 | 表达式
 *   函数定义 := '函数' 名字 '(' 参数表? ')' ('=' 表达式 | ':' 块)
 *   若语句  := '若' 表达式 (':' 块 | '则' 表达式 '否则' 表达式)
 *             ('否则' (若语句 | ':' 块))?       ← 否则若链
 *   块      := ':' 同行单句 | 换行 INDENT 语句+ DEDENT
 *   表达式  := 若表达式 | 或者链
 *   若表达式 := '若' 表达式 '则' 表达式 '否则' 表达式      （单行式，V0.2 同款）
 *   或者链  := 并且链 ('或者'|'||' 并且链)*               ← 短路
 *   并且链  := 非链 ('且'|'并且'|'&&' 非链)*               ← 短路
 *   非链    := '非' 非链 | 比较
 *   比较    := 求和 (比较符 求和)?          ← 不许连写（要用 且/或者）
 *   求和    := 项 (('+'|'-') 项)*
 *   项      := 因子 (('*'|'/'|'//'|'%') 因子)*
 *   因子    := '-' 因子 | 非链的高层进不来 | 幂
 *   幂      := 原子 ('^' 因子)?
 *   原子    := 数字 | 字符串(V0.5) | 真 | 假 | 名字 | 名字'('参数表?')' | '(' 表达式 ')'
 *
 * NEED_MORE 协议：块开着而输入停在软尾（TK_END）→ 返回 NULL 且
 * errPos == 明_待续，主控继续喂行。整个缓冲每次从头重析，无状态残留。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <math.h>
#include "明.h"

static char 插值错[256];
static void 消哨兵(char *s) {   /* v3.1：\{ \} 哨兵还原成字面花括号——JSON 写进源码的通路 */
    if (!s) return;
    char *w = s;
    for (char *p = s; *p; p++) {
        if (*p == '\x01') *w++ = '{';
        else if (*p == '\x02') *w++ = '}';
        else *w++ = *p;
    }
    *w = 0;
}

   /* V1.0 插值报错缓冲（errmsg 生命周期内有效） */
static Node *插值链(const char *模板, int 行);
static const Token *cur;
static const Token *toks_base;
static const int   *行号表;
static int  errpos;      /* 行号，或 明_待续 */
static const char *errmsg;
static int  块深;

static Node *expression(void);
static Node *unary(void);
static Node *if_statement(void);
static Node *statement(void);
static Node *block_after_colon(int headerLine);

static const Token *peek(void)  { return cur; }
static const Token *peek2(void) { return cur[0].type == TK_END || cur[0].type == TK_EOF
                                       ? cur : cur + 1; }

static void advance(void) {
    if (cur->type != TK_END && cur->type != TK_EOF) cur++;
}

static int line_of(const Token *t) {
    int idx = (int)(t - toks_base);
    return 行号表[idx];
}

static Node *fail(const char *msg, int line) {
    errmsg = msg;
    errpos = line;
    return NULL;
}

static Node *need_more(void) {
    errmsg = NULL;
    errpos = 明_待续;
    return NULL;
}

static Node *new_node(void) { return calloc(1, sizeof(Node)); }

static char *dup_name(const Token *t) {
    char *s = malloc((size_t)t->nameLen + 1);
    if (!s) return NULL;
    memcpy(s, t->name, (size_t)t->nameLen);
    s[t->nameLen] = 0;
    return s;
}

static int is_cmp(TokenType t) {
    return t == TK_EQ || t == TK_NE || t == TK_LT ||
           t == TK_GT || t == TK_LE || t == TK_GE;
}

static Node *atom(void) {
    const Token *t = peek();

    if (t->type == TK_NUM) {
        Node *n = new_node();
        if (!n) return fail("内存不够了", line_of(t));
        n->type = ND_NUM;
        n->line = line_of(t);
        n->isInt = t->isInt;
        n->num = t->dval;
        n->inum = t->ival;
        advance();
        return n;
    }
    if (t->type == TK_LB) {                       /* V0.6：列表字面量 [a, b, c] */
        Node *n = new_node();
        if (!n) return fail("内存不够了", line_of(t));
        n->type = ND_LIST;
        n->line = line_of(t);
        advance();
        if (peek()->type != TK_RB) {
            Node **tail = &n->arg;   /* V0.6 修复：元素链走 arg（next 会跟嵌套列表自身的元素链打架） */
            for (;;) {
                Node *e = expression();
                if (!e) { free_tree(n); return NULL; }
                *tail = e;
                tail = &e->next;
                if (peek()->type == TK_COMMA) { advance(); continue; }
                break;
            }
        }
        if (peek()->type != TK_RB) {
            free_tree(n);
            return fail("列表没闭合——少了右中括号 ]", line_of(peek()));
        }
        advance();
        return n;
    }
    if (t->type == TK_LBRACE) {                   /* V0.8：字典字面量 {"键": 值, ...} */
        Node *n = new_node();
        if (!n) return fail("内存不够了", line_of(t));
        n->type = ND_DICT;
        n->line = line_of(t);
        advance();
        if (peek()->type != TK_RBRACE) {
            Node **tail = &n->arg;   /* 键,值 交替成链（成对收） */
            for (;;) {
                if (peek()->type != TK_STR)
                    { free_tree(n); return fail("字典的键要字符串：{\"名字\": 值}", line_of(peek())); }
                {
                    Node *k = expression();
                    if (!k) { free_tree(n); return NULL; }
                    *tail = k; tail = &k->next;
                }
                if (peek()->type != TK_COLON)
                    { free_tree(n); return fail("键后面要有冒号：{\"名字\": 值}", line_of(peek())); }
                advance();
                {
                    Node *v = expression();
                    if (!v) { free_tree(n); return NULL; }
                    *tail = v; tail = &v->next;
                }
                if (peek()->type == TK_COMMA) { advance(); continue; }
                break;
            }
        }
        if (peek()->type != TK_RBRACE) {
            free_tree(n);
            return fail("字典没闭合——少了右花括号 }", line_of(peek()));
        }
        advance();
        return n;
    }
    if (t->type == TK_STR) {                      /* V0.5：字符串字面量 */
        Node *n = new_node();
        if (!n) return fail("内存不够了", line_of(t));
        n->type = ND_STR;
        n->line = line_of(t);
        n->name = dup_name(t);
        if (!n->name) { free(n); return fail("内存不够了", line_of(t)); }
        advance();
        if (strchr(n->name, '{') && strchr(n->name, '}')) {
            Node *链 = 插值链(n->name, line_of(t));     /* V1.0 字符串插值："你好，{名}！" */
            free(n->name); free(n);
            if (!链) return NULL;
            return 链;
        }
        消哨兵(n->name);   /* v3.1：\{ \} 是字面花括号，不是插值 */
        return n;
    }
    if (t->type == TK_TRUE || t->type == TK_FALSE) {
        Node *n = new_node();
        if (!n) return fail("内存不够了", line_of(t));
        n->type = ND_NUM;
        n->line = line_of(t);
        n->isInt = 1;
        n->isBool = 1;
        n->inum = (t->type == TK_TRUE);
        advance();
        return n;
    }
    if (t->type == TK_IDENT) {
        if (peek2()->type == TK_LP) {
            Node *call = new_node();
            if (!call) return fail("内存不够了", line_of(t));
            call->type = ND_CALL;
            call->line = line_of(t);
            call->name = dup_name(t);
            if (!call->name) { free(call); return fail("内存不够了", line_of(t)); }
            advance();   /* 名字 */
            advance();   /* ( */
            if (peek()->type != TK_RP) {
                Node **tail = &call->chain;              /* V0.9 修：实参链改挂 chain——
                                                            * 挂 next 会跟内层调用自己的参数链撞字段，
                                                            * 长度(拼("ab","cd")) 会被读成 3 个参数 */
                for (;;) {
                    Node *a = expression();
                    if (!a) { free_tree(call); return NULL; }
                    *tail = a;
                    tail = &a->next;    /* 兄弟位用 next（参数链自身在各自 chain） */
                    if (peek()->type == TK_COMMA) { advance(); continue; }
                    break;
                }
            }
            if (peek()->type != TK_RP) {
                free_tree(call);
                return fail("参数表没闭合——少了右括号", line_of(peek()));
            }
            advance();
            /* 0.5 链式调用：外(1)(2)(3)——右括号后紧跟左括号→包 ND_CALLEX（callee=已析调用） */
            while (peek()->type == TK_LP) {
                advance();
                Node *nc = new_node();
                if (!nc) { free_tree(call); return fail("内存不够了", line_of(peek())); }
                nc->type = ND_CALLEX;
                nc->line = call->line;
                nc->arg = call;                /* callee：前面的整个表达式（含 ND_CALL/ND_CALLEX 链） */
                nc->chain = NULL;
                Node **tail = &nc->chain;
                if (peek()->type != TK_RP) {
                    for (;;) {
                        Node *a = expression();
                        if (!a) { free_tree(nc); return NULL; }
                        *tail = a; tail = &a->next;
                        if (peek()->type == TK_COMMA) { advance(); continue; }
                        break;
                    }
                }
                if (peek()->type != TK_RP) { free_tree(nc); return fail("参数表没闭合——少了右括号", line_of(peek())); }
                advance();
                call = nc;
            }
            return call;
        }
        Node *v = new_node();
        if (!v) return fail("内存不够了", line_of(t));
        v->type = ND_VAR;
        v->line = line_of(t);
        v->name = dup_name(t);
        if (!v->name) { free(v); return fail("内存不够了", line_of(t)); }
        advance();
        return v;
    }
    if (t->type == TK_LP) {
        Node *e;
        advance();
        e = expression();
        if (!e) return NULL;
        if (peek()->type != TK_RP) {
            free_tree(e);
            return fail("括号没闭合——少了右括号", line_of(peek()));
        }
        advance();
        return e;
    }
    if (t->type == TK_IF)
        return fail("“若”要整个一起用：若 条件 则 A 否则 B（放进算式请加括号）", line_of(t));
    if (t->type == TK_FN)
        return fail("函数定义要整行写在开头：函数 名字(参数) = 算式 或 函数 名字(参数)：", line_of(t));
    if (t->type == TK_ASSIGN)
        return fail("这里多了一个“=”——赋值要整行写 x = 3；相等比较写 ==", line_of(t));
    if (t->type == TK_RET)
        return fail("“返回”只能整行写在函数体里", line_of(t));
    if (t->type == TK_WHILE || t->type == TK_UNTIL)
        return fail(t->type == TK_WHILE
                    ? "“当”只能整行开块：当 条件："
                    : "“直到”只能整行开块：直到 条件：", line_of(t));
    if (t->type == TK_BREAK || t->type == TK_CONTINUE)
        return fail(t->type == TK_BREAK
                    ? "“停”只能整行写在循环体里"
                    : "“跳过”只能整行写在循环体里", line_of(t));
    if (t->type == TK_PRINT)
        return fail("“打印”是整行语句：打印 算式——不能塞进别的算式里", line_of(t));
    if (t->type == TK_COLON)
        return fail("这里多了个冒号——冒号只用在 若/函数 的块头", line_of(t));
    if (t->type == TK_AND || t->type == TK_OR)
        return fail("这里多了一个逻辑词——且/或者 要放在两个算式中间", line_of(t));
    if (t->type == TK_END || t->type == TK_EOF)
        return fail("算式写了一半就完了", line_of(t));
    if (t->type == TK_RP)
        return fail("多了个右括号", line_of(t));
    if (t->type == TK_NEWLINE)
        return fail("算式没写完就换行了——一行写完一个算式", line_of(t));
    if (t->type == TK_INDENT)
        return fail("这里不该缩进——缩进只跟在 冒号 的下一行", line_of(t));
    return fail("这里要一个数字、变量或左括号", line_of(t));
}

/* ---- V1.0 字符串插值："你好，{名}！{岁+1}岁" →
 * 段1 加 文本(名) 加 段2 加 文本(岁+1) 加 段3。迷你解析：快照-解析-恢复。 */
static Node *插值链(const char *模板, int 行) {
    Node *头 = NULL, **尾 = &头;
    const char *段首 = 模板;
    for (const char *p = 模板; ; p++) {
        if (*p == '{') {
            const char *闭 = strchr(p, '}');
            if (!闭) return fail("插值：{ 后面没有 }——成对写：\"你好，{名}\"", 行);
            if (p > 段首) {
                Node *字 = new_node();
                if (!字) return fail("内存不够了", 行);
                字->type = ND_STR; 字->line = 行;
                char *片 = malloc((size_t)(p - 段首) + 1);
                memcpy(片, 段首, (size_t)(p - 段首)); 片[p - 段首] = 0;
                消哨兵(片);   /* v3.1：插值串里的 \{ \} 也是字面花括号 */
                字->name = 片;
                *尾 = 字; 尾 = &字->next;
            }
            {
                size_t 表长 = (size_t)(闭 - p - 1);
                char 表[256];
                if (表长 == 0) return fail("插值：{} 里是空的——放个算式，比如 {岁 加 1}", 行);
                if (表长 >= sizeof 表) return fail("插值：{} 里的算式太长了", 行);
                memcpy(表, p + 1, 表长); 表[表长] = 0;
                Token 迷你[64];
                int 迷你行[64], 迷你n = 0;
                const char *msg = NULL; int epos = -1, bad;
                const Token *存cur = cur; const Token *存base = toks_base;
                const int *存行表 = 行号表; int 存errpos = errpos;
                const char *存errmsg = errmsg; int 存块深 = 块深;
                int 存缩进 = 词法_深度();
                int 存池 = 词法_池记();          /* 名字池顶快照：外层令牌名一根毫毛都不能动 */
                bad = tokenize_line(表, 迷你, 62, &迷你n, &msg, &epos);
                if (bad || 迷你n == 0) {
                    词法_缩进定(存缩进);
                    snprintf(插值错, sizeof 插值错, "插值 {%s}：这不是一个能算的算式", 表);
                    return fail(插值错, 行);
                }
                while (迷你n > 0 && (迷你[迷你n-1].type == TK_NEWLINE ||
                                     迷你[迷你n-1].type == TK_DEDENT || 迷你[迷你n-1].type == TK_INDENT))
                    迷你n--;                              /* 剥尾：词法会补的行尾令牌 */
                {   /* 剥头：状态机有时会先补一行尾令牌（缩进快照后遗症） */
                    int 头 = 0;
                    while (头 < 迷你n && (迷你[头].type == TK_NEWLINE ||
                                          迷你[头].type == TK_DEDENT || 迷你[头].type == TK_INDENT)) 头++;
                    if (头 > 0) { memmove(迷你, 迷你 + 头, (size_t)(迷你n - 头) * sizeof(Token));
                                  memmove(迷你行, 迷你行 + 头, (size_t)(迷你n - 头) * sizeof(int)); 迷你n -= 头; }
                }
                for (int k = 0; k < 迷你n; k++) 迷你行[k] = 行;
                memset(&迷你[迷你n], 0, sizeof(Token));
                迷你[迷你n].type = TK_END; 迷你行[迷你n] = 行;
                toks_base = 迷你; 行号表 = 迷你行; cur = 迷你;
                errmsg = NULL; errpos = -1;
                if (getenv("明跟踪")) for (int k = 0; k <= 迷你n; k++) fprintf(stderr, "[ip] mini[%d]=%d\n", k, 迷你[k].type);
                Node *e = expression();
                if (getenv("明跟踪")) fprintf(stderr, "[ip] 解析后 peek=%d 消耗=%ld\n", peek()->type, (long)(cur - 迷你));
                int 尾净 = (peek()->type == TK_END || peek()->type == TK_EOF);
                词法_池回(存池);
                词法_缩进定(存缩进);
                cur = 存cur; toks_base = 存base; 行号表 = 存行表;
                errpos = 存errpos; errmsg = 存errmsg; 块深 = 存块深;
                if (!e) return fail(插值错, 行);
                if (!尾净) return fail("插值：{} 里只能放一个算式", 行);
                Node *调 = new_node();
                if (!调) return fail("内存不够了", 行);
                调->type = ND_CALL; 调->line = 行;
                调->name = strdup("文本");
                调->chain = e;
                *尾 = 调; 尾 = &调->next;
            }
            p = 闭;
            段首 = p + 1;
            if (!*p) break;
            continue;
        }
        if (!*p) break;
    }
    if (*段首 || 段首 == 模板) {
        Node *字 = new_node();
        if (!字) return fail("内存不够了", 行);
        字->type = ND_STR; 字->line = 行;
        字->name = strdup(段首);
        *尾 = 字; 尾 = &字->next;
    }
    if (!头) return fail("插值：空串", 行);
    Node *累 = 头;
    while (累->next) {
        Node *右 = 累->next;
        Node *余 = 右->next;
        右->next = NULL;
        Node *加 = new_node();
        if (!加) { free_tree(累); return fail("内存不够了", 行); }
        加->type = ND_BIN; 加->op = TK_ADD; 加->line = 行;
        累->next = NULL;                    /* 斩旧链：lhs 收编后原兄弟位必须清（双重引用=双重释放） */
        加->lhs = 累; 加->rhs = 右;
        加->next = 余;
        累 = 加;
    }
    累->line = 行;
    return 累;
}

static Node *power(void) {
    Node *base = atom();
    if (!base) return NULL;
    while (peek()->type == TK_LB) {               /* V0.6：a[i] 下标（后缀，最紧） */
        int ln = line_of(peek());
        Node *ix, *n;
        advance();
        ix = expression();
        if (!ix) { free_tree(base); return NULL; }
        if (peek()->type != TK_RB) {
            free_tree(base); free_tree(ix);
            return fail("下标没闭合——少了右中括号 ]", line_of(peek()));
        }
        advance();
        n = new_node();
        if (!n) { free_tree(base); free_tree(ix); return fail("内存不够了", ln); }
        n->type = ND_INDEX;
        n->line = ln;
        n->lhs = base;
        n->rhs = ix;
        base = n;
    }
    if (peek()->type == TK_POW) {
        int ln = line_of(peek());
        Node *n;
        advance();
        Node *ex = unary();           /* 右结合，且 2^-3 合法 */
        if (!ex) { free_tree(base); return NULL; }
        n = new_node();
        if (!n) { free_tree(base); free_tree(ex); return fail("内存不够了", ln); }
        n->type = ND_BIN;
        n->op = TK_POW;
        n->line = ln;
        n->lhs = base;
        n->rhs = ex;
        return n;
    }
    return base;
}

static Node *unary(void) {
    const Token *t = peek();
    /* 0.5.10：算术词前缀调用式 乘(a,b)/除以(a,b)/整除(a,b)/模(a,b)/乘方(a,b)
     * ——AI 高频自然写法（横评实锤）→ 编译为 ND_BIN（享既有常量折叠）。
     * 白名单只收无歧义五词：加减与一元 -(/+( 冲突不收 */
    if ((t->type == TK_MUL || t->type == TK_DIV || t->type == TK_IDIV ||
         t->type == TK_MOD || t->type == TK_POW) && peek2()->type == TK_LP) {
        int ln = line_of(t);
        TokenType op = t->type;
        Node *a, *b, *n;
        advance();   /* 算术词 */
        advance();   /* ( */
        a = expression();
        if (!a) return NULL;
        if (peek()->type != TK_COMMA) { free_tree(a); return fail("前缀式要两个参数：比如 整除(a, b)——中间用逗号", line_of(peek())); }
        advance();
        b = expression();
        if (!b) { free_tree(a); return NULL; }
        if (peek()->type != TK_RP) { free_tree(a); free_tree(b); return fail("前缀式右括号没找到：比如 整除(a, b)", line_of(peek())); }
        advance();
        n = new_node();
        if (!n) { free_tree(a); free_tree(b); return fail("内存不够了", ln); }
        n->type = ND_BIN; n->line = ln; n->op = op;
        n->lhs = a; n->rhs = b;
        return n;
    }
    if (t->type == TK_SUB) {
        int ln = line_of(t);
        Node *c, *n;
        advance();
        c = unary();
        if (!c) return NULL;
        n = new_node();
        if (!n) { free_tree(c); return fail("内存不够了", ln); }
        n->type = ND_NEG;
        n->line = ln;
        n->lhs = c;
        return n;
    }
    return power();
}

static Node *term(void) {
    Node *l = unary();
    if (!l) return NULL;                    /* V0.9.1 修：左臂失败立刻退，
                                             * 否则 整除(3) 会拼成 BIN(整除, NULL, 3) 编译期段错误 */
    for (;;) {
        TokenType tt = peek()->type;
        Node *r, *n;
        int ln;
        if (tt != TK_MUL && tt != TK_DIV && tt != TK_IDIV && tt != TK_MOD) break;
        ln = line_of(peek());
        advance();
        r = unary();
        if (!r) { free_tree(l); return NULL; }
        n = new_node();
        if (!n) { free_tree(l); free_tree(r); return fail("内存不够了", ln); }
        n->type = ND_BIN;
        n->line = ln;
        n->op = tt;
        n->lhs = l;
        n->rhs = r;
        l = n;
    }
    return l;
}

static Node *sum(void) {
    Node *l = term();
    if (!l) return NULL;                    /* V0.9.1 修：同 term，左臂失败立刻退 */
    for (;;) {
        TokenType tt = peek()->type;
        Node *r, *n;
        int ln;
        if (tt != TK_ADD && tt != TK_SUB) break;
        ln = line_of(peek());
        advance();
        r = term();
        if (!r) { free_tree(l); return NULL; }
        n = new_node();
        if (!n) { free_tree(l); free_tree(r); return fail("内存不够了", ln); }
        n->type = ND_BIN;
        n->line = ln;
        n->op = tt;
        n->lhs = l;
        n->rhs = r;
        l = n;
    }
    return l;
}

static Node *comparison(void) {
    Node *l = sum();
    if (!l) return NULL;
    if (is_cmp(peek()->type)) {
        int ln = line_of(peek());
        int op = peek()->type;
        Node *r, *n;
        advance();
        r = sum();   /* v3.2 修（蓝图「比较右算式」项）：右边原只认一元——a == b + c 都解析不了。
                        现在收完整加减乘除——a < b + 1、甲 == 乙 + "尾" 全合法；
                        连写禁止保留（1<2<3 仍报错——sum 不吞比较符）。 */
        if (!r) { free_tree(l); return NULL; }
        if (is_cmp(peek()->type)) {
            free_tree(l);
            free_tree(r);
            return fail("比较不能连写（比如 1<2<3）——要写 1<2 且 2<3", line_of(peek()));
        }
        n = new_node();
        if (!n) { free_tree(l); free_tree(r); return fail("内存不够了", ln); }
        n->type = ND_BIN;
        n->op = op;
        n->line = ln;
        n->lhs = l;
        n->rhs = r;
        return n;
    }
    return l;
}

static Node *not_expr(void) {
    const Token *t = peek();
    if (t->type == TK_NOT) {
        int ln = line_of(t);
        Node *c, *n;
        advance();
        c = not_expr();
        if (!c) return NULL;
        n = new_node();
        if (!n) { free_tree(c); return fail("内存不够了", ln); }
        n->type = ND_NEG;
        n->op = TK_NOT;
        n->line = ln;
        n->lhs = c;
        return n;
    }
    return comparison();
}

static Node *and_expr(void) {
    Node *l = not_expr();
    if (!l) return NULL;
    while (peek()->type == TK_AND) {
        int ln = line_of(peek());
        Node *r, *n;
        advance();
        r = not_expr();
        if (!r) { free_tree(l); return NULL; }
        n = new_node();
        if (!n) { free_tree(l); free_tree(r); return fail("内存不够了", ln); }
        n->type = ND_BIN;
        n->op = TK_AND;
        n->line = ln;
        n->lhs = l;
        n->rhs = r;
        l = n;
    }
    return l;
}

static Node *or_expr(void) {
    Node *l = and_expr();
    if (!l) return NULL;
    while (peek()->type == TK_OR) {
        int ln = line_of(peek());
        Node *r, *n;
        advance();
        r = and_expr();
        if (!r) { free_tree(l); return NULL; }
        n = new_node();
        if (!n) { free_tree(l); free_tree(r); return fail("内存不够了", ln); }
        n->type = ND_BIN;
        n->op = TK_OR;
        n->line = ln;
        n->lhs = l;
        n->rhs = r;
        l = n;
    }
    return l;
}

static Node *expression(void) {
    if (peek()->type == TK_IF) {
        int ln = line_of(peek());
        Node *c, *a, *b, *n;
        advance();
        c = expression();
        if (!c) return NULL;
        if (peek()->type != TK_THEN) {
            free_tree(c);
            return fail("若…后面缺“则”：若 条件 则 A 否则 B", line_of(peek()));
        }
        advance();
        a = expression();
        if (!a) { free_tree(c); return NULL; }
        if (peek()->type != TK_ELSE) {
            free_tree(c); free_tree(a);
            return fail("若…则…后面缺“否则”", line_of(peek()));
        }
        advance();
        b = expression();
        if (!b) { free_tree(c); free_tree(a); return NULL; }
        n = new_node();
        if (!n) { free_tree(c); free_tree(a); free_tree(b); return fail("内存不够了", ln); }
        n->type = ND_IF;
        n->line = ln;
        n->lhs = c;
        n->rhs = a;
        n->arg = b;
        return n;
    }
    return or_expr();
}

static Node *statement_core(void) {
    const Token *t = peek();
    int ln = line_of(t);

    if (t->type == TK_RET) {
        Node *v, *n;
        if (块深 == 0)
            return fail("“返回”只能写在函数体里——顶层没有东西可返回", ln);
        advance();
        if (peek()->type == TK_NEWLINE || peek()->type == TK_END || peek()->type == TK_EOF)
            return fail("返回后面要一个算式（比如 返回 n 乘 2）", ln);
        v = expression();
        if (!v) return NULL;
        n = new_node();
        if (!n) { free_tree(v); return fail("内存不够了", ln); }
        n->type = ND_RET;
        n->line = ln;
        n->lhs = v;
        return n;
    }

    if (t->type == TK_BREAK || t->type == TK_CONTINUE) {
        Node *n;
        advance();
        n = new_node();
        if (!n) return fail("内存不够了", ln);
        n->type = (t->type == TK_BREAK) ? ND_BREAK : ND_CONTINUE;
        n->line = ln;
        return n;
    }
    if (t->type == TK_PRINT) {
        /* V1.0.1：打印 a, b, c —— 括号可有可无、逗号分隔多参（Python print 手感）。
         * 歧义裁决：打印(x) 的括号既是参表也可能是分组（打印 (1加3)乘4+阶乘(6)）。
         * 裁法：先按参表试探；括号闭合后若紧跟运算词 → 回溯词牌游标，按普通表达式重析。
         * 逗号是铁证：括号内一旦见逗号，必是参表，不再回溯。 */
        advance();
        {
            Node **件 = malloc(sizeof(Node *) * 8);
            int 计 = 0, 容 = 8;
            if (!件) return fail("内存不够了", ln);
            if (peek()->type == TK_LP) {
                const Token *存 = cur;
                advance();
                if (peek()->type == TK_RP) {         /* V1.0.2：打印() → 空行 */
                    advance();
                    goto 组打印;
                }
                Node *e1 = expression();
                if (!e1) goto 件清;
                if (peek()->type == TK_COMMA) {
                    件[计++] = e1;                       /* 逗号铁证：参数表坐实 */
                    for (;;) {
                        advance();
                        Node *e = expression();
                        if (!e) goto 件清;
                        if (计 == 容) { 容 *= 2; Node **再 = realloc(件, sizeof(Node *) * (size_t)容);
                                        if (!再) { free_tree(e); goto 件清; } 件 = 再; }
                        件[计++] = e;
                        if (peek()->type == TK_COMMA) continue;
                        break;
                    }
                    if (peek()->type != TK_RP) goto 件清;
                    advance();
                    while (peek()->type == TK_COMMA) {   /* 打印 (x), y —— 括号后接参也接 */
                        advance();
                        Node *e = expression();
                        if (!e) goto 件清;
                        if (计 == 容) { 容 *= 2; Node **再 = realloc(件, sizeof(Node *) * (size_t)容);
                                        if (!再) { free_tree(e); goto 件清; } 件 = 再; }
                        件[计++] = e;
                    }
                    goto 组打印;
                }
                if (peek()->type == TK_RP) {
                    advance();
                    {
                        TokenType 后 = peek()->type;
                        int 接算 = (后 == TK_ADD || 后 == TK_SUB || 后 == TK_MUL || 后 == TK_DIV ||
                                    后 == TK_IDIV || 后 == TK_MOD || 后 == TK_POW ||
                                    后 == TK_EQ || 后 == TK_NE || is_cmp(后) ||
                                    后 == TK_AND || 后 == TK_OR || 后 == TK_LB);
                        if (!接算) {                      /* 打印(x)：参表读法成立 */
                            件[计++] = e1;
                            while (peek()->type == TK_COMMA) {
                                advance();
                                Node *e = expression();
                                if (!e) goto 件清;
                                if (计 == 容) { 容 *= 2; Node **再 = realloc(件, sizeof(Node *) * (size_t)容);
                                                if (!再) { free_tree(e); goto 件清; } 件 = 再; }
                                件[计++] = e;
                            }
                            goto 组打印;
                        }
                        /* 打印 (1加3)乘4……：括号是分组的——回溯重析 */
                        cur = 存;
                        free_tree(e1);
                        goto 表达式路;
                    }
                }
                /* 括号内既无逗号也不闭合：不是参表——回溯按表达式（报错也更贴切） */
                cur = 存;
                free_tree(e1);
                goto 表达式路;
            }
        表达式路:
            {
                for (;;) {
                    Node *e = expression();
                    if (!e) goto 件清;
                    if (计 == 容) { 容 *= 2; Node **再 = realloc(件, sizeof(Node *) * (size_t)容);
                                    if (!再) { free_tree(e); goto 件清; } 件 = 再; }
                    件[计++] = e;
                    if (peek()->type == TK_COMMA) { advance(); continue; }
                    break;
                }
                goto 组打印;
            }
        组打印:
            {
                Node *打 = new_node();
                if (!打) goto 件清;
                打->type = ND_PRINT; 打->line = ln;
                if (计 == 0) {                           /* 打印() → 空行 */
                    Node *空 = new_node();
                    if (!空) { free(打); goto 件清; }
                    空->type = ND_STR; 空->line = ln;
                    空->name = malloc(1); 空->name[0] = 0;
                    打->lhs = 空;
                } else {
                    打->lhs = 件[0];
                    Node **尾 = &打->chain;              /* 参数 2..N 用 next 串成链（与 ND_CALL 实参同款） */
                    for (int i = 1; i < 计; i++) { *尾 = 件[i]; 尾 = &件[i]->next; }
                    *尾 = NULL;
                }
                free(件);
                return 打;
            }
        件清:
            for (int i = 0; i < 计; i++) free_tree(件[i]);
            free(件);
            return fail("打印的参数列表没写对——括号要配对、逗号后要有算式", line_of(peek()));
        }
    }
    if (t->type == TK_TRAV) {                     /* V0.7：遍历 x 于 列表：块体 */
        Node *n, *seq;
        char *var;
        advance();                                /* 遍历 */
        if (t->type != TK_IDENT && peek()->type != TK_IDENT)
            return fail("遍历后面要一个变量名：遍历 x 于 列表", line_of(peek()));
        {
            const Token *vt = peek();
            var = dup_name(vt);
            if (!var) return fail("内存不够了", ln);
            advance();
        }
        {
            const Token *w = peek();
            if ((w->type == TK_IDENT && w->nameLen == 3 && memcmp(w->name, "于", 3) == 0) ||
                (w->type == TK_IDENT && w->nameLen == 3 && memcmp(w->name, "从", 3) == 0)) advance();   /* 0.5.9：从=于（AI 高频写 遍历 i 从 1 到 5） */
            else {
                free(var);
                return fail("遍历 x 后面要 于 列表：——比如 遍历 x 于 成绩：", line_of(peek()));
            }
        }
        seq = expression();
        if (!seq) { free(var); return NULL; }
        /* 0.5.9：遍历 i 于 A 到 B：—— 范围式（AI 高频自然写法，横评 9/50 实锤）→ 编译为 序列(A, B) 调用，零 VM 改动 */
        {
            const Token *w = peek();
            if (w->type == TK_IDENT && w->nameLen == 3 && memcmp(w->name, "到", 3) == 0) {
                Node *b2 = NULL, *调;
                advance();                            /* 吃 到 */
                b2 = expression();
                if (!b2) { free(var); free_tree(seq); return NULL; }
                调 = new_node();
                if (!调) { free(var); free_tree(seq); free_tree(b2); return fail("内存不够了", ln); }
                调->type = ND_CALL; 调->line = ln;
                调->name = malloc(7);
                if (!调->name) { free(调); free(var); free_tree(seq); free_tree(b2); return fail("内存不够了", ln); }
                memcpy(调->name, "范围\0", 7);
                调->chain = seq;                       /* 实参 1（chain=参链头） */
                seq->next = b2;                        /* 实参 2（next=参链尾） */
                seq = 调;
            }
        }
        n = new_node();
        if (!n) { free(var); free_tree(seq); return fail("内存不够了", ln); }
        n->type = ND_FOREACH;
        n->line = ln;
        n->name = var;                            /* 循环变量（所有权归节点） */
        n->lhs = seq;                             /* 列表表达式 */
        if (peek()->type != TK_COLON) {
            if (peek()->type != TK_NEWLINE) {   /* 0.5.9 容错：忘行尾冒号（AI 高频错，横评 11/20）——换行即块体，静默补 */
                free_tree(n);
                return fail("遍历头后面要有冒号：", line_of(peek()));
            }
        } else advance();                      /* 吃掉冒号 */
        n->arg = block_after_colon(ln);           /* 块体 */
        if (!n->arg) { free_tree(n); return NULL; }
        n->blockform = 1;
        return n;
    }

    if (t->type == TK_WHILE || t->type == TK_UNTIL) {
        Node *cond, *body, *n;
        advance();
        cond = expression();
        if (!cond) return NULL;
        if (peek()->type != TK_COLON) {
            if (peek()->type != TK_NEWLINE) {   /* 0.5.9 容错：忘行尾冒号 */
                free_tree(cond);
                return fail(t->type == TK_WHILE
                            ? "“当”后面要 '：' 开块：当 条件：（下一行缩进写循环体）"
                            : "“直到”后面要 '：' 开块：直到 条件：", line_of(peek()));
            }
        } else advance();
        body = block_after_colon(ln);
        if (!body) { free_tree(cond); return NULL; }
        n = new_node();
        if (!n) { free_tree(cond); free_tree(body); return fail("内存不够了", ln); }
        n->type = (t->type == TK_WHILE) ? ND_WHILE : ND_UNTIL;
        n->line = ln;
        n->blockform = 1;
        n->lhs = cond;
        n->rhs = body;
        return n;
    }

    if (t->type == TK_FN) {
        char *params[明_参数上限];
        const Token *ptoks[明_参数上限];
        int np = 0, k;
        Node *def, *body;
        advance();
        if (peek()->type != TK_IDENT)
            return fail("函数名要是名字（中英文都行）：函数 名字(参数) = 算式", line_of(peek()));
        def = new_node();
        if (!def) return fail("内存不够了", ln);
        def->type = ND_DEF;
        def->line = ln;
        def->name = dup_name(peek());
        if (!def->name) { free(def); return fail("内存不够了", ln); }
        advance();
        if (peek()->type != TK_LP) {
            free(def->name); free(def);
            return fail("函数名后面要有括号和参数：函数 名字(参数) = 算式", line_of(peek()));
        }
        advance();
        if (peek()->type != TK_RP) {
            for (;;) {
                if (np >= 明_参数上限) {
                    while (np) free(params[--np]);
                    free(def->name); free(def);
                    return fail("参数太多了（上限 16 个）", line_of(peek()));
                }
                if (peek()->type != TK_IDENT) {
                    while (np) free(params[--np]);
                    free(def->name); free(def);
                    return fail("参数名要是名字", line_of(peek()));
                }
                for (k = 0; k < np; k++) {
                    if (ptoks[k]->nameLen == peek()->nameLen &&
                        memcmp(ptoks[k]->name, peek()->name, (size_t)peek()->nameLen) == 0) {
                        while (np) free(params[--np]);
                        free(def->name); free(def);
                        return fail("参数重名了——每个参数名字要不一样", line_of(peek()));
                    }
                }
                ptoks[np] = peek();
                params[np] = dup_name(peek());
                if (!params[np]) {
                    while (np) free(params[--np]);
                    free(def->name); free(def);
                    return fail("内存不够了", ln);
                }
                np++;
                advance();
                if (peek()->type == TK_COMMA) { advance(); continue; }
                break;
            }
        }
        if (peek()->type != TK_RP) {
            while (np) free(params[--np]);
            free(def->name); free(def);
            return fail("参数表没闭合——少了右括号", line_of(peek()));
        }
        advance();

        if (peek()->type == TK_ASSIGN) {           /* 单表达式形式 */
            advance();
            body = expression();
            if (!body) {
                while (np) free(params[--np]);
                free(def->name); free(def);
                return NULL;
            }
            def->arg = body;
            def->nparam = np;
            def->params = malloc(sizeof(char *) * (size_t)(np ? np : 1));
            if (!def->params) {
                free_tree(body);
                while (np) free(params[--np]);
                free(def->name); free(def);
                return fail("内存不够了", ln);
            }
            for (k = 0; k < np; k++) def->params[k] = params[k];
            return def;
        }
        if (peek()->type == TK_COLON || peek()->type == TK_NEWLINE) {   /* 多行体形式（0.5.9：忘行尾冒号也容错） */
            if (peek()->type == TK_COLON) advance();
            body = block_after_colon(ln);
            if (!body) {
                while (np) free(params[--np]);
                free(def->name); free(def);
                return NULL;
            }
            def->arg = body;
            def->nparam = np;
            def->params = malloc(sizeof(char *) * (size_t)(np ? np : 1));
            if (!def->params) {
                free_tree(body);
                while (np) free(params[--np]);
                free(def->name); free(def);
                return fail("内存不够了", ln);
            }
            for (k = 0; k < np; k++) def->params[k] = params[k];
            def->blockform = 1;
            return def;
        }
        while (np) free(params[--np]);
        free(def->name); free(def);
        return fail("函数定义要 '='（单表达式）或 '：'（多行函数体）", line_of(peek()));
    }

    if (t->type == TK_IF)
        return if_statement();

    {
        /* V0.6：赋值目标支持 名字 和 a[i]——先按表达式解析，撞到 = 再回看目标 */
        Node *target = expression();
        if (!target) return NULL;
        if (peek()->type == TK_ASSIGN) {
            Node *v;
            advance();   /* = */
            v = expression();
            if (!v) { free_tree(target); return NULL; }
            if (target->type == ND_VAR) {
                Node *set = target;
                set->type = ND_SET;      /* V0.6：复用节点，类型必须换牌 */
                set->line = ln;
                set->lhs = v;
                return set;
            }
            if (target->type == ND_INDEX) {
                Node *set = new_node();
                if (!set) { free_tree(target); free_tree(v); return fail("内存不够了", ln); }
                set->type = ND_SETIDX;
                set->line = ln;
                set->lhs = target;    /* a[i] 整体 */
                set->rhs = v;         /* 右值 */
                return set;
            }
            free_tree(target); free_tree(v);
            return fail("不能给算式赋值——等号左边要是变量或 a[i]", ln);
        }
        return target;
    }
}

static Node *if_statement(void) {
    const Token *t = peek();
    int ln = line_of(t);
    Node *cond, *then_blk, *else_blk = NULL, *n;

    advance();   /* 若 */
    cond = expression();
    if (!cond) return NULL;

    if (peek()->type == TK_THEN) {                 /* 单行式（V0.2 同款） */
        Node *a, *b;
        advance();
        a = expression();
        if (!a) { free_tree(cond); return NULL; }
        if (peek()->type != TK_ELSE) {
            free_tree(cond); free_tree(a);
            return fail("若…则…后面缺“否则”", line_of(peek()));
        }
        advance();
        b = expression();
        if (!b) { free_tree(cond); free_tree(a); return NULL; }
        n = new_node();
        if (!n) { free_tree(cond); free_tree(a); free_tree(b); return fail("内存不够了", ln); }
        n->type = ND_IF;
        n->line = ln;
        n->lhs = cond;
        n->rhs = a;
        n->arg = b;
        return n;
    }

    if (peek()->type != TK_COLON) {
        if (peek()->type != TK_NEWLINE)   /* 0.5.9 容错：忘行尾冒号 */
            return fail("若后面要 '则'（单行式）或 '：'（语句块）", line_of(peek()));
    } else advance();
    then_blk = block_after_colon(ln);
    if (!then_blk) { free_tree(cond); return NULL; }

    if (peek()->type == TK_ELSE) {
        advance();
        if (peek()->type == TK_IF) {               /* 否则若 链 */
            else_blk = if_statement();
            if (!else_blk) { free_tree(cond); free_tree(then_blk); return NULL; }
        } else {
            if (peek()->type != TK_COLON) {
                if (peek()->type != TK_NEWLINE) {   /* 0.5.9 容错：忘行尾冒号 */
                    free_tree(cond); free_tree(then_blk);
                    return fail("“否则”后面要接 '：' 开块，或直接写 否则 若…", line_of(peek()));
                }
            } else advance();
            else_blk = block_after_colon(ln);
            if (!else_blk) { free_tree(cond); free_tree(then_blk); return NULL; }
        }
    }

    n = new_node();
    if (!n) {
        free_tree(cond); free_tree(then_blk); free_tree(else_blk);
        return fail("内存不够了", ln);
    }
    n->type = ND_IFS;
    n->line = ln;
    n->blockform = 1;
    n->lhs = cond;
    n->rhs = then_blk;
    n->arg = else_blk;
    return n;
}

/* v2 修（V1.0 老病）：语句链挂在 ->chain，而 ND_CALL 的实参链也在 ->chain——
 * 函数体里一旦有裸调用语句，下一条语句就把实参链踩掉，块被截断。
 * 修法：裸调用 / 多参打印 语句包一层 ND_BLOCK 壳（blockform=2），语句链走壳，实参链留在里头。
 * 虚拟机侧 comp_stmt 对 blockform==2 的壳直接透传编译（echo 也透传）。 */
static Node *语句入链(Node *st) {
    /* v2.4 修（V1.0 老病漏网）：单参 打印(x) 的参数走 lhs、chain 空着——
     * 块链借 chain 串下一条语句，编译器又把 chain 当参数链走——下一条语句被当参数吃掉。
     * 打印语句一律包壳（与裸调用同款），链路各归各。 */
    if (st && (st->type == ND_CALL || st->type == ND_PRINT)) {
        Node *w = new_node();
        if (!w) return NULL;
        w->type = ND_BLOCK; w->line = st->line; w->lhs = st; w->blockform = 2;
        return w;
    }
    return st;
}

static Node *block_after_colon(int headerLine) {
    Node *head = NULL, **tail = &head;

    块深++;
    if (peek()->type != TK_NEWLINE) {              /* 同行单句块 */
        Node *st = statement();
        块深--;
        if (!st) return NULL;
        return st;
    }
    advance();   /* 换行 */
    if (peek()->type == TK_INDENT) {
        advance();
    } else if (peek()->type == TK_END || peek()->type == TK_EOF) {
        块深--;
        return (peek()->type == TK_END) ? need_more()
             : fail("文件在冒号后就结束了——块内容还没写", headerLine);
    } else if (peek()->type == TK_DEDENT) {
        块深--;
        return fail("冒号后面是空的——下一行缩进一格写块内容", headerLine);
    } else {
        块深--;
        return fail("冒号后面要换行，然后缩进一格写块内容", line_of(peek()));
    }

    for (;;) {
        TokenType tt = peek()->type;
        if (tt == TK_DEDENT) { advance(); break; }
        if (tt == TK_EOF) break;
        if (tt == TK_END) {
            块深--;
            free_tree(head);
            return need_more();
        }
        {
            Node *st = statement();
            if (!st) { 块深--; free_tree(head); return NULL; }
            st = 语句入链(st);
            if (!st) { 块深--; free_tree(head); return fail("内存不够了", headerLine); }
            *tail = st;
            tail = &st->chain;
        }
    }
    块深--;
    if (!head)
        return fail("这个块是空的——缩进行里至少写一句（比如 返回 0）", headerLine);
    {
        Node *blk = new_node();
        if (!blk) { free_tree(head); return fail("内存不够了", headerLine); }
        blk->type = ND_BLOCK;
        blk->line = headerLine;
        blk->lhs = head;
        return blk;
    }
}

static Node *statement(void) {
    Node *n = statement_core();
    if (!n) return NULL;
    if (!n->blockform) {
        if (peek()->type == TK_NEWLINE) {
            advance();
        } else if (peek()->type != TK_END && peek()->type != TK_DEDENT &&
                   peek()->type != TK_EOF) {
            TokenType tt = peek()->type;
            free_tree(n);
            if (tt == TK_NUM || tt == TK_IDENT || tt == TK_TRUE || tt == TK_FALSE)
                return fail("名字和数字/名字要隔开——汉字名相连会吞成一个名字，运算词两边留空格", line_of(peek()));
            return fail("一句后面还有多余的东西——多句请分行写", line_of(peek()));
        }
    }
    return n;
}

/* ---- 常量折叠（V0.4）：把纯常量子树在解析期算掉——用户的"特化"想法第一步。
 * 铁律：与求值.c 语义逐位一致；可能报错（除零/溢出/阶乘21）的子树一律不折，
 * 留给运行时诚实报错；短路逻辑只在"一侧已定胜负且另一侧可证无错"时折。 ---- */

static void fold_stmts_impl(Node *head);   /* 前置：fold_stmt 的 ND_BLOCK 分支要用 */

static int num_truthy(const Node *c) {
    return c->isInt ? (c->inum != 0) : (c->num != 0.0);
}

static void fold_node(Node *n) {
    if (!n) return;
    switch (n->type) {
    case ND_NEG: {
        Node *c;
        fold_node(n->lhs);
        c = n->lhs;
        if (c && c->type == ND_NUM && !c->isBool &&
            !(c->isInt && c->inum == LLONG_MIN)) {   /* -MIN 溢出，留给运行时 */
            if (c->isInt) { n->inum = -c->inum; n->isInt = 1; n->isBool = 0; }
            else          { n->num  = -c->num;  n->isInt = 0; n->isBool = 0; }
            n->type = ND_NUM;
            free(c);
            n->lhs = NULL;
        }
        return;
    }
    case ND_BIN: {
        Node *l, *r;
        long long li, ri, res;
        double ld, rd;
        int bothInt;
        fold_node(n->lhs);
        fold_node(n->rhs);
        l = n->lhs; r = n->rhs;
        /* v2.9 常量折叠补：字面量拼接——"文" 加 "本" 解析期合成 "文本"（含 {} 插值的早成链，不来这） */
        if (n->op == TK_ADD && l && r && l->type == ND_STR && r->type == ND_STR) {
            size_t 合长 = strlen(l->name) + strlen(r->name);
            if (合长 < (1u << 20)) {                       /* 超长不折，留给运行时 */
                char *合 = malloc(合长 + 1);
                if (合) {
                    memcpy(合, l->name, strlen(l->name));
                    memcpy(合 + strlen(l->name), r->name, strlen(r->name) + 1);
                    free_tree(l); free_tree(r);
                    n->lhs = n->rhs = NULL;
                    n->type = ND_STR;
                    n->name = 合;                           /* 原 ND_BIN 无 name——直接接管 */
                    return;
                }
            }
        }
        if (!l || !r || l->type != ND_NUM || r->type != ND_NUM) return;
        /* 短路：一侧已定胜负就折（ND_NUM 子树已可证无报错） */
        if (n->op == TK_OR) {
            int val = num_truthy(l) ? 1 : (num_truthy(r));
            if (num_truthy(l) || r->type == ND_NUM) {
                free_tree(l); free_tree(r);
                n->lhs = n->rhs = NULL;
                n->type = ND_NUM; n->isBool = 1; n->isInt = 1; n->inum = val;
                return;
            }
            return;
        }
        if (n->op == TK_AND) {
            int val = !num_truthy(l) ? 0 : (num_truthy(r));
            if (!num_truthy(l) || r->type == ND_NUM) {
                free_tree(l); free_tree(r);
                n->lhs = n->rhs = NULL;
                n->type = ND_NUM; n->isBool = 1; n->isInt = 1; n->inum = val;
                return;
            }
            return;
        }
        li = l->inum; ri = r->inum;
        ld = l->isInt ? (double)l->inum : l->num;
        rd = r->isInt ? (double)r->inum : r->num;
        bothInt = l->isInt && r->isInt;
        if (n->op == TK_EQ || n->op == TK_NE || n->op == TK_LT ||
            n->op == TK_GT || n->op == TK_LE || n->op == TK_GE) {
            int cmp;
            if (bothInt) cmp = (li < ri) ? -1 : (li > ri) ? 1 : 0;
            else         cmp = (ld < rd) ? -1 : (ld > rd) ? 1 : 0;
            switch (n->op) {
            case TK_EQ: res = (cmp == 0); break;
            case TK_NE: res = (cmp != 0); break;
            case TK_LT: res = (cmp <  0); break;
            case TK_GT: res = (cmp >  0); break;
            case TK_LE: res = (cmp <= 0); break;
            default:    res = (cmp >= 0); break;
            }
            free_tree(l); free_tree(r);
            n->lhs = n->rhs = NULL;
            n->type = ND_NUM; n->isBool = 1; n->isInt = 1; n->inum = res;
            return;
        }
        switch (n->op) {
        case TK_ADD: case TK_SUB: case TK_MUL:
            if (bothInt) {
                long long acc = 0; int of = 0;
                if (n->op == TK_ADD) { if (__builtin_add_overflow(li, ri, &acc)) of = 1; }
                else if (n->op == TK_SUB) { if (__builtin_sub_overflow(li, ri, &acc)) of = 1; }
                else { if (__builtin_mul_overflow(li, ri, &acc)) of = 1; }
                if (of) return;                       /* 溢出留给运行时报错 */
                free_tree(l); free_tree(r);
                n->lhs = n->rhs = NULL;
                n->type = ND_NUM; n->isBool = 0; n->isInt = 1; n->inum = acc;
            } else {
                double acc = (n->op == TK_ADD) ? ld + rd : (n->op == TK_SUB) ? ld - rd : ld * rd;
                if (isinf(acc) || isnan(acc)) return;
                free_tree(l); free_tree(r);
                n->lhs = n->rhs = NULL;
                n->type = ND_NUM; n->isBool = 0; n->isInt = 0; n->num = acc;
            }
            return;
        case TK_DIV:
            if (rd == 0.0 || isinf(ld / rd) || isnan(ld / rd)) return;
            free_tree(l); free_tree(r);
            n->lhs = n->rhs = NULL;
            n->type = ND_NUM; n->isBool = 0; n->isInt = 0; n->num = ld / rd;
            return;
        case TK_IDIV:
            if (!bothInt || ri == 0 || (li == LLONG_MIN && ri == -1)) return;
            free_tree(l); free_tree(r);
            n->lhs = n->rhs = NULL;
            n->type = ND_NUM; n->isBool = 0; n->isInt = 1; n->inum = li / ri;
            return;
        case TK_MOD:
            if (!bothInt || ri == 0 || (li == LLONG_MIN && ri == -1)) return;
            free_tree(l); free_tree(r);
            n->lhs = n->rhs = NULL;
            n->type = ND_NUM; n->isBool = 0; n->isInt = 1; n->inum = li % ri;
            return;
        case TK_POW:
            if (bothInt && ri >= 0) {
                long long acc = 1, base = li; long long e = ri; int of = 0;
                while (e > 0) {
                    if (e & 1) { if (__builtin_mul_overflow(acc, base, &acc)) { of = 1; break; } }
                    e >>= 1;
                    if (e) { if (__builtin_mul_overflow(base, base, &base)) { of = 1; break; } }
                }
                if (of) return;
                free_tree(l); free_tree(r);
                n->lhs = n->rhs = NULL;
                n->type = ND_NUM; n->isBool = 0; n->isInt = 1; n->inum = acc;
            } else {
                double v;
                if (ld == 0.0 && rd < 0) return;
                v = pow(ld, rd);
                if (isnan(v) || isinf(v)) return;
                free_tree(l); free_tree(r);
                n->lhs = n->rhs = NULL;
                n->type = ND_NUM; n->isBool = 0; n->isInt = 0; n->num = v;
            }
            return;
        default:
            return;
        }
    }
    case ND_CALL: {
        Node *a;
        for (a = n->chain; a; a = a->next) fold_node(a);   /* 实参链：chain 起头、next 兄弟 */
        /* 阶乘(0..20 的整常量) → 直接折成数（21 起留给运行时执法报错） */
        if (n->name && strlen(n->name) == 6 &&
            memcmp(n->name, "\xE9\x98\xB6\xE4\xB9\x98", 6) == 0 &&
            n->chain && !n->chain->next &&
            n->chain->type == ND_NUM && n->chain->isInt && !n->chain->isBool &&
            n->chain->inum >= 0 && n->chain->inum <= 20) {
            long long k = n->chain->inum, acc = 1;
            for (long long t = 2; t <= k; t++) acc *= t;
            free(n->name);
            n->name = NULL;
            free_tree(n->chain);
            n->chain = NULL;
            n->type = ND_NUM; n->isBool = 0; n->isInt = 1; n->inum = acc;
        }
        return;
    }
    case ND_IF: {
        Node *keep, *dead;
        fold_node(n->lhs);
        fold_node(n->rhs);
        fold_node(n->arg);
        if (n->lhs && n->lhs->type == ND_NUM) {   /* 常量条件：运行时只走一支，折叠同构 */
            keep = num_truthy(n->lhs) ? n->rhs : n->arg;
            dead = num_truthy(n->lhs) ? n->arg : n->rhs;
            if (!keep) return;
            if (dead) free_tree(dead);
            free_tree(n->lhs);
            {
                Node tmp = *keep;
                free(keep);
                *n = tmp;
            }
        }
        return;
    }
    default:
        /* v2.9 破案：ND_PRINT/ND_RET/ND_SET 的实参从前根本没人递归——折叠形同虚设。
         * 默认走查三杆（lhs/rhs/arg）——fold_node 幂等，重复走安全；块节点走 lhs 不走链（链归 fold_stmts_impl） */
        fold_node(n->lhs);
        fold_node(n->rhs);
        fold_node(n->arg);
        return;
    }
}

static void fold_block(Node *b);   /* 块：ND_BLOCK 语句链 或 同行单句 */

static void fold_stmt(Node *n) {
    if (!n) return;
    switch (n->type) {
    case ND_SET: case ND_RET: case ND_PRINT:
    case ND_NEG: case ND_BIN: case ND_VAR: case ND_NUM: case ND_IF:
    case ND_CALL:
        fold_node(n);
        break;
    case ND_IFS:
        fold_node(n->lhs);
        fold_block(n->rhs);
        fold_block(n->arg);
        break;
    case ND_WHILE: case ND_UNTIL:
        fold_node(n->lhs);
        fold_block(n->rhs);
        break;
    case ND_DEF:
        fold_block(n->arg);
        break;
    case ND_BLOCK:
        fold_stmts_impl(n->lhs);
        break;
    default:
        break;
    }
}

static void fold_stmts_impl(Node *head) {
    for (; head; head = head->chain) fold_stmt(head);
}

static void fold_block(Node *b) {
    if (!b) return;
    if (b->type == ND_BLOCK) fold_stmts_impl(b->lhs);
    else fold_stmt(b);
}

Node *parse(const Token *toks, const int *lines, const char **errMsg, int *errPos) {
    Node *head = NULL, **tail = &head, *prog;

    cur = toks;
    toks_base = toks;
    行号表 = lines;
    errmsg = NULL;
    errpos = -1;
    块深 = 0;

    for (;;) {
        TokenType tt = peek()->type;
        Node *st;
        if (tt == TK_EOF || tt == TK_END) break;
        if (tt == TK_DEDENT) { advance(); break; }
        if (tt == TK_NEWLINE) { advance(); continue; }
        st = statement();
        if (!st) {
            free_tree(head);
            *errMsg = errmsg;
            *errPos = errpos;
            return NULL;
        }
        st = 语句入链(st);
        if (!st) { free_tree(head); *errMsg = "内存不够了"; *errPos = -1; return NULL; }
        *tail = st;
        tail = &st->chain;
    }

    if (!head) {
        if (peek()->type == TK_EOF) {
            prog = new_node();
            if (!prog) { *errMsg = "内存不够了"; *errPos = -1; return NULL; }
            prog->type = ND_BLOCK;
            *errMsg = NULL;
            *errPos = -1;
            return prog;
        }
        *errMsg = NULL;
        *errPos = 明_待续;
        return NULL;
    }

    prog = new_node();
    if (!prog) { free_tree(head); *errMsg = "内存不够了"; *errPos = -1; return NULL; }
    prog->type = ND_BLOCK;
    prog->line = head->line;
    prog->lhs = head;
    fold_stmts_impl(prog->lhs);   /* 常量折叠：解析期把纯常量算掉（V0.4） */
    *errMsg = NULL;
    *errPos = -1;
    return prog;
}

void free_tree(Node *n) {
    if (!n) return;
    free_tree(n->lhs);
    free_tree(n->rhs);
    free_tree(n->arg);
    free_tree(n->next);
    free_tree(n->chain);
    free(n->name);
    if (n->params) {
        for (int k = 0; k < n->nparam; k++) free(n->params[k]);
        free(n->params);
    }
    free(n);
}
