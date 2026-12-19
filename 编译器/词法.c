/* 词法.c —— 第一站：把一串 UTF-8 字符切成令牌（token）。V0.3：缩进状态机版。
 *
 * V0.3 新增：
 *   - 跨行状态：缩进栈 + INDENT/DEDENT/NEWLINE 令牌（Python 同款离边规则）；
 *   - 冒号（: ：）开块；返回/且/并且/或/或者/非 保留字；&& || 别名；
 *   - 空行/纯注释不出令牌（缩进状态不变）；Tab 缩进执法报错。
 * V0.2 规则延续：
 *   - 名字 = 最长吞并：汉字名吞 [汉字|字母|_]，英文名吞 [字母|数字|_]；
 *     保留字只在整段精确等于时生效（加法、小明、函数式 都是合法名字）；
 *   - 单独的“除”“整”保留教学报错。
 * 报错原则：永不预设用户已知——说人话、给位置、指出路。
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include "明.h"

static char errbuf[512];   /* 报错缓冲（单线程，够用） */

/* 名字池：标识符在分词时就拷进来（令牌的名字指针指向池，不指向易逝的行缓冲）。
 * V0.3 教训：多行批处理把解析推迟了几十行，行缓冲早被覆盖——V0.2 逐行即析
 * 即跑侥幸没事，V0.3 必须在这里拷。池随 词法_重置() 归零。 */
static char 名字池[65536];
static int  名字池顶 = 0;

/* 读出一个 UTF-8 码点，返回读完后的指针；非法编码按单字节坏字符处理 */
static const unsigned char *next_cp(const unsigned char *p, unsigned *cp) {
    unsigned char c = p[0];
    if (c < 0x80) { *cp = c; return p + 1; }
    if ((c & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
        *cp = ((unsigned)(c & 0x1F) << 6) | (unsigned)(p[1] & 0x3F);
        return p + 2;
    }
    if ((c & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        *cp = ((unsigned)(c & 0x0F) << 12) | ((unsigned)(p[1] & 0x3F) << 6)
            | (unsigned)(p[2] & 0x3F);
        return p + 3;
    }
    if ((c & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80
                          && (p[3] & 0xC0) == 0x80) {
        *cp = ((unsigned)(c & 0x07) << 18) | ((unsigned)(p[1] & 0x3F) << 12)
            | ((unsigned)(p[2] & 0x3F) << 6) | (unsigned)(p[3] & 0x3F);
        return p + 4;
    }
    *cp = c;
    return p + 1;
}

static unsigned peek_cp(const unsigned char *p) {
    unsigned cp;
    next_cp(p, &cp);
    return cp;
}

static int is_hanzi(unsigned cp) { return cp >= 0x4E00 && cp <= 0x9FFF; }
static int is_letter(unsigned cp) {
    return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || cp == '_';
}

/* 保留字表：整段精确匹配才算（最长吞并规则） */
static const struct { const char *b; int len; TokenType t; } 词表[] = {
    {"\xE4\xB8\x8D\xE7\xAD\x89\xE4\xBA\x8E", 9, TK_NE},    /* 不等于 */
    {"\xE4\xB8\x8D\xE5\xB0\x8F\xE4\xBA\x8E", 9, TK_GE},    /* 不小于 */
    {"\xE4\xB8\x8D\xE5\xA4\xA7\xE4\xBA\x8E", 9, TK_LE},    /* 不大于 */
    {"\xE5\xB0\x8F\xE4\xBA\x8E\xE7\xAD\x89\xE4\xBA\x8E", 12, TK_LE},  /* 小于等于（0.5.9 AI 高频自然写法） */
    {"\xE5\xA4\xA7\xE4\xBA\x8E\xE7\xAD\x89\xE4\xBA\x8E", 12, TK_GE},  /* 大于等于（0.5.9） */
    {"\xE4\xB9\x98\xE6\x96\xB9", 6, TK_POW},               /* 乘方 */
    {"\xE6\x95\xB4\xE9\x99\xA4", 6, TK_IDIV},              /* 整除 */
    {"\xE9\x99\xA4\xE4\xBB\xA5", 6, TK_DIV},               /* 除以 */
    {"\xE5\x90\xA6\xE5\x88\x99", 6, TK_ELSE},              /* 否则 */
    {"\xE5\x87\xBD\xE6\x95\xB0", 6, TK_FN},                /* 函数 */
    {"\xE7\xAD\x89\xE4\xBA\x8E", 6, TK_EQ},                /* 等于 */
    {"\xE5\xA4\xA7\xE4\xBA\x8E", 6, TK_GT},                /* 大于 */
    {"\xE5\xB0\x8F\xE4\xBA\x8E", 6, TK_LT},                /* 小于 */
    {"\xE6\x88\x96\xE8\x80\x85", 6, TK_OR},                /* 或者 */
    {"\xE5\xB9\xB6\xE4\xB8\x94", 6, TK_AND},               /* 并且 */
    {"\xE8\xBF\x94\xE5\x9B\x9E", 6, TK_RET},               /* 返回 */
    {"\xE5\xBD\x93", 3, TK_WHILE},                         /* 当（V0.4） */
    {"\xE7\x9B\xB4\xE5\x88\xB0", 6, TK_UNTIL},             /* 直到（V0.4） */
    {"\xE5\x81\x9C", 3, TK_BREAK},                         /* 停（V0.4） */
    {"\xE8\xB7\xB3\xE5\x87\xBA", 6, TK_BREAK},             /* 跳出（0.5.9 停的别名——AI 高频自然写法，横评实锤） */
    {"\xE9\x81\x8D\xE5\x8E\x86", 6, TK_TRAV},               /* 遍历（V0.7） */
    {"\xE5\xBE\xAA\xE7\x8E\xAF", 6, TK_TRAV},               /* 循环（0.5.9 遍历的别名——AI 高频自然写法） */
    {"\xE8\xB7\xB3\xE8\xBF\x87", 6, TK_CONTINUE},          /* 跳过（V0.4） */
    {"\xE6\x89\x93\xE5\x8D\xB0", 6, TK_PRINT},             /* 打印（V0.4） */
    {"\xE5\x8A\xA0", 3, TK_ADD},                           /* 加 */
    {"\xE5\x87\x8F", 3, TK_SUB},                           /* 减 */
    {"\xE4\xB9\x98", 3, TK_MUL},                           /* 乘 */
    {"\xE6\xA8\xA1", 3, TK_MOD},                           /* 模 */
    {"\xE6\x88\x96", 3, TK_OR},                            /* 或 */
    {"\xE4\xB8\x94", 3, TK_AND},                           /* 且 */
    {"\xE9\x9D\x9E", 3, TK_NOT},                           /* 非 */
    {"\xE8\x8B\xA5", 3, TK_IF},                            /* 若 */
    {"\xE5\x88\x99", 3, TK_THEN},                          /* 则 */
    {"\xE7\x9C\x9F", 3, TK_TRUE},                          /* 真 */
    {"\xE5\x81\x87", 3, TK_FALSE},                         /* 假 */
};

/* 运算词子表：名字吞噬检查用（小明加小红 → 提示留空格） */
static const struct { const char *b; int len; } 运算词[] = {
    {"\xE4\xB8\x8D\xE7\xAD\x89\xE4\xBA\x8E", 9},  /* 不等于 */
    {"\xE4\xB8\x8D\xE5\xB0\x8F\xE4\xBA\x8E", 9},  /* 不小于 */
    {"\xE4\xB8\x8D\xE5\xA4\xA7\xE4\xBA\x8E", 9},  /* 不大于 */
    {"\xE4\xB9\x98\xE6\x96\xB9", 6},              /* 乘方 */
    {"\xE6\x95\xB4\xE9\x99\xA4", 6},              /* 整除 */
    {"\xE9\x99\xA4\xE4\xBB\xA5", 6},              /* 除以 */
    {"\xE7\xAD\x89\xE4\xBA\x8E", 6},              /* 等于 */
    {"\xE5\xA4\xA7\xE4\xBA\x8E", 6},              /* 大于 */
    {"\xE5\xB0\x8F\xE4\xBA\x8E", 6},              /* 小于 */
    {"\xE5\x8A\xA0", 3},                          /* 加 */
    {"\xE5\x87\x8F", 3},                          /* 减 */
    {"\xE4\xB9\x98", 3},                          /* 乘 */
    {"\xE6\xA8\xA1", 3},                          /* 模 */
};

int name_has_op_word(const char *s, int len) {
    for (size_t k = 0; k < sizeof 运算词 / sizeof 运算词[0]; k++)
        for (int i = 0; i + 运算词[k].len <= len; i++)
            if (memcmp(s + i, 运算词[k].b, (size_t)运算词[k].len) == 0)
                return 1;
    return 0;
}

/* ---- 缩进状态机（跨行） ---- */
// 缩进上限用 明.h 的 明_缩进上限
static int 缩进栈[明_缩进上限 + 1] = {0};
static int 缩进顶 = 0;            /* 当前深度；缩进栈[0]=0 永在 */

void 词法_重置(void) {
    缩进顶 = 0;
    名字池顶 = 0;
}

int 词法_深度(void) {
    return 缩进顶;
}
void 词法_缩进定(int 深) {           /* V1.0：插值迷你解析的状态快照恢复用 */
    缩进顶 = 深;
}
int 词法_池记(void) {                /* V1.0：插值迷你解析不动外层名字池 */
    return 名字池顶;
}
void 词法_池回(int 顶) {
    名字池顶 = 顶;
}

/* REPL 空行收块：把所有未退的缩进补发成 DEDENT 令牌并清栈。
 * 返回 0 成功；令牌写入 out。主控拿到后追加进缓冲再解析。 */
int 词法_收块令牌(Token *out, int maxTokens, int *count) {
    int n = 0;
    Token t;
    memset(&t, 0, sizeof t);
    t.pos = 0;
    while (缩进顶 > 0) {
        if (n >= maxTokens) return 1;
        t.type = TK_DEDENT;
        out[n++] = t;
        缩进顶--;
    }
    *count = n;
    return 0;
}

int tokenize_line(const char *line, Token *out, int maxTokens, int *count,
                  const char **errMsg, int *errPos) {
    const unsigned char *p;
    Token t;
    int n = 0, cpPos = 0;

    *errMsg = NULL;
    *errPos = -1;
    *count = 0;
    memset(&t, 0, sizeof t);

    /* ---- 输入结束：补发 DEDENT + EOF ---- */
    if (line == NULL) {
        while (缩进顶 > 0) {
            if (n >= maxTokens) { *errMsg = "这一段太复杂了，令牌装不下"; return 1; }
            t.type = TK_DEDENT;
            out[n++] = t;
            缩进顶--;
        }
        if (n >= maxTokens) { *errMsg = "这一段太复杂了，令牌装不下"; return 1; }
        t.type = TK_EOF;
        out[n++] = t;
        *count = n;
        return 0;
    }

    /* ---- 行首：缩进处理 ---- */
    {
        int spaces = 0;
        const unsigned char *q = (const unsigned char *)line;
        while (*q == ' ') { q++; spaces++; }
        if (*q == '\t') {
            *errMsg = "缩进请用空格，别用 Tab（一格就是一格，Tab 宽窄不一坑人）";
            *errPos = 0;
            return 1;
        }
        if (*q == 0 || *q == '#') {   /* 空行/纯注释：不出令牌，状态不变 */
            *count = 0;
            return 0;
        }
        if (spaces > 缩进栈[缩进顶]) {
            if (缩进顶 >= 明_缩进上限) {
                *errMsg = "缩进太深了（超过 23 层）——想想是不是少了个返回";
                *errPos = 0;
                return 1;
            }
            缩进栈[++缩进顶] = spaces;
            t.type = TK_INDENT;
            t.pos = 0;
            if (n >= maxTokens) { *errMsg = "这一段太复杂了，令牌装不下"; return 1; }
            out[n++] = t;
        } else if (spaces < 缩进栈[缩进顶]) {
            while (缩进顶 > 0 && spaces < 缩进栈[缩进顶]) {
                缩进顶--;
                t.type = TK_DEDENT;
                t.pos = 0;
                if (n >= maxTokens) { *errMsg = "这一段太复杂了，令牌装不下"; return 1; }
                out[n++] = t;
            }
            if (spaces != 缩进栈[缩进顶]) {
                *errMsg = "缩进对不齐——这一行和上面哪一块都对不上（对齐到 4 格的倍数试试）";
                *errPos = 0;
                return 1;
            }
        }
        p = q;
        cpPos = spaces;
    }

    /* ---- 行内令牌 ---- */
    while (*p) {
        unsigned cp;
        const unsigned char *q = next_cp(p, &cp);
        memset(&t, 0, sizeof t);
        t.pos = cpPos;

        if (cp == ' ') { p = q; cpPos++; continue; }
        if (cp == '#') break;                       /* 注释到行尾 */
        if (cp == '\r') { p = q; cpPos++; continue; }

        if ((cp >= '0' && cp <= '9') || (cp >= 0xFF10 && cp <= 0xFF19) || cp == '.' || cp == 0xFF0E) {
            /* 数字：半角/全角统一收。全角０-９(FF10-FF19)、．(FF0E) 归一成 ASCII。 */
            char nbuf[48];
            int ni = 0, hasDot = 0;
            for (;;) {
                if (cp >= '0' && cp <= '9') {
                    nbuf[ni++] = (char)cp;
                } else if (cp >= 0xFF10 && cp <= 0xFF19) {
                    nbuf[ni++] = (char)('0' + (cp - 0xFF10));
                } else if (cp == '.' || cp == 0xFF0E) {
                    if (hasDot) {
                        *errMsg = "一个数里最多一个小数点";
                        *errPos = cpPos;
                        return 1;
                    }
                    nbuf[ni++] = '.';
                    hasDot = 1;
                } else break;
                if (ni >= 40) {
                    *errMsg = "这个数太长了";
                    *errPos = cpPos;
                    return 1;
                }
                p = q;
                cpPos++;
                q = next_cp(p, &cp);
                if (q == p) break;   /* 坏字节防死循环 */
            }
            nbuf[ni] = 0;
            if (hasDot) {
                t.dval = strtod(nbuf, NULL);
                t.isInt = 0;
            } else {
                errno = 0;
                t.ival = strtoll(nbuf, NULL, 10);
                if (errno == ERANGE) {
                    *errMsg = "这个整数太大（上限 ±9.2×10^18）——带小数点可当浮点数";
                    *errPos = cpPos;
                    return 1;
                }
                t.isInt = 1;
            }
            t.type = TK_NUM;
            goto emit;
        }

        if ((cp >= 0x4E00 && cp <= 0x9FFF) || is_letter(cp)) {
            const unsigned char *start = p;
            int blen = 0, hanzi_run = is_hanzi(cp);
            for (;;) {
                unsigned c2;
                const unsigned char *r2 = next_cp(p, &c2);
                /* v2.3 修：英文名也吞汉字——KMP找、RK找 这类中英混名是合法名字；
                 * 汉字名仍不吞数字——1除以0 的数字要留在运算里 */
                int ok = hanzi_run ? (is_hanzi(c2) || is_letter(c2))
                                   : (is_letter(c2) || is_hanzi(c2) || (c2 >= '0' && c2 <= '9'));
                if (!ok) break;
                blen += (int)(r2 - p);
                p = r2;
            }
            (void)blen;
            {
                int kw = 0;
                for (size_t k = 0; k < sizeof 词表 / sizeof 词表[0]; k++) {
                    if ((int)strlen(词表[k].b) == (int)(p - start) &&
                        memcmp(词表[k].b, start, (size_t)(p - start)) == 0) {
                        kw = 1;
                        t.type = 词表[k].t;
                        break;
                    }
                }
                if (!kw) {
                    int blen2 = (int)(p - start);
                    if (名字池顶 + blen2 + 1 > (int)sizeof 名字池) {
                        *errMsg = "这一段名字太多了——分几段来";
                        *errPos = cpPos;
                        return 1;
                    }
                    memcpy(名字池 + 名字池顶, start, (size_t)blen2);
                    名字池[名字池顶 + blen2] = 0;
                    t.type = TK_IDENT;
                    t.name = 名字池 + 名字池顶;
                    t.nameLen = blen2;
                    名字池顶 += blen2 + 1;
                }
                /* 单独的“除”“整”：保留 V0.1 的教学报错（方向坑人，不收名字） */
                if (!kw && (p - start) == 3) {
                    if (memcmp(start, "\xE9\x99\xA4", 3) == 0) {
                        *errMsg = "看到“除”没看到“以”——请写“除以”。（数学里“A除B”算的是 B÷A，方向坑人，本语言只收“除以”）";
                        *errPos = cpPos;
                        return 1;
                    }
                    if (memcmp(start, "\xE6\x95\xB4", 3) == 0) {
                        *errMsg = "看到“整”没看到“除”——请写“整除”";
                        *errPos = cpPos;
                        return 1;
                    }
                }
            }
            cpPos += 1;   /* 位置精度到“第几个字符”即可 */
            goto emit;
        }

        if (cp == '"' || cp == 0x201C) {          /* V0.5：字符串 "..." 或 “...” */
            unsigned close = (cp == 0x201C) ? 0x201D : '"';
            char sbuf[4096];
            int si = 0, bad = 0;
            p = q; cpPos++;
            for (;;) {
                unsigned c2;
                const unsigned char *r2;
                if (*p == 0) {
                    *errMsg = "字符串没闭合——少了个右引号（引号要成对：\"...\" 或 “...”）";
                    *errPos = cpPos;
                    return 1;
                }
                r2 = next_cp(p, &c2);
                if (c2 == close) { p = r2; cpPos++; break; }
                if (c2 == '\\') {                 /* 转义：\n \t \\ \" */
                    unsigned c3;
                    const unsigned char *r3 = next_cp(r2, &c3);
                    if (*r2 == 0) {
                        *errMsg = "反斜杠后面没字符了——字符串没闭合";
                        *errPos = cpPos;
                        return 1;
                    }
                    switch (c3) {
                    case 'n': if (si < 4090) sbuf[si++] = '\n'; break;
                    case 't': if (si < 4090) sbuf[si++] = '\t'; break;
                    case 'r': if (si < 4090) sbuf[si++] = '\r'; break;   /* V3.0：工程一号实锤——HTTP 的 CR-LF 写不出 */
                    case 'b': if (si < 4090) sbuf[si++] = '\b'; break;
                    case 'f': if (si < 4090) sbuf[si++] = '\f'; break;
                    case '0': if (si < 4090) sbuf[si++] = '\0'; break;
                    case '\\': if (si < 4090) sbuf[si++] = '\\'; break;
                    case '"': if (si < 4090) sbuf[si++] = '"'; break;
                    case 'e': if (si < 4090) sbuf[si++] = 27; break;   /* ESC */
                    case '{': if (si < 4090) sbuf[si++] = '\x01'; break;  /* V3.1：\{ \} 字面花括号（哨兵）——JSON 写进源码不被插值啃 */
                    case '}': if (si < 4090) sbuf[si++] = '\x02'; break;
                    default:
                        snprintf(errbuf, sizeof errbuf,
                                 "不认识的转义 \\%s——收 \\n \\t \\r \\b \\f \\0 \\e \\\\ \\\"",
                                 (c3 < 0x80) ? (char[]){(char)c3, 0} : "?");
                        *errMsg = errbuf; *errPos = cpPos; return 1;
                    }
                    p = r3; cpPos += 2;
                    continue;
                }
                {
                    int bl = (int)(r2 - p);
                    if (si + bl > 4090) { bad = 1; }
                    else { memcpy(sbuf + si, p, (size_t)bl); si += bl; }
                }
                p = r2; cpPos++;
            }
            if (bad) {
                *errMsg = "这个字符串太长了（上限约 4000 字）";
                *errPos = cpPos;
                return 1;
            }
            if (名字池顶 + si + 1 > (int)sizeof 名字池) {
                *errMsg = "这一段名字/字符串太多了——分几段来";
                *errPos = cpPos;
                return 1;
            }
            memcpy(名字池 + 名字池顶, sbuf, (size_t)si);
            名字池[名字池顶 + si] = 0;
            t.type = TK_STR;
            t.name = 名字池 + 名字池顶;
            t.nameLen = si;
            名字池顶 += si + 1;
            goto emit;
        }

        switch (cp) {
        case '+': case 0xFF0B: t.type = TK_ADD; break;
        case '-': case 0xFF0D: t.type = TK_SUB; break;
        case '*': case 0xFF0A:
            if ((cp == '*' && peek_cp(q) == '*') ||
                (cp == 0xFF0A && peek_cp(q) == 0xFF0A)) {
                p = next_cp(q, &cp); cpPos += 2; t.type = TK_POW; goto emit;
            }
            t.type = TK_MUL; break;
        case '%': case 0xFF05: t.type = TK_MOD; break;
        case '/': case 0xFF0F:
            if ((cp == '/' && peek_cp(q) == '/') ||
                (cp == 0xFF0F && peek_cp(q) == 0xFF0F)) {
                p = next_cp(q, &cp); cpPos += 2; t.type = TK_IDIV; goto emit;
            }
            t.type = TK_DIV; break;
        case '^': case 0xFF3E: t.type = TK_POW; break;
        case '[': case 0x3010: t.type = TK_LB; break;   /* V0.6：下标/列表 */
        case ']': case 0x3011: t.type = TK_RB; break;
        case '{': case 0xFF5B: t.type = TK_LBRACE; break; /* V0.8：字典 */
        case '}': case 0xFF5D: t.type = TK_RBRACE; break;
        case '(': case 0xFF08: t.type = TK_LP; break;
        case ')': case 0xFF09: t.type = TK_RP; break;
        case ',': case 0xFF0C: case 0x3001: t.type = TK_COMMA; break;
        case ':': case 0xFF1A: t.type = TK_COLON; break;
        case '&':
            if (peek_cp(q) == '&') { p = next_cp(q, &cp); cpPos += 2; t.type = TK_AND; goto emit; }
            *errMsg = "单个 & 不认识——“并且”写 且 或 &&";
            *errPos = cpPos; return 1;
        case '|':
            if (peek_cp(q) == '|') { p = next_cp(q, &cp); cpPos += 2; t.type = TK_OR; goto emit; }
            *errMsg = "单个 | 不认识——“或者”写 或者 或 ||";
            *errPos = cpPos; return 1;
        case '=': case 0xFF1D:
            if ((cp == '=' && peek_cp(q) == '=') ||
                (cp == 0xFF1D && peek_cp(q) == 0xFF1D)) {
                p = next_cp(q, &cp); cpPos += 2; t.type = TK_EQ; goto emit;
            }
            t.type = TK_ASSIGN; break;
        case '!': case 0xFF01:
            if ((cp == '!' && peek_cp(q) == '=') ||
                (cp == 0xFF01 && peek_cp(q) == 0xFF1D)) {
                p = next_cp(q, &cp); cpPos += 2; t.type = TK_NE; goto emit;
            }
            *errMsg = "单独的“!”不认识——不等于写 != 或 不等于；阶乘写成 阶乘(6)";
            *errPos = cpPos; return 1;
        case '<': case 0xFF1C: case 0x2264:
            if ((cp == '<' && peek_cp(q) == '=') ||
                (cp == 0xFF1C && peek_cp(q) == 0xFF1D)) {
                p = next_cp(q, &cp); cpPos += 2; t.type = TK_LE; goto emit;
            }
            t.type = (cp == 0x2264) ? TK_LE : TK_LT; break;
        case '>': case 0xFF1E: case 0x2265:
            if ((cp == '>' && peek_cp(q) == '=') ||
                (cp == 0xFF1E && peek_cp(q) == 0xFF1D)) {
                p = next_cp(q, &cp); cpPos += 2; t.type = TK_GE; goto emit;
            }
            t.type = (cp == 0x2265) ? TK_GE : TK_GT; break;
        case 0x2260: t.type = TK_NE; break;
        case 0x3002:
            *errMsg = "中文句号“。”不用写——算式敲完直接回车";
            *errPos = cpPos; return 1;
        default:
            snprintf(errbuf, sizeof errbuf,
                     "第 %d 个字符看不懂（U+%04X）——bz 看帮助", cpPos + 1, cp);
            *errMsg = errbuf; *errPos = cpPos; return 1;
        }

        p = q;
        cpPos++;
emit:
        if (n >= maxTokens) { *errMsg = "这一段太复杂了，令牌装不下"; return 1; }
        out[n++] = t;
    }

    if (n >= maxTokens) { *errMsg = "这一段太复杂了，令牌装不下"; return 1; }
    t.type = TK_NEWLINE;
    t.pos = cpPos;
    out[n++] = t;
    *count = n;
    return 0;
}
