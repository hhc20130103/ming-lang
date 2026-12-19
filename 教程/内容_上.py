# -*- coding: utf-8 -*-
"""明语言教程 第1章 —— 内容（上）：章首、1.1–1.3。
C++ Primer 式体例：版本徽标（每个特性标注引入版本，如〔V0.2〕）、
关键概念框、可运行实录、章末小结/术语表/习题。"""


def h1(story, text):
    from reportlab.platypus import Paragraph
    story.append(Paragraph(text, S["h1"]))


def h2(story, text):
    from reportlab.platypus import Paragraph
    story.append(Paragraph(text, S["h2"]))


def p(story, text):
    from reportlab.platypus import Paragraph
    story.append(Paragraph(text, S["body"]))


def code(story, lines):
    from reportlab.platypus import Table, TableStyle, Spacer, Paragraph
    rows = [[Paragraph(ln, S["code_p"])] for ln in lines]
    t = Table(rows, colWidths=[S["avail"] - 24], hAlign="CENTER")
    t.setStyle(TableStyle([
        ("BACKGROUND", (0, 0), (-1, -1), S["code_bg"]),
        ("LINEBEFORE", (0, 0), (0, -1), 2.2, S["accent"]),
        ("LEFTPADDING", (0, 0), (-1, -1), 12),
        ("RIGHTPADDING", (0, 0), (-1, -1), 10),
        ("TOPPADDING", (0, 0), (-1, -1), 1.2),
        ("BOTTOMPADDING", (0, 0), (-1, -1), 1.2),
    ]))
    story.append(Spacer(1, 4))
    story.append(t)
    story.append(Spacer(1, 10))


def keybox(story, title, body):
    from reportlab.platypus import Table, TableStyle, Spacer, Paragraph
    data = [[Paragraph("<b>" + title + "</b>", S["box_head"])],
            [Paragraph(body, S["box_body"])]]
    t = Table(data, colWidths=[S["avail"] - 20], hAlign="CENTER")
    t.setStyle(TableStyle([
        ("BACKGROUND", (0, 0), (-1, -1), S["card_bg"]),
        ("BOX", (0, 0), (-1, -1), 0.8, S["border"]),
        ("LINEBEFORE", (0, 0), (0, -1), 3, S["accent"]),
        ("LEFTPADDING", (0, 0), (-1, -1), 12),
        ("RIGHTPADDING", (0, 0), (-1, -1), 12),
        ("TOPPADDING", (0, 0), (0, 0), 8),
        ("BOTTOMPADDING", (0, -1), (-1, -1), 8),
    ]))
    story.append(Spacer(1, 6))
    story.append(t)
    story.append(Spacer(1, 10))


def warnbox(story, title, body):
    from reportlab.platypus import Table, TableStyle, Spacer, Paragraph
    data = [[Paragraph("<b>" + title + "</b>", S["box_head_w"])],
            [Paragraph(body, S["box_body"])]]
    t = Table(data, colWidths=[S["avail"] - 20], hAlign="CENTER")
    t.setStyle(TableStyle([
        ("BACKGROUND", (0, 0), (-1, -1), S["card_bg"]),
        ("BOX", (0, 0), (-1, -1), 0.8, S["warn"]),
        ("LINEBEFORE", (0, 0), (0, -1), 3, S["warn"]),
        ("LEFTPADDING", (0, 0), (-1, -1), 12),
        ("RIGHTPADDING", (0, 0), (-1, -1), 12),
        ("TOPPADDING", (0, 0), (0, 0), 8),
        ("BOTTOMPADDING", (0, -1), (-1, -1), 8),
    ]))
    story.append(Spacer(1, 6))
    story.append(t)
    story.append(Spacer(1, 10))


def table3(story, header, rows, widths):
    """三线表：header=表头列表，rows=行列表，widths=比例"""
    from reportlab.platypus import Table, TableStyle, Spacer, Paragraph
    data = [[Paragraph(c, S["th_p"]) for c in header]]
    for r in rows:
        data.append([Paragraph(c, S["td_p"]) for c in r])
    t = Table(data, colWidths=[w * (S["avail"] - 20) for w in widths], hAlign="CENTER", repeatRows=1)
    t.setStyle(TableStyle([
        ("BACKGROUND", (0, 0), (-1, 0), S["header_fill"]),
        ("TEXTCOLOR", (0, 0), (-1, 0), S["page_bg"]),
        ("LINEBELOW", (0, 0), (-1, 0), 1.0, S["header_fill"]),
        ("LINEBELOW", (0, -1), (-1, -1), 1.0, S["header_fill"]),
        ("ROWBACKGROUNDS", (0, 1), (-1, -1), [S["page_bg"], S["stripe"]]),
        ("TOPPADDING", (0, 0), (-1, -1), 4),
        ("BOTTOMPADDING", (0, 0), (-1, -1), 4),
        ("LEFTPADDING", (0, 0), (-1, -1), 8),
    ]))
    story.append(Spacer(1, 6))
    story.append(t)
    story.append(Spacer(1, 10))


def add(story):
    # ================= 本章内容 =================
    h1(story, "本章内容")
    p(story, "1.1　明语言是什么　✦　1.2　迈出第一步：运行明　✦　1.3　算术：与数学一字不差　✦　"
             "1.4　变量与命名　✦　1.5　函数　✦　1.6　比较与真假　✦　1.7　逻辑运算　✦　"
             "1.8　打印与循环　✦　1.9　若的两种形态　✦　1.10　读报错　✦　1.11　语言演进对表　✦　小结·术语·习题。字符串与字节码见第 2 章")
    p(story, "<b>如何使用本教程：</b>全书体例与 C++ Primer 相同——概念先行、示例可跑、"
             "报错可读。<b>版本徽标</b>是本教程的惯例：特性旁标注〔V0.1〕～〔V3.6〕，"
             "表示它在该版本引入（就像 C++ Primer 给新特性标注 C++11）。不带徽标的内容"
             "自 V0.1 就有。本教程随语言版本同步更新：语言每发一版，对应章节必改。"
             "所有示例都在 V3.6 引擎上逐条实测，输入输出原样呈现。")

    # ================= 1.1 =================
    h1(story, "1.1　明语言是什么")
    p(story, "明是一门用中文思考的系统级编程语言：变量、函数、循环、逻辑全部用中文词表达，"
             "语义逐条与数学对表，报错说人话、给位置、指出路。〔V0.5〕起它是一台真正的"
             "<b>编译器</b>：你的代码先被翻译成字节码，再由虚拟机执行（1.2.4 与第 2 章详谈）。"
             "本机码编译在路线图上，地基已经打好。")
    p(story, "两条设计铁律贯穿全书。第一条：<b>与数学一字不差</b>。7除以2 得 3.5，"
             "乘方比负号优先，-2^2 是 -4——凡数学有约定的地方，明不发明第二套。"
             "第二条：<b>报错是老师，不是敌人</b>。除零、溢出、没定义、没返回，"
             "解释器都用一句话告诉你错在哪、怎么改，绝不悄悄给一个错的数。")
    h2(story, "1.1.1　语言演进对表")
    p(story, "明按版本小步快跑，每版只加经过冻结讨论的特性。这张对表全书通用："
             "看到某特性，就能知道它是哪一版来的、当时为什么这么定。")
    table3(story,
           ["版本", "新增", "一句话记忆"],
           [["〔V0.1〕", "算术全家（加减乘除以整除模乘方阶乘）、全角数字、中文报错、REPL 与文件模式",
             "一台会执法的中文计算器"],
            ["〔V0.2〕", "变量赋值、比较与真假、单行若、函数（单表达式体）、递归",
             "从算式到程序的第一步"],
            ["〔V0.3〕", "且/或者/非（短路）、冒号块与缩进、多行函数体与返回、函数局部变量",
             "语句块来了，函数有了自己的地盘"],
            ["〔V0.4〕", "当/直到循环、停/跳过、打印语句、常量折叠与语句缓存（引擎内幕）",
             "会重复做事，会自己说话"],
            ["〔V0.5〕", "字符串（字面量/拼接/比较/长度/文本）、字节码虚拟机——编译成纸带码运行",
             "跨过真编译器门槛"],
            ["〔V0.6〕", "列表（字面量/下标/追加/深比较/引用共享）、槽位+内联缓存+线程派发",
             "循环快 2.4 倍，反超 CPython"],
            ["〔V0.7〕", "遍历语句（遍历 x 于 列表：）、环回收器（标记清扫）、长度成指令",
             "环有地方收，遍历快过 CPython"],
            ["〔V0.8〕", "字典（任意类型键、深比较、遍历）、WASM 后端（浏览器里跑 C 引擎正身）",
             "键值容器+第二个后端"],
            ["〔V0.9〕", "浮点刻度统一、字符串内建九件、函数当值传（进列表/字典）",
             "双后端时代的语言成熟"],
            ["〔V1.0〕", "标准库开卷（数学/字符串/时间/文件 58 件内建）",
             "从语言到工具箱"],
            ["〔V2.x〕", "内核分册：文件系统/多进程/多线程/socket/SQLite/压缩/哈希/正则——三后端工程",
             "系统级语言的底气（第 7–8 章）"],
            ["〔V3.3〕", "数值数组（纯 double 连续内存）、PID/滤波/FFT/FOC 嵌入式算法卷",
             "一列数变成一块铁（第 10 章）"],
            ["〔V3.5/V3.6〕", "张量地基七件（序列/随机/统计/矩阵乘）、AVX-512 向量化（FMA 归约/微内核）",
             "SIMD 直算，随机胜 numpy 7.7×（第 11 章）"]],
           [0.14, 0.56, 0.30])
    p(story, "本章是全语言的第一遍快跑：1.2 装上解释器，1.3–1.8 依次过算术、变量、函数、"
             "比较、逻辑、循环，1.9 把两种条件形态收拢，1.10 教你读报错，1.11 是演进对表。"
             "每一节的知识都会在后续章节加深，不必一次吃透。")

    # ================= 1.2 =================
    h1(story, "1.2　迈出第一步：运行明")
    h2(story, "1.2.1　构建解释器〔V0.1〕")
    p(story, "明用标准 C 写成（约三千九百行，只依赖 libc/libm），一条命令构建："
             "<b>sh 构建.sh</b>。产出一个可执行文件 明。没有依赖、没有包管理、"
             "没有需要导出的环境变量——构建失败本身就是第一条教学报错。")
    h2(story, "1.2.2　交互模式（REPL）〔V0.1〕")
    p(story, "不带参数运行 ./明 进入交互模式：提示符 明> 后输入算式，回车即算。"
             "bz 看帮助，tc 退出。它的学名叫 <b>REPL</b>——读入、求值、打印、循环，"
             "和 Python 交互模式同款手感：")
    code(story, ["$ ./明",
                 "明 v0.7 —— 中文计算器·变量·函数·块·循环·字符串·列表·遍历（编译成字节码运行）",
                 "输入算式回车即算；bz 看帮助，tc 退出。",
                 "明> 1加2",
                 "3",
                 "明> 阶乘(6)",
                 "720",
                 "明> tc",
                 "再见。"])
    p(story, "〔V0.3〕冒号开块后提示符变成 <b>……&gt;</b>，块写完敲一个<b>空行</b>收块执行——"
             "缩进的手感与 Python 交互模式一致（1.8 节的循环全靠它）。")
    h2(story, "1.2.3　文件模式与 .ming〔V0.1〕")
    p(story, "把程序写进 <b>.ming</b> 文件，用 ./明 算式.ming 执行：逐行执行、"
             "错一处即停并报行号。与 REPL 的差别只在空行——文件里空行只是排版，"
             "不收块（REPL 里空行收块）。")
    h2(story, "1.2.4　注释〔V0.1〕")
    p(story, "# 开头到行尾是注释，解释器当它不存在。注释写给三个月后的自己。")
    keybox(story, "关键概念：编译器怎么跑你的代码〔V0.5 起〕",
           "明内部是一条四站流水线：<b>词法</b>把字符切成令牌（1加2 → 三个令牌）→ "
           "<b>语法</b>把令牌拼成语法树、顺手把纯常量算掉（<b>常量折叠</b>）→ "
           "<b>编译</b>把树翻译成一条<b>字节码纸带</b>（存变量 x、假则跳 37 这样的指令）→ "
           "<b>虚拟机</b>像放录音带一样一口气执行。〔V0.5〕起重复出现的单行语句缓存的是"
           "编译好的纸带——命中连编译都省，直接跑（第 2.5 节亲眼看看你的纸带）。"
           "停/跳过/返回写错位置，编译期就报错，不用等跑到那一行。")

    # ================= 1.3 =================
    h1(story, "1.3　算术：与数学一字不差〔V0.1〕")
    p(story, "明承认三种数：整数、小数、真假（1.6 节）。算术运算符中英文全角通用，"
             "数学里怎么写，这里就怎么写：")
    table3(story,
           ["写法", "含义", "示例与结果"],
           [["加 / + / ＋", "加法", "1加2 → 3"],
            ["减 / -", "减法（也是一元负号）", "5减3 → 2；-2^2 → -4"],
            ["乘 / *", "乘法", "6乘7 → 42"],
            ["除以 / /", "真除法：有小数就出小数", "7除以2 → 3.5"],
            ["整除 / //", "商向零取整", "7//2 → 3；-7//2 → -3"],
            ["模 / %", "余数，符号随被除数", "-8模3 → -2；8%-3 → 2"],
            ["乘方 / ^", "幂；右结合，优先级高于负号", "2^10 → 1024；2^3^2 → 512"],
            ["阶乘( )", "内建阶乘函数", "阶乘(6) → 720"],
            ["（ ）", "括号，最高优先级", "（1加2）乘4 → 12"]],
           [0.22, 0.36, 0.42])
    p(story, "优先级从低到高：或者 ＜ 且 ＜ 非 ＜ 比较 ＜ 加减 ＜ 乘除模整除 ＜ "
             "一元负号 ＜ 乘方 ＜ 括号。乘方<b>右结合</b>且优先级高于负号，这两条与数学"
             "约定完全一致：-2^2 是 -(2^2) 即 -4；2^3^2 是 2^(3^2) 即 512。"
             "记不清的时候，括号永远合法。")
    keybox(story, "关键概念：整除与模是自洽的计算机约定",
           "纯数学里除法不定义“取整方向”，数论还要求余数恒为非负。明选择整除向零取整、"
           "模的符号跟随被除数（-7//2 = -3，-8模3 = -2）——与 C/Java 一致，为了将来直接"
           "映射到硬件除法指令。它与数论约定不同，但同样自洽：恒等式 "
           "a = b×(a整除b) + (a模b) 永远成立，你可以代入 -8 与 3 验证。")
    p(story, "两处“报错比沉默好”的地方需要专门点名。<b>除零</b>：数学不许，Python 也报错，"
             "明跟 Python。整数<b>溢出</b>：64 位整数封顶约 ±9.2×10^18，"
             "阶乘(21) 会得到一条告诉你“20! 已是极限”的报错——而不是一个悄悄错的数。")
    warnbox(story, "注意：0.1+0.2 不等于 0.3",
            "输入 0.1+0.2 会得到 0.30000000000000004。这不是明的 bug——所有按 IEEE 754 "
            "标准存小数的语言（Python、C、Java）都如此：二进制浮点只能近似十进制小数。"
            "明选择诚实显示最短往返表示，而不是偷偷四舍五入成 0.3。需要精确比较时用"
            "差值小于一个极小数的方式（第 1.6 节的比较运算会用到这个思路）。")
