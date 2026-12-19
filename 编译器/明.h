/* 明.h —— 明语言 V0.5 公共接口。
 *
 * 四站流水线：词法.c（字→令牌，含缩进状态机）→ 语法.c（令牌→树+常量折叠）
 *           → 虚拟机.c（树→字节码 + 栈式虚拟机）→ 主.c（REPL/文件外壳）。
 * V0.5：求值站退役，编译站+虚拟机站上岗（真编译器门槛：源码→纸带码→虚拟机）。
 *       字符串字面量登场（拼接/比较/长度/文本）；停/跳过/返回执法前移到编译期。
 */
#ifndef MING_H
#define MING_H

/* ---------- 字节码 ---------- */
enum {
    OP_HALT = 0,   /* 停机（语句块结尾） */
    OP_POP,        /* 弹出弃值（块内表达式语句） */
    OP_LDI,        /* +i32 常量号：压入整数/真假 */
    OP_LDD,        /* +i32 常量号：压入浮点 */
    OP_LDS,        /* +i32 常量号：压入字符串（strdup 拷贝） */
    OP_LOADG,      /* +i32 常量号(名字)：取全局（V0.6 内联缓存候选） */
    OP_STOREG,     /* +i32 常量号(名字)：存全局（弹出） */
    OP_LOADG_S,    /* +i32 槽号：内联缓存已装的全局直取（指令自改写） */
    OP_STOREG_S,   /* +i32 槽号：内联缓存已装的存全局 */
    OP_LOADL,      /* +i32 槽号：取本帧局部（函数内） */
    OP_STOREL,     /* +i32 槽号：存本帧局部（弹出） */
    OP_LOADN,      /* +i32 常量号(名字)：运行期全名解析（外帧→全局，罕见路） */
    OP_NEG,        /* 取负 */
    OP_NOT,        /* 非 */
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_IDIV, OP_MOD, OP_POW,
    OP_EQ, OP_NE, OP_LT, OP_GT, OP_LE, OP_GE,
    OP_JMP,        /* +i32 绝对目标 */
    OP_JMPF,       /* +i32 绝对目标：弹出，假则跳 */
    OP_MKLIST,     /* +i16 个数：栈上聚合成列表（V0.6） */
    OP_MKDICT,     /* +i16 对数：栈上聚合成字典（V0.8，键值交替压栈） */
    OP_GETIDX,     /* a[i]（V0.6） */
    OP_SETIDX,     /* a[i] = v（V0.6） */
    OP_LEN,        /* 长度（V0.7：字符串数码点/列表数元素） */
    OP_CALL,       /* +i32 常量号(名字) +i16 参数个数 */
    OP_ECHO,       /* 回显（repr 风格，弹出） */
    OP_PRINT,      /* 打印（原样，弹出） */
    OP_RET,        /* 函数返回：栈顶即返回值 */
    OP_NORET,      /* +i32 常量号(函数名)：走完没返回，报错 */
    OP_CALLV,      /* +i16 参数个数：调用变量里装的函数值（V1.0 函数当值） */
    OP_LOADBI,     /* +i32 常量号(名字)：裸内建名 → 内建函数值（V1.0.1） */
    OP_PRINTN,     /* +i16 个数：弹 N 个值，空格连接打印（V1.0.1） */
    OP_ADDRG,      /* +i32 常量号(变量名)：指向(x) → 变量指针（v2 指针） */
    OP_ADDRIDX,    /* 容器+下标已压栈：指向(容器[位置]) → 元素指针 */
    OP_ADDRGF,     /* +i32：引用(变量) —— 读用时解、赋值写穿 */
    OP_ADDRIDXF    /* 容器+下标已压栈：引用(容器[位置]) */,
    OP_CLOENV,     /* +i32 常量号(函数名)：V4.8 嵌套函数定义——造闭包值（快照当前帧环境） */
    OP_LOADG_I,    /* v2.10 内联缓存：+i32 槽号（首访自改）——PEP 659 特化同款 */
    OP_STOREG_I,   /* v2.10 内联缓存：+i32 槽号（首访自改） */
    OP_FORG,       /* v3.2 循环归纳 IC：+i32 槽 +i64 界 +i32 出口——当 名<整界 判融合 */
    OP_FORSTEP,    /* v3.2 循环归纳 IC：+i32 槽 +i32 回跳——名+=1 回 FORG（体尾 名=名+1 融合） */
    OP_JITR,       /* V3.2 本机后端：进 JIT 区（+i32 区号）——jit_武装 自改写 */
    OP_STOREN      /* 0.5 可变捕获写：+i32 常量号(名字)——帧链走查写穿（闭包 env 共享） */
};

/* ---------- 令牌 ---------- */
typedef enum {
    TK_NUM,     /* 数字字面量 */
    TK_STR,     /* 字符串字面量（V0.5："..."，全角“”同义） */
    TK_LB,      /* [ 下标/列表字面量（V0.6，全角【同义） */
    TK_RB,      /* ]（V0.6，全角】同义） */
    TK_LBRACE,  /* { 字典字面量（V0.8，全角｛同义） */
    TK_RBRACE,  /* }（V0.8，全角｝同义） */
    TK_IDENT,   /* 标识符（中文/英文变量名、函数名） */
    TK_TRUE,    /* 真 */
    TK_FALSE,   /* 假 */
    TK_FN,      /* 函数 */
    TK_IF,      /* 若 */
    TK_THEN,    /* 则（单行式） */
    TK_ELSE,    /* 否则 */
    TK_RET,     /* 返回 */
    TK_WHILE,   /* 当（V0.4：前测循环） */
    TK_UNTIL,   /* 直到（V0.4：后测循环，条件成立即止） */
    TK_BREAK,   /* 停（V0.4：跳出本层循环） */
    TK_CONTINUE,/* 跳过（V0.4：结束本轮） */
    TK_TRAV,    /* 遍历（V0.7：逐个于 列表） */
    TK_PRINT,   /* 打印（V0.4：输出语句） */
    TK_AND,     /* 且 / 并且 / && */
    TK_OR,      /* 或者 / 或 / || */
    TK_NOT,     /* 非 */
    TK_ADD, TK_SUB, TK_MUL, TK_DIV, TK_IDIV, TK_MOD, TK_POW,
    TK_ASSIGN,  /* = 赋值 */
    TK_EQ,      /* == 等于 */
    TK_NE,      /* != ≠ 不等于 */
    TK_LT,      /* < 小于 */
    TK_GT,      /* > 大于 */
    TK_LE,      /* <= ≤ 不大于 */
    TK_GE,      /* >= ≥ 不小于 */
    TK_COLON,   /* : ：（块头） */
    TK_COMMA,   /* , ，、 */
    TK_LP, TK_RP,
    TK_NEWLINE, /* 逻辑行结束 */
    TK_INDENT,  /* 缩进开始（进块） */
    TK_DEDENT,  /* 缩进结束（出块，可连发多个） */
    TK_END,     /* 软结尾：当前输入到此，后面可能还有（REPL 续行判断用） */
    TK_EOF      /* 硬结尾：输入真正结束 */
} TokenType;

typedef struct {
    TokenType   type;
    long long   ival;
    double      dval;
    int         isInt;
    int         pos;      /* 码点序号（行内），报错用 */
    const char *name;     /* TK_IDENT：指向行缓冲的名字片段 */
    int         nameLen;  /* 名字字节数 */
} Token;

#define 明_令牌上限 8192

/* 词法.c：喂一行物理行，产出这一行的令牌（含行首 INDENT/DEDENT，行尾 NEWLINE）。
 * line == NULL 表示输入结束：补发未退的 DEDENT 和 TK_EOF。
 * 返回 0 成功；非 0 失败（errMsg/errPos 给出中文错误与行内码点位置）。
 * count==0 表示空行/纯注释（缩进状态不变，主控决定跳过还是收块）。 */
int tokenize_line(const char *line, Token *out, int maxTokens, int *count,
                  const char **errMsg, int *errPos);

/* REPL 空行收块：把所有未退的缩进补发成 DEDENT 令牌并清栈（主控追加进缓冲） */
int 词法_收块令牌(Token *out, int maxTokens, int *count);

/* 出错后重置词法状态（缩进栈清空） */
void 词法_重置(void);
int 词法_深度(void);
void 词法_缩进定(int 深);   /* V1.0：插值迷你解析用 */
int 词法_池记(void);      /* V1.0：名字池顶快照 */
void 词法_池回(int 顶);

/* 名字里是否吞了运算词（"小明加小红"式），用于报错提示 */
int name_has_op_word(const char *s, int len);

/* ---------- 语法树 ---------- */
typedef enum {
    ND_NUM, ND_STR, ND_VAR, ND_NEG, ND_BIN, ND_SET,
    ND_LIST, ND_INDEX, ND_SETIDX,   /* V0.6：列表字面量 / a[i] / a[i]=v */
    ND_DICT,                        /* V0.8：字典字面量 ｛"键": 值, ...｝
                                       arg 链 = 键,值,键,值 交替（成对收） */
    ND_CALL, ND_IF,      /* ND_IF：单行式 若…则…否则…（表达式） */
    ND_CALLEX,           /* 0.5 链式调用：arg=callee（任意表达式求值→函数值）、chain=实参链 */
    ND_IFS,              /* ND_IFS：语句级 若：块 否则：块 */
    ND_RET, ND_BLOCK, ND_DEF,
    ND_WHILE, ND_UNTIL,     /* V0.4：lhs=条件, rhs=块 */
    ND_FOREACH,             /* V0.7：遍历 x 于 列表：name=变量 lhs=列表 arg=块体 */
    ND_BREAK, ND_CONTINUE,  /* V0.4：循环控制 */
    ND_PRINT                /* V0.4：lhs=表达式 */
} NodeType;

/* ---- V0.9.1 IO 接口：程序的一切输入输出走这两个口，引擎不认 stdout/stdin ----
 * 屏幕只是默认汇口；文件、管道、浏览器 postMessage、网络……换钩子即可，引擎一行不动。
 * 这是 v5.20「生态级语言」的地基：输出方式永不焊死。 */
typedef void (*明_汇口型)(const char *文本);
extern 明_汇口型 明_汇口;                  /* NULL = 默认屏幕 */
void 明_汇文(const char *文本);            /* 程序输出：一截文本 */
void 明_汇字(char c);                      /* 程序输出：一个字符 */
int  明_读一行(char *收, int 容量);         /* 程序输入：一行（去尾换行），EOF 返 -1 */

#define 明_参数上限 16
#define 明_待续 (-1000)  /* errPos 的哨兵值：输入还没给够，继续喂行 */
#define 明_缩进上限 24   /* 缩进栈深度（块嵌套层数上限） */

typedef struct Node Node;
struct Node {
    NodeType  type;
    double    num;      /* ND_NUM */
    long long inum;
    int       isInt;
    int       isBool;   /* ND_NUM：真/假字面量 */
    int       op;       /* ND_BIN（含 且/或者） */
    int       blockform;/* ND_DEF/ND_IFS：块形式（行尾不需要 NEWLINE） */
    int       line;     /* 语句所在物理行号（报错用，主控填好行号表） */
    char      *name;    /* ND_VAR/ND_SET/ND_CALL/ND_DEF：自有名（strdup） */
                        /* V0.9：ND_CALL 实参链挂 chain（原挂 next，与内层调用参数链撞字段） */
    char      **params; /* ND_DEF：参数名数组 */
    int       nparam;
    Node      *lhs;     /* ND_BIN 左 / ND_NEG 孩子 / ND_IF·ND_IFS 条件 / ND_SET 值 */
    Node      *rhs;     /* ND_BIN 右 / ND_IF 则分支 / ND_IFS 则块 */
    Node      *arg;     /* ND_CALL 首参 / ND_IF 否则分支 / ND_IFS 否则块 / ND_DEF 函数体 */
    Node      *next;    /* ND_CALL 参数链 */
    Node      *chain;   /* ND_BLOCK 语句链（独立字段，避免与 next/arg 冲突） */
};

/* 解析整个令牌缓冲。成功返回程序树（ND_BLOCK）；
 * 输入未完返回 NULL 且 *errPos == 明_待续；出错返回 NULL 并给出中文错误。
 * 行号表 lines 与令牌一一对应（主控维护），错误与语句都会记行号。 */
Node *parse(const Token *toks, const int *lines, const char **errMsg, int *errPos);
void  free_tree(Node *n);

/* ---------- 值与环境 ---------- */
typedef enum { VK_INT, VK_DBL, VK_BOOL, VK_STR, VK_LIST, VK_DICT, VK_FN, VK_PTR, VK_TREE,
               VK_ARR } ValueKind;   /* v3.3：VK_ARR=数值数组（一维 double buffer，FFT/滤波/张量地基） */
/* VK_FN：函数当值（V1.0）——ref = Fn*。函数名不带括号出现在值位置 → LOADG 兜底产出；
 * 变量里装的函数用 OP_CALLV 调用。GC 不管它（Fn 活在函数表里，进程级）。 */
typedef struct ListObj ListObj;
typedef struct ArrObj ArrObj;   /* v3.3 数值数组 */
typedef struct DictObj DictObj;
/* ref 字段：VK_STR → char*（独占自有缓冲）；VK_LIST → ListObj*（引用计数）；
 * VK_DICT → DictObj*（V0.8：按引用共享，引用计数 + 环回收，纪律与列表同）。
 * 字符串纪律（V0.5）：字符串不可变，独占自有。
 * 列表纪律（V0.6）：按引用共享（跟 Python），引用计数管生死（跟 CPython）。 */
typedef struct { ValueKind kind; long long i; double d; void *ref; } Value;

struct Chunk {
    unsigned char *code; int len, cap;   /* 纸带 */
    Value *consts; int nc, ccap;         /* 常量池（字符串归块所有） */
    int *lines; int lcap;                /* 与 code 平行：指令的行号 */
    int *slotnames; int nslots;          /* V0.6：函数局部槽 → 名字常量号（读外层回退用） */
    int 武装过;   /* V3.2：本机 JIT 已武装 */
    int 回跳数;   /* V3.2：热循环侦测——JMPF 回跳计数，达阈值重扫武装 */
    int 热头;     /* V3.7 刀五：热循环头 pc——按需武装 [热头, 体尾)，VM 跳回头即派发进区 */
    int 禁武装;   /* 0.6.2：跑码() 产块禁 JIT 武装——块码流跑完即释放，武装出去的区会悬挂 */
    int 跑码块;     /* 0.6.5：明侧产出的码块（跑码/定义函数）——调用时不走名字地址缓存（常量池寿命短，地址会被复用） */
};

/* V0.6 环境清空：进程结束前释放全局槽/函数表/字符串池（内存审计用） */
void 明_环境清空(void);

/* 打印一个值：print_value = 原样（打印语句用）；
 * print_value_repr = repr 风格（字符串带引号，REPL 回显用，跟 Python 同款区别） */
void print_value(const Value *v);
void print_value_repr(const Value *v);

/* 把 double 打成 Python 风格最短往返文本（主控与虚拟机共用） */
void format_double(double v, char *buf, int cap);

/* ---------- 编译与虚拟机（V0.5） ---------- */
typedef struct Chunk Chunk;

/* 编译一条顶层语句为字节码。echo=1 时裸表达式语句产生“回显”指令。
 * 出错返回 NULL：*errMsg 为中文错误、*errLine 为出错行号。 */
Chunk *编译顶层(const Node *st, int echo, int *errLine, const char **errMsg);

/* 编译函数体：expbody=1（单表达式体）结尾自产返回值；块体里 返回 交值，
 * 走完没返回 = 运行期报错（不学 Python 给空值）。
 * 参数编译期定槽（V0.6 槽位制）。
 * 编译期执法：返回 只许在函数里；停/跳过 必须在循环里；函数不许嵌套定义。 */
Chunk *编译函数体(const Node *body, int expbody, const char *fname,
                 char **params, int nparam, int *errLine, const char **errMsg, char **外名, int n外名);

/* 跑一段字节码。返回 0 成功；出错 *errLine 为出错指令行号、*errMsg 中文错误。 */
int 虚拟机跑(Chunk *c, int *errLine, const char **errMsg);

void 释放块(Chunk *c);

/* -b 转储：把字节码打成中文助记符纸带码（可读中文 IR，北极星特性） */
void 字节码转储(const Chunk *c);

/* V0.8 WASM 后端：整棵树 → .wat 文本（WebAssembly 文本格式）。
 * 收整数算术/变量/若/当；不收的给出中文报错。 */
int wasm导出(const Node *prog, const char *outpath, int *errLine, const char **errMsg);
void wasm清空(void);

/* 主控拦到 ND_DEF 后登记函数：编译函数体存字节码，参数/函数体所有权移入函数表。 */
int define_function(Node *def, int *errLine, const char **errMsg, char **外名, int n外名);
int 明_标准库认(const char *名, int nargs);   /* V1.0：编译期分流——WASM 侧诚实拦截用 */

#endif /* MING_H */
