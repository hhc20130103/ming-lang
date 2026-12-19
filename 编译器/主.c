/* 主.c —— 第四站：REPL 外壳 + 文件模式（V0.3）。
 *
 * ./明              → REPL：bz 帮助，tc 退出；冒号开块后提示符变 ……>，
 *                     空行收块（跟 Python 交互模式同款手感）
 * ./明 算式.ming    → 文件模式：流式逐行执行，语句齐了立刻跑；
 *                     错一处即停并报行号（跟 python 文件.py 同款）
 * 教训实录：文件模式曾把整个文件攒到最后一次解析，10 万行直接爆令牌缓冲——
 * V0.3 起一律流式：词法喂一行、解析试一次、完整即执行、NEED_MORE 才续行。
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include <errno.h>
#include "明.h"

/* ---------- 0.5.6：MCP stdio server（四家 coding agent 插件位） ----------
 * 协议：换行分隔 JSON-RPC 2.0（MCP stdio 传输）。工具 ming_run(code, timeout_ms)。
 * 沙箱：fork 子进程跑 /tmp 临时文件（崩溃不伤 server）；alarm 超时杀——防 agent 写死循环挂 harness。 */

static void mcp_写u8(char **w, unsigned cp) {   /* Unicode 码点 → UTF-8（\uXXXX 解码用） */
    if (cp < 0x80) { *(*w)++ = (char)cp; }
    else if (cp < 0x800) { *(*w)++ = (char)(0xC0 | (cp >> 6)); *(*w)++ = (char)(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { *(*w)++ = (char)(0xE0 | (cp >> 12)); *(*w)++ = (char)(0x80 | ((cp >> 6) & 0x3F)); *(*w)++ = (char)(0x80 | (cp & 0x3F)); }
    else { *(*w)++ = (char)(0xF0 | (cp >> 18)); *(*w)++ = (char)(0x80 | ((cp >> 12) & 0x3F)); *(*w)++ = (char)(0x80 | ((cp >> 6) & 0x3F)); *(*w)++ = (char)(0x80 | (cp & 0x3F)); }
}

static char *mcp_解串(const char *s, size_t len) {   /* "…" 引号内文本 → 转义展开（\uXXXX→UTF-8） */
    char *out = malloc(len * 4 + 1), *w = out;       /* 最坏每 \uXXXX 展 4B */
    for (size_t i = 0; i < len; i++) {
        if (s[i] != '\\' || i + 1 >= len) { *w++ = s[i]; continue; }
        i++;
        switch (s[i]) {
        case '"': case '\\': case '/': *w++ = s[i]; break;
        case 'n': *w++ = '\n'; break;
        case 't': *w++ = '\t'; break;
        case 'r': *w++ = '\r'; break;
        case 'b': *w++ = '\b'; break;
        case 'f': *w++ = '\f'; break;
        case 'u': {
            if (i + 4 >= len) { *w++ = 'u'; break; }
            unsigned cp = 0;
            int ok = 1;
            for (int k = 1; k <= 4; k++) {
                char h = s[i + k]; cp <<= 4;
                if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
                else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
                else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
                else { ok = 0; break; }
            }
            if (!ok) { *w++ = 'u'; break; }
            mcp_写u8(&w, cp);
            i += 4;
            break;
        }
        default: *w++ = s[i]; break;
        }
    }
    *w = 0;
    return out;
}

/* 在 json 里找 "key":"值" —— 返回展开后的副本（无则 NULL）。子串匹配足够：MCP 消息由 harness 规范生成。 */
static char *mcp_取串(const char *json, const char *key) {
    size_t kl = strlen(key);
    for (const char *p = json; (p = strstr(p, key)) != NULL; p += kl) {
        const char *q = p + kl;
        while (*q == ' ' || *q == '\t') q++;
        if (*q == ':' && q[1] == '"') {
            const char *v = q + 2;
            const char *e = v;
            while (*e && *e != '"') { if (*e == '\\' && e[1]) e += 2; else e++; }
            return mcp_解串(v, (size_t)(e - v));
        }
    }
    return NULL;
}

static int mcp_取数(const char *json, const char *key, long 缺) {   /* "key":数 —— 无则缺省 */
    size_t kl = strlen(key);
    for (const char *p = json; (p = strstr(p, key)) != NULL; p += kl) {
        const char *q = p + kl;
        while (*q == ' ' || *q == '\t') q++;
        if (*q == ':' && (q[1] == '-' || (q[1] >= '0' && q[1] <= '9'))) return (int)strtol(q + 1, NULL, 10);
    }
    return 缺;
}

static void mcp_印转(const char *s) {   /* 文本 → JSON 字符串转义并印出 */
    putchar('"');
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        switch (*p) {
        case '"': fputs("\\\"", stdout); break;
        case '\\': fputs("\\\\", stdout); break;
        case '\n': fputs("\\n", stdout); break;
        case '\t': fputs("\\t", stdout); break;
        case '\r': fputs("\\r", stdout); break;
        default:
            if (*p < 0x20) printf("\\u%04x", *p);
            else putchar(*p);   /* UTF-8 原样（JSON 合法） */
        }
    }
    putchar('"');
}

static volatile sig_atomic_t mcp_闹 = 0;
static void mcp_闹铃(int sig) { (void)sig; mcp_闹 = 1; }

/* fork 子进程跑明代码，收 stdout+stderr，超时杀。返回 malloc 的「输出全文」（exit 码在 *rc） */
static char *mcp_沙箱(const char *code, int 超时秒, int *rc) {
    char 路名[64];
    snprintf(路名, sizeof 路名, "/tmp/明mcp_%d.ming", (int)getpid());
    FILE *f = fopen(路名, "w");
    if (!f) { *rc = -1; return strdup("错误：沙箱临时文件写不进"); }
    fputs(code, f);
    fclose(f);

    int outfd[2];
    if (pipe(outfd) != 0) { remove(路名); *rc = -1; return strdup("错误：管道建不成"); }
    pid_t pid = fork();
    if (pid == 0) {   /* 子：接管 stderr→stdout 合流，替换程序=自身 */
        close(outfd[0]);
        dup2(outfd[1], 1);
        dup2(outfd[1], 2);
        close(outfd[1]);
        execl("/proc/self/exe", "明", 路名, (char *)NULL);
        _exit(127);
    }
    close(outfd[1]);
    /* 父：alarm 打断阻塞读——死循环子进程超时被杀，不挂 harness */
    mcp_闹 = 0;
    struct sigaction sa = {0}; sa.sa_handler = mcp_闹铃; sigaction(SIGALRM, &sa, NULL);
    alarm((unsigned)(超时秒 > 0 ? 超时秒 : 10));
    size_t cap = 1 << 16, len = 0;
    char *buf = malloc(cap);
    for (;;) {
        char tmp[4096];
        if (mcp_闹) break;   /* 0.5.6 修（超时雷）：死循环狂打印→管道数据不断→n>0 恒 continue，alarm 触发了却查不到——超时检查必须在收数据前 */
        if (len >= (1u << 20)) { mcp_闹 = 1; break; }   /* 0.5.6：收流上限 1MB——狂打印不再膨胀内存 */
        ssize_t n = read(outfd[0], tmp, sizeof tmp);
        if (n > 0) {
            if (len + (size_t)n + 1 > cap) { while (len + (size_t)n + 1 > cap) cap *= 2; buf = realloc(buf, cap); }
            memcpy(buf + len, tmp, (size_t)n); len += (size_t)n;
            continue;
        }
        if (n == 0) break;                    /* 管道关=子进程毕 */
        if (n < 0 && errno == EINTR && mcp_闹) break;   /* 超时闹 */
        if (n < 0 && errno != EINTR) break;
    }
    alarm(0);
    int st = 0;
    if (mcp_闹) { kill(pid, SIGKILL); *rc = 124; waitpid(pid, &st, 0); }
    else { waitpid(pid, &st, 0); *rc = WIFEXITED(st) ? WEXITSTATUS(st) : 130; }
    close(outfd[0]);
    remove(路名);
    if (len > 8192) {   /* 0.5.6：长输出截断——头 4KB+尾 4KB，防撑爆 agent 上下文 */
        char *剪 = malloc(8192 + 128);
        memcpy(剪, buf, 4096);
        int hl = snprintf(剪 + 4096, 120, "\n…[明沙箱] 输出超长，已省略 %zu 字节（保留头尾各 4KB）…\n", len - 8192);
        memcpy(剪 + 4096 + hl, buf + len - 4096, 4096);
        剪[4096 + hl + 4096] = 0;
        free(buf);
        buf = 剪;
    }
    else if (len + 1 > cap) { cap = len + 1; buf = realloc(buf, cap); }
    buf[len] = 0;   /* 0.5.7 修（脏数据雷）：无终止符=堆残渣混进输出（短输出路径 len+1≤cap 时从未置 0——第 4 轮混第 3 轮残文本实锤） */
    if (mcp_闹) {   /* 超时/超流注记（截断分支已把 buf 压到 ≤8KB+，直接追加） */
        static const char 超注[] = "\n[明沙箱] 超时——进程已被杀";
        size_t tl = strlen(buf);
        char *nb = realloc(buf, tl + sizeof 超注);
        memcpy(nb + tl, 超注, sizeof 超注);
        buf = nb;
    }
    return buf;
}

static void mcp_回文本(long id, const char *text, int isErr) {   /* tools/call 成功响应 */
    printf("{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":{\"content\":[{\"type\":\"text\",\"text\":", id);
    mcp_印转(text);
    printf("}],\"isError\":%s}}\n", isErr ? "true" : "false");
    fflush(stdout);
}

static int mcp模式(void) {
    char *行 = NULL;
    size_t cap = 0;
    ssize_t n;
    while ((n = getline(&行, &cap, stdin)) > 0) {
        while (n > 0 && (行[n - 1] == '\n' || 行[n - 1] == '\r')) 行[--n] = 0;
        if (!*行) continue;
        long id = (long)mcp_取数(行, "\"id\"", -1);
        char *method = mcp_取串(行, "\"method\"");
        if (!method) continue;   /* 纯响应或不认识——忽略 */
        if (strcmp(method, "initialize") == 0) {
            printf("{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":{\"protocolVersion\":\"2024-11-05\",\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"ming-sandbox\",\"version\":\"0.5.6\"}}}\n", id);
            fflush(stdout);
        } else if (strcmp(method, "notifications/initialized") == 0 ||
                   strcmp(method, "initialized") == 0) {
            /* 通知——无响应 */
        } else if (strcmp(method, "tools/list") == 0) {
            printf("{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":{\"tools\":[{\"name\":\"ming_run\",\"description\":\"运行明语言（中文编程语言）代码并返回全部输出。语法：x = 5 赋值；打印(x) 输出（可多参数）；算术 加 减 乘 除以 整除 模 乘方（或 + - * / %）；比较 大于 小于 等于 不等于（或 > < == !=，小于等于/大于等于也认）；若 条件：…否则…；当 条件：循环；遍历 x 于 列表： 或 遍历 i 于 1 到 5：范围式；函数 名(参数)：…返回 值；跳出/停 终止循环；列表 [1,2]（追加(x) 排序(r) 长度(r)）；字典 {键: 值}（键集(d)）；字符串：长度(s) 大写(s) 小写(s) 反转(s) 去空格(s) 分(s,分隔) 找位置(s,子) 文本(x) 转串 整数(x) 转整数 范围(起,止) 整数列表，加 号拼接。变量名可用中文，块头行尾冒号可省略（换行缩进即可）。\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"code\":{\"type\":\"string\",\"description\":\"明语言源代码（多语句逐行；错误即停并报行号）\"},\"timeout_ms\":{\"type\":\"integer\",\"description\":\"超时毫秒（默认 10000，上限 60000）\"}},\"required\":[\"code\"]}}]}}\n", id);
            fflush(stdout);
        } else if (strcmp(method, "tools/call") == 0) {
            char *name = mcp_取串(行, "\"name\"");
            char *code = mcp_取串(行, "\"code\"");
            if (!name || strcmp(name, "ming_run") != 0) {
                printf("{\"jsonrpc\":\"2.0\",\"id\":%ld,\"error\":{\"code\":-32602,\"message\":\"未知工具\"}}\n", id);
                fflush(stdout);
            } else if (!code) {
                printf("{\"jsonrpc\":\"2.0\",\"id\":%ld,\"error\":{\"code\":-32602,\"message\":\"缺 code 参数\"}}\n", id);
                fflush(stdout);
            } else {
                int tms = mcp_取数(行, "\"timeout_ms\"", 10000);
                if (tms <= 0 || tms > 60000) tms = 10000;
                int rc = 0;
                char *out = mcp_沙箱(code, (tms + 999) / 1000, &rc);
                size_t ol = strlen(out);
                char 尾[64];
                int nl = snprintf(尾, sizeof 尾, "\n[明沙箱] 退出码=%d", rc);
                char *带rc = malloc(ol + (ol ? 0 : 8) + (size_t)nl + 1);   /* 空输出垫占位 */
                memcpy(带rc, ol ? out : "[无输出]", ol ? ol : 8);
                memcpy(带rc + (ol ? ol : 8), 尾, (size_t)nl + 1);
                mcp_回文本(id, 带rc, rc != 0);
                free(带rc);
                free(out);
            }
            free(name);
        } else if (strcmp(method, "ping") == 0) {
            printf("{\"jsonrpc\":\"2.0\",\"id\":%ld,\"result\":{}}\n", id);
            fflush(stdout);
        } else if (id >= 0) {   /* 认识不了但带 id——回方法不存在，别让 harness 挂等 */
            printf("{\"jsonrpc\":\"2.0\",\"id\":%ld,\"error\":{\"code\":-32601,\"message\":\"method not found\"}}\n", id);
            fflush(stdout);
        }
        free(method);
    }
    free(行);
    return 0;
}


#define 明_令牌上限 8192

/* format_double / print_value / print_value_repr 移居虚拟机.c（V0.5，
 * 虚拟机的 回显/打印 指令与主控共用同一套值显示） */

static void print_err(int line, int pos, const char *msg) {
    if (pos >= 0)
        printf("错误（第 %d 行，第 %d 个字符）：%s\n", line, pos, msg);
    else
        printf("错误（第 %d 行）：%s\n", line, msg);
}

/* ---------- 跨行令牌缓冲（REPL 与文件模式共用） ---------- */
static Token 缓冲[明_令牌上限];
static int   每行[明_令牌上限];
static int   缓冲n = 0;

static void 全部清空(void) {
    缓冲n = 0;
    词法_重置();
}

static int 缓冲追加(const Token *ts, int cnt, int line) {
    if (cnt <= 0) return 0;
    if (缓冲n + cnt >= 明_令牌上限 - 1) {
        print_err(line, -1, "这一段太复杂了，令牌装不下（分几段来）");
        全部清空();
        return 1;
    }
    for (int k = 0; k < cnt; k++) {
        缓冲[缓冲n] = ts[k];
        每行[缓冲n] = line;
        缓冲n++;
    }
    return 0;
}

/* 跑一批语句：V0.5 起逐条编译成字节码再上虚拟机。
 * 定义不产生代码（登记函数即编译函数体）；回显由编译期决定（OP_ECHO）。
 * 单条可缓存语句跑完后经 *out单块 交还主控入缓存。返回 0 成功，1 出错 */
static int g_dump = 0;   /* -b：只编译+转储纸带码，不运行 */
static int 明_语句回显 = 1;  /* V0.9.1：REPL 裸语句回显=1；文件模式=0（像 Python 脚本：只有 打印 出声） */

static int 执行程序(const Node *prog, Chunk **out单块, int 回显) {
    *out单块 = NULL;
    for (const Node *st = prog->lhs; st; st = st->chain) {
        const char *msg = NULL;
        int errLine = 0;
        if (st->type == ND_DEF) {
            if (define_function((Node *)st, &errLine, &msg, NULL, 0)) {
                print_err(errLine > 0 ? errLine : st->line, -1, msg);
                return 1;
            }
            continue;
        }
        if (!g_dump && prog->lhs == st && !st->chain && st->type != ND_DEF) {
            /* 单条语句：编译→跑→块交还缓存（特化快路存的就是纸带） */
            Chunk *c = 编译顶层((Node *)st, 回显, &errLine, &msg);
            if (!c) {
                print_err(errLine > 0 ? errLine : st->line, -1, msg);
                return 1;
            }
            if (虚拟机跑(c, &errLine, &msg)) {
                print_err(errLine > 0 ? errLine : st->line, -1, msg);
                释放块(c);
                return 1;
            }
            *out单块 = c;
            continue;
        }
        {
            Chunk *c = 编译顶层((Node *)st, 回显, &errLine, &msg);
            if (!c) {
                print_err(errLine > 0 ? errLine : st->line, -1, msg);
                return 1;
            }
            if (g_dump) {
                printf("── 第 %d 行语句的字节码 ──\n", st->line);
                字节码转储(c);
            } else if (虚拟机跑(c, &errLine, &msg)) {
                print_err(errLine > 0 ? errLine : st->line, -1, msg);
                释放块(c);
                return 1;
            }
            释放块(c);
        }
    }
    return 0;
}

/* 尝试解析并执行当前缓冲。
 * 返回 0 = 还差输入（NEED_MORE）；1 = 完整执行完；2 = 出错（已报并清空）。 */
static int 尝试(void) {
    const char *msg = NULL;
    int epos = -1;
    Node *prog;
    int 尾行 = 缓冲n ? 每行[缓冲n - 1] : 1;

    if (缓冲n >= 明_令牌上限 - 2) {
        print_err(尾行, -1, "这一段太复杂了，令牌装不下（分几段来）");
        全部清空();
        return 2;
    }
    memset(&缓冲[缓冲n], 0, sizeof(Token));
    缓冲[缓冲n].type = TK_END;      /* 软尾哨兵：后面可能还有 */
    每行[缓冲n] = 尾行;
    缓冲n++;

    prog = parse(缓冲, 每行, &msg, &epos);
    缓冲n--;                          /* 摘掉哨兵，等下一行或 EOF */

    if (!prog) {
        if (epos == 明_待续) return 0;  /* 块没闭合，继续输入 */
        print_err(epos > 0 ? epos : 尾行, -1, msg);
        全部清空();
        return 2;
    }
    {
        int bad;
        Chunk *单块 = NULL;
        bad = 执行程序(prog, &单块, 明_语句回显);
        if (单块) 释放块(单块);          /* REPL 不入缓存（文件模式才特化） */
        free_tree(prog);
        全部清空();
        return bad ? 2 : 1;
    }
}

static void help(void) {
    fputs(
"明 v4.6 会这些：\n"
"  算式：1加2、7除以2、7//2、-8模3、2^10、阶乘(6)    （中/英文运算符都行）\n"
"  变量：x = 5      比较：> < >= <= == != 或 大于 小于 等于 不等于…\n"
"  逻辑：且/并且、或者/或、非（真短路求值），也可写 && ||\n"
"  字符串：\"你好\" 或 “你好”；加=拼接，比较按码点；长度(s)、文本(x)\n"
"  字典：｛\"键\": 值｝——表[\"键\"] 取存、有键(表,k)、删除(表,k)、键集(表)\n"
"  单行条件：若 条件 则 A 否则 B\n"
"  循环：当 条件：块 / 直到 条件：块（后测）；停=跳出，跳过=下一轮\n"
"  输出：打印 算式（整行语句）；回显带引号、打印原样（Python 同款区别）\n"
"  语句块（缩进 4 空格；空行收块）：\n"
"    函数 符号(x)：\n"
"        若 x > 0：\n"
"            返回 1\n"
"        返回 0\n"
"  多行函数体必须用 返回 交值；单表达式体直接写：函数 平方(x) = x*x\n"
"  函数里的赋值只动本函数（读外层、写本层）；递归上限 1000 层\n"
"  标准库·输入输出：读()读一行文本、读数()读一行数、转数(“42”)\n"
"  标准库·文件：句=打开(路径, “读”/“写”/“追加”)；写(句,文本)、行读(句)、关(句)\n"
"  标准库·加密（V3.1，OpenSSL）：MD5(串)、SHA1(串)、SHA256(串)→十六进制；Base64编码/解码(串)；\n"
"    AES加密(文本, 键)/AES解密(密文, 键)——AES-256-CBC，键任意长（内部 SHA256 成真键），密文=Base64(IV‖密文)\n"
"  标准库·时间（V3.1）：现在秒()、现在毫秒()、现刻(格式)、刻化(时间戳, 格式)——格式走 strftime 标准符\n"
"  标准库·正则（V3.1，PCRE2+JIT）：匹配(串,模式)→真假、抓组(串,模式)→[整段,组1...]、全找(串,模式)→列表、\n"
"    替换正则(串,模式,新)。\d\s\w 按 Unicode 走；正则里量词花括号写 \\{2\\}（绕开插值）；模式自动缓存+JIT\n"
"  标准库·日志/测试（V3.1）：定日志级别(\"调试\"/\"信息\"/\"警告\"/\"错误\")、日志(级别, 文本)→[时间][级别]文；断言(条件[,消息])\n"
"  标准库·压缩（V3.2，蓝图专节）：压缩(文本, 算法[,级别])/解压——zlib/gzip/bz2/lzma/zstd/lz4 六算法统一接口（Base64 封装；zlib/gzip 走 libdeflate 心脏——同格式快 1.5-2×）；\n"
        "  标准库·WebSocket（V3.2，网络卷收口）：WS连(ws://址)——RFC 6455 握手+Accept 严格校验；WS发(连,文[,真])/WS收(连)——掩码帧+分片自动拼+ping 自动回 pong；WS关(连)——礼貌关闭帧；wss/TLS 下版\n"
        "  标准库·压缩收口（V3.2）：RLE压/RLE解——字节对连跑（英文/图纹 95×，UTF-8 中文差——用 LZW）；LZW压/LZW解——12 位码字典（GIF 同族）；新压流/压流喂/压流收+新解流/解流喂/解流收——zlib 流式分块（边传边压；段对段喂、产物 Base64）；流压包(块列表[,级别])——整套 C 层循环（大批量快）\n"
"    智压(文本[, \"快\"/\"狠\"])→｛算法,数据,原长,压长｝ 自动选型、智解(结果字典)\n"
"  标准库·JSON（V3.2）：JSON化(值)→串（中文明文直行）、JSON析(串)→字典/列表/数（null→假）\n"
        "  标准库·FOC 四件（V3.3.1，嵌入式算法卷收官·电机控制心脏）：克拉克变(a,b,c数组)→[α数组,β数组]（等幅值 abc→αβ）；帕克变(α,β,θ数组)→[d,q数组]（θ 同步出直流）；逆帕克变(d,q,θ)→[α,β]；SVPWM(α,β,Vdc)→[Ta,Tb,Tc,扇区数组]（零序注入等效七段式）；100 万点四件链 119ms vs numpy 191ms=1.61×；正弦/余弦 收数组逐点出数组\n"
"  数值数组·广播算术（V3.3.1）：数组 + - * / 数 或 数组 + 数组（等长逐元素，numpy 一维语义；52万点 ARR+ARR 1.23× 于 numpy）；比较广播 a > 3 产 0/1 数组（筛选用）；数组 buffer 池化+免清零脏构造（malloc 税根治）——a + b / a * 2.5 全 C 直算（SIMD）；拼接/追加走 转列表(a)；转数组(列表)/转列表(数组)——桥；JSON析 全数大数组自动产数组\n"
"  标准库·FFT 三件+数值数组（V3.3，嵌入式算法卷第三件）：FFT变(序列[,点数])→[实部数组,虚部数组]（非2幂自动补零；FFTW 换心 2^20 全链 1.8× 于 numpy）；IFFT变(实部,虚部[,点数])——共轭法逆变换（还原差 1e-13 级）；频谱(序列[,采样率])→[频轴,幅值]（r2c 实专路 2^20 25ms vs numpy rfft 29ms=1.16×）；转数组(列表)/转列表(数组)——桥；VK_ARR 数值数组：FFT/滤波/JSON析(全数大数组)自动产——下标/求和/最大/遍历全 C 直读免装箱\n"
"  标准库·滤波五件（V3.3，嵌入式算法卷第二件·蓝图「急需补」）：滑均滤(序列,窗口)——前向滑窗高频平滑；中值滤(序列,窗口)——毛刺杀手（statistics.median 同款）；FIR滤(序列,系数表)——加权滑动平均；IIR滤(序列,b表,a表)——递归低通（scipy lfilter zi=0 同款、连 scipy 都 1.3× 快）；卡尔曼滤(序列[,q,r])——标量最优估计；五件×10万点 31ms vs Python 209ms=6.7×\n"
"  标准库·PID 六件（V3.3，嵌入式算法卷首件·蓝图「急需补」）：新PID(kp,ki,kd[,限低,限高])——抗饱和(夹限回滚积分)+限幅；PID算(句,目标,测量[,dt秒])——位置式；PID增量算(同参)——Δu=kp·Δe+ki·e·dt+kd·Δ²e/dt（阀门/步进）；PID定参(句,kp,ki,kd)——在线整定；PID重置(句)——清态留参；PID仿真(句,目标,步数,τ[,dt])——一阶闭环 C 循环返[测量序列,输出序列]（50 万步 5.9× Python、逐位同果）\n"
"  标准库·文本三件套（V3.2，蓝图专节）：CSV析(文本[,分隔符])/CSV化(表)——RFC 4180 引号转义+跨行字段、数值自动文本化；模板渲染(模板,数据)——{键}占位（模板串里写 \\{ \\} 防插值）、{{ }}缩回字面；XML析(串)/XML化(树)——四键树(标签/属性/子/文本)、实体自动解码；读全(路径)——整文件一次读（大文件正解，串接循环 O(n²) 勿用）；比较右算式已解锁：a == b + c 合法\n"
"  数值数组卷（V3.5）：序列(起,止[,步])/均匀随机数组(长,下,上)/正态随机数组(长,均,σ)——NumPy rand 族；点积(a,b)/均值(x)/标准差(x)——数组列表双吃；数组矩阵乘(a,b,行,同,列)——AVX-512 微内核（i4×j4 16 FMA/拍+双线程 j 分片，500³ 31ms 胜 CPython 148×）；点积 AVX-512 FMA 归约（百万 1ms）；均匀随机 xoshiro256++（百万 7ms 胜 numpy 7.7×）\n"
"  标准库·网络（V3.1 补）：网页提交(址, 体[, 超秒, 头列表])=HTTP POST；网页请求=GET\n"
"  标准库·网络收口（V3.8）：新UDP(端口[,0=只发])/发UDP(号,址,口,文)/收UDP(号[,超毫])→[文,源IP]（超时空列表）；查域(域名)→IP；关服务(号)——TCP/UDP fd 通用关件\n"
"  标准库·HTTP 服务器（V3.8）：轮=起服务(端口, 函数[, 最大轮])——一体件：收连+解头+调 函数(方法, 路径, 体)→返文体(200) 或 [码,文体]（302/404/500 语义）+回发；处理函数即路由\n"
"  标准库·并发收口（V3.8）：新锁()/进锁(号)/出锁(号)——互斥三件（蓝图 P0「同步」锁半，通道即条件件）\n"
"  标准库·数学三系（V3.9，蓝图 cmath/fractions/statistics 对标）：复数=[实,虚]——新复数/复数加/复数乘/复数模/复数共轭/复数辐角/极转复(模,角)；分数=[分子,分母] 自动约分——新分数/分数加/分数乘/分数字→\"3/4\"；统计五件——中位数/分位数(表,q)/众数/相关系数(皮尔逊)/抽样(表,n[,真=放回])\n"
"  标准库·数据结构+文本（V3.9，蓝图 bisect/Counter/deque/difflib 对标）：二分查(有序表,值)→左插位；计数器(表)→{值:次数}；推头(表,值)/弹头(表)——双端队列两头；文本差异(甲,乙)→行级 LCS 差异（\"- 甲行/+ 乙行\" 列表）；堆走 新堆/堆推/堆弹\n"
"  自举链六环（V4.6）：./明 自举.ming——**环境帧落地**：函数调用压帧（名表+值表），查名先帧后全局、赋值帧内未得即建局部（Python 语义：赋值建局部；改全局走 环境[键] 字典法）、返回值入帧、弹帧即弃（参数污染老雷一并根治）。**自吃实测**：自举前端完整解释 自举.ming 副本 661 行（外层级联全通+用户级调函数(跑段) 二层级联）——内层第三级块语义余半步（V4.7）。**自举前端已超宿主**：嵌套函数定义 通（真机 VM 尚不支持——超集特性）\n"
"  标准库·V4.2 快件八件（蓝图文件系统/进程/爬虫/终端UI 收口）：列目录(路径)→[名]；建目录(路径)；删文件；复制文件(源,目的)；移动文件；跑命令(串)→输出（subprocess 对标）；剥标签(HTML)→纯文本；进度条(当前,总数[,标签])——终端进度条（tqdm 对标）\n"
"  标准库·V4.0 三件：解码址(\"%E4%BD%A0\")→\"你\"（百分号解码+加号空格）/编码址——起服务的中文路径配套；精数（蓝图 decimal 对标）——新精数(整数,小数位)→[值,标度] 无浮点误差，精数加/精数乘/精数比/精数字→\"1.23\"（999999e-6 平方=0.999998000001 十二位精确）\n"
"  标准库·并发（V3.1 通道）：号=新通道(容量)；放(号,值[,超毫])、收(号[,超毫]) 满空让路等，关通道=优雅停\n"
"  字符串转义补：\\{ \\} = 字面花括号（JSON 直接写源码不被插值啃）\n"
"  标准库·数据库（V3.1，SQLite 内嵌）：库=开库(路径)；执行(库,SQL[,参数列表])→受影响行数；\n"
"    查询(库,SQL[,参数列表])→行列表（每行是字典）；开事务(库)/提交(库)/回滚(库)；关库(库)。\n"
"    参数化：SQL 里写 ? 占位、参数按顺序进列表——注入这条路从语言层焊死。\n"
"  标准库·列表：排序、反转、求和、最大、最小、找(列表,值)\n"
"  标准库·字符串：大写、小写、找字(串,子[,起])、切片(s,起,终)、替换(s,旧,新)、分(s,分隔)\n"
"  标准库·数学杂项：平根、正弦、余弦、正切、对数(ln)、指数、取整、四舍(x,位)、随机(下,上)、随机小数、计时()\n"
"  标准库·字符串补全：插入(串,位,子)、删段(串,起,终)、去空格、重复(串,n)\n"
"  标准库·列表补全：去重、计数(列表,值)、有没有(列表,值)、累乘、入栈/出栈、入队/出队\n"
"  函数当值：函数名不带括号就是函数值——f = 先于、排序(表, 先于)（先于(a,b) 返 真 表示 a 在前）\n"
"  你的代码编译成字节码再跑：./明 -b 文件.ming 看纸带\n"
"  出 WebAssembly：./明 -w 文件.ming 生成 .wat，node 运行wasm.mjs 它.wat\n"
"V1.0 新增：标准库 46 内建 · 函数当值 · 字符串插值 · 模块导入 纳。tc 退出。\n", stdout);
}

/* ---------- REPL ---------- */
static int repl(void) {
    char line[4096];
    Token 临时[明_缩进上限 + 明_参数上限 + 16];
    int repl行 = 0;

    fputs("明 v0.5 —— 中文思维直达的系统级语言（字节码+C 双后端 · 中端优化管线开工 · 闭包链 · 标准库 266 内建 · 0.x=自举前·野心坐标）\n输入算式回车即算；bz 看帮助，tc 退出。\n", stdout);
    for (;;) {
        const char *msg = NULL;
        int epos = -1, bad, cnt = 0;

        fputs(缓冲n ? "……> " : "明> ", stdout);
        fflush(stdout);
        if (!fgets(line, sizeof line, stdin)) {
            if (缓冲n) { 全部清空(); fputs("\n（这一段没写完就退出了）\n", stdout); }
            fputs("再见。\n", stdout);
            break;
        }
        repl行++;
        {
            size_t len = strlen(line);
            if (len == sizeof line - 1 && line[len - 1] != '\n') {
                int c;
                while ((c = getchar()) != EOF && c != '\n') {}
                fputs("错误：这一行太长了（上限 4095 字节）\n", stdout);
                全部清空();
                continue;
            }
            if (len && line[len - 1] == '\n') line[--len] = 0;
            if (len && line[len - 1] == '\r') line[--len] = 0;
        }
        {
            char *s = line;
            while (*s == ' ') s++;
            if (缓冲n == 0 && (!*s || !strcmp(s, "bz") || !strcmp(s, "帮助") ||
                               !strcmp(s, "tc") || !strcmp(s, "退出") ||
                               !strcmp(s, "exit") || !strcmp(s, "quit"))) {
                if (!*s) continue;
                if (s[0] == 't') { fputs("再见。\n", stdout); break; }
                help();
                continue;
            }
        }

        if (!*line || *line == '#') {           /* REPL 空行：收块（Python 手感） */
            if (缓冲n) {
                Token 收[明_缩进上限 + 1];
                int 收n = 0;
                if (词法_收块令牌(收, 明_缩进上限 + 1, &收n)) {
                    print_err(repl行, -1, "内部错误：收块失败");
                    全部清空();
                    continue;
                }
                if (收n) {
                    if (缓冲追加(收, 收n, repl行)) continue;
                    尝试();
                }
            }
            continue;
        }

        {
            bad = tokenize_line(line, 临时, (int)(sizeof 临时 / sizeof 临时[0]),
                                &cnt, &msg, &epos);
        }
        if (bad) {
            print_err(repl行, epos, msg);
            全部清空();
            continue;
        }
        if (cnt == 0) continue;                 /* 纯注释行 */
        if (缓冲追加(临时, cnt, repl行)) continue;
        尝试();
    }
    return 0;
}


/* ---- 语句缓存（V0.4 起，V0.5 升级）：用户的"特化"想法第二半——对语句分类
 * （单行简单语句）、范围减小（整行文本精确匹配）、单独一套快的。
 * V0.5 起缓存的是编译好的字节码块：命中即连词法/解析/编译全免，直接跑纸带。
 * 只缓存顶层单语句且非函数定义（定义移交函数体，无可复用代码）。
 * 容量上限防内存失控；溢出即整体清空（简单、可预期）。 ---- */
#define 明_缓存桶 1024
#define 明_缓存上限 4096
typedef struct 缓存项 { char *行文本; Chunk *块; struct 缓存项 *next; } 缓存项;
static 缓存项 *语句缓存[明_缓存桶];
static int 缓存计数 = 0;

static unsigned long long 行哈希(const char *s) {
    unsigned long long h = 1469598103934665603ULL;   /* FNV-1a 64 */
    while (*s) { h ^= (unsigned char)*s++; h *= 1099511628211ULL; }
    return h;
}

static Chunk *缓存查(const char *s) {
    for (缓存项 *p = 语句缓存[行哈希(s) % 明_缓存桶]; p; p = p->next)
        if (strcmp(p->行文本, s) == 0) return p->块;
    return NULL;
}

static void 缓存清空(void) {
    for (int b = 0; b < 明_缓存桶; b++) {
        缓存项 *p = 语句缓存[b];
        while (p) { 缓存项 *nx = p->next; free(p->行文本); 释放块(p->块); free(p); p = nx; }
        语句缓存[b] = NULL;
    }
    缓存计数 = 0;
}

static void 缓存存(const char *s, Chunk *块) {
    unsigned long long b = 行哈希(s) % 明_缓存桶;
    缓存项 *p;
    if (缓存计数 >= 明_缓存上限) 缓存清空();
    p = malloc(sizeof(缓存项));
    if (!p) return;
    p->行文本 = strdup(s);
    if (!p->行文本) { free(p); return; }
    p->块 = 块;
    p->next = 语句缓存[b];
    语句缓存[b] = p;
    缓存计数++;
}

/* ---------- 文件模式：流式逐行执行，错一处即停 ---------- */
/* ---- V1.0 模块导入：纳 "库.ming" —— 文本级包含（文件栈 + 环防护）----
 * 被纳的文件在「纳」这一行执行前整体读完：函数定义、全局变量全部就位。
 * 已纳过的文件不重复纳（按路径记账）；嵌套上限 8 层。 */
static FILE *纳_文件栈[8];
static char *纳_路径账[64];
static int 纳_账n = 0, 纳_账cap = 64;
static int 纳_已在账(const char *路径) {
    for (int k = 0; k < 纳_账n; k++) if (strcmp(纳_路径账[k], 路径) == 0) return 1;
    return 0;
}
static void 纳_记账(const char *路径) {
    if (纳_账n >= 纳_账cap) return;
    纳_路径账[纳_账n++] = strdup(路径);
}
static const char *纳_取路径(const char *行) {   /* 纳 "路径" —— 提取引号内路径，失败返回 NULL */
    const char *p = 行;
    while (*p == ' ' || *p == '\t') p++;
    if (strncmp(p, "纳", 3) != 0) return NULL;
    p += 3;
    while (*p == ' ' || *p == '\t') p++;
    char 引 = 0;
    if (*p == '"') 引 = '"';
    else if ((unsigned char)p[0] == 0xe2 && (unsigned char)p[1] == 0x80 && (unsigned char)p[2] == 0x9c) { 引 = '“'; p += 3; }
    else return NULL;
    p++;
    const char *尾 = p;
    while (*尾 && *尾 != 引) 尾++;
    if (*尾 != 引 || 尾 == p) return NULL;
    static char 路径[512];
    size_t 长 = (size_t)(尾 - p);
    if (长 >= sizeof 路径) return NULL;
    memcpy(路径, p, 长); 路径[长] = 0;
    return 路径;
}

static int 文件模式(const char *路径) {
    明_语句回显 = 0;    /* 文件模式：裸语句不回显 */
    FILE *fp = fopen(路径, "r");
    char line[4096];
    Token 临时[明_缩进上限 + 明_参数上限 + 16];
    int 行 = 0;
    FILE *纳_栈[8]; int 纳_栈行[8]; int 纳_深 = 0;

    if (!fp) {
        printf("错误：打不开文件“%s”\n", 路径);
        return 2;
    }
    纳_记账(路径);
    while (fgets(line, sizeof line, fp)) {
        const char *msg = NULL;
        int epos = -1, bad, cnt = 0;
        size_t len;

        行++;
        len = strlen(line);
        if (len == sizeof line - 1 && line[len - 1] != '\n') {
            int c;
            while ((c = getchar()) != EOF && c != '\n') {}
            print_err(行, -1, "这一行太长了（上限 4095 字节）");
            fclose(fp);
            全部清空();
            return 1;
        }
        if (len && line[len - 1] == '\n') line[--len] = 0;
        if (len && line[len - 1] == '\r') line[--len] = 0;

        if (缓冲n == 0) {
            /* V1.0：纳 "库.ming" —— 压栈转入被纳文件（仅顶层，块内不认） */
            const char *纳径 = 纳_取路径(line);
            if (纳径) {
                if (纳_深 >= 8) { print_err(行, -1, "纳：嵌套太深（上限 8 层）"); fclose(fp); 全部清空(); return 1; }
                if (纳_已在账(纳径)) continue;               /* 已纳过：跳过（环防护） */
                FILE *子 = fopen(纳径, "r");
                if (!子) { print_err(行, -1, "纳：打不开这个库——查查路径（跟主文件同一目录找）"); fclose(fp); 全部清空(); return 1; }
                纳_记账(纳径);
                纳_栈[纳_深] = fp; 纳_栈行[纳_深] = 行; 纳_深++;
                fp = 子; 行 = 0;
                continue;
            }
            /* 顶层：先查语句缓存（特化快路）——块内行绝不走这里 */
            if (!*line || *line == '#') continue;
            if (!g_dump) {
                Chunk *块 = 缓存查(line);
                if (块) {
                    const char *msg2 = NULL;
                    int el = 0;
                    if (虚拟机跑(块, &el, &msg2)) {      /* 纸带现成，直接跑 */
                        print_err(el > 0 ? el : 行, -1, msg2);
                        fclose(fp);
                        全部清空();
                        缓存清空();
                        return 1;
                    }
                    词法_重置();                          /* 名字池随行清零，防长文件撑爆 */
                    continue;
                }
            }
            /* 缓存未命中：单行本地管线试析（能完整解析的单行语句→执行+入缓存） */
            {
                Token 本地[512];
                int 本地行[512];
                Node *prog;
                for (int k = 0; k < 512; k++) 本地行[k] = 行;
                bad = tokenize_line(line, 本地, 510, &cnt, &msg, &epos);
                if (bad) {
                    print_err(行, epos, msg);
                    fclose(fp);
                    全部清空();
                    缓存清空();
                    return 1;
                }
                if (cnt > 0) {
                    memset(&本地[cnt], 0, sizeof(Token));
                    本地[cnt].type = TK_END;              /* 软尾哨兵 */
                    本地行[cnt] = 行;
                    prog = parse(本地, 本地行, &msg, &epos);
                    if (!prog && epos == 明_待续) {
                        /* 块头（当/直到/若/函数）：落到底下的流式路径 */
                    } else if (!prog) {
                        print_err(epos > 0 ? epos : 行, -1, msg);
                        fclose(fp);
                        全部清空();
                        缓存清空();
                        return 1;
                    } else {
                        int r;
                        Chunk *单块 = NULL;
                        r = 执行程序(prog, &单块, 0);
                        if (r) {
                            if (单块) 释放块(单块);
                            fclose(fp);
                            全部清空();
                            缓存清空();
                            return 1;
                        }
                        free_tree(prog);
                        if (单块)                        /* 特化：存纸带不存树 */
                            缓存存(line, 单块);
                        词法_重置();
                        continue;
                    }
                }
            }
        }

        bad = tokenize_line(line, 临时, (int)(sizeof 临时 / sizeof 临时[0]),
                            &cnt, &msg, &epos);
        if (bad) {                    /* 词法错：报行号即停 */
            print_err(行, epos, msg);
            fclose(fp);
            全部清空();
            return 1;
        }
        if (cnt == 0) continue;       /* 空行/纯注释：块继续（文件语义） */
        if (缓冲追加(临时, cnt, 行)) {
            fclose(fp);
            return 1;
        }
        {
            int r = 尝试();
            if (r == 2) {             /* 语法/运行错：报行号即停 */
                fclose(fp);
                return 1;
            }
        }
    }
    /* 读完了：纳栈有存货就弹回去继续读主文件 */
    while (纳_深 > 0) {
        fclose(fp);
        纳_深--;
        fp = 纳_栈[纳_深]; 行 = 纳_栈行[纳_深];
        int 弹完 = 0;
        while (fgets(line, sizeof line, fp)) {
            const char *msg2 = NULL;
            int epos2 = -1, bad2, cnt2 = 0;
            size_t len2;
            行++;
            len2 = strlen(line);
            if (len2 && line[len2 - 1] == '\n') line[--len2] = 0;
            if (len2 && line[len2 - 1] == '\r') line[--len2] = 0;
            if (缓冲n == 0) {
                const char *纳径2 = 纳_取路径(line);
                if (纳径2) {
                    if (纳_深 >= 8) { print_err(行, -1, "纳：嵌套太深（上限 8 层）"); fclose(fp); 全部清空(); return 1; }
                    if (纳_已在账(纳径2)) continue;
                    FILE *子 = fopen(纳径2, "r");
                    if (!子) { print_err(行, -1, "纳：打不开这个库——查查路径"); fclose(fp); 全部清空(); return 1; }
                    纳_记账(纳径2);
                    纳_栈[纳_深] = fp; 纳_栈行[纳_深] = 行; 纳_深++;
                    fp = 子; 行 = 0;
                    break;
                }
            }
            bad2 = tokenize_line(line, 临时, (int)(sizeof 临时 / sizeof 临时[0]), &cnt2, &msg2, &epos2);
            if (bad2) { print_err(行, epos2, msg2); fclose(fp); 全部清空(); return 1; }
            if (cnt2 == 0) continue;
            if (缓冲追加(临时, cnt2, 行)) { fclose(fp); return 1; }
            { int r2 = 尝试(); if (r2 == 2) { fclose(fp); return 1; } }
        }
        if (纳_深 > 0 && !feof(fp)) { 弹完 = 1; break; }   /* 转入了更深一层，外层稍后再弹 */
        (void)弹完;
    }
    fclose(fp);

    /* 文件读完：补发 DEDENT + EOF，收尾最后一条语句 */
    {
        Token 收[明_缩进上限 + 2];
        int 收n = 0;
        const char *msg = NULL;
        int epos = -1, r;
        Node *prog;

        if (词法_收块令牌(收, 明_缩进上限 + 2, &收n)) {
            print_err(行 ? 行 : 1, -1, "内部错误：收块失败");
            return 1;
        }
        if (收n && 缓冲追加(收, 收n, 行 ? 行 : 1)) return 1;
        memset(&收[0], 0, sizeof(Token));
        收[0].type = TK_EOF;
        if (缓冲追加(&收[0], 1, 行 ? 行 : 1)) return 1;

        prog = parse(缓冲, 每行, &msg, &epos);
        if (!prog) {
            print_err(epos > 0 ? epos : (行 ? 行 : 1), -1,
                      epos == 明_待续 ? "文件没写完就断了（块没闭合）" : msg);
            全部清空();
            return 1;
        }
        {
            Chunk *单块 = NULL;
            if (getenv("明跟踪")) fprintf(stderr, "[eof] 收尾重放：prog=%d\n", prog->type);
            r = 执行程序(prog, &单块, 0);
            if (单块) 释放块(单块);
        }
        if (getenv("明跟踪")) fprintf(stderr, "[eof] 开始 free_tree\n");
        free_tree(prog);
        全部清空();
        缓存清空();              /* V0.6：收摊前清纸带缓存（内存审计账面干净） */
        return r;
    }
}

extern void 明_gc账本(void);

/* ---------- V0.8 WASM 模式：整文件 → 一棵树 → .wat ---------- */
static int wasm模式(const char *路径) {
    FILE *fp = fopen(路径, "r");
    char line[4096];
    Token 临时[明_缩进上限 + 明_参数上限 + 16];
    int 行 = 0;
    const char *msg = NULL;
    int epos = -1, cnt = 0;
    Node *prog;

    if (!fp) { printf("错误：打不开文件“%s”\n", 路径); return 2; }
    while (fgets(line, sizeof line, fp)) {
        int bad;
        size_t len = strlen(line);
        if (len && line[len - 1] == '\n') line[--len] = 0;
        if (len && line[len - 1] == '\r') line[--len] = 0;
        行++;
        bad = tokenize_line(line, 临时, (int)(sizeof 临时 / sizeof 临时[0]),
                            &cnt, &msg, &epos);
        if (bad) { print_err(行, epos, msg); fclose(fp); return 2; }
        if (cnt == 0) continue;
        if (缓冲追加(临时, cnt, 行)) { fclose(fp); return 2; }
    }
    fclose(fp);

    memset(&缓冲[缓冲n], 0, sizeof(Token));
    缓冲[缓冲n].type = TK_END;          /* 硬尾哨兵：全文到此为止 */
    每行[缓冲n] = 行 ? 行 : 1;
    缓冲n++;

    prog = parse(缓冲, 每行, &msg, &epos);
    if (!prog) {
        print_err(epos > 0 ? epos : 行, epos == 明_待续 ? -1 : epos,
                  epos == 明_待续 ? "文件写到一半就断了——块没闭合" : msg);
        全部清空();
        return 2;
    }
    {
        /* 输出路径：xxx.ming → xxx.wat */
        char watpath[4096];
        snprintf(watpath, sizeof watpath, "%s", 路径);
        {
            char *dot = strrchr(watpath, '.');
            if (dot && dot != watpath) *dot = 0;
        }
        strncat(watpath, ".wat", sizeof watpath - strlen(watpath) - 1);
        {
            int errLine = 0;
            const char *errMsg = NULL;
            if (wasm导出(prog, watpath, &errLine, &errMsg)) {
                print_err(errLine > 0 ? errLine : 行, -1, errMsg);
                free_tree(prog); 全部清空(); wasm清空();
                return 2;
            }
            printf("WAT 已生成：%s\n下一步：node 运行wasm.mjs %s\n", watpath, watpath);
        }
    }
    free_tree(prog); 全部清空(); wasm清空();
    return 0;
}

void 明_本机开(void);   /* V3.2 本机后端旗 */
int c导出(const Node *prog, const char *c路径, int *errLine, const char **errMsg);   /* V5.0 重做：C 后端 */

static int 明_编译成ELF(const char *源路径) {
    /* V5.0（重做）：真编译器命令——前端(词法/语法→AST) + C 后端(AST→C 源) + 系统 gcc(C→ELF)
     * 产物脱离 VM 独立运行。cfront 路线（C++ 1989 前就这么干）。 */
    char 源c[512], 源elf[512], 命令[1200], 源行[4096];
    Token 临时令[明_缩进上限 + 明_参数上限 + 16];
    const char *errMsg = NULL;
    Node *prog;
    FILE *fp;
    int errLine = 0, cnt = 0, 行数 = 0;

    /* 词法：wasm模式同款流（tokenize_line + 缓冲追加） */
    词法_重置();
    缓冲n = 0;
    fp = fopen(源路径, "r");
    if (!fp) { printf("错误：打不开文件\"%s\"\n", 源路径); return 2; }
    while (fgets(源行, sizeof 源行, fp)) {
        int bad;
        size_t len = strlen(源行);
        int 此行 = ++行数;
        if (len && 源行[len - 1] == '\n') 源行[--len] = 0;
        if (len && 源行[len - 1] == '\r') 源行[--len] = 0;
        bad = tokenize_line(源行, 临时令, (int)(sizeof 临时令 / sizeof 临时令[0]), &cnt, &errMsg, &errLine);
        if (bad) { printf("错误（第 %d 行）：%s\n", 此行, errMsg ? errMsg : "词法失败"); fclose(fp); return 2; }
        if (cnt == 0) continue;
        if (缓冲追加(临时令, cnt, 此行)) { fclose(fp); return 2; }
    }
    fclose(fp);
    memset(&缓冲[缓冲n], 0, sizeof(Token));
    缓冲[缓冲n].type = TK_END;
    每行[缓冲n] = 行数 ? 行数 : 1;
    缓冲n++;
    prog = parse(缓冲, 每行, &errMsg, &errLine);
    if (!prog) { printf("错误：%s\n", errMsg ? errMsg : "语法失败"); return 2; }
    snprintf(源c, sizeof 源c, "%s", 源路径);
    snprintf(源elf, sizeof 源elf, "%s", 源路径);
    { char *dot = strrchr(源c, '.'); if (dot) *dot = 0; dot = strrchr(源elf, '.'); if (dot) *dot = 0; }
    strncat(源c, ".c", sizeof 源c - strlen(源c) - 1);

    if (c导出(prog, 源c, &errLine, &errMsg)) {
        print_err(errLine > 0 ? errLine : 1, -1, errMsg);
        free_tree(prog); 全部清空(); wasm清空();
        return 2;
    }
    free_tree(prog); 全部清空(); wasm清空();
    printf("[前端] AST ✓  [C 后端] %s ✓  [系统 gcc] 编译中…\n", 源c);
    snprintf(命令, sizeof 命令, "gcc -O2 -o \"%s\" \"%s\" 2>/tmp/明c后端错.log", 源elf, 源c);
    if (system(命令) != 0) {
        printf("[gcc] 失败（详见 /tmp/明c后端错.log）\n");
        return 2;
    }
    printf("[ELF] %s——独立可执行（脱离 VM）\n", 源elf);
    return 0;
}
int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);   /* V3.0 工程补：管道/重定向下打字即回显（长跑服务的日志才看得见） */
    setvbuf(stderr, NULL, _IONBF, 0);
    if (argc == 2 && strcmp(argv[1], "--mcp") == 0) {
        return mcp模式();   /* 0.5.6：MCP stdio server——四家 coding agent（DS Harness/ZCode/Qwen Code/kimi-code）插件位 */
    }
    if (argc == 3 && strcmp(argv[1], "-e") == 0) {
        /* 0.5.6：-e "代码" —— 一次性执行（MCP 沙箱与脚本管道的地基） */
        char 路名[64];
        snprintf(路名, sizeof 路名, "/tmp/明e_%d.ming", (int)getpid());
        FILE *f = fopen(路名, "w");
        if (!f) { fprintf(stderr, "错误：临时文件写不进\n"); return 1; }
        fputs(argv[2], f);
        fclose(f);
        int r = 文件模式(路名);
        remove(路名);
        return r;
    }
    if (argc == 3 && strcmp(argv[1], "-gc") == 0) {
        /* V0.7：-gc 文件 —— 运行 + 环回收账本（stderr） */
        FILE *fp = fopen(argv[2], "r");
        if (!fp) { fprintf(stderr, "错误：打不开文件\"%s\"\n", argv[2]); return 1; }
        fclose(fp);
        int r = 文件模式(argv[2]);
        明_gc账本();
        明_环境清空();
        return r;
    }
    if (argc == 3 && strcmp(argv[1], "-c") == 0) {
        return 明_编译成ELF(argv[2]);
    }
    if (argc == 3 && strcmp(argv[1], "-b") == 0) {
        g_dump = 1;                     /* -b：编译并转储纸带码（可读中文 IR） */
        return 文件模式(argv[2]);
    }
    if (argc == 3 && strcmp(argv[1], "-n") == 0) {
        明_本机开();                    /* V3.2：-n —— 本机后端（x86-64 JIT 热区间直通） */
        return 文件模式(argv[2]);
    }
    if (argc == 3 && strcmp(argv[1], "-w") == 0) {
        return wasm模式(argv[2]);       /* V0.8：整文件 → .wat（WebAssembly） */
    }
    if (argc > 2) {
        fputs("用法：./明 进入交互；./明 算式.ming 跑文件；./明 -b 算式.ming 看字节码\n", stderr);
        return 2;
    }
    {
        int r;
        if (argc == 2) r = 文件模式(argv[1]);
        else r = repl();
        明_环境清空();          /* V0.6：进程收摊，账面清零（内存审计用） */
        return r;
    }
}
