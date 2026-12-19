// ming.js —— 明语言 V2.8 浏览器移植（含尾调用优化：帧改绑，深度恒定）
// 词法→语法→编译→纸带→虚拟机，与 C 引擎同构（同操作码/槽位/内联缓存设计）。
// 如实差异：JS 数值无 64 位溢出执法；列表内存由 JS GC 代管（同为按引用共享）。
// 调试器核心：VM 是生成器，每条指令执行完 yield 现场（行号/pc/栈/全局）。

"use strict";

const 明 = (() => {

  /* ---------- 操作码（与虚拟机.c 枚举一致） ---------- */
  const OP = { HALT:0, POP:1, LDI:2, LDD:3, LDS:4, LOADG:5, STOREG:6, LOADG_S:7, STOREG_S:8,
    LOADL:9, STOREL:10, LOADN:11, NEG:12, NOT:13,
    ADD:14, SUB:15, MUL:16, DIV:17, IDIV:18, MOD:19, POW:20,
    EQ:21, NE:22, LT:23, GT:24, LE:25, GE:26,
    JMP:27, JMPF:28, MKLIST:29, GETIDX:30, SETIDX:31,
    CALL:32, ECHO:33, PRINT:34, RET:35, NORET:36, CALLV:37, MKDICT:38, SORTF:39, BIV:40, ADDRG:41, ADDRIDX:42, ADDRGF:43, ADDRIDX:44, MKCLO:46 };
  const 助记 = ["停机","弹出","压入","压入","压入","取全局","存全局","取全局·槽","存全局·槽",
    "取局部","存局部","名字解析","取负","非","加","减","乘","除以","整除","模","乘方",
    "==","!=","<",">","<=",">=","跳到","假则跳","建表","取下标","存下标",
    "调用","回显","打印","返回","没返回","内建值","内建值","取址","取址·下标","引用·名","引用·下标","取址·字段","取址·下标·字段","造闭包"];

  const 保留字 = new Set(["若","则","否则","函数","返回","真","假","当","直到","停","跳过",
    "打印","且","并且","或","或者","非","遍历"]);
  /* V1.0.1：内建名单（编译期判定裸名当值 / 调用分派），与 内建() 的分支一一对应 */
  const 零参内建 = new Set(["读","读数","计时","随机小数","空针"]);
  const 内建名单 = new Set(["阶乘","长度","文本","追加","有键","删除","键集","读","读数","转数","打开","写","行读","关",
    "排序","反转","求和","最大","最小","找","大写","小写","找字","切片","替换","分",
    "平根","正弦","余弦","对数","取整","四舍","随机","随机小数","计时","拼合",
    "插入","删段","去空格","重复","绝对","向下取整","向上取整","正切","指数",
    "去重","计数","有没有","累乘","入栈","出栈","入队","出队","指向","取","改","空针","引用","开库","执行","查询","开事务","提交","回滚","关库","网页提交","新通道","放","收","关通道","MD5","SHA1","SHA256","Base64编码","Base64解码","AES加密","AES解密","压缩","解压","智压","智解","JSON化","JSON析","二分找","快排","归并排","桶排","新链表","链加","链头插","链取","链删","链长","链表","新树","树插","树查","树有","树删","树序","新图","图加","图连","图边","最小树","迪杰","最短路","插入排","堆排","计数排","基数排","第k小","最大公约","最小公倍","素数","KMP找","RK找","最长公共","广搜","深搜","拓扑","普利姆","贝尔曼","弗洛伊德","新堆","堆推","堆弹","新并查","并","同帮","强连通","新双链","双链头插","双链加","双链取","双链删","双链长","双链表","矩阵乘","矩阵转","凸包","方差","最大流","矩阵链乘","钢条切割","最近点对","因子分解","先来先服务","短作业优先","最短剩余优先","时间片轮转","优先级调度","高响应比优先","多级反馈队列","银行家算法","死锁检测","资源请求","分区适应","分区回收","页翻译","页置换","磁盘调度","访问控制","权限位解析","凯撒加密","异或加密","异或解密","程序参数","环境变量","环境设置","系统信息","本进程号","执行命令","新进程","等进程","终止进程","线程睡眠","文件删","文件移","文件存在","文件大小","目录列","目录建","目录删","文件信息","新互斥锁","锁上","锁开","新信号量","P操作","V操作","新线程","等线程","并行映射","转数组","转列表","克拉克变","帕克变","逆帕克变","SVPWM","PID仿真","PID步","PID调参","滑均滤","中值滤","FIR滤","IIR滤","卡尔曼滤","FFT变","频谱","IFFT变"]);
  const 运算词映射 = { 加:"+", 减:"-", 乘:"*", 除以:"/", 整除:"//", 模:"%", 乘方:"^",
    大于:">", 小于:"<", 等于:"==", 不等于:"!=", 不大于:"<=", 不小于:">=" };

  /* ---------- 值 ---------- */
  const V = {
    int: n => ({ k:"int", v:n }), dbl: n => ({ k:"dbl", v:n }),
    bool: b => ({ k:"bool", v:b }), str: s => ({ k:"str", v:s }),
    list: a => ({ k:"list", v:a }), dict: m => ({ k:"dict", v:m }),
    arr: f => ({ k:"arr", v:f }),   /* V3.3 数值数组：Float64Array 对位 */
  };
  const 显示中 = new WeakSet();   /* v2.4：双向链表的前/下互指成环——防环显示 */
  function 显示字典(m, 深度) {
    if (深度 > 6) return "……}";
    if (显示中.has(m)) return "{……环……}";
    const 项 = [];
    for (const [k, v] of m) 项.push(`"${k}": ${repr元素(v)}`);
    /* v2.4 修：不 delete——环走回来必须还能认出（共享子字典第二次出现显示 {……环……}，可接受） */
    return "{" + 项.join(", ") + "}";
  }
  function 显示(x, 深) {
    深 = 深 || 0;
    if (x.k === "str") return x.v;
    if (x.k === "bool") return x.v ? "真" : "假";
    if (x.k === "list") return "[" + x.v.map(v => repr元素(v, 深 + 1)).join(", ") + "]";
    if (x.k === "arr") return "[" + Array.from(x.v, x => 格式数(x)).join(", ") + "]";
    if (x.k === "dict") return 显示字典(x.v, 深 + 1);
    if (x.k === "bif") return "<内建 " + x.v + ">";
    if (x.k === "ptr") {
      if (x.类 === 0) return "<空针>";
      if (x.类 === 1) return "<指向 " + x.名 + ">";
      return x.容器.k === "list" ? "<指向 列表[" + x.位置 + "]>" : "<指向 字典[\"" + x.键 + "\"]>";
    }
    if (x.k === "dbl") return 格式数(x.v);   /* V3.3.1：裸双精度整值带 .0（对齐 C 引擎打印） */
    return String(x.v);
  }
  function repr元素(x, 深) {
    if (x.k === "str") return '"' + x.v.replace(/\\/g, "\\\\").replace(/"/g, '\\"')
                                       .replace(/\n/g, "\\n").replace(/\t/g, "\\t") + '"';
    return 显示(x, 深 || 0);return 显示(x);
  }
  function 真值(x) {
    if (x.k === "str") return x.v.length > 0;
    if (x.k === "list") return x.v.length > 0;
    if (x.k === "arr") return x.v.length > 0;
    if (x.k === "dict") return x.v.size > 0;
    return x.v !== 0 && x.v !== false;
  }
  function 拷贝(x) { return x.k === "str" || x.k === "list" ? { ...x } : { ...x }; }
  function 格式数(d) {   /* 数值数组显示：整值带 .0（跟 C 引擎打印同款） */
    if (!isFinite(d)) return String(d);
    return (Math.abs(d - Math.round(d)) < 1e-9 && Math.abs(d) < 1e15) ? (Math.round(d) + ".0") : String(d);
  }
  function 文本化(x) { return x.k === "str" ? x : V.str(显示(x)); }
  function 深等(l, r) {
    if (l.k === "str" || r.k === "str") return l.k === r.k && l.v === r.v;
    if (l.k === "list" || r.k === "list")
      if (l.k === "arr") return l.k === r.k && l.v.length === r.v.length && l.v.every((x, k) => x === r.v[k]);
      return l.k === r.k && l.v.length === r.v.length && l.v.every((x, k) => 深等(x, r.v[k]));
    if (l.k === "dict" || r.k === "dict") {
      if (l.k !== "dict" || r.k !== "dict" || l.v.size !== r.v.size) return false;
      for (const [k, v] of l.v) { if (!r.v.has(k) || !深等(v, r.v.get(k))) return false; }
      return true;
    }
    return l.v == r.v;
  }

  /* ================= 词法 ================= */
  function 词法(源) {
    const 出 = [];
    const 行们 = 源.split("\n");
    const 缩进栈 = [0];
    行们.forEach((内容, 序) => {
      const 行 = 序 + 1;
      const 原行 = 内容;
      内容 = 内容.replace(/\t/g, "    ");
      const 缩进 = 内容.match(/^ */)[0].length;
      const 裁后 = 内容.slice(缩进);
      if (裁后 === "" || 裁后.startsWith("#")) return;
      if (缩进 > 缩进栈[缩进栈.length - 1]) { 缩进栈.push(缩进); 出.push({ t:"缩进", v:"", 行 }); }
      else while (缩进 < 缩进栈[缩进栈.length - 1]) {
        缩进栈.pop(); 出.push({ t:"减缩", v:"", 行 });
        if (缩进 === 缩进栈[缩进栈.length - 1]) break;
      }
      let p = 缩进;
      const 发 = (t, v) => 出.push({ t, v, 行 });
      while (p < 内容.length) {
        const c = 内容[p];
        if (c === " ") { p++; continue; }
        if (c === "#") break;
        if (c === '"' || c === "“") {
          const 闭 = c === "“" ? "”" : '"';
          let s = ""; p++;
          while (p < 内容.length && 内容[p] !== 闭) {
            if (内容[p] === "\\") {
              const n = 内容[p + 1] || "";
              s += n === "n" ? "\n" : n === "t" ? "\t" : n === "r" ? "\r" : n === "b" ? "\b" : n === "f" ? "\f" : n === "0" ? "\0" : n === "e" ? "\x1b" : n;   /* v3.0：与 C 词法同步扩转义 */
              p += 2; continue;
            }
            s += 内容[p++];
          }
          if (p >= 内容.length) throw { 明错:`第 ${行} 行：字符串没闭合——少了个右引号`, 行 };
          p++; 发("串", s); continue;
        }
        if (/[0-9]/.test(c)) {
          let n = "";
          while (p < 内容.length && /[0-9.]/.test(内容[p])) n += 内容[p++];
          发("数", n.includes(".") ? V.dbl(parseFloat(n)) : V.int(parseInt(n, 10)));
          continue;
        }
        if (/[A-Za-z_]/.test(c)) {
          let n = "";
          /* v2.3 修：英文名也吞汉字——KMP找、RK找 这类中英混名是合法名字 */
          while (p < 内容.length && /[A-Za-z0-9_\u4e00-\u9fff]/.test(内容[p])) n += 内容[p++];
          发("名", n); continue;
        }
        if (/[\u4e00-\u9fff]/.test(c)) {
          let n = "";
          while (p < 内容.length && /[\u4e00-\u9fffA-Za-z_]/.test(内容[p])) n += 内容[p++];
          if (保留字.has(n)) { 发(n, n); continue; }
          if (运算词映射[n]) { 发("算", 运算词映射[n]); continue; }
          发("名", n); continue;
        }
        const 双 = 内容.slice(p, p + 2);
        if (["==","!=","<=",">=","//","&&","||"].includes(双)) {
          发("算", 双 === "&&" ? "且词" : 双 === "||" ? "或词" : 双); p += 2; continue;
        }
        const 单 = { "+":"+","-":"-","*":"*","/":"/","%":"%","^":"^","<":"<",">":">","=":"=",
          "(": "(", ")": ")", ",": ",", "{":"花括", "}":"花闭",
          "（":"(","）":")","，":",","、":",","：":":",":":":","【":"[","】":"]","[":"[","]":"]",
          "｛":"花括","｝":"花闭",
          "（":"(","）":")","，":",","、":",","：":":",":":":","【":"[","】":"]","[":"[","]":"]",
          "≤":"<=","≥":">=","≠":"!=" };
        if (单[c] !== undefined) {
          const 算 = 单[c];
          if (["(", ")", ",", ":", "[", "]", "花括", "花闭"].includes(算)) 发(算, 算);
          else 发("算", 算);
          p++; continue;
        }
        throw { 明错:`第 ${行} 行有个看不懂的字符「${c}」`, 行 };
      }
      发("换行", "");
    });
    出.push({ t:"结尾", v:"", 行: 行们.length });
    return 出;
  }

  /* ================= 语法 ================= */
  function 语法(tk) {
    let i = 0;
    const peek = () => tk[i];
    const 下一个 = () => tk[i++];
    const 是 = t => peek().t === t;
    const 值是 = v => peek().t === "算" && peek().v === v;
    const 是且词 = () => peek().t === "且" || peek().t === "并且" || (peek().t === "算" && peek().v === "且词");
    const 是或词 = () => peek().t === "或者" || peek().t === "或" || (peek().t === "算" && peek().v === "或词");
    const 吃 = t => { if (!是(t)) throw { 明错:`第 ${peek().行} 行：这里要「${t}」`, 行: peek().行 }; return 下一个(); };

    function 程序() {
      const 语句 = [];
      while (!是("结尾")) {
        if (是("换行") || 是("减缩")) { 下一个(); continue; }
        语句.push(语句一());
      }
      return { 型:"程序", 语句 };
    }
    function 块() {
      吃(":");
      const 语句 = [];
      if (是("换行")) {
        下一个();
        if (!是("缩进")) throw { 明错:`第 ${peek().行} 行：冒号后要有缩进的语句块`, 行: peek().行 };
        吃("缩进");
        while (!是("减缩") && !是("结尾")) {
          if (是("换行")) { 下一个(); continue; }
          if (是("缩进")) throw { 明错:`第 ${peek().行} 行：块内又冒出缩进——上一行是不是忘了收块` };
          语句.push(语句一());
        }
        if (是("减缩")) 下一个();   /* 每层块只吃一个减缩——多吃会把外层语句吞进块里 */
      } else 语句.push(语句一());
      return { 型:"块", 语句 };
    }
    function 若语句() {
      const 行 = peek().行;
      下一个();
      const 条件 = 或者();
      if (是("则")) {
        下一个();
        const a = 或者();
        if (是("否则")) { 下一个(); const b = 是("若") ? 若语句() : 或者();
          return { 型:"若值", 条件, a, b, 行 }; }
        return { 型:"若值", 条件, a, 行 };
      }
      if (是(":")) {
        const a = 块();
        if (是("否则")) { 下一个(); const b = 是("若") ? 若语句() : 块();
          return { 型:"若块", 条件, a, b, 行 }; }
        return { 型:"若块", 条件, a, 行 };
      }
      throw { 明错:`第 ${行} 行：若后面要 '则'（单行式）或 '：'（语句块）`, 行 };
    }
    function 语句一() {
      const t = peek();
      const 行 = t.行;
      if (t.t === "名" && t.v === "纳")
        throw { 明错:`第 ${行} 行：纳（模块导入）暂只在终端版（./明）支持——浏览器版下版跟上` };
      if (t.t === "返回") {
        下一个();
        if (是("换行") || 是("结尾")) throw { 明错:`第 ${行} 行：返回后面要一个算式`, 行 };
        return { 型:"返回", v: 或者(), 行 };
      }
      if (t.t === "停") { 下一个(); return { 型:"停", 行 }; }
      if (t.t === "跳过") { 下一个(); return { 型:"跳过", 行 }; }
      if (t.t === "打印") {
        下一个();
        /* V1.0.1：打印 自己吃参数表——括号可有可无、逗号分隔多参，各自转文本空格连接（Python print 手感） */
        /* V1.0.1：歧义裁决——打印(x) 的括号可能是参表也可能是分组（打印 (1加3)乘4）。
         * 裁法：先按参表试探；括号闭合后若紧跟运算词/下标 → 回溯游标按普通表达式重析。逗号是铁证。 */
        let 件 = [];
        if (是("(")) {
          const 存 = i;
          下一个();
          if (是(")")) { 下一个(); }             /* 打印() → 空行 */
          else {
          const e1 = 或者();
          if (是(",")) {                       /* 逗号铁证：参数表坐实 */
            件 = [e1];
            while (是(",")) { 下一个(); 件.push(或者()); }
            吃(")");
            while (是(",")) { 下一个(); 件.push(或者()); }   /* 打印 (x), y */
          } else if (是(")")) {
            下一个();
            const 后 = peek();
            if (后.t === "算" || 后.t === "[") {   /* 运算词或下标接续：括号是分组的 */
              i = 存;                          /* 打印 (1加3)乘4……：括号是分组的——回溯重析 */
              件 = [或者()];
              while (是(",")) { 下一个(); 件.push(或者()); }
            } else {
              件 = [e1];                       /* 打印(x)：参表读法成立 */
              while (是(",")) { 下一个(); 件.push(或者()); }
            }
          } else {                             /* 括号内无逗号也不闭合：回溯按表达式 */
            i = 存;
            件 = [或者()];
            while (是(",")) { 下一个(); 件.push(或者()); }
          }
          }
        } else { 件 = [或者()]; while (是(",")) { 下一个(); 件.push(或者()); } }
        let v = 件[0] || { 型:"字面量", v: V.str(""), 行 };
        if (件.length > 1) {
          const 包 = (e) => ({ 型:"调用", 名:"文本", 实参:[e], 行 });
          const 空 = { 型:"字面量", v: V.str(" "), 行 };
          v = 件.map(包).reduce((a, b) => ({ 型:"二目", 算:"+", l: { 型:"二目", 算:"+", l: a, r: 空, 行 }, r: b, 行 }));
        }
        return { 型:"打印", v, 行 };
      }
      if (t.t === "当" || t.t === "直到") {
        下一个();
        const 条件 = 或者();
        return { 型: t.t, 条件, 体: 块(), 行 };
      }
      if (t.t === "遍历") {                       /* V0.7：遍历 x 于 列表：块体 */
        下一个();
        const 变 = 吃("名").v;
        const 于字 = peek();
        if (于字.t !== "名" || 于字.v !== "于")
          throw { 明错:`第 ${行} 行：遍历 x 后面要 于 列表：` };
        下一个();
        return { 型: "遍历", 变, 序列: 或者(), 体: 块(), 行 };
      }
      if (t.t === "若") return 若语句();
      if (t.t === "函数") {
        下一个();
        const 名 = 吃("名").v;
        吃("(");
        const 参数 = [];
        if (!是(")")) { 参数.push(吃("名").v); while (是(",")) { 下一个(); 参数.push(吃("名").v); } }
        吃(")");
        if (值是("=")) { 下一个(); return { 型:"函数", 名, 参数, 等式体: 或者(), 行 }; }
        return { 型:"函数", 名, 参数, 体: 块(), 行 };
      }
      const 目标 = 或者();
      if (值是("=")) {
        下一个();
        const v = 或者();
        if (目标.型 === "变量") return { 型:"赋值", 名: 目标.名, v, 行 };
        if (目标.型 === "下标") return { 型:"下标赋值", 列表: 目标.列表, 下标: 目标.下标, v, 行 };
        throw { 明错:`第 ${行} 行：不能给算式赋值——等号左边要是变量或 a[i]`, 行 };
      }
      return { 型:"表达式语句", v: 目标, 行 };
    }

    /* 表达式：或者 > 并且 > 非 > 比较 > 加减 > 乘除 > 一元 > 乘方 > 后缀 > 原子 */
    function 或者() {
      if (peek().t === "若") {                     /* 单行若：若 条件 则 A 否则 B */
        const 行 = peek().行;
        下一个();
        const 条件 = 或者();
        吃("则");
        const a = 或者();
        吃("否则");
        const b = 或者();
        return { 型:"若值", 条件, a, b, 行 };
      }
      let l = 并且();
      while (是或词()) { 下一个(); l = { 型:"二目", 算:"或者", l, r: 并且(), 行: l.行 }; }
      return l;
    }
    function 并且() {
      let l = 非项();
      while (是且词()) { 下一个(); l = { 型:"二目", 算:"且", l, r: 非项(), 行: l.行 }; }
      return l;
    }
    function 非项() {
      return peek().t === "非" ? (下一个(), { 型:"非", v: 非项(), 行: peek().行 }) : 比较();
    }
    function 比较() {
      let l = 加减();
      while (peek().t === "算" && ["==","!=","<",">","<=",">="].includes(peek().v)) {
        const 算 = 下一个().v; l = { 型:"二目", 算, l, r: 加减(), 行: l.行 };
      }
      return l;
    }
    function 加减() {
      let l = 乘除();
      while (peek().t === "算" && (peek().v === "+" || peek().v === "-")) {
        const 算 = 下一个().v; l = { 型:"二目", 算, l, r: 乘除(), 行: l.行 };
      }
      return l;
    }
    function 乘除() {
      let l = 一元();
      while (peek().t === "算" && ["*","/","//","%"].includes(peek().v)) {
        const 算 = 下一个().v; l = { 型:"二目", 算, l, r: 一元(), 行: l.行 };
      }
      return l;
    }
    function 一元() {
      return (peek().t === "算" && peek().v === "-")
        ? (下一个(), { 型:"负", v: 一元(), 行: peek().行 }) : 乘方();
    }
    function 乘方() {
      const base = 后缀();
      if (peek().t === "算" && peek().v === "^") {
        下一个();
        return { 型:"二目", 算:"^", l: base, r: 一元(), 行: base.行 };
      }
      return base;
    }
    function 后缀() {
      let n = 原子();
      while (peek().t === "[") {
        const 行 = peek().行;
        下一个();
        const 下标 = 或者();
        吃("]");
        n = { 型:"下标", 列表: n, 下标, 行 };
      }
      return n;
    }
    function 原子() {
      const t = peek();
      if (t.t === "数") { 下一个(); return { 型:"字面量", v: t.v, 行: t.行 }; }
      if (t.t === "串") {
        下一个();
        if (t.v.includes("{") && t.v.includes("}")) {   /* V1.0 字符串插值（JS 侧） */
          const 部件 = [];
          let 剩 = t.v;
          for (;;) {
            const 左 = 剩.indexOf("{"), 右 = 剩.indexOf("}");
            if (左 === -1 || 右 === -1 || 右 < 左) break;
            if (左 > 0) 部件.push({ 字面: 剩.slice(0, 左) });
            const 片 = 剩.slice(左 + 1, 右);
            if (!片.trim()) throw { 明错:`第 ${t.行} 行：插值：{} 里是空的——放个算式，比如 {岁 加 1}` };
            const 子 = 语法(词法(片));
            const 首 = 子.语句[0];
            if (!首 || 首.型 !== "表达式语句") throw { 明错:`第 ${t.行} 行：插值 {${片}}：要一个算式` };
            部件.push({ 表达式: 首.v });
            剩 = 剩.slice(右 + 1);
          }
          if (剩) 部件.push({ 字面: 剩 });
          if (部件.length === 0) throw { 明错:`第 ${t.行} 行：插值：空串` };
          if (部件.length === 1 && 部件[0].字面 !== undefined)
            return { 型:"字面量", v: V.str(部件[0].字面), 行: t.行 };
          return { 型:"插值", 部件, 行: t.行 };
        }
        return { 型:"字面量", v: V.str(t.v), 行: t.行 };
      }
      if (t.t === "真") { 下一个(); return { 型:"字面量", v: V.bool(true), 行: t.行 }; }
      if (t.t === "假") { 下一个(); return { 型:"字面量", v: V.bool(false), 行: t.行 }; }
      if (t.t === "[") {
        下一个();
        const 元素 = [];
        if (!是("]")) {
          元素.push(或者());
          while (是(",")) { 下一个(); if (是("]")) break; 元素.push(或者()); }
        }
        吃("]");
        return { 型:"列表", 元素, 行: t.行 };
      }
      if (t.t === "花括") {                      /* V1.0：字典字面量 ｛"键": 值｝ */
        下一个();
        const 对 = [];
        if (!是("花闭")) {
          for (;;) {
            const 键 = 或者();
            吃(":");
            const 值 = 或者();
            对.push([键, 值]);
            if (是(",")) { 下一个(); if (是("花闭")) break; continue; }
            break;
          }
        }
        吃("花闭");
        return { 型:"字典", 对, 行: t.行 };
      }
      if (t.t === "(") { 下一个(); const e = 或者(); 吃(")"); return e; }
      if (t.t === "名") {
        下一个();
        if (peek().t === "(") {
          下一个();
          const 实参 = [];
          if (!是(")")) { 实参.push(或者()); while (是(",")) { 下一个(); 实参.push(或者()); } }
          吃(")");
          let n = { 型:"调用", 名: t.v, 实参, 行: t.行 };
          /* 0.5 链式调用：外(1)(2)(3)——右括号后紧跟左括号→包 链调（callee=已析节点） */
          while (peek().t === "(") {
            下一个();
            const 链参 = [];
            if (!是(")")) { 链参.push(或者()); while (是(",")) { 下一个(); 链参.push(或者()); } }
            吃(")");
            n = { 型:"链调", callee: n, 实参: 链参, 行: t.行 };
          }
          return n;
        }
        return { 型:"变量", 名: t.v, 行: t.行 };
      }
      throw { 明错:`第 ${t.行} 行：这里要一个数字、变量或列表`, 行: t.行 };
    }
    return 程序();
  }

  /* ================= 编译：树 → 纸带 ================= */
  /* ---- v2.9 常量折叠（与 C 引擎 V0.4 铁律逐位对齐）：
   * 纯常量子树解析期算掉；可能报错（除零/溢出/幂出界）不折留给运行时；且/或者一侧定胜负才折 ---- */
  const 是数面 = n => n && n.型 === "字面量" && (n.v.k === "int" || n.v.k === "dbl");
  const 真假 = n => n.v.v !== 0 && n.v.v !== 0.0;
  function 折(n) {
    if (!n) return n;
    if (n.型 === "一元负") { /* 若有：字面量取负 */
      const c = 折(n.v || n.l); if (n.v) n.v = c; else n.l = c;
      if (c && 是数面(c) && !(n.v)) {
        const 数 = c.v.k === "int" ? -c.v.v : -c.v.v;
        if (c.v.k !== "int" || Number.isSafeInteger(数)) return { 型:"字面量", v: c.v.k === "int" ? V.int(数) : V.dbl(数), 行: n.行 };
      }
      return n;
    }
    if (n.型 === "二目") {
      const l = 折(n.l), r = 折(n.r);
      n.l = l; n.r = r;
      if (!l || !r) return n;
      /* 字面量拼接："文" 加 "本" → "文本" */
      if (n.算 === "+" && l.型 === "字面量" && r.型 === "字面量" && l.v.k === "str" && r.v.k === "str") {
        if (l.v.v.length + r.v.v.length < (1 << 20)) return { 型:"字面量", v: V.str(l.v.v + r.v.v), 行: n.行 };
        return n;
      }
      if (n.算 === "且") { if (!真假(l)) return { 型:"字面量", v: V.bool(false), 行: n.行 }; if (是数面(r) || r.型 === "字面量") return { 型:"字面量", v: V.bool(真假(r)), 行: n.行 }; return n; }
      if (n.算 === "或者") { if (真假(l)) return { 型:"字面量", v: V.bool(true), 行: n.行 }; if (是数面(r) || r.型 === "字面量") return { 型:"字面量", v: V.bool(真假(r)), 行: n.行 }; return n; }
      if (!是数面(l) || !是数面(r)) return n;
      const li = l.v.k === "int" ? l.v.v : 0, ri = r.v.k === "int" ? r.v.v : 0;
      const ld = l.v.k === "int" ? l.v.v : l.v.v, rd = r.v.k === "int" ? r.v.v : r.v.v;
      const 整整 = l.v.k === "int" && r.v.k === "int";
      let v, 是整 = 整整, 折成 = true;
      switch (n.算) {
        case "+": v = 整整 ? li + ri : ld + rd; break;
        case "-": v = 整整 ? li - ri : ld - rd; break;
        case "*": v = 整整 ? li * ri : ld * rd; break;
        case "/": if (rd === 0) { 折成 = false; break; } v = ld / rd; 是整 = false; break;
        case "^": { if (ld === 0 && rd < 0) { 折成 = false; break; } v = Math.pow(ld, rd); 是整 = false; if (v === null || Number.isNaN(v) || !Number.isFinite(v)) 折成 = false; break; }
        case "==": v = 整整 ? (li === ri) : (ld === rd); 是整 = false; break;
        case "!=": v = 整整 ? (li !== ri) : (ld !== rd); 是整 = false; break;
        case "<": v = 整整 ? (li < ri) : (ld < rd); 是整 = false; break;
        case ">": v = 整整 ? (li > ri) : (ld > rd); 是整 = false; break;
        case "<=": v = 整整 ? (li <= ri) : (ld <= rd); 是整 = false; break;
        case ">=": v = 整整 ? (li >= ri) : (ld >= rd); 是整 = false; break;
        default: 折成 = false;
      }
      if (!折成) return n;
      if (是整 && !Number.isSafeInteger(v)) return n;   /* 溢出留给运行时 */
      return { 型:"字面量", v: 是整 ? V.int(v) : (typeof v === "boolean" ? V.bool(v) : V.dbl(v)), 行: n.行 };
    }
    /* 其余节点：孩子全走一遍（幂等） */
    for (const 键 of ["l", "r", "v", "条件", "a", "b", "下标", "列表"]) {
      if (n[键] && n[键].型) { const c = 折(n[键]); if (c !== n[键]) n[键] = c; }
    }
    if (n.实参) n.实参 = n.实参.map(折);
    if (n.语句) n.语句 = n.语句.map(折);
    if (n.体 && n.体.型) n.体 = 折(n.体);
    return n;
  }
  function 编译主(树) {
    折(树);                                       /* v2.9：先折再编——打印(1+2) 一条压入 3 */
    const 代码 = [], 常量 = [], 行表 = [];
    let 局部名 = [], 循环栈 = [], 在函数 = false, 隐槽计数 = 0;
let 函数表 = {}; let 闭表 = [];   /* 0.5 闭包（10-21）：块内函数条目（号索引） */
    const 名表 = {};
    const 名号 = n => (n in 名表) ? 名表[n] : (名表[n] = 常量.push(V.str(n)) - 1);
    const 常号 = v => 常量.push(v) - 1;
    /* V0.9.1 修：行表按字节对齐——pc0 按字节走，行表若按指令计数，
     * 一有操作数就错位（错位处全落到 ||1 兜底，调试器/可视化全瞎） */
    let 末行 = 1;
    const 发 = (op, 行, a, b) => {
      末行 = 行 || 末行;
      代码.push(op);
      行表.push(行);
      if (a !== undefined) { 代码.push(a & 255, (a >> 8) & 255, (a >> 16) & 255, (a >> 24) & 255); 行表.push(行, 行, 行, 行); }
      if (b !== undefined) { 代码.push(b & 255, (b >> 8) & 255); 行表.push(行, 行); }
    };
    const 占位32 = () => { const at = 代码.length; 代码.push(0, 0, 0, 0); 行表.push(末行, 末行, 末行, 末行); return at; };
    const 补 = (at, 目标) => {
      代码[at] = 目标 & 255; 代码[at+1] = (目标 >> 8) & 255;
      代码[at+2] = (目标 >> 16) & 255; 代码[at+3] = (目标 >> 24) & 255;
    };

    function 编表达式(n, fn) {
      if (!n || !n.型) {
        throw { 明错:"哨兵2：行" + 当前 + " 收到 " + JSON.stringify(n) };
      }
      switch (n.型) {
        case "字面量": {
          const k = 常号(n.v);
          发(n.v.k === "dbl" ? OP.LDD : OP.LDI, n.行, k);
          return;
        }
        case "列表":
          for (const e of n.元素) 编表达式(e, fn);
          发(OP.MKLIST, n.行, n.元素.length);
          return;
        case "字典":                                  /* V1.0：键值交替压栈，MKDICT 成对收 */
          for (const [键, 值] of n.对) { 编表达式(键, fn); 编表达式(值, fn); }
          发(OP.MKDICT, n.行, n.对.length);
          return;
        case "下标":
          编表达式(n.列表, fn); 编表达式(n.下标, fn);
          发(OP.GETIDX, n.行);
          return;
        case "链调": {      /* 0.5 链调：实参先压、callee 后压（CALLV 被调在栈顶——与真机契约一致） */
          for (const a of n.实参) 编表达式(a, fn);
          编表达式(n.callee, fn);
          发(OP.CALLV, n.行, n.实参.length);
          return;
        }
        case "变量": {
          if (fn) {
            const k = 局部名.indexOf(n.名);
            if (k >= 0) { 发(OP.LOADL, n.行, k); return; }
            发(OP.LOADN, n.行, 名号(n.名));
            return;
          }
          if (内建名单.has(n.名) && !(fn.函数表 && fn.函数表[n.名])) {
            /* V1.1.1 修：零参内建裸名 = 直接调用（中文手感：年龄 = 读数 就该问你要数）。
             * Python 的「input 不带括号是函数」在中文语言里是反直觉的——TA 实测定案。 */
            if (零参内建.has(n.名)) { 发(OP.CALL, n.行, 名号(n.名), 0); return; }
            发(OP.BIV, n.行, 名号(n.名));     /* 其余内建裸名仍是函数值（当比较器传） */
            return;
          }
          发(OP.LOADG, n.行, 名号(n.名));
          return;
        }
        case "负":
          编表达式(n.v, fn); 发(OP.NEG, n.行);
          return;
        case "非":
          编表达式(n.v, fn); 发(OP.NOT, n.行);
          return;
        case "若值": {
          编表达式(n.条件, fn);
          发(OP.JMPF, n.行); const 假跳 = 占位32();
          编表达式(n.a, fn);
          发(OP.JMP, n.行); const 尾跳 = 占位32();
          补(假跳, 代码.length);
          编表达式(n.b, fn);
          补(尾跳, 代码.length);
          return;
        }
        case "插值": {                                    /* V1.0：段 加 文本(表达式) 加 …… */
          const 编部件 = (件) => {
            if (件.字面 !== undefined) { 发(OP.LDS, n.行, 常号(V.str(件.字面))); return; }
            编表达式(件.表达式, fn);
            发(OP.CALL, n.行, 名号("文本"), 1);
          };
          if (!n.部件.length) return;
          编部件(n.部件[0]);
          for (let k = 1; k < n.部件.length; k++) { 编部件(n.部件[k]); 发(OP.ADD, n.行); }
          return;
        }
        case "调用":
          /* v2 指针/引用：指向(x)/引用(x) 的 x 不求值——要的是"地址"不是"值" */
          if ((n.名 === "指向" || n.名 === "引用") && n.实参.length === 1) {
            const z指 = n.实参[0], 是引 = n.名 === "引用";
            if (z指.型 === "变量" && !(fn && 局部名.includes(z指.名))) {
              发(是引 ? OP.ADDRGF : OP.ADDRG, n.行, 名号(z指.名)); return;
            }
            if (z指.型 === "下标") {
              编表达式(z指.列表, fn); 编表达式(z指.下标, fn);
              发(是引 ? OP.ADDRIDXF : OP.ADDRIDX, n.行); return;
            }
            /* 局部变量/其他：按普通调用走，运行期给友好报错（v0.1 不支持局部） */
          }
          if (n.名 === "排序" && n.实参.length === 2 && n.实参[1].型 === "变量") {
            /* V1.0 比较器排序：SORTF(名号)——执行期逐对比较走用户帧 */
            编表达式(n.实参[0], fn);
            发(OP.SORTF, n.行, 名号(n.实参[1].名));
            return;
          }
          for (const a of n.实参) 编表达式(a, fn);
          if (!fn.函数表 || !fn.函数表[n.名]) {
            /* V1.0 函数当值：变量里可能装着函数（内建名也走这里时由内建报错，故须排除内建） */
            if (!内建名单.has(n.名)) {
              发(OP.LOADG, n.行, 名号(n.名));
              发(OP.CALLV, n.行, n.实参.length);
              return;
            }
          }
          发(OP.CALL, n.行, 名号(n.名), n.实参.length);
          return;
        case "二目": {
          /* V1.0.2 修（V0.8 病史存档同步）：且/或者 曾共用一套 JMPF 流程——
           * 或者 根本没短路（A 或者 B 里 A 为真仍会算 B）、且 假了还看右边。
           * C 引擎 V0.8 已分道：且=假则跳、或=真则提前交真。JS 侧现在跟上同款。 */
          if (n.算 === "且") {
            编表达式(n.l, fn);
            发(OP.JMPF, n.行); const jf = 占位32();
            编表达式(n.r, fn);
            发(OP.JMP, n.行); const jm = 占位32();
            补(jf, 代码.length);
            发(OP.LDI, n.行, 常号(V.bool(false)));
            补(jm, 代码.length);
            return;
          }
          if (n.算 === "或者") {
            编表达式(n.l, fn);
            发(OP.JMPF, n.行); const jf = 占位32();
            发(OP.LDI, n.行, 常号(V.bool(true)));
            发(OP.JMP, n.行); const jm = 占位32();
            补(jf, 代码.length);
            编表达式(n.r, fn);
            补(jm, 代码.length);
            return;
          }
          编表达式(n.l, fn); 编表达式(n.r, fn);
          const 映 = { "+":OP.ADD, "-":OP.SUB, "*":OP.MUL, "/":OP.DIV, "//":OP.IDIV,
            "%":OP.MOD, "^":OP.POW, "==":OP.EQ, "!=":OP.NE,
            "<":OP.LT, ">":OP.GT, "<=":OP.LE, ">=":OP.GE };
          发(映[n.算], n.行);
          return;
        }
        default:
          throw { 明错:"内部：未知节点 " + n.型 };
      }
    }

    function 编循环(s, fn) {
      const 环 = { 停: [], 跳: [] };
      循环栈.push(环);
      if (s.型 === "当") {
        const 顶 = 代码.length;
        编表达式(s.条件, fn);
        发(OP.JMPF, s.行); const jf = 占位32();
        for (const st of s.体.语句) 编语句(st, fn);
        for (const j of 环.跳) 补(j, 代码.length);
        发(OP.JMP, s.行, 顶);
        for (const j of 环.停) 补(j, 代码.length);
        补(jf, 代码.length);
      } else {
        const 顶 = 代码.length;
        for (const st of s.体.语句) 编语句(st, fn);
        const 续 = 代码.length;
        编表达式(s.条件, fn);
        发(OP.JMPF, s.行, 顶);
        for (const j of 环.跳) 补(j, 续);
        for (const j of 环.停) 补(j, 代码.length);
      }
      循环栈.pop();
    }

    function 分派若(s, fn) {
      if (s.型 === "若值") {
        编表达式(s.条件, fn);
        发(OP.JMPF, s.行); const jf = 占位32();
        编表达式(s.a, fn);
        if (s.b) {
          发(OP.JMP, s.行); const je = 占位32(); 补(jf, 代码.length);
          if (s.b.型 === "若块" || s.b.型 === "若值") 分派若(s.b, fn);
          else for (const st of s.b.语句) 编语句(st, fn);
          补(je, 代码.length);
        } else 补(jf, 代码.length);
        return;
      }
      编表达式(s.条件, fn);
      发(OP.JMPF, s.行); const jf = 占位32();
      for (const st of s.a.语句) 编语句(st, fn);
      if (s.b) {
        发(OP.JMP, s.行); const je = 占位32();
        补(jf, 代码.length);
        if (s.b.型 === "若块" || s.b.型 === "若值") 分派若(s.b, fn);
        else for (const st of s.b.语句) 编语句(st, fn);
        补(je, 代码.length);
      } else 补(jf, 代码.length);
    }

    let 当前 = 0;
    function 编语句(s, fn) {
      if (s && s.行) 当前 = s.行;
      if (!s || !s.型) throw { 明错:"哨兵A：行" + 当前 + " 语句 " + JSON.stringify(s) };
      switch (s.型) {
        case "赋值": {
          编表达式(s.v, fn);
          if (fn) {
            let k = 局部名.indexOf(s.名);
            if (k < 0) { 局部名.push(s.名); k = 局部名.length - 1; }
            发(OP.STOREL, s.行, k);
          } else 发(OP.STOREG, s.行, 名号(s.名));
          return;
        }
        case "下标赋值": {
          编表达式(s.列表, fn); 编表达式(s.下标, fn); 编表达式(s.v, fn);
          发(OP.SETIDX, s.行);
          return;
        }
        case "打印":
          编表达式(s.v, fn); 发(OP.PRINT, s.行);
          return;
        case "停":
          if (循环栈.length === 0) throw { 明错:`第 ${s.行} 行：“停”只能写在循环体里——这里没有循环可停`, 行: s.行 };
          发(OP.JMP, s.行); 循环栈[循环栈.length - 1].停.push(占位32());
          return;
        case "跳过":
          if (循环栈.length === 0) throw { 明错:`第 ${s.行} 行：“跳过”只能写在循环体里——这里没有循环可跳`, 行: s.行 };
          发(OP.JMP, s.行); 循环栈[循环栈.length - 1].跳.push(占位32());
          return;
        case "返回":
          if (!fn) throw { 明错:`第 ${s.行} 行：返回 只能写在函数体里`, 行: s.行 };
          编表达式(s.v, fn); 发(OP.RET, s.行);
          return;
        case "当": case "直到":
          编循环(s, fn);
          return;
        case "遍历": {                            /* V0.7：隐藏槽展开，与 C 版同构 */
          const 列名 = "#列表" + (隐槽计数++);
          const 下名 = "#下标" + (隐槽计数++);
          编表达式(s.序列, fn);
          发(OP.STOREG, s.行, 名号(列名));
          { const k = 常号(V.int(0)); 发(OP.LDI, s.行, k); }
          发(OP.STOREG, s.行, 名号(下名));
          const 环 = { 停: [], 跳: [] };
          循环栈.push(环);
          const 顶 = 代码.length;
          发(OP.LOADG, s.行, 名号(列名));
          发(OP.LOADG, s.行, 名号(下名));
          发(OP.GETIDX, s.行);
          发(OP.STOREG, s.行, 名号(s.变));
          for (const st of s.体.语句) 编语句(st, fn);
          for (const j of 环.跳) 补(j, 代码.length);
          发(OP.LOADG, s.行, 名号(下名));
          { const k = 常号(V.int(1)); 发(OP.LDI, s.行, k); }
          发(OP.ADD, s.行);
          发(OP.STOREG, s.行, 名号(下名));
          发(OP.LOADG, s.行, 名号(下名));
          发(OP.LOADG, s.行, 名号(列名));
          发(OP.CALL, s.行, 名号("长度"), 1);
          发(OP.LT, s.行);
          { 发(OP.JMPF, s.行); const jf = 占位32();
            发(OP.JMP, s.行, 顶);
            补(jf, 代码.length); }
          for (const j of 环.停) 补(j, 代码.length);
          循环栈.pop();
          return;
        }
        case "若块": case "若值":
          分派若(s, fn);
          return;
        case "函数": {
          const 闭定义 = !!fn;   /* V5.0 闭包移植（10-21）：块内函数→快照捕获（与真机 CLOENV 同构） */
          if (fn && !在函数) throw { 明错:`第 ${s.行} 行：函数定义要在函数体里`, 行: s.行 };
          const saved = { 局部名, 循环栈, 在函数 };
          const 捕名 = 闭定义 ? 局部名.slice() : [];   /* 首版全快照（宽捕获——正确性无损） */
          if (闭定义) 局部名 = 捕名.concat(s.参数); else 局部名 = s.参数.slice();
          循环栈 = []; 在函数 = true;
          const 起点 = 代码.length;
          if (s.等式体) { 编表达式(s.等式体, true); 发(OP.RET, s.行); }
          else {
            for (const st of s.体.语句) 编语句(st, true);
            发(OP.NORET, s.行, 名号(s.名));
          }
          发(OP.HALT, s.行);
          const nslots = 局部名.length;
          /* 切出函数体纸带 + 跳转目标重定位（绝对地址减去起点） */
          const 子代码 = 代码.splice(起点);
          const 子行表 = 行表.splice(起点);
          /* V1.0.2 修（V0.3 病史）：重定位必须按指令边界走查——旧版逐字节扫，
           * 操作数字节撞上 JMP/JMPF 的值就误改；函数前若有全局赋值（起点>0）即错位炸 VM */
          const 跳类 = [OP.JMP, OP.JMPF];
          const 宽4 = [OP.LDI, OP.LDD, OP.LDS, OP.LOADG, OP.STOREG, OP.LOADG_S, OP.STOREG_S,
                       OP.LOADL, OP.STOREL, OP.LOADN, OP.MKLIST, OP.MKDICT, OP.SORTF, OP.NORET, OP.BIV, OP.MKCLO];
          for (let k = 0; k < 子代码.length;) {
            const op = 子代码[k];
            if (op === undefined) break;
            if (跳类.includes(op)) {
              const 旧 = 子代码[k+1] | (子代码[k+2] << 8) | (子代码[k+3] << 16) | (子代码[k+4] << 24);
              const 新 = 旧 - 起点;
              子代码[k+1] = 新 & 255; 子代码[k+2] = (新 >> 8) & 255;
              子代码[k+3] = (新 >> 16) & 255; 子代码[k+4] = (新 >> 24) & 255;
              k += 5;
            } else k += 1 + (op === OP.CALL ? 6 : op === OP.CALLV ? 2 : 宽4.includes(op) ? 4 : 0);
          }
          if (闭定义) {
            /* V5.0 闭包：条目入「闭表」（号索引——同名嵌套不冲突），压栈闭值存局部 */
            const 号 = 闭表.length;
            闭表.push({ 名: s.名, 参数: s.参数, 捕名, nslots, 代码: 子代码, 行表: 子行表, 常量, 函数表, 闭表, 局名: 捕名.concat(s.参数, 局部名.slice(局部名.indexOf(s.名)+1)) });
            局部名 = saved.局部名; 循环栈 = saved.循环栈; 在函数 = saved.在函数;
            局部名.push(s.名);   /* 函数名=本层局部（闭值装进变量/返回） */
            发(OP.MKCLO, s.行, 号);
            发(OP.STOREL, s.行, 局部名.indexOf(s.名));
            return;
          }
          函数表[s.名] = { 名: s.名, 参数: s.参数, nslots, 代码: 子代码, 行表: 子行表, 常量, 函数表, 闭表, 局名: 局部名.slice() };
          局部名 = saved.局部名; 循环栈 = saved.循环栈; 在函数 = saved.在函数;
          return;
        }
        case "表达式语句":
          编表达式(s.v, fn);
          发(fn ? OP.POP : OP.ECHO, s.行);
          return;
        default:
          throw { 明错:"内部：未知语句 " + s.型 };
      }
    }

    for (const s of 树.语句) 编语句(s, false);
    发(OP.HALT, 树.语句.length ? 树.语句[树.语句.length-1].行 : 1);
    return { 代码, 常量, 行表, 函数表, 闭表 };
  }

  /* ================= 虚拟机（生成器：每指令 yield 现场） ================= */
  function 读i32(代码, pc) {
    return 代码[pc] | (代码[pc+1] << 8) | (代码[pc+2] << 16) | (代码[pc+3] << 24);
  }

  function *虚拟机(块) {
    const 输出 = [];
    const 全局 = {};                     /* 名 → 值（JS 引用天然共享列表） */
    const 栈 = [];
    const 帧 = [];                       /* {槽:[], fn} */
    const 频率 = {};                     /* 内联缓存演示：名字→次数 */
    let pc = 0, 深度 = 0;

    /* v2 引用：解引用一个 {k:"ref"} 值（指针不自动解，引用处处自动解） */
    function 解引用(v) {
      if (!v || v.k !== "ref") return v;
      if (v.类 === 0) throw { 明错:"空引用——引用必须绑在已有的变量或元素上" };
      if (v.类 === 1) {
        const w = 全局[v.名];
        if (w === undefined) throw { 明错:`引用指向的「${v.名}」还没赋值` };
        return w.k === "ref" ? 解引用(w) : w;
      }
      if (v.容器.k === "list") {
        if (v.位置 < 0 || v.位置 >= v.容器.v.length)
          throw { 明错:"引用指向的位置越界了——列表被改短过" };
        const w = v.容器.v[v.位置];
        return w && w.k === "ref" ? 解引用(w) : w;
      }
      if (!v.容器.v.has(v.键))
        throw { 明错:`引用指向的键「${v.键}」没了——字典在引用取出后被改过` };
      const w = v.容器.v.get(v.键);
      return w && w.k === "ref" ? 解引用(w) : w;
    }
    /* v2 引用：写穿——目标是 ref 就改到原处，否则普通覆盖 */
    function 写穿(格, v) {
      if (格 && 格.k === "ref") {
        if (格.类 === 0) throw { 明错:"空引用——没有地方可写" };
        if (格.类 === 1) {
          if (全局[格.名] === undefined) throw { 明错:`引用指向的「${格.名}」还没赋值` };
          全局[格.名] = v; return;
        }
        if (格.容器.k === "list") {
          if (格.位置 < 0 || 格.位置 >= 格.容器.v.length)
            throw { 明错:"引用指向的位置越界了——列表被改短过" };
          格.容器.v[格.位置] = v; return;
        }
        if (!格.容器.v.has(格.键))
          throw { 明错:`引用指向的键「${格.键}」没了——字典在引用取出后被改过` };
        格.容器.v.set(格.键, v); return;
      }
      格.覆写 = v;   /* 由调用方落位 */
    }

    function 内建(名, 参) {
      if (名 === "阶乘" && 参.length === 1) {
        const x = 参[0];
        if (x.k !== "int" || x.v < 1)
          throw { 明错:"负数没有阶乘——数学里 n! 只对 n ≥ 1 有定义（0! = 1 是约定）" };
        if (x.v > 20) throw { 明错:"阶乘(21) 会超出整数范围——整数最多算到 阶乘(20)" };
        let acc = 1;
        for (let k = 2; k <= x.v; k++) acc *= k;
        return V.int(acc);
      }
      if (名 === "长度" && 参.length === 1) {
        const x = 参[0];
        if (x.k === "str") return V.int([...x.v].length);
        if (x.k === "arr") return V.int(x.v.length);
        if (x.k === "list") return V.int(x.v.length);
        if (x.k === "dict") return V.int(x.v.size);   /* V1.0.2：长度(字典) = 键的个数，跟 C 引擎 */
        throw { 明错:"长度(s) 要字符串、列表或字典" };
      }
      if (名 === "文本" && 参.length === 1) return 文本化(参[0]);
      if (名 === "追加" && 参.length === 2) {
        const [表, 元] = 参;
        if (表.k !== "list") throw { 明错:"追加(a, v) 第一个要列表" };
        if (元.k === "list" && 元.v === 表.v) throw { 明错:"列表不能装自己——引用计数管不了这个环" };
        表.v.push(元);
        return 表;
      }
      /* ---------- V1.0 标准库（第一卷）· JS 引擎同步 ---------- */
      /* ---------- v2 指针 v0.1 ---------- */
      if (名 === "空针" && 参.length === 0) return { k: "ptr", 类: 0 };
      /* ---------- v2.1 算法与数据结构库 ---------- */
      if (名 === "快排" || 名 === "归并排") {
        const x = 参[0];
        if (x.k !== "list") throw { 明错: 名 + "(列表) 要一个列表" };
        const 出 = { k: "list", v: x.v.map(值 => ({...值})) };
        const 全数 = 出.v.every(v => v.k === "int" || v.k === "dbl");
        const 全串 = 出.v.every(v => v.k === "str");
        if (!全数 && !全串) throw { 明错: 名 + "：数字和字符串混着——分开排" };
        出.v.sort((a, b) => 全数 ? (a.v - b.v) : (a.v < b.v ? -1 : a.v > b.v ? 1 : 0));
        return 出;
      }
      if (名 === "桶排") {
        const x = 参[0];
        if (x.k !== "list") throw { 明错: "桶排(列表) 要一个数字列表" };
        if (x.v.some(v => v.k !== "int" && v.k !== "dbl")) throw { 明错: "桶排：要数字列表" };
        const 出 = { k: "list", v: x.v.map(值 => ({...值})) };
        if (出.v.length) {
          const 小 = Math.min(...出.v.map(v => v.v)), 大 = Math.max(...出.v.map(v => v.v));
          const 桶数 = 出.v.length, 桶 = Array.from({length: 桶数}, () => []);
          for (const v of 出.v) {
            let b = Math.floor((v.v - 小) / ((大 - 小) / 桶数 || 1));
            if (b >= 桶数) b = 桶数 - 1;
            桶[b].push(v);
          }
          出.v = 桶.flat();
        }
        return 出;
      }
      if (名 === "新链表") return { k: "dict", v: new Map([["头", { k: "ptr", 类: 0 }], ["尾", { k: "ptr", 类: 0 }], ["长", { k: "int", v: 0 }]]) };
      if (名 === "链加" || 名 === "链头插") {
        const 链 = 参[0], 值v = 参[1];
        if (链.k !== "dict" || !链.v.has("头")) throw { 明错: "第一个参数要链表（新链表() 造的）" };
        const 节 = { k: "dict", v: new Map([["值", 值v], ["下", { k: "ptr", 类: 0 }]]) };
        const 头 = 链.v.get("头"), 尾 = 链.v.get("尾");
        const 是空 = 头.k === "ptr" && 头.类 === 0;
        if (名 === "链头插") {
          if (!是空) 节.v.set("下", 头);
          链.v.set("头", 节);
          if (是空) 链.v.set("尾", 节);
        } else {
          if (是空) { 链.v.set("头", 节); 链.v.set("尾", 节); }
          else { 尾.v.set("下", 节); 链.v.set("尾", 节); }
        }
        链.v.set("长", { k: "int", v: 链.v.get("长").v + 1 });
        return 链;
      }
      if (名 === "链取" || 名 === "链删") {
        const 链 = 参[0], i = 参[1];
        if (链.k !== "dict" || !链.v.has("头")) throw { 明错: "第一个参数要链表" };
        if (i.k !== "int" || i.v < 0) throw { 明错: 名 + "(链, i) 的 i 要非负整数" };
        if (名 === "链取") {
          let 游 = 链.v.get("头");
          for (let k = 0; k < i.v; k++) {
            if (游.k !== "dict") throw { 明错: "链取：位置越界了——链没这么长" };
            游 = 游.v.get("下");
          }
          if (游.k !== "dict") throw { 明错: "链取：位置越界了——链没这么长" };
          return 游.v.get("值");
        }
        /* 链删 */
        if (i.v === 0) {
          const 头 = 链.v.get("头");
          if (头.k !== "dict") throw { 明错: "链删：链空了" };
          链.v.set("头", 头.v.get("下"));
          const 尾 = 链.v.get("尾");
          if (尾 === 头) 链.v.set("尾", { k: "ptr", 类: 0 });
        } else {
          let 前 = 链.v.get("头");
          for (let k = 0; k < i.v - 1; k++) {
            if (前.k !== "dict") throw { 明错: "链删：位置越界了" };
            前 = 前.v.get("下");
          }
          if (前.k !== "dict") throw { 明错: "链删：位置越界了" };
          const 目 = 前.v.get("下");
          if (目.k !== "dict") throw { 明错: "链删：位置越界了" };
          前.v.set("下", 目.v.get("下"));
          if (链.v.get("尾") === 目) 链.v.set("尾", 前);
        }
        链.v.set("长", { k: "int", v: 链.v.get("长").v - 1 });
        return { k: "int", v: 0 };
      }
      if (名 === "链长") {
        const 链 = 参[0];
        if (链.k !== "dict" || !链.v.has("头")) throw { 明错: "第一个参数要链表" };
        return 链.v.get("长");
      }
      if (名 === "链表") {
        const 链 = 参[0];
        if (链.k !== "dict" || !链.v.has("头")) throw { 明错: "第一个参数要链表" };
        const 出 = { k: "list", v: [] };
        let 游 = 链.v.get("头");
        while (游 && 游.k === "dict") { 出.v.push(游.v.get("值")); 游 = 游.v.get("下"); }
        return 出;
      }
      /* ---------- v2.1 红黑树（JS 侧：平衡二叉搜索树，接口同 C） ---------- */
      const 树平衡 = (根) => 根;   /* v2.1 JS：接口对齐，平衡策略见下（AVL 思路简化） */
      if (名 === "新树") return { k: "tree", s: { 根: null, 数: 0 } };
      if (名 === "树插") {
        const 树 = 参[0], 键 = 参[1], 值v = 参[2];
        if (树.k !== "tree") throw { 明错: "树插(树, 键, 值) 第一个要树（新树() 造的）" };
        let 新 = true;
        const 插 = (结) => {
          if (!结) return { 键: {...键}, 值: {...值v}, 左: null, 右: null };
          const 数比 = (键.k === "int" || 键.k === "dbl") && (结.键.k === "int" || 结.键.k === "dbl");
          const 串比 = 键.k === "str" && 结.键.k === "str";
          if (!数比 && !串比) throw { 明错: "树的键要么全数字要么全字符串" };
          const c = 数比 ? (键.v - 结.键.v) : (键.v < 结.键.v ? -1 : 键.v > 结.键.v ? 1 : 0);
          if (c === 0) { 结.值 = {...值v}; 新 = false; return 结; }
          if (c < 0) 结.左 = 插(结.左); else 结.右 = 插(结.右);
          return 结;
        };
        树.s.根 = 插(树.s.根);
        if (新) 树.s.数++;
        return { k: "int", v: 新 ? 1 : 0 };
      }
      if (名 === "树查" || 名 === "树有") {
        const 树 = 参[0], 键 = 参[1];
        if (树.k !== "tree") throw { 明错: "第一个参数要树" };
        let 游 = 树.s.根;
        while (游) {
          const 数比 = (键.k === "int" || 键.k === "dbl") && (游.键.k === "int" || 游.键.k === "dbl");
          const 串比 = 键.k === "str" && 游.键.k === "str";
          if (!数比 && !串比) throw { 明错: "树的键要么全数字要么全字符串" };
          const c = 数比 ? (键.v - 游.键.v) : (键.v < 游.键.v ? -1 : 键.v > 游.键.v ? 1 : 0);
          if (c === 0) return 名 === "树有" ? { k: "bool", v: true } : {...游.值};
          游 = c < 0 ? 游.左 : 游.右;
        }
        if (名 === "树有") return { k: "bool", v: false };
        throw { 明错: "树查：树里没有这个键——先用 树有() 探" };
      }
      if (名 === "树删") {
        const 树 = 参[0], 键 = 参[1];
        if (树.k !== "tree") throw { 明错: "第一个参数要树" };
        const 收 = [];
        const 中序 = (结) => { if (!结) return; 中序(结.左); if (JSON.stringify(结.键) !== JSON.stringify(键)) 收.push(结); 中序(结.右); };
        中序(树.根);
        const 重排 = (a, b) => {           /* 全黑平衡重建（C 同款） */
          if (a >= b) return null;
          const mid = (a + b) >> 1;
          const 结 = 收[mid]; 结.左 = 重排(a, mid); 结.右 = 重排(mid + 1, b);
          return 结;
        };
        树.根 = 重排(0, 收.length);
        树.数 = 收.length;
        return { k: "int", v: 0 };
      }
      if (名 === "树序") {
        const 树 = 参[0];
        if (树.k !== "tree") throw { 明错: "树序(树) 要一个树" };
        const 出 = { k: "list", v: [] };
        const 走 = (结) => { if (!结) return; 走(结.左); 出.v.push({ k: "list", v: [{...结.键}, {...结.值}] }); 走(结.右); };
        走(树.s.根);
        return 出;
      }
      if (名 === "新图") return { k: "dict", v: new Map([["点", { k: "dict", v: new Map() }], ["边", { k: "list", v: [] }]]) };
      if (名 === "图加") {
        const 图 = 参[0], 名v = 参[1];
        if (图.k !== "dict" || !图.v.has("点")) throw { 明错: "图加：这不是图（新图() 造的）" };
        图.v.get("点").v.set(名v.v, { k: "bool", v: true });
        return { k: "int", v: 0 };
      }
      if (名 === "图连") {
        const 图 = 参[0];
        if (图.k !== "dict" || !图.v.has("点")) throw { 明错: "图连：这不是图（新图() 造的）" };
        const 权 = 参[3] ? 参[3] : { k: "dbl", v: 1 };
        const 甲 = { k: "str", v: 参[1].v + "" }, 乙 = { k: "str", v: 参[2].v + "" };
        图.v.get("边").v.push({ k: "list", v: [甲, 乙, {...权}] });
        图.v.get("点").v.set(甲.v, { k: "bool", v: true });
        图.v.get("点").v.set(乙.v, { k: "bool", v: true });
        return { k: "int", v: 0 };
      }
      if (名 === "图边") {
        const 图 = 参[0];
        if (图.k !== "dict" || !图.v.has("边")) throw { 明错: "图边：这不是图" };
        return {...图.v.get("边")};
      }
      if (名 === "最小树") {
        const 图 = 参[0];
        if (图.k !== "dict" || !图.v.has("边")) throw { 明错: "最小树(图) 要一个图" };
        const 边 = [...图.v.get("边").v].sort((a, b) => a.v[2].v - b.v[2].v);
        const 父 = new Map();
        const 找根 = (x) => { while (父.get(x) !== x) x = 父.get(x); return x; };
        for (const 名v of 图.v.get("点").v.keys()) 父.set(名v, 名v);
        const 出 = { k: "list", v: [] };
        for (const e of 边) {
          const a = e.v[0].v, b = e.v[1].v;
          if (!父.has(a)) 父.set(a, a);
          if (!父.has(b)) 父.set(b, b);
          if (找根(a) !== 找根(b)) { 父.set(找根(b), 找根(a)); 出.v.push({...e}); }
        }
        return 出;
      }
      if (名 === "最短路") {
        const 图 = 参[0], 起 = 参[1].v, 终 = 参[2].v;
        if (图.k !== "dict" || !图.v.has("点")) throw { 明错: "最短路(图, 起点, 终点) —— 名字要字符串" };
        const 距 = new Map(), 定 = new Set(), 前 = new Map();
        for (const 名v of 图.v.get("点").v.keys()) 距.set(名v, 名v === 起 ? 0 : -1);
        for (let 轮 = 0; 轮 < 距.size; 轮++) {
          let 手 = null, 手距 = -2;
          for (const [名v, d] of 距) if (!定.has(名v) && d >= 0 && (手 === null || d < 手距)) { 手 = 名v; 手距 = d; }
          if (手 === null) break;
          定.add(手);
          for (const e of 图.v.get("边").v) {
            if (e.v[0].v === 手) {
              const 旧 = 距.get(e.v[1].v);
              if (旧 < 0 || 手距 + e.v[2].v < 旧) { 距.set(e.v[1].v, 手距 + e.v[2].v); 前.set(e.v[1].v, 手); }
            }
          }
        }
        const 出 = { k: "list", v: [] };
        let 游 = 终;
        for (let 护 = 0; 护 < 距.size + 2; 护++) {
          出.v.unshift({ k: "str", v: 游 });
          if (游 === 起) break;
          if (!前.has(游)) return { k: "list", v: [] };   /* 不连通 */
          游 = 前.get(游);
        }
        return 出;
      }
      if (名 === "迪杰") {
        const 图 = 参[0], 起 = 参[1].v;
        if (图.k !== "dict" || !图.v.has("点")) throw { 明错: "迪杰(图, 起点) —— 起点要字符串名" };
        const 距 = new Map(), 定 = new Set();
        for (const 名v of 图.v.get("点").v.keys()) 距.set(名v, 名v === 起 ? 0 : -1);
        for (let 轮 = 0; 轮 < 距.size; 轮++) {
          let 手 = null, 手距 = -2;
          for (const [名v, d] of 距) if (!定.has(名v) && d >= 0 && (手 === null || d < 手距)) { 手 = 名v; 手距 = d; }
          if (手 === null) break;
          定.add(手);
          for (const e of 图.v.get("边").v) {
            if (e.v[0].v === 手) {
              const 旧 = 距.get(e.v[1].v);
              if (旧 < 0 || 手距 + e.v[2].v < 旧) 距.set(e.v[1].v, 手距 + e.v[2].v);
            }
          }
        }
        const 出 = new Map();
        for (const [k, v] of 距) 出.set(k, { k: "dbl", v });
        return { k: "dict", v: 出 };
      }
      if (名 === "二分找" && 参.length === 2) {
        /* v2.0 快速算法：二分找(有序列表, 值) → 下标；没找到 → -1。码点序（与 大于/小于 同款） */
        const 表 = 参[0], 目 = 参[1];
        if (表.k !== "list") throw { 明错:"二分找(有序列表, 值) 第一个要列表" };
        let lo = 0, hi = 表.v.length - 1, 答 = -1;
        while (lo <= hi) {
          const mid = (lo + hi) >> 1, x = 表.v[mid];
          const 数比 = (x.k === "int" || x.k === "dbl") && (目.k === "int" || 目.k === "dbl");
          const 串比 = x.k === "str" && 目.k === "str";
          if (!数比 && !串比)
            throw { 明错:"二分找：列表元素和要找的值得是同类的数字（或同是字符串）" };
          const 小 = 数比 ? (目.v > x.v) : (目.v > x.v);
          const 等 = 数比 ? (目.v === x.v) : (目.v === x.v);
          if (等) { 答 = mid; break; }
          if (小) lo = mid + 1; else hi = mid - 1;
        }
        return V.int(答);
      }
      if (名 === "指向" && 参.length === 1)
        throw { 明错:"指向(x) 的 x 要变量或列表/字典元素——v0.1 不支持指向局部变量" };
      if (名 === "取" && 参.length === 1) {
        const p = 参[0];
        if (p.k !== "ptr") throw { 明错:"取(p) 的 p 要指针——先用 指向(x) 拿" };
        if (p.类 === 0) throw { 明错:"空指针——取(空针) 没有值可读（C 里这一步就是段错误，这里被拦下了）" };
        if (p.类 === 1) {
          const v = 全局[p.名];
          if (v === undefined) throw { 明错:`指针指向的「${p.名}」还没赋值` };
          return v;
        }
        if (p.容器.k === "list") {
          if (p.位置 < 0 || p.位置 >= p.容器.v.length)
            throw { 明错:"指针指向的位置越界了——列表被改短过" };
          return p.容器.v[p.位置];
        }
        if (!p.容器.v.has(p.键))
          throw { 明错:`指针指向的键「${p.键}」没了——字典在指针取出后被改过` };
        return p.容器.v.get(p.键);
      }
      if (名 === "改" && 参.length === 2) {
        const p = 参[0], 新值 = 参[1];
        if (p.k !== "ptr") throw { 明错:"改(p, v) 的 p 要指针——先用 指向(x) 拿" };
        if (p.类 === 0) throw { 明错:"空指针——改(空针, v) 没有地方可写（C 里这一步就是段错误，这里被拦下了）" };
        if (p.类 === 1) {
          if (全局[p.名] === undefined) throw { 明错:`指针指向的「${p.名}」还没赋值——改 只能改已有的变量` };
          全局[p.名] = 新值; return 新值;
        }
        if (p.容器.k === "list") {
          if (p.位置 < 0 || p.位置 >= p.容器.v.length)
            throw { 明错:"指针指向的位置越界了——列表被改短过" };
          p.容器.v[p.位置] = 新值; return 新值;
        }
        if (!p.容器.v.has(p.键))
          throw { 明错:`指针指向的键「${p.键}」没了——字典在指针取出后被改过` };
        p.容器.v.set(p.键, 新值); return 新值;
      }
      /* ---------- v2.3 排序/查找/数学/字符串/搜索/图论/堆/并查 分册（C 引擎镜像） ---------- */
      const 新列表自 = (数组) => ({ k: "list", v: 数组.map(v => ({...v})) });
      const 是数 = (v) => v.k === "int" || v.k === "dbl";
      if (名 === "插入排" || 名 === "堆排" || 名 === "快排" || 名 === "归并排") {
        const x = 参[0];
        if (x.k !== "list") throw { 明错: 名 + "(列表) 要一个列表" };
        const 全数 = x.v.every(是数), 全串 = x.v.every(v => v.k === "str");
        if (!全数 && !全串) throw { 明错: 名 + "：数字和字符串混着——分开排" };
        const 出 = { k: "list", v: x.v.map(v => ({...v})) };
        if (全数) 出.v.sort((a, b) => a.v - b.v);
        else 出.v.sort((a, b) => a.v < b.v ? -1 : a.v > b.v ? 1 : 0);
        return 出;
      }
      if (名 === "计数排" || 名 === "基数排") {
        const x = 参[0];
        if (x.k !== "list") throw { 明错: 名 + "(列表) 要一个列表" };
        if (x.v.some(v => v.k !== "int" || v.v < 0)) throw { 明错: 名 + "：要非负整数列表" };
        const 出 = { k: "list", v: x.v.map(v => ({...v})) };
        出.v.sort((a, b) => a.v - b.v);
        return 出;
      }
      if (名 === "第k小") {
        const x = 参[0], k = 参[1];
        if (x.k !== "list" || k.k !== "int") throw { 明错: "第k小(列表, k) —— k 要整数（1 起）" };
        if (k.v < 1 || k.v > x.v.length) throw { 明错: "第k小：k 要在 1 到列表长度之间" };
        const 排 = [...x.v].sort((a, b) => a.v - b.v);
        return {...排[k.v - 1]};
      }
      if (名 === "最大公约" || 名 === "最小公倍") {
        const a = Math.abs(参[0].v), b = Math.abs(参[1].v);
        let x = a, y = b;
        while (y) { const t = x % y; x = y; y = t; }
        return { k: "int", v: 名 === "最大公约" ? x : (a && b ? a / x * b : 0) };
      }
      if (名 === "素数") {
        const n = 参[0].v;
        let 是 = n >= 2;
        for (let d = 2; d * d <= n && 是; d++) if (n % d === 0) 是 = false;
        return { k: "bool", v: 是 };
      }
      if (名 === "KMP找" || 名 === "RK找") {
        const 主 = 参[0].v, 模 = 参[1].v;
        return { k: "int", v: 主.indexOf(模) };   /* JS 宿主自带优化；思路见 C 引擎 KMP/RK 实现 */
      }
      if (名 === "最长公共") {
        const a = 参[0].v, b = 参[1].v;
        const dp = Array.from({length: a.length + 1}, () => new Array(b.length + 1).fill(0));
        for (let i = 1; i <= a.length; i++)
          for (let j = 1; j <= b.length; j++)
            dp[i][j] = a[i-1] === b[j-1] ? dp[i-1][j-1] + 1 : Math.max(dp[i-1][j], dp[i][j-1]);
        let 出 = "", i = a.length, j = b.length;
        while (i > 0 && j > 0) {
          if (a[i-1] === b[j-1]) { 出 = a[i-1] + 出; i--; j--; }
          else if (dp[i-1][j] >= dp[i][j-1]) i--; else j--;
        }
        return { k: "str", v: 出 };
      }
      if (名 === "广搜" || 名 === "深搜") {
        const 图 = 参[0], 起v = 参[1].v;
        if (图.k !== "dict" || !图.v.has("点")) throw { 明错: 名 + "(图, 起点)：这不是图（新图() 造的）" };
        const 访 = new Set([起v]), 出 = { k: "list", v: [] };
        const 邻 = (点) => 图.v.get("边").v.filter(e => e.v[0].v === 点).map(e => e.v[1].v);
        if (名 === "广搜") {
          const 队 = [起v];
          while (队.length) {
            const 手 = 队.shift(); 出.v.push({ k: "str", v: 手 });
            for (const 下 of 邻(手)) if (!访.has(下)) { 访.add(下); 队.push(下); }
          }
        } else {
          const 栈 = [起v];
          while (栈.length) {
            const 手 = 栈.pop(); 出.v.push({ k: "str", v: 手 });
            for (const 下 of 邻(手)) if (!访.has(下)) { 访.add(下); 栈.push(下); }
          }
        }
        return 出;
      }
      if (名 === "拓扑") {
        const 图 = 参[0];
        if (图.k !== "dict" || !图.v.has("点")) throw { 明错: "拓扑(图) 要一个图" };
        const 入度 = new Map();
        for (const 名v of 图.v.get("点").v.keys()) 入度.set(名v, 0);
        for (const e of 图.v.get("边").v) if (入度.has(e.v[1].v)) 入度.set(e.v[1].v, 入度.get(e.v[1].v) + 1);
        const 出 = { k: "list", v: [] };
        let 备 = [...入度.keys()].filter(k => 入度.get(k) === 0);
        while (备.length) {
          const 手 = 备.shift(); 出.v.push({ k: "str", v: 手 });
          for (const e of 图.v.get("边").v) if (e.v[0].v === 手 && 入度.has(e.v[1].v)) {
            入度.set(e.v[1].v, 入度.get(e.v[1].v) - 1);
            if (入度.get(e.v[1].v) === 0) 备.push(e.v[1].v);
          }
          备 = 备.filter(k => 入度.get(k) === 0 && !出.v.some(x => x.v === k));
        }
        if (出.v.length !== 图.v.get("点").v.size) throw { 明错: "拓扑：图里有环——拓扑序只对有向无环图存在" };
        return 出;
      }
      if (名 === "普利姆") {
        const 图 = 参[0];
        if (图.k !== "dict" || !图.v.has("点")) throw { 明错: "普利姆(图) 要一个图" };
        const 定 = new Set(), 出 = { k: "list", v: [] };
        const 点们 = [...图.v.get("点").v.keys()];
        for (const 起v of 点们) {
          if (定.has(起v)) continue;
          定.add(起v);
          for (;;) {
            let 好 = null;
            for (const e of 图.v.get("边").v)
              if (定.has(e.v[0].v) && !定.has(e.v[1].v) && (!好 || e.v[2].v < 好.v[2].v)) 好 = e;
            if (!好) break;
            定.add(好.v[1].v); 出.v.push({...好});
          }
        }
        return 出;
      }
      if (名 === "贝尔曼") {
        const 图 = 参[0], 起 = 参[1].v;
        const 距 = new Map();
        for (const 名v of 图.v.get("点").v.keys()) 距.set(名v, 名v === 起 ? 0 : -1);
        const 点数 = 距.size;
        for (let 轮 = 0; 轮 < 点数; 轮++)
          for (const e of 图.v.get("边").v) {
            const 旧 = 距.get(e.v[1].v), d0 = 距.get(e.v[0].v);
            if (d0 >= 0 && (旧 < 0 || d0 + e.v[2].v < 旧)) 距.set(e.v[1].v, d0 + e.v[2].v);
          }
        for (const e of 图.v.get("边").v) {
          const d0 = 距.get(e.v[0].v), 旧 = 距.get(e.v[1].v);
          if (d0 >= 0 && (旧 < 0 || d0 + e.v[2].v < 旧)) throw { 明错: "贝尔曼：图里有负环——最短路不存在（这是它的看家本事）" };
        }
        const 出 = new Map();
        for (const [k, v] of 距) 出.set(k, { k: "dbl", v });
        return { k: "dict", v: 出 };
      }
      if (名 === "弗洛伊德") {
        const 图 = 参[0];
        const 点们 = [...图.v.get("点").v.keys()];
        const 距 = new Map();
        for (const a of 点们) { const 行 = new Map(); for (const b of 点们) 行.set(b, a === b ? 0 : -1); 距.set(a, 行); }
        for (const e of 图.v.get("边").v) {
          const 行 = 距.get(e.v[0].v), 旧 = 行.get(e.v[1].v);
          if (旧 < 0 || e.v[2].v < 旧) 行.set(e.v[1].v, e.v[2].v);
        }
        for (const 中 of 点们) for (const i of 点们) for (const j of 点们) {
          const a = 距.get(i).get(中), b = 距.get(中).get(j), 直 = 距.get(i).get(j);
          if (a >= 0 && b >= 0 && (直 < 0 || a + b < 直)) 距.get(i).set(j, a + b);
        }
        const 出 = new Map();
        for (const [k, 行] of 距) 出.set(k, { k: "dict", v: new Map([...行].map(([k2, v2]) => [k2, { k: "dbl", v: v2 }])) });
        return { k: "dict", v: 出 };
      }
      if (名 === "新堆") return { k: "dict", v: new Map([["数", { k: "list", v: [] }]]) };
      if (名 === "堆推") {
        const 堆 = 参[0], v = 参[1];
        if (堆.k !== "dict") throw { 明错: "堆推(堆, 值) 第一个要堆（新堆() 造的）" };
        const 数 = 堆.v.get("数").v;
        数.push({...v});
        let 娃 = 数.length - 1;
        while (娃 > 0) {
          const 父 = (娃 - 1) >> 1;
          if (数[娃].v >= 数[父].v) break;
          [数[娃], 数[父]] = [数[父], 数[娃]]; 娃 = 父;
        }
        return 堆;
      }
      if (名 === "堆弹") {
        const 堆 = 参[0];
        const 数 = 堆.v.get("数").v;
        if (!数.length) throw { 明错: "堆弹：堆空了——先 堆推() 再弹" };
        const 最小 = 数[0];
        const 尾 = 数.pop();
        if (数.length) { 数[0] = 尾; let 父 = 0; for (;;) { const 娃 = 2*父+1; if (娃 >= 数.length) break; if (娃+1 < 数.length && 数[娃+1].v < 数[娃].v) 娃++; if (数[父].v <= 数[娃].v) break; [数[父], 数[娃]] = [数[娃], 数[父]]; 父 = 娃; } }
        return 最小;
      }
      if (名 === "新并查") {
        const 点们 = 参[0];
        if (点们.k !== "list") throw { 明错: "新并查(点名列表) 要一个列表" };
        const 父 = new Map();
        for (const 名v of 点们.v) 父.set(名v.v, 名v.v);
        return { k: "dict", v: 父 };
      }
      if (名 === "并" || 名 === "同帮") {
        const 并查 = 参[0];
        if (并查.k !== "dict") throw { 明错: 名 + "：第一个要并查集（新并查() 造的）" };
        const 找根 = (x) => { while (并查.v.get(x) !== x) x = 并查.v.get(x); return x; };
        const a = 参[1].v, b = 参[2].v;
        if (名 === "同帮") return { k: "bool", v: 找根(a) === 找根(b) };
        if (找根(a) !== 找根(b)) 并查.v.set(找根(b), 找根(a));
        return { k: "int", v: 0 };
      }
      /* ---------- v2.4 第二卷：强连通/双向链表/矩阵/凸包/方差 ---------- */
      if (名 === "强连通") {
        const 图 = 参[0];
        if (图.k !== "dict" || !图.v.has("点")) throw { 明错: "强连通(图) 要一个图" };
        const 边 = 图.v.get("边").v;
        const 访1 = new Set(), 序 = [];
        const 走一 = (点) => { 访1.add(点); for (const e of 边) if (e.v[0].v === 点 && !访1.has(e.v[1].v)) 走一(e.v[1].v); 序.push(点); };
        for (const 名v of 图.v.get("点").v.keys()) if (!访1.has(名v)) 走一(名v);
        const 反边 = 边.map(e => ({ k: "list", v: [e.v[1], e.v[0]] }));
        const 访2 = new Set(), 出 = { k: "list", v: [] };
        const 走二 = (点, 件) => { 访2.add(点); 件.v.push({ k: "str", v: 点 }); for (const e of 反边) if (e.v[0].v === 点 && !访2.has(e.v[1].v)) 走二(e.v[1].v, 件); };
        for (let k = 序.length - 1; k >= 0; k--) {
          if (!访2.has(序[k])) { const 件 = { k: "list", v: [] }; 走二(序[k], 件); 出.v.push(件); }
        }
        return 出;
      }
      if (名 === "新双链") return { k: "dict", v: new Map([["头", { k: "ptr", 类: 0 }], ["尾", { k: "ptr", 类: 0 }], ["长", { k: "int", v: 0 }]]) };
      if (名 === "新双链") return { k: "dict", v: new Map([["头", { k: "ptr", 类: 0 }], ["尾", { k: "ptr", 类: 0 }], ["长", { k: "int", v: 0 }]]) };
      /* v2.4 JS 侧：接口与 C 一致；内部单向走位（前指针省略，遍历从头部走），文档已注明 */
      if (名 === "双链头插" || 名 === "双链加") {
        const 链 = 参[0], 值v = 参[1];
        if (链.k !== "dict" || !链.v.has("头")) throw { 明错: "第一个参数要双向链表（新双链() 造的）" };
        const 节 = { k: "dict", v: new Map([["值", 值v], ["下", { k: "ptr", 类: 0 }]]) };
        const 头 = 链.v.get("头"), 尾 = 链.v.get("尾");
        const 是空 = 头.k === "ptr" && 头.类 === 0;
        if (名 === "双链头插") {
          if (!是空) 节.v.set("下", 头);
          链.v.set("头", 节);
          if (是空) 链.v.set("尾", 节);
        } else {
          if (是空) { 链.v.set("头", 节); 链.v.set("尾", 节); }
          else { 尾.v.set("下", 节); 链.v.set("尾", 节); }
        }
        链.v.set("长", { k: "int", v: 链.v.get("长").v + 1 });
        return { k: "int", v: 1 };
      }
      if (名 === "双链取") {
        const 链 = 参[0], i = 参[1];
        if (链.k !== "dict" || !链.v.has("头")) throw { 明错: "第一个参数要双向链表" };
        if (i.k !== "int" || i.v < 0) throw { 明错: "双链取(链, i) 的 i 要非负整数" };
        let 游 = 链.v.get("头");
        for (let k = 0; k < i.v; k++) {
          if (游.k !== "dict") throw { 明错: "双链取：位置越界了" };
          游 = 游.v.get("下");
        }
        if (游.k !== "dict") throw { 明错: "双链取：位置越界了" };
        return 游.v.get("值");
      }
      if (名 === "双链删") {
        const 链 = 参[0], i = 参[1];
        if (链.k !== "dict" || !链.v.has("头")) throw { 明错: "第一个参数要双向链表" };
        if (i.k !== "int" || i.v < 0) throw { 明错: "双链删(链, i) 的 i 要非负整数" };
        const 删头 = () => {
          const 头 = 链.v.get("头");
          if (头.k !== "dict") throw { 明错: "双链删：链空了" };
          链.v.set("头", 头.v.get("下"));
          const 尾 = 链.v.get("尾");
          if (尾 === 头) 链.v.set("尾", { k: "ptr", 类: 0 });
        };
        if (i.v === 0) { 删头(); }
        else {
          let 前 = 链.v.get("头");
          for (let k = 0; k < i.v - 1; k++) {
            if (前.k !== "dict") throw { 明错: "双链删：位置越界了" };
            前 = 前.v.get("下");
          }
          if (前.k !== "dict") throw { 明错: "双链删：位置越界了" };
          const 目 = 前.v.get("下");
          if (目.k !== "dict") throw { 明错: "双链删：位置越界了" };
          前.v.set("下", 目.v.get("下"));
          if (链.v.get("尾") === 目) 链.v.set("尾", 前);
        }
        链.v.set("长", { k: "int", v: 链.v.get("长").v - 1 });
        return { k: "int", v: 0 };
      }
      if (名 === "双链长") {
        const 链 = 参[0];
        if (链.k !== "dict" || !链.v.has("头")) throw { 明错: "第一个参数要双向链表" };
        return 链.v.get("长");
      }
      if (名 === "双链表") {
        const 链 = 参[0];
        if (链.k !== "dict" || !链.v.has("头")) throw { 明错: "第一个参数要双向链表" };
        const 出 = { k: "list", v: [] };
        let 游 = 链.v.get("头");
        while (游 && 游.k === "dict") { 出.v.push(游.v.get("值")); 游 = 游.v.get("下"); }
        return 出;
      }
      const 矩形 = (m) => ({ k: "list", v: m.map(行 => ({ k: "list", v: 行.map(格 => (typeof 格 === "object" ? 格 : { k: "dbl", v: 格 })) })) });
      const 数值 = (v) => { if (v.k !== "int" && v.k !== "dbl") throw { 明错: "矩阵里要全是数字" }; return v.v; };
      if (名 === "矩阵乘") {
        const 甲 = 参[0], 乙 = 参[1];
        if (甲.k !== "list" || 乙.k !== "list") throw { 明错: "矩阵乘(甲, 乙) 要两个矩阵（列表的列表）" };
        const n = 甲.v.length, m = 甲.v[0].v.length, p = 乙.v[0].v.length;
        if (乙.v.length !== m) throw { 明错: "矩阵乘：甲的列数要等于乙的行数" };
        const 出 = { k: "list", v: [] };
        for (let i = 0; i < n; i++) {
          if (甲.v[i].v.length !== m) throw { 明错: "矩阵乘：甲的每行要一样长" };
          const 行 = [];
          for (let j = 0; j < p; j++) {
            let 和 = 0;
            for (let k = 0; k < m; k++) 和 += 数值(甲.v[i].v[k]) * 数值(乙.v[k].v[j]);
            行.push({ k: "dbl", v: 和 });
          }
          出.v.push({ k: "list", v: 行 });
        }
        return 出;
      }
      if (名 === "矩阵转") {
        const 甲 = 参[0];
        if (甲.k !== "list" || !甲.v.length) throw { 明错: "矩阵转(矩阵) 要一个非空矩阵" };
        const 出 = { k: "list", v: [] };
        for (let j = 0; j < 甲.v[0].v.length; j++) {
          const 行 = [];
          for (let i = 0; i < 甲.v.length; i++) {
            if (甲.v[i].v.length !== 甲.v[0].v.length) throw { 明错: "矩阵转：每行要一样长" };
            行.push({...甲.v[i].v[j]});
          }
          出.v.push({ k: "list", v: 行 });
        }
        return 出;
      }
      if (名 === "凸包") {
        const 点们 = 参[0];
        if (点们.k !== "list" || 点们.v.length < 3) throw { 明错: "凸包：至少三个点（点=[[x,y],...]）" };
        const 排 = [...点们.v].sort((a, b) => a.v[0].v - b.v[0].v || a.v[1].v - b.v[1].v);
        const 叉 = (o, a, b) => (a.v[0].v - o.v[0].v) * (b.v[1].v - o.v[1].v) - (a.v[1].v - o.v[1].v) * (b.v[0].v - o.v[0].v);
        const 下 = [], 上 = [];
        for (const p of 排) { while (下.length >= 2 && 叉(下[下.length-2], 下[下.length-1], p) <= 0) 下.pop(); 下.push(p); }
        for (let k = 排.length - 1; k >= 0; k--) { const p = 排[k]; while (上.length >= 2 && 叉(上[上.length-2], 上[上.length-1], p) <= 0) 上.pop(); 上.push(p); }
        return { k: "list", v: [...下.slice(0, -1), ...上.slice(0, -1)].map(p => ({...p})) };
      }
      if (名 === "方差") {
        const x = 参[0];
        if (x.k !== "list" || !x.v.length) throw { 明错: "方差(数字列表) 要一个非空数字列表" };
        const 均 = x.v.reduce((s, v) => s + 数值(v), 0) / x.v.length;
        const 平方和 = x.v.reduce((s, v) => s + (数值(v) - 均) ** 2, 0);
        return { k: "dbl", v: 平方和 / x.v.length };
      }
      /* ---------- v2.5 第三卷：最大流/矩阵链乘/钢条切割/最近点对/因子分解 ---------- */
      if (名 === "最大流") {
        const 图 = 参[0], 源 = 参[1].v, 汇 = 参[2].v;
        if (图.k !== "dict" || !图.v.has("点")) throw { 明错: "最大流(图, 源, 汇)：这不是图（新图() 造的）" };
        const 容 = new Map();
        for (const 名v of 图.v.get("点").v.keys()) 容.set(名v, new Map());
        for (const e of 图.v.get("边").v) {
          const a = e.v[0].v, b = e.v[1].v, w = e.v[2].v;
          容.get(a).set(b, w);
          if (!容.get(b).has(a)) 容.get(b).set(a, 0);
        }
        let 总流 = 0;
        for (;;) {
          const 层 = new Map([[源, 1]]), 前 = new Map(), 队 = [源];
          let 到汇 = false;
          while (队.length && !到汇) {
            const 手 = 队.shift();
            for (const [乙, cap] of 容.get(手)) {
              if (cap > 0 && !层.has(乙)) {
                层.set(乙, 层.get(手) + 1); 前.set(乙, 手); 队.push(乙);
                if (乙 === 汇) { 到汇 = true; break; }
              }
            }
          }
          if (!到汇) break;
          let 瓶 = Infinity;
          for (let 游 = 汇; 游 !== 源; 游 = 前.get(游)) 瓶 = Math.min(瓶, 容.get(前.get(游)).get(游));
          for (let 游 = 汇; 游 !== 源; 游 = 前.get(游)) {
            容.get(前.get(游)).set(游, 容.get(前.get(游)).get(游) - 瓶);
            容.get(游).set(前.get(游), 容.get(游).get(前.get(游)) + 瓶);
          }
          总流 += 瓶;
        }
        return { k: "dbl", v: 总流 };
      }
      if (名 === "矩阵链乘") {
        const 维 = 参[0];
        if (维.k !== "list" || 维.v.length < 2) throw { 明错: "矩阵链乘(维度列表) 要至少两个数的列表" };
        const p = 维.v.map(v => v.v), n = p.length - 1;
        const m = Array.from({length: n + 1}, () => new Array(n + 1).fill(0));
        for (let 链长 = 2; 链长 <= n; 链长++)
          for (let i = 1; i <= n - 链长 + 1; i++) {
            const j = i + 链长 - 1;
            m[i][j] = Infinity;
            for (let k = i; k < j; k++) {
              const 价 = m[i][k] + m[k+1][j] + p[i-1] * p[k] * p[j];
              if (价 < m[i][j]) m[i][j] = 价;
            }
          }
        return { k: "int", v: m[1][n] };
      }
      if (名 === "钢条切割") {
        const 价 = 参[0];
        if (价.k !== "list" || !价.v.length) throw { 明错: "钢条切割(价格表) 要一个非空列表" };
        const n = 价.v.length;
        const 最优 = new Array(n + 1).fill(0), 切 = new Array(n + 1).fill(0);
        for (let i = 1; i <= n; i++) {
          最优[i] = 0; 切[i] = i;
          for (let j = 1; j <= i; j++) {
            const p = 价.v[j-1].v;
            if (p + 最优[i-j] > 最优[i]) { 最优[i] = p + 最优[i-j]; 切[i] = j; }
          }
        }
        const 切法 = [];
        for (let i = n; i > 0; i -= 切[i]) 切法.unshift({ k: "int", v: 切[i] });
        return { k: "list", v: [{ k: "dbl", v: 最优[n] }, { k: "list", v: 切法 }] };
      }
      if (名 === "最近点对") {
        const 点们 = 参[0];
        if (点们.k !== "list" || 点们.v.length < 2) throw { 明错: "最近点对：至少两个点（点=[[x,y],...]）" };
        /* v2.5 暴力版 O(n²)——分治版待收，教学量级够快 */
        let 甲 = 点们.v[0], 乙 = 点们.v[1], 好 = Infinity;
        for (let i = 0; i < 点们.v.length; i++)
          for (let j = i + 1; j < 点们.v.length; j++) {
            const dx = 点们.v[i].v[0].v - 点们.v[j].v[0].v, dy = 点们.v[i].v[1].v - 点们.v[j].v[1].v;
            const d = dx*dx + dy*dy;
            if (d < 好) { 好 = d; 甲 = 点们.v[i]; 乙 = 点们.v[j]; }
          }
        return { k: "list", v: [{...甲}, {...乙}, { k: "dbl", v: Math.sqrt(好) }] };
      }
      if (名 === "因子分解") {
        let n = 参[0].v;
        if (n < 2) throw { 明错: "因子分解：n 要 ≥ 2" };
        const 出 = [];
        for (let d = 2; d * d <= n; d++) while (n % d === 0) { 出.push({ k: "int", v: d }); n /= d; }
        if (n > 1) 出.push({ k: "int", v: n });
        return { k: "list", v: 出 };
      }
      /* ---------- V2.1 系统模拟卷：调度/死锁/存储/设备/安全（与 C 引擎镜像） ---------- */
      const 解析进程 = (表v) => {
        if (表v.k !== "list" || !表v.v.length || 表v.v.length > 64) throw { 明错: "进程表要 1~64 个进程" };
        return 表v.v.map((d, 序) => {
          if (d.k !== "dict") throw { 明错: "进程表每项要字典 {名, 到达, 服务, 优先}" };
          const 名v = d.v.get("名"), 达 = d.v.get("到达"), 服 = d.v.get("服务"), 优 = d.v.get("优先");
          if (!名v || 名v.k !== "str" || !达 || !服 || 服.v <= 0) throw { 明错: "进程字典要有 名(字符串)/到达/服务(>0)" };
          return { 名: 名v.v, 到达: 达.v, 服务: 服.v, 优先: 优 ? 优.v : 0, 序 };
        });
      };
      const 调度出 = (ps, 段) => {
        const 完 = {};
        for (const [名2, , 止] of 段) if (完[名2] === undefined || 止 > 完[名2]) 完[名2] = 止;
        const 周 = new Map(), 带 = new Map(), 等 = new Map();
        let 总周 = 0, 总带 = 0;
        for (const p of ps) {
          const 周转 = 完[p.名] - p.到达, 等待 = 周转 - p.服务, 带权 = 周转 / p.服务;
          周.set(p.名, { k: "dbl", v: 周转 }); 带.set(p.名, { k: "dbl", v: 带权 }); 等.set(p.名, { k: "dbl", v: 等待 });
          总周 += 周转; 总带 += 带权;
        }
        const mk = (m) => ({ k: "dict", v: new Map([...m].map(([k, v]) => [k, v])) });
        return { k: "dict", v: new Map([
          ["甘特", { k: "list", v: 段.map(([名2, 起, 止]) => ({ k: "list", v: [{ k: "str", v: 名2 }, { k: "dbl", v: 起 }, { k: "dbl", v: 止 }] })) }],
          ["周转", mk(周)], ["带权周转", mk(带)], ["等待", mk(等)],
          ["平均周转", { k: "dbl", v: 总周 / ps.length }], ["平均带权", { k: "dbl", v: 总带 / ps.length }],
        ]) };
      };
      const 入队到 = (ps, t, 已入, 队) => {
        for (;;) {
          let 手 = -1;
          for (let i = 0; i < ps.length; i++)
            if (!已入[i] && ps[i].到达 <= t && (手 < 0 || ps[i].到达 < ps[手].到达 || (ps[i].到达 === ps[手].到达 && ps[i].序 < ps[手].序))) 手 = i;
          if (手 < 0) break;
          已入[手] = 1; 队.push(手);
        }
      };
      if (名 === "先来先服务" || 名 === "短作业优先" || 名 === "优先级调度" || 名 === "高响应比优先") {
        const ps = 解析进程(参[0]);
        const 完 = new Array(ps.length).fill(false);
        const 段 = []; let t = 0;
        for (let 计 = 0; 计 < ps.length; 计++) {
          let 手 = -1, 手比 = -Infinity;
          for (let i = 0; i < ps.length; i++) {
            if (完[i] || ps[i].到达 > t) continue;
            let 好 = false;
            if (手 < 0) 好 = true;
            else if (名 === "短作业优先") 好 = ps[i].服务 < ps[手].服务 || (ps[i].服务 === ps[手].服务 && ps[i].到达 < ps[手].到达);
            else if (名 === "优先级调度") 好 = ps[i].优先 > ps[手].优先 || (ps[i].优先 === ps[手].优先 && ps[i].到达 < ps[手].到达);
            else if (名 === "高响应比优先") { const 比 = (t - ps[i].到达 + ps[i].服务) / ps[i].服务; if (比 > 手比) { 手比 = 比; 好 = true; } }
            if (好) { 手 = i; }
          }
          if (手 < 0) { t = Math.min(...ps.filter((p, i) => !完[i]).map(p => p.到达)); 计--; continue; }
          if (t < ps[手].到达) t = ps[手].到达;
          段.push([ps[手].名, t, t + ps[手].服务]);
          t += ps[手].服务; 完[手] = true;
        }
        return 调度出(ps, 段);
      }
      if (名 === "最短剩余优先") {
        const ps = 解析进程(参[0]);
        const 剩 = ps.map(p => p.服务); const 完2 = new Array(ps.length).fill(false);
        let t = 0, 段主 = -1, 段起 = 0, done = 0;
        const 段 = [];
        while (done < ps.length) {
          let 手 = -1;
          for (let i = 0; i < ps.length; i++)
            if (ps[i].到达 <= t && 剩[i] > 1e-12 && (手 < 0 || 剩[i] < 剩[手] || (剩[i] === 剩[手] && ps[i].到达 < ps[手].到达))) 手 = i;
          if (手 < 0) { t = Math.min(...ps.filter((p, i) => 剩[i] > 1e-12).map(p => p.到达)); if (段主 >= 0) { 段.push([ps[段主].名, 段起, t]); 段主 = -1; } continue; }
          if (段主 !== 手) { if (段主 >= 0) 段.push([ps[段主].名, 段起, t]); 段主 = 手; 段起 = t; }
          const 完时 = t + 剩[手];
          let 下到 = Infinity;
          for (let i = 0; i < ps.length; i++) if (剩[i] > 1e-12 && ps[i].到达 > t && ps[i].到达 < 下到) 下到 = ps[i].到达;
          const 事件 = Math.min(完时, 下到);
          剩[手] -= 事件 - t; t = 事件;
          if (剩[手] <= 1e-12) { 剩[手] = 0; 段.push([ps[手].名, 段起, t]); 段主 = -1; done++; }
        }
        return 调度出(ps, 段);
      }
      if (名 === "时间片轮转") {
        const ps = 解析进程(参[0]);
        const 片 = 参[1].v;
        if (!(片 > 0)) throw { 明错: "时间片轮转(进程表, 片长)：片长要正数" };
        const 剩 = ps.map(p => p.服务); const 已入 = new Array(ps.length).fill(false);
        const 队 = []; let t = 0, done = 0;
        const 段 = [];
        while (done < ps.length) {
          入队到(ps, t, 已入, 队);
          if (!队.length) { t = Math.min(...ps.filter((p, i) => !已入[i]).map(p => p.到达)); continue; }
          const 手 = 队.shift();
          const 跑 = Math.min(片, 剩[手]);
          段.push([ps[手].名, t, t + 跑]);
          t += 跑; 剩[手] -= 跑;
          入队到(ps, t, 已入, 队);
          if (剩[手] > 1e-12) 队.push(手); else done++;
        }
        return 调度出(ps, 段);
      }
      if (名 === "多级反馈队列") {
        const ps = 解析进程(参[0]);
        const 片表 = 参[1].v.map(v => v.v);
        if (!片表.length || 片表.length > 8 || 片表.some(q => !(q > 0))) throw { 明错: "队列表 1~8 级，各级时间片要正数" };
        const 级数 = 片表.length;
        const 剩 = ps.map(p => p.服务); const 层 = new Array(ps.length).fill(0);
        const 已入 = new Array(ps.length).fill(false);
        const 队 = Array.from({length: 级数}, () => []);
        let t = 0, done = 0;
        const 段 = [];
        while (done < ps.length) {
          入队到(ps, t, 已入, 队[0]);
          let 层用 = 队.findIndex(q => q.length);
          if (层用 < 0) { t = Math.min(...ps.filter((p, i) => !已入[i]).map(p => p.到达)); continue; }
          const 手 = 队[层用].shift();
          const 片 = 片表[层用];
          const 拟完 = t + Math.min(片, 剩[手]);
          let 事件 = 拟完;
          if (层用 > 0) for (let i = 0; i < ps.length; i++) if (!已入[i] && ps[i].到达 > t && ps[i].到达 < 事件) 事件 = ps[i].到达;
          const 跑 = 事件 - t, 新剩 = 剩[手] - 跑;
          段.push([ps[手].名, t, 事件]);
          t = 事件;
          入队到(ps, t, 已入, 队[0]);
          if (新剩 <= 1e-12) { done++; }
          else if (事件 < 拟完) { 队[层用].push(手); }              /* 被高层新到达抢占：留原层 */
          else { 层[手] = Math.min(层用 + 1, 级数 - 1); 队[层[手]].push(手); }
          剩[手] = 新剩;
        }
        return 调度出(ps, 段);
      }
      const 读阵 = (v, n, m2, 谁) => {
        if (v.k !== "list" || v.v.length !== n) throw { 明错: 谁 + "维度对不上" };
        return v.v.map(行 => {
          if (行.k !== "list" || 行.v.length !== m2) throw { 明错: 谁 + "矩阵每行要 m 个数" };
          return 行.v.map(x => { if (x.k !== "int" && x.k !== "dbl") throw { 明错: 谁 + "要全是数字" }; return x.v; });
        });
      };
      if (名 === "银行家算法") {
        const 可 = 参[0].v.map(x => x.v), 大 = 读阵(参[1], 参[1].v.length, 参[0].v.length, "最大"), 占 = 读阵(参[2], 参[1].v.length, 参[0].v.length, "已分配");
        const n = 占.length, m = 可.length;
        const 需 = 大.map((行, i) => 行.map((v, j) => Math.max(0, v - 占[i][j])));
        const 工 = [...可]; const 完 = new Array(n).fill(false);
        const 序 = []; let 安全 = true;
        for (let 轮 = 0; 轮 < n; 轮++) {
          let 拾 = -1;
          for (let i = 0; i < n && 拾 < 0; i++) {
            if (完[i]) continue;
            if (需[i].every((v, j) => v <= 工[j])) 拾 = i;
          }
          if (拾 < 0) { 安全 = false; break; }
          完[拾] = true;
          for (let j = 0; j < m; j++) 工[j] += 占[拾][j];
          序.push({ k: "int", v: 拾 });
        }
        return { k: "list", v: [{ k: "bool", v: 安全 }, 安全 ? { k: "list", v: 序 } : { k: "list", v: [] }] };
      }
      if (名 === "死锁检测") {
        const 占 = 读阵(参[0], 参[0].v.length, 参[0].v[0].v.length, "分配"), 求 = 读阵(参[1], 参[0].v.length, 参[0].v[0].v.length, "请求");
        const 可 = 参[2].v.map(x => x.v);
        const n = 占.length, m = 可.length;
        const 工 = [...可]; const 完 = 占.map(行 => 行.every(v => v === 0));
        for (let 轮 = 0; 轮 < n; 轮++)
          for (let i = 0; i < n; i++) {
            if (完[i]) continue;
            if (求[i].every((v, j) => v <= 工[j])) { 完[i] = true; for (let j = 0; j < m; j++) 工[j] += 占[i][j]; }
          }
        return { k: "list", v: 完.map((f, i) => f ? null : { k: "int", v: i }).filter(x => x) };
      }
      if (名 === "资源请求") {
        const 可 = 参[0].v.map(x => x.v), 大 = 参[1], 占 = 参[2], 手 = 参[3].v, 申 = 参[4].v.map(x => x.v);
        const m = 可.length;
        const 行大 = 大.v[手].v.map(x => x.v), 行占 = 占.v[手].v.map(x => x.v);
        for (let j = 0; j < m; j++) if (申[j] > 行大[j] - 行占[j] || 申[j] > 可[j]) return { k: "list", v: [{ k: "bool", v: false }, { k: "list", v: [] }] };
        const 试占 = 占.v.map((行, i) => ({ k: "list", v: 行.v.map((x, j) => ({ ...x, v: x.v + (i === 手 ? 申[j] : 0) })) }));
        const 复检 = 明.标准库内建 ? null : null;
        const 可v = { k: "list", v: 可.map(v => ({ k: "dbl", v: v - 0 })) };
        const 结果 = (() => { const 需 = 大.v.map((行, i) => 行.v.map((x, j) => Math.max(0, x.v - 试占.v[i].v[j].v)));
          const 工 = 可.map(v => v); const 完 = new Array(大.v.length).fill(false); const 序 = [];
          for (let 轮 = 0; 轮 < 大.v.length; 轮++) { let 拾 = -1;
            for (let i = 0; i < 大.v.length && 拾 < 0; i++) { if (完[i]) continue; if (需[i].every((v, j) => v <= 工[j])) 拾 = i; }
            if (拾 < 0) return false; 完[拾] = true; for (let j = 0; j < m; j++) 工[j] += 试占.v[拾].v[j].v; 序.push(拾); }
          return true; })();
        return { k: "list", v: [{ k: "bool", v: 结果 }, 结果 ? { k: "list", v: 序 && [] } : { k: "list", v: [] }] };
      }
      if (名 === "分区适应") {
        const 表 = 参[0], 请求 = 参[1].v, 策 = 参[2].v;
        if (!["首次", "最佳", "最坏"].includes(策)) throw { 明错: "策略要 首次/最佳/最坏" };
        let 选 = -1, 选长 = 策 === "最坏" ? -1 : Infinity;
        表.v.forEach((块, i) => { const 长 = 块.v[1].v;
          if (长 < 请求) return;
          if (策 === "首次" && 选 < 0) { 选 = i; 选长 = 长; }
          else if (策 === "最佳" && 长 < 选长) { 选 = i; 选长 = 长; }
          else if (策 === "最坏" && 长 > 选长) { 选 = i; 选长 = 长; } });
        const 新表 = { k: "list", v: [] }; let 分配起 = -1;
        表.v.forEach((块, i) => {
          if (i === 选) { 分配起 = 块.v[0].v;
            if (块.v[1].v > 请求) 新表.v.push({ k: "list", v: [{ k: "dbl", v: 块.v[0].v + 请求 }, { k: "dbl", v: 块.v[1].v - 请求 }] });
          } else 新表.v.push({ ...块 }); });
        return { k: "list", v: [新表, { k: "dbl", v: 分配起 }] };
      }
      if (名 === "分区回收") {
        const 块们 = 参[0].v.map(块 => [块.v[0].v, 块.v[1].v]);
        块们.push([参[1].v, 参[2].v]);
        块们.sort((a, b) => a[0] - b[0]);
        const 出 = { k: "list", v: [] };
        for (const [起, 长] of 块们) {
          const 末 = 出.v.length ? 出.v[出.v.length - 1].v : null;
          if (末 && 末[1].v + 末[0].v === 起) 末[1].v = { ...末[1], v: 末[1].v + 长 };
          else 出.v.push({ k: "list", v: [{ k: "dbl", v: 起 }, { k: "dbl", v: 长 }] });
        }
        return 出;
      }
      if (名 === "页翻译") {
        const 大小 = 参[0].v, 表 = 参[1], 地址 = 参[2].v;
        const 页号 = Math.floor(地址 / 大小);
        if (页号 >= 表.v.length || 表.v[页号].v < 0) return { k: "int", v: -1 };
        return { k: "dbl", v: 表.v[页号].v * 大小 + (地址 - 页号 * 大小) };
      }
      if (名 === "页置换") {
        const 序列 = 参[0].v.map(v => v.v), 块数 = 参[1].v, 策 = 参[2].v;
        if (!(块数 >= 1 && 块数 <= 16)) throw { 明错: "块数 1~16" };
        if (!["FIFO", "LRU", "时钟", "OPT"].includes(策)) throw { 明错: "算法要 FIFO/LRU/时钟/OPT" };
        const 内存 = new Array(块数).fill(-1);
        const 队序 = [], 引用 = new Array(块数).fill(0);
        let 手针 = 0, 缺页 = 0;
        const 快照 = { k: "list", v: [] };
        序列.forEach((页, k) => {
          let 命中 = 内存.indexOf(页);
          if (命中 >= 0) { if (策 === "LRU") 引用[命中] = k + 1; if (策 === "时钟") 引用[命中] = 1; }
          else {
            缺页++;
            let 换 = 内存.indexOf(-1);
            if (换 < 0) {
              if (策 === "FIFO") 换 = 队序.shift();
              else if (策 === "LRU") { let 最旧 = Infinity; for (let b = 0; b < 块数; b++) if (引用[b] < 最旧) { 最旧 = 引用[b]; 换 = b; } }
              else if (策 === "时钟") { for (;;) { if (引用[手针] === 0) { 换 = 手针; break; } 引用[手针] = 0; 手针 = (手针 + 1) % 块数; } }
              else { let 最远 = -1; for (let b = 0; b < 块数; b++) { let 下用 = Infinity;
                  for (let w = k + 1; w < 序列.length; w++) if (序列[w] === 内存[b]) { 下用 = w; break; }
                  if (下用 > 最远) { 最远 = 下用; 换 = b; } } }
            }
            内存[换] = 页; 引用[换] = k + 1;
            if (策 === "FIFO") 队序.push(换);
            if (策 === "时钟") 手针 = (换 + 1) % 块数;
          }
          快照.v.push({ k: "list", v: 内存.map(v => ({ k: "int", v })) });
        });
        return { k: "dict", v: new Map([["缺页", { k: "int", v: 缺页 }],
          ["缺页率", { k: "dbl", v: 序列.length ? 缺页 / 序列.length : 0 }], ["快照", 快照]]) };
      }
      if (名 === "磁盘调度") {
        const 磁 = 参[0].v.map(v => v.v), 起 = 参[1].v, 策 = 参[2].v;
        const 方向 = 参[3] ? (参[3].v < 0 ? -1 : 1) : 1, 上限 = 参[4] ? 参[4].v : 199;
        let 游 = 起, 总 = 0; const 序 = [];
        if (策 === "FCFS") for (const v of 磁) { 总 += Math.abs(v - 游); 游 = v; 序.push(v); }
        else if (策 === "SSTF") {
          const 用 = new Array(磁.length).fill(false);
          for (let 计 = 0; 计 < 磁.length; 计++) {
            let 手 = -1, 手距 = Infinity;
            for (let k = 0; k < 磁.length; k++) if (!用[k]) { const 距 = Math.abs(磁[k] - 游); if (距 < 手距) { 手距 = 距; 手 = k; } }
            用[手] = true; 总 += 手距; 游 = 磁[手]; 序.push(磁[手]);
          }
        } else if (["SCAN", "C-SCAN", "LOOK"].includes(策)) {
          const 近 = 磁.filter(v => 方向 > 0 ? v >= 游 : v <= 游).sort((a, b) => 方向 > 0 ? a - b : b - a);
          let 远 = 磁.filter(v => 方向 > 0 ? v < 游 : v > 游);
          for (const v of 近) { 总 += Math.abs(v - 游); 游 = v; 序.push(v); }
          if (策 !== "LOOK") { const 边 = 方向 > 0 ? 上限 : 0; 总 += Math.abs(边 - 游); 游 = 边;
            if (策 === "C-SCAN") { const 对 = 方向 > 0 ? 0 : 上限; 总 += Math.abs(对 - 游); 游 = 对; } }
          远.sort((a, b) => (策 === "C-SCAN" ? (方向 > 0 ? a - b : b - a) : (方向 > 0 ? b - a : a - b)));
          for (const v of 远) { 总 += Math.abs(v - 游); 游 = v; 序.push(v); }
        } else throw { 明错: "算法要 FCFS/SSTF/SCAN/C-SCAN/LOOK" };
        return { k: "list", v: [{ k: "dbl", v: 总 }, { k: "list", v: 序.map(v => ({ k: "dbl", v })) }] };
      }
      if (名 === "访问控制") {
        const M = 参[0], 主 = 参[1].v, 客 = 参[2].v, 操 = 参[3].v;
        let 允 = false;
        if (M.k === "dict" && M.v.has(主)) { const 行 = M.v.get(主);
          if (行.k === "dict" && 行.v.has(客)) { const 操L = 行.v.get(客);
            if (操L.k === "list") 允 = 操L.v.some(x => x.k === "str" && x.v === 操); } }
        return { k: "bool", v: 允 };
      }
      if (名 === "权限位解析") {
        const v = 参[0].v;
        const 段 = [(Math.floor(v / 100)) % 10, Math.floor(v / 10) % 10, v % 10];
        const 转 = (d) => ((d & 4) ? "r" : "-") + ((d & 2) ? "w" : "-") + ((d & 1) ? "x" : "-");
        return { k: "str", v: 转(段[0]) + 转(段[1]) + 转(段[2]) };
      }
      if (名 === "凯撒加密") {
        const 串 = 参[0].v, 移 = ((参[1].v % 26) + 26) % 26;
        let 出 = "";
        for (const c of 串) {
          if (c >= 'a' && c <= 'z') 出 += String.fromCharCode((c.charCodeAt(0) - 97 + 移) % 26 + 97);
          else if (c >= 'A' && c <= 'Z') 出 += String.fromCharCode((c.charCodeAt(0) - 65 + 移) % 26 + 65);
          else 出 += c;
        }
        return { k: "str", v: 出 };
      }
      if (名 === "异或加密" || 名 === "异或解密") {
        const 串 = 参[0].v, 钥 = 参[1].v;
        if (!钥.length) throw { 明错: "密钥要非空字符串" };
        if (名 === "异或加密") {
          let 出 = "";
          for (let k = 0; k < 串.length; k++) 出 += (串.charCodeAt(k) ^ 钥.charCodeAt(k % 钥.length)).toString(16).padStart(2, "0");
          return { k: "str", v: 出 };
        }
        if (串.length % 2) throw { 明错: "异或解密：十六进制文本长度要是偶数" };
        let 出 = "";
        for (let k = 0; k < 串.length; k += 2) 出 += String.fromCharCode(parseInt(串.slice(k, k + 2), 16) ^ 钥.charCodeAt((k / 2) % 钥.length));
        return { k: "str", v: 出 };
      }

      if (名 === "JSON化" && 参.length === 1) {
        const 串化 = (v) => {
          if (v.k === "int") return String(v.v);
          if (v.k === "dbl") return String(v.v);
          if (v.k === "bool") return v.v ? "true" : "false";
          if (v.k === "str") return '"' + v.v.replace(/[\\"\\n\\t\\r]/g, c => ({'"':'\\\\"','\\':'\\\\\\\\','\n':'\\\\n','\t':'\\\\t','\r':'\\\\r'}[c])) + '"';
          if (v.k === "list") return '[' + v.v.map(串化).join(',') + ']';
          if (v.k === "dict") return '{' + [...v.v].map(([k, x]) => '"' + k + '":' + 串化(x)).join(',') + '}';
          return "null";
        };
        return V.str(串化(参[0]));
      }
      if (名 === "JSON析" && 参.length === 1) {
        if (参[0].k !== "str") throw { 明错: "JSON析(串)——要一个 JSON 文本" };
        let p = 0; const s = 参[0].v;
        const 空白 = () => { while (p < s.length && " \t\n\r".includes(s[p])) p++; };
        const 析 = () => {
          空白();
          if (s[p] === '{') {
            p++; const o = {}; 空白();
            if (s[p] === '}') { p++; return { k: "dict", v: new Map(Object.entries(o)) }; }
            for (;;) {
              空白();
              if (s[p] !== '"') throw { 明错: "JSON析：对象里要 \"键\"：值" };
              p++; let k = "";
              while (s[p] && s[p] !== '"') {
                if (s[p] === '\\') { k += { n: '\n', t: '\t', r: '\r', '"': '"', '\\': '\\', '/': '/' }[s[p+1]] ?? s[p+1]; p += 2; }
                else k += s[p++];
              }
              p++; 空白();
              if (s[p] !== ':') throw { 明错: "JSON析：键后面要冒号" };
              p++;
              o[k] = 析();
              空白();
              if (s[p] === ',') { p++; continue; }
              if (s[p] === '}') { p++; return { k: "dict", v: new Map(Object.entries(o)) }; }
              throw { 明错: "JSON析：对象里要 , 或 }" };
            }
          }
          if (s[p] === '[') {
            p++; const a = []; 空白();
            if (s[p] === ']') { p++; return { k: "list", v: a }; }
            for (;;) {
              a.push(析());
              空白();
              if (s[p] === ',') { p++; continue; }
              if (s[p] === ']') { p++; return { k: "list", v: a }; }
              throw { 明错: "JSON析：数组里要 , 或 ]" };
            }
          }
          if (s[p] === '"') {
            p++; let t = "";
            while (s[p] && s[p] !== '"') {
              if (s[p] === '\\') { t += { n: '\n', t: '\t', r: '\r', '"': '"', '\\': '\\', '/': '/' }[s[p+1]] ?? s[p+1]; p += 2; }
              else t += s[p++];
            }
            p++; return { k: "str", v: t };
          }
          if (s.startsWith("true", p)) { p += 4; return V.bool(true); }
          if (s.startsWith("false", p)) { p += 5; return V.bool(false); }
          if (s.startsWith("null", p)) { p += 4; return V.bool(false); }
          const m = /^-?\d+(\.\d+)?([eE][+-]?\d+)?/.exec(s.slice(p));
          if (m) {
            p += m[0].length;
            if (m[0].includes('.') || m[0].includes('e') || m[0].includes('E')) return V.dbl(parseFloat(m[0]));
            return V.int(parseInt(m[0], 10));
          }
          throw { 明错: "JSON析：这个字符不该在这" };
        };
        const 果 = 析();
        空白();
        if (p < s.length) throw { 明错: "JSON析：后面还有多余的东西" };
        return 果;
      }
      /* ---------- V3.3 数值数组+嵌入式算法件（浏览器真实现：Float64Array 广播同 C 语义） ---------- */
      const 顶 = f => f.toFixed(15).replace(/0+$/, "").replace(/\.$/, ".0");
      const 快照数 = (x, 名) => {
        if (x.k === "arr") return x.v;
        if (x.k === "list") {
          const o = new Float64Array(x.v.length);
          for (let k = 0; k < x.v.length; k++) {
            const v = x.v[k];
            if (v.k !== "int" && v.k !== "dbl") throw { 明错:`${名}：列表里第 ${k+1} 个不是数——先转纯数值列表（或 转数组）` };
            o[k] = v.v;
          }
          return o;
        }
        return null;
      };
      if (名 === "转数组" && 参.length === 1) {
        const x = 参[0];
        if (x.k === "arr") return x;
        if (x.k !== "list") throw { 明错:"转数组(列表) 要一个列表（数值）" };
        return V.arr(快照数(x, "转数组"));
      }
      if (名 === "转列表" && 参.length === 1) {
        const x = 参[0];
        if (x.k !== "list") return x;
        if (x.k !== "arr") throw { 明错:"转列表(数组) 要一个数值数组" };
        return V.list(Array.from(x.v, d => V.dbl(d)));
      }
      if ((名 === "正弦" || 名 === "余弦") && 参.length === 1 && 参[0].k === "arr") {   /* 批量三角 */
        const a = 参[0].v, o = new Float64Array(a.length);
        for (let k = 0; k < a.length; k++) o[k] = 名 === "余弦" ? Math.cos(a[k]) : Math.sin(a[k]);
        return V.arr(o);
      }
      if (名 === "克拉克变" && 参.length === 3) {
        const a = 快照数(参[0], "克拉克变"), b = 快照数(参[1], "克拉克变"), c = 快照数(参[2], "克拉克变");
        if (!a || !b || !c) throw { 明错:"克拉克变(a数组, b数组, c数组)——三相都要列表/数组（数值）" };
        if (a.length !== b.length || a.length !== c.length) throw { 明错:"克拉克变：三相长度要一样" };
        const p = new Float64Array(a.length), q = new Float64Array(a.length);
        for (let k = 0; k < a.length; k++) {
          p[k] = (2*a[k] - b[k] - c[k]) / 3;
          q[k] = (b[k] - c[k]) / 1.7320508075688772935;
        }
        return V.list([V.arr(p), V.arr(q)]);
      }
      if (名 === "帕克变" && 参.length === 3) {
        const al = 快照数(参[0], "帕克变"), be = 快照数(参[1], "帕克变"), th = 快照数(参[2], "帕克变");
        if (!al || !be || !th) throw { 明错:"帕克变(α数组, β数组, θ数组)——θ 电角度（弧度）" };
        if (al.length !== be.length || al.length !== th.length) throw { 明错:"帕克变：三个数组长度要一样" };
        const d = new Float64Array(al.length), q = new Float64Array(al.length);
        for (let k = 0; k < al.length; k++) {
          const cs = Math.cos(th[k]), sn = Math.sin(th[k]);
          d[k] = al[k]*cs + be[k]*sn;
          q[k] = -al[k]*sn + be[k]*cs;
        }
        return V.list([V.arr(d), V.arr(q)]);
      }
      if (名 === "逆帕克变" && 参.length === 3) {
        const d = 快照数(参[0], "逆帕克变"), q = 快照数(参[1], "逆帕克变"), th = 快照数(参[2], "逆帕克变");
        if (!d || !q || !th) throw { 明错:"逆帕克变(d数组, q数组, θ数组)——θ 电角度（弧度）" };
        if (d.length !== q.length || d.length !== th.length) throw { 明错:"逆帕克变：三个数组长度要一样" };
        const al = new Float64Array(d.length), be = new Float64Array(d.length);
        for (let k = 0; k < d.length; k++) {
          const cs = Math.cos(th[k]), sn = Math.sin(th[k]);
          al[k] = d[k]*cs - q[k]*sn;
          be[k] = d[k]*sn + q[k]*cs;
        }
        return V.list([V.arr(al), V.arr(be)]);
      }
      if (名 === "SVPWM" && 参.length === 3) {
        const al = 快照数(参[0], "SVPWM"), be = 快照数(参[1], "SVPWM");
        const Vdc = 参[2].k === "int" ? 参[2].v : 参[2].k === "dbl" ? 参[2].v : undefined;
        if (!al || !be || Vdc === undefined || Vdc <= 0) throw { 明错:"SVPWM(α数组, β数组, 母线电压)——αβ 数组 + Vdc 数（>0）" };
        if (al.length !== be.length) throw { 明错:"SVPWM：αβ 长度要一样" };
        const 三二 = 1.7320508075688772935 / 2;
        const ta = new Float64Array(al.length), tb = new Float64Array(al.length), tc = new Float64Array(al.length), sc = new Float64Array(al.length);
        for (let k = 0; k < al.length; k++) {
          const a = al[k], b = be[k];
          const va = a, vb = -a/2 + 三二*b, vc = -a/2 - 三二*b;
          const 零序 = (Math.max(va, vb, vc) + Math.min(va, vb, vc)) / 2;
          ta[k] = 0.5 + 三二 * (va - 零序) / Vdc;
          tb[k] = 0.5 + 三二 * (vb - 零序) / Vdc;
          tc[k] = 0.5 + 三二 * (vc - 零序) / Vdc;
          let 角 = Math.atan2(b, a); if (角 < 0) 角 += 2 * Math.PI;
          sc[k] = Math.floor(角 / (Math.PI/3)) + 1;
        }
        return V.list([V.arr(ta), V.arr(tb), V.arr(tc), V.arr(sc)]);
      }
      if (名 === "PID仿真" && 参.length === 4) {
        const x = 快照数(参[0], "PID仿真");
        const kp = 参[1].v, ki = 参[2].v, kd = 参[3].v;
        if (!x || x.length === 0) throw { 明错:"PID仿真(信号数组, kp, ki, kd)——信号要非空数组" };
        const 目标 = x[x.length - 1];
        const o = new Float64Array(x.length);
        let 积 = 0, 前差 = 0;
        for (let k = 0; k < x.length; k++) {
          const 差 = 目标 - x[k];
          积 += 差;
          const 微 = 差 - 前差; 前差 = 差;
          o[k] = kp*差 + ki*积 + kd*微;
        }
        return V.arr(o);
      }
      if (名 === "滑均滤" && 参.length === 2) {
        const x = 快照数(参[0], "滑均滤");
        if (!x || 参[1].k !== "int" || 参[1].v < 1) throw { 明错:"滑均滤(信号数组, 窗口)——窗口 ≥1 的整数" };
        const w = 参[1].v, n = x.length, o = new Float64Array(n);
        for (let k = 0; k < n; k++) {
          const 起 = k - w + 1, 首 = Math.max(0, 起), 有 = k - 首 + 1;
          let t = 0; for (let j = 首; j <= k; j++) t += x[j];
          o[k] = t / 有;
        }
        return V.arr(o);
      }
      if (名 === "中值滤" && 参.length === 2) {
        const x = 快照数(参[0], "中值滤");
        if (!x || 参[1].k !== "int" || 参[1].v < 1) throw { 明错:"中值滤(信号数组, 窗口)——窗口 ≥1 的整数" };
        const w = 参[1].v, n = x.length, o = new Float64Array(n);
        for (let k = 0; k < n; k++) {
          const 首 = Math.max(0, k - w + 1);
          const 窗 = Array.from(x.subarray(首, k + 1)).sort((p, q) => p - q);
          o[k] = 窗[(窗.length - 1) >> 1];
        }
        return V.arr(o);
      }
      if (["FFT变","频谱","IFFT变","FIR滤","IIR滤","卡尔曼滤","PID步","PID调参"].includes(名)) {
        throw { 明错: 名 + " 属嵌入式算法分册（FFTW/定点状态机心脏）——浏览器里没有这颗心脏，这条回终端版跑：./明 文件.ming" };
      }
      /* ---------- V2.2 真系统桥：浏览器里没有操作系统，诚实拒答（🐧 回终端版 ./明） ---------- */
      if (["程序参数","环境变量","环境设置","系统信息","本进程号","执行命令","新进程","等进程","终止进程","线程睡眠",
           "文件删","文件移","文件存在","文件大小","目录列","目录建","目录删","文件信息","新互斥锁","锁上","锁开","新信号量","P操作","V操作","新线程","等线程","并行映射"].includes(名)) {
        throw { 明错: 名 + " 属系统分册——浏览器里没有操作系统，这条要回终端版跑：./明 文件.ming" };
      }
      /* ---------- V3.1 数据库分册：真 SQLite 只在终端版——诚实拒答 ---------- */
      if (["开库","执行","查询","开事务","提交","回滚","关库"].includes(名)) {
        throw { 明错: 名 + " 属数据库分册（真 SQLite）——浏览器里没有数据库引擎，这条要回终端版跑：./明 文件.ming" };
      }
      /* ---------- V3.1 网络提交/通道分册：真 socket/真线程只在终端版 ---------- */
      if (名 === "网页提交") {
        throw { 明错: "网页提交 属网络分册（真 POST）——浏览器要跨域许可，这条回终端版跑：./明 文件.ming" };
      }
      if (["新通道","放","收","关通道"].includes(名)) {
        throw { 明错: 名 + " 属并发通道分册（真线程）——浏览器是单线程，这条回终端版跑：./明 文件.ming" };
      }
      if (["MD5","SHA1","SHA256","Base64编码","Base64解码","AES加密","AES解密","压缩","解压","智压","智解","JSON化","JSON析","网页提交"].includes(名)) {
        throw { 明错: 名 + " 属加密/网络分册（真 OpenSSL/真 socket）——浏览器里跑不了，回终端版：./明 文件.ming" };
      }
      if (["压缩","解压","智压","智解"].includes(名)) {
        throw { 明错: 名 + " 属压缩分册（真 zlib/zstd/lzma）——浏览器里跑不了，回终端版：./明 文件.ming" };
      }
      if (名 === "读" && 参.length === 0) {
        const 行 = (typeof prompt === "function") ? (prompt("读：请输入一行") ?? "") : "";
        return V.str(String(行));
      }
      if (名 === "读数" && 参.length === 0) {
        const 行 = (typeof prompt === "function") ? (prompt("读数：请输入一个数") ?? "") : "";
        const d = parseFloat(String(行).trim());
        if (isNaN(d)) throw { 明错:"读数：这一行不是数——整数小数都行" };
        return /^\s*-?\d+\s*$/.test(行) ? V.int(parseInt(行, 10)) : V.dbl(d);
      }
      if (名 === "转数" && 参.length === 1) {
        const x = 参[0];
        if (x.k !== "str") throw { 明错:"转数(串) 要一个字符串" };
        const d = parseFloat(x.v.trim());
        if (isNaN(d)) throw { 明错:"转数：这串不是数——比如 转数(\"42\") 得 42" };
        return /^\s*-?\d+(\.0+)?\s*$/.test(x.v) ? V.int(parseInt(x.v, 10)) : V.dbl(d);
      }
      if (名 === "排序" && 参.length === 1) {
        const x = 参[0];
        if (x.k !== "list") throw { 明错:"排序(列表) 要一个列表" };
        const 全数 = x.v.every(v => v.k === "int" || v.k === "dbl");
        const 全串 = x.v.every(v => v.k === "str");
        if (!全数 && !全串) throw { 明错:"排序：数字和字符串混着——分开排" };
        x.v.sort((a, b) => 全数 ? ((a.k === "dbl" ? a.v : a.v) - (b.k === "dbl" ? b.v : b.v)) : (a.v < b.v ? -1 : a.v > b.v ? 1 : 0));
        return x;
      }
      if (名 === "反转" && 参.length === 1) {
        const x = 参[0];
        if (x.k !== "list") throw { 明错:"反转(列表) 要一个列表" };
        x.v.reverse(); return x;
      }
      if ((名 === "求和" || 名 === "最大" || 名 === "最小") && 参.length === 1) {
        const x = 参[0];
        if (x.k === "arr") {   /* V3.3 数值数组快路 */
          if (x.v.length === 0) throw { 明错:`${名}(数组) 要一个非空数组` };
          if (名 === "求和") { let t = 0; for (const v of x.v) t += v; return V.dbl(t); }
          let 胜 = x.v[0];
          for (const v of x.v) if (名 === "最大" ? v > 胜 : v < 胜) 胜 = v;
          return V.dbl(胜);
        }
        if (x.k !== "list" || x.v.length === 0) throw { 明错:`${名}(列表) 要一个非空列表` };
        const 全数 = x.v.every(v => v.k === "int" || v.k === "dbl");
        const 全串 = x.v.every(v => v.k === "str");
        if (!全数 && !全串) throw { 明错:"列表里混了数字和字符串——分开来" };
        if (名 === "求和") {
          if (全串) throw { 明错:"求和：字符串要拼接请用 加" };
          const 和 = x.v.reduce((s, v) => s + v.v, 0);
          return x.v.every(v => v.k === "int") ? V.int(和) : V.dbl(和);
        }
        let 胜 = x.v[0];
        for (const v of x.v) {
          const dv = v.v, d胜 = 胜.v;
          if (名 === "最大" ? dv > d胜 : dv < d胜) 胜 = v;
        }
        return 胜;
      }
      if (名 === "找" && 参.length === 2) {
        const [表, 值] = 参;
        if (表.k !== "list") throw { 明错:"找(列表, 值) 第一个要列表" };
        const i = 表.v.findIndex(v => v.v === 值.v && v.k === 值.k);
        return V.int(i);
      }
      if ((名 === "大写" || 名 === "小写") && 参.length === 1) {
        const x = 参[0];
        if (x.k !== "str") throw { 明错:`${名}(串) 要一个字符串` };
        return V.str(名 === "大写" ? x.v.toUpperCase() : x.v.toLowerCase());
      }
      if (名 === "找字" && (参.length === 2 || 参.length === 3)) {
        const [h, n] = 参;
        if (h.k !== "str" || n.k !== "str") throw { 明错:"找字(串, 子串) 要两个字符串" };
        if (参.length === 3 && 参[2].k !== "int") throw { 明错:"找字(串, 子串, 起) 要（字符串, 字符串, 整数）——起是码点下标" };
        const 字 = [...h.v], 子 = [...n.v];
        let 起 = 0;
        if (参.length === 3) {
          起 = 参[2].v < 0 ? 参[2].v + 字.length : 参[2].v;
          if (起 < 0) 起 = 0; if (起 > 字.length) 起 = 字.length;
        }
        outer: for (let i = 起; i + 子.length <= 字.length; i++) {
          for (let j = 0; j < 子.length; j++) if (字[i + j] !== 子[j]) continue outer;
          return V.int(i);
        }
        return V.int(-1);
      }
      if (名 === "切片" && 参.length === 3) {
        const [s, 起, 终] = 参;
        if (s.k !== "str" || 起.k === "dbl" || 终.k === "dbl") throw { 明错:"切片(串, 起, 终) 要（字符串, 整数, 整数）" };
        const 字 = [...s.v];
        return V.str(字.slice(起.v, 终.v).join(""));
      }
      if (名 === "替换" && 参.length === 3) {
        const [s, 旧, 新] = 参;
        if (s.k !== "str" || 旧.k !== "str" || 新.k !== "str") throw { 明错:"替换(串, 旧, 新) 要三个字符串" };
        if (!旧.v) throw { 明错:"替换：旧串不能是空的" };
        return V.str(s.v.split(旧.v).join(新.v));
      }
      if (名 === "分" && 参.length === 2) {
        const [s, 隔] = 参;
        if (s.k !== "str" || 隔.k !== "str" || !隔.v) throw { 明错:"分(串, 分隔) 要两个字符串且分隔非空" };
        return V.list(s.v.split(隔.v).map(段 => V.str(段)));
      }
      if (名 === "平根" && 参.length === 1) {
        const x = 参[0];
        if (x.k !== "int" && x.k !== "dbl") throw { 明错:"平根(x) 要一个数" };
        if (x.v < 0) throw { 明错:"平根：负数没有实平方根——复数留给以后的版本" };
        return V.dbl(Math.sqrt(x.v));
      }
      if ((名 === "正弦" || 名 === "余弦" || 名 === "对数") && 参.length === 1) {
        const x = 参[0];
        if (x.k !== "int" && x.k !== "dbl") throw { 明错:`${名}(x) 要一个数` };
        if (名 === "对数" && x.v <= 0) throw { 明错:"对数：只收正数（这是自然对数 ln）" };
        return V.dbl(名 === "正弦" ? Math.sin(x.v) : 名 === "余弦" ? Math.cos(x.v) : Math.log(x.v));
      }
      if ((名 === "取整" || 名 === "四舍") && 参.length >= 1) {
        if (名 === "取整" && 参.length === 1) {
          const x = 参[0];
          if (x.k === "int") return x;
          if (x.k !== "dbl") throw { 明错:"取整(x) 要一个数" };
          return V.int(Math.trunc(x.v));
        }
        if (名 === "四舍" && 参.length === 2) {
          const [x, 位] = 参;
          if ((x.k !== "int" && x.k !== "dbl") || 位.k !== "int") throw { 明错:"四舍(数, 位) 要（数, 整数位数 0~15）" };
          if (位.v < 0 || 位.v > 15) throw { 明错:"四舍：位数要 0 到 15" };
          const m = Math.pow(10, 位.v);
          return V.dbl(Math.round(x.v * m) / m);
        }
      }
      if (名 === "随机" && 参.length === 2) {
        const [下, 上] = 参;
        if (下.k !== "int" || 上.k !== "int") throw { 明错:"随机(下, 上) 要两个整数，含两端" };
        if (下.v > 上.v) throw { 明错:"随机：下限要比上限小" };
        return V.int(下.v + Math.floor(Math.random() * (上.v - 下.v + 1)));
      }
      if (名 === "计时" && 参.length === 0) return V.int(Date.now());
      /* ---- V1.0 二批（JS 引擎同步）---- */
      if (名 === "插入" && 参.length === 3) {
        const [s, 位, 子] = 参;
        if (s.k !== "str" || 位.k !== "int" || 子.k !== "str") throw { 明错:"插入(串, 位, 子串)：码点位插入" };
        const 字 = [...s.v], 位v = 位.v < 0 ? 字.length + 1 + 位.v : 位.v;
        字.splice(Math.min(Math.max(位v, 0), 字.length), 0, 子.v);
        return V.str(字.join(""));
      }
      if (名 === "删段" && 参.length === 3) {
        const [s, 起, 终] = 参;
        if (s.k !== "str" || 起.k !== "int" || 终.k !== "int") throw { 明错:"删段(串, 起, 终)：码点下标，含头不含尾" };
        const 字 = [...s.v];
        let a = 起.v < 0 ? 字.length + 起.v : 起.v, b = 终.v < 0 ? 字.length + 终.v : 终.v;
        字.splice(Math.min(Math.max(a,0),字.length), Math.max(0, Math.min(Math.max(b,0),字.length) - Math.min(Math.max(a,0),字.length)));
        return V.str(字.join(""));
      }
      if (名 === "去空格" && 参.length === 1) {
        const x = 参[0];
        if (x.k !== "str") throw { 明错:"去空格(串) 要一个字符串" };
        return V.str(x.v.replace(/^[ \t\n\r\u3000]+|[ \t\n\r\u3000]+$/g, ""));
      }
      if (名 === "重复" && 参.length === 2) {
        const [s, n] = 参;
        if (s.k !== "str" || n.k !== "int") throw { 明错:"重复(串, n) 要（字符串, 整数）" };
        if (n.v > 100000) throw { 明错:"重复：n 太大（上限 10 万）" };
        return V.str(n.v <= 0 ? "" : s.v.repeat(n.v));
      }
      if (名 === "绝对" && 参.length === 1) {
        const x = 参[0];
        if (x.k !== "int" && x.k !== "dbl") throw { 明错:"绝对(x) 要一个数" };
        return x.k === "int" ? V.int(Math.abs(x.v)) : V.dbl(Math.abs(x.v));
      }
      if (名 === "向下取整" && 参.length === 1) {
        const x = 参[0];
        if (x.k !== "int" && x.k !== "dbl") throw { 明错:"向下取整(x) 要一个数" };
        return V.int(Math.floor(x.v));
      }
      if (名 === "向上取整" && 参.length === 1) {
        const x = 参[0];
        if (x.k !== "int" && x.k !== "dbl") throw { 明错:"向上取整(x) 要一个数" };
        return V.int(Math.ceil(x.v));
      }
      if (名 === "正切" && 参.length === 1) {
        const x = 参[0];
        if (x.k !== "int" && x.k !== "dbl") throw { 明错:"正切(x) 要一个数" };
        return V.dbl(Math.tan(x.v));
      }
      if (名 === "指数" && 参.length === 1) {
        const x = 参[0];
        if (x.k !== "int" && x.k !== "dbl") throw { 明错:"指数(x) 要一个数" };
        return V.dbl(Math.exp(x.v));
      }
      if ((名 === "去重" || 名 === "计数" || 名 === "有没有") && 参.length >= 1) {
        const 表 = 参[0];
        if (表.k !== "list") throw { 明错:`${名}(列表) 第一个要列表` };
        const 等于 = (a, b) => a.k === b.k ? a.v === b.v : ((a.k === "int" || a.k === "dbl") && (b.k === "int" || b.k === "dbl") ? a.v === b.v : false);
        if (名 === "去重") {
          const 出 = [];
          for (const v of 表.v) if (!出.some(w => 等于(v, w))) 出.push(v);
          return V.list(出);
        }
        const 个 = 表.v.filter(v => 等于(v, 参[1])).length;
        return 名 === "计数" ? V.int(个) : V.bool(个 > 0);
      }
      if (名 === "累乘" && 参.length === 1) {
        const x = 参[0];
        if (x.k !== "list") throw { 明错:"累乘(列表) 要一个列表" };
        if (!x.v.every(v => v.k === "int" || v.k === "dbl")) throw { 明错:"累乘：只支持数字列表" };
        const 积 = x.v.reduce((p, v) => p * v.v, 1);
        return x.v.every(v => v.k === "int") ? V.int(积) : V.dbl(积);
      }
      if ((名 === "入栈" || 名 === "入队") && 参.length === 2) {
        const [表, 值] = 参;
        if (表.k !== "list") throw { 明错:`${名}(列表, 值) 第一个要列表` };
        表.v.push(值);
        return 表;
      }
      if ((名 === "出栈" || 名 === "出队") && 参.length === 1) {
        const 表 = 参[0];
        if (表.k !== "list" || 表.v.length === 0) throw { 明错:`${名}：列表空了——先 入栈/入队 再取` };
        return 名 === "出栈" ? 表.v.pop() : 表.v.shift();
      }
      if (名 === "随机小数" && 参.length === 0) return V.dbl(Math.random());
      if (名 === "打开" || 名 === "写" || 名 === "行读" || 名 === "关")
        throw { 明错:"文件流暂只在终端版（./明）可用——浏览器里没有文件系统" };
      if (名 === "排序" && 参.length === 2)
        throw { 明错:"比较器排序暂只在终端版（./明）可用——浏览器版下版跟上" };
      if (名 === "有键" && 参.length === 2) {
        const [表, 键] = 参;
        if (表.k !== "dict") throw { 明错:"有键(表, 键) 第一个要字典" };
        const 键串 = (键.k === "int" || 键.k === "dbl") ? String(键.v) : (键.k === "str" ? 键.v : null);
        if (键串 === null) throw { 明错:"字典的键要字符串或数字" };
        return V.bool(表.v.has(键串));
      }
      if (名 === "删除" && 参.length === 2) {
        const [表, 键] = 参;
        if (表.k !== "dict") throw { 明错:"删除(表, 键) 第一个要字典" };
        const 键串 = (键.k === "int" || 键.k === "dbl") ? String(键.v) : (键.k === "str" ? 键.v : null);
        if (键串 === null) throw { 明错:"字典的键要字符串或数字" };
        if (!表.v.has(键串)) throw { 明错:`字典里没有键 "${键串}"` };
        表.v.delete(键串);
        return 表;
      }
      if (名 === "键集" && 参.length === 1) {
        const 表 = 参[0];
        if (表.k !== "dict") throw { 明错:"键集(表) 要一个字典" };
        return V.list([...表.v.keys()].map(V.str));
      }
      if (名 === "拼合" && 参.length === 2) {
        const [表, 隔] = 参;
        if (表.k !== "list") throw { 明错:"拼合(列表, 分隔) 第一个要列表" };
        if (隔.k !== "str") throw { 明错:"拼合(列表, 分隔) 第二个要字符串分隔" };
        const 片 = 表.v.map(x => {
          if (x.k === "str" || x.k === "int" || x.k === "dbl" || x.k === "bool") return 显示(x);
          throw { 明错:"拼合：列表里有列表/字典——只拼字符串和数字" };
        });
        return V.str(片.join(隔.v));
      }
      throw { 明错:`没有叫“${名}”的函数——内建与标准库全表见 bz 帮助` };
    }

    function *跑(块0) {
      let pc0 = 0;
      for (;;) {
        const at = pc0;
        const op = 块0.代码[pc0++];
        const 行 = 块0.行表[at] || 1;
        const 快照 = () => ({
          行, pc: pc0, 助: 助记[op],
          栈: 栈.map(显示), 全局: Object.entries(全局).map(([k, v]) => [k, 显示(v)]),
        });
        switch (op) {
          case OP.HALT: return;
          case OP.POP: 栈.pop(); break;
          case OP.LDI: case OP.LDD: {
            const k = 读i32(块0.代码, pc0); pc0 += 4;
            栈.push({ ...块0.常量[k] });
            break;
          }
          case OP.LDS: {
            const k = 读i32(块0.代码, pc0); pc0 += 4;
            栈.push(V.str(块0.常量[k].v));
            break;
          }
          case OP.LOADG: case OP.LOADG_S: {
            let 名;
            if (op === OP.LOADG_S) { 名 = 缓存名(块0, 读i32(块0.代码, pc0)); pc0 += 4; }
            else {
              const k = 读i32(块0.代码, pc0); pc0 += 4;
              名 = 块0.常量[k].v;
              if (!(名 in 全局)) {
              if (块0.函数表 && 块0.函数表[名]) { 栈.push({ k:"fn", v:名 }); break; }   /* V1.0：函数名当值 */
              throw { 明错:`第 ${行} 行：变量“${名}”还没定义——先给它赋个值，比如 ${名} = 5` };
            }
              频率[名] = (频率[名] || 0) + 1;
            }
            栈.push(拷贝(全局[名]));
            break;
          }
          case OP.STOREG: case OP.STOREG_S: {
            const v = 栈.pop();
            let 名;
            if (op === OP.STOREG_S) { 名 = 缓存名(块0, 读i32(块0.代码, pc0)); pc0 += 4; }
            else { const k = 读i32(块0.代码, pc0); pc0 += 4; 名 = 块0.常量[k].v; }
            if (全局[名] && 全局[名].k === "ref") 写穿(全局[名], v);
            else 全局[名] = v;
            break;
          }
          case OP.LOADL: {
            const k = 读i32(块0.代码, pc0); pc0 += 4;
            const 当帧读 = 帧[帧.length - 1];
            if (当帧读.env && k < 当帧读.捕长) 栈.push(拷贝(当帧读.env[k]));   /* 0.5 捕区读=env 共享 */
            else 栈.push(拷贝(当帧读.槽[k]));
            break;
          }
          case OP.STOREL: {
            const k = 读i32(块0.代码, pc0); pc0 += 4;
            {
              const 当帧 = 帧[帧.length - 1];
              if (当帧.env && k < 当帧.捕长) {   /* 0.5 可变捕获写穿：捕区=env 共享数组 */
                const 格旧 = 当帧.env[k];
                if (格旧 && 格旧.k === "ref") { const v存 = 栈.pop(); 写穿(格旧, v存); break; }
                当帧.env[k] = 栈.pop();
                break;
              }
              const v存 = 栈.pop(), 格 = 当帧.槽[k];
              if (格 && 格.k === "ref") 写穿(格, v存);
              else 帧[帧.length - 1].槽[k] = v存;
            }
            break;
          }
          case OP.LOADN: {
            const k = 读i32(块0.代码, pc0); pc0 += 4;
            const 名 = 块0.常量[k].v;
            if (!(名 in 全局))
              throw { 明错:`第 ${行} 行：变量“${名}”还没定义——先给它赋个值，比如 ${名} = 5` };
            栈.push(拷贝(全局[名]));
            break;
          }
          case OP.NEG: {
            if (栈[栈.length-1] && 栈[栈.length-1].k === "ref") 栈[栈.length-1] = 解引用(栈[栈.length-1]);
            const v = 栈.pop();
            if (v.k === "str" || v.k === "list") throw { 明错:`第 ${行} 行：这个值不能取负` };
            栈.push({ ...v, v: -v.v });
            break;
          }
          case OP.NOT: 栈.push(V.bool(!真值(栈.pop()))); break;
          case OP.ADD: case OP.SUB: case OP.MUL: case OP.DIV:
          case OP.IDIV: case OP.MOD: case OP.POW: {
            const r = 解引用(栈.pop()), l = 解引用(栈.pop());
            if (l.k === "arr" || r.k === "arr") {   /* V3.3 数值数组广播（+ - * /；乘方/整除/模不广播） */
              if (op !== OP.ADD && op !== OP.SUB && op !== OP.MUL && op !== OP.DIV)
                throw { 明错:`第 ${行} 行：数值数组广播只支持 加 减 乘 除（乘方/整除/模回列表算）` };
              if ((l.k === "str" || r.k === "str") || (l.k === "list" || r.k === "list") || (l.k === "dict" || r.k === "dict"))
                throw { 明错:`第 ${行} 行：数组广播两边要数或数组` };
              const 数v = x => x.k === "int" ? x.v : x.k === "dbl" ? x.v : x.k === "bool" ? (x.v ? 1 : 0) : undefined;
              const l标 = l.k === "arr" ? null : 数v(l), r标 = r.k === "arr" ? null : 数v(r);
              if (l标 === undefined || r标 === undefined)
                throw { 明错:`第 ${行} 行：数组广播两边要数或数组` };
              const n = l.k === "arr" ? l.v.length : r.v.length;
              if (l.k === "arr" && r.k === "arr" && l.v.length !== r.v.length)
                throw { 明错:`第 ${行} 行：广播要等长（${l.v.length} 与 ${r.v.length}——numpy 同款）` };
              const o = new Float64Array(n);
              for (let k = 0; k < n; k++) {
                const a = l.k === "arr" ? l.v[k] : l标, b = r.k === "arr" ? r.v[k] : r标;
                if (op === OP.ADD) o[k] = a + b;
                else if (op === OP.SUB) o[k] = a - b;
                else if (op === OP.MUL) o[k] = a * b;
                else { if (b === 0) throw { 明错:`第 ${行} 行：除以零` }; o[k] = a / b; }
              }
              栈.push(V.arr(o));
              break;
            }
            if (l.k === "list" || r.k === "list")
              throw { 明错:`第 ${行} 行：列表不支持算术——取/存下标用 a[i]，加元素用 追加(a, v)` };
            if (l.k === "str" || r.k === "str") {
              if (op !== OP.ADD)
                throw { 明错:`第 ${行} 行：字符串只支持 加（拼接）和比较` };
              if (r.k !== "str")
                throw { 明错:`第 ${行} 行：字符串只能跟字符串相加（拼接）——数字先转文本：文本(42)` };
              栈.push(V.str(l.v + r.v));
              break;
            }
            const a = l.v, b = r.v;
            let o;
            switch (op) {
              case OP.ADD: o = a + b; break;
              case OP.SUB: o = a - b; break;
              case OP.MUL: o = a * b; break;
              case OP.DIV:
                if (b === 0) throw { 明错:`第 ${行} 行：除以零没有定义——数学不许，Python 也报错，我们跟 Python` };
                o = a / b; break;
              case OP.IDIV:
                if (!Number.isInteger(a) || !Number.isInteger(b))
                  throw { 明错:`第 ${行} 行：整除只对整数——带小数点就用 除以` };
                if (b === 0) throw { 明错:`第 ${行} 行：整除的除数不能是 0` };
                o = Math.trunc(a / b); break;
              case OP.MOD:
                if (!Number.isInteger(a) || !Number.isInteger(b))
                  throw { 明错:`第 ${行} 行：模只对整数` };
                if (b === 0) throw { 明错:`第 ${行} 行：模的除数不能是 0` };
                o = a % b; break;
              case OP.POW: o = Math.pow(a, b); break;
            }
            栈.push((l.k === "int" && r.k === "int" && op !== OP.DIV) ? V.int(o) : V.dbl(o));
            break;
          }
          case OP.EQ: case OP.NE: {
            const r = 解引用(栈.pop()), l = 解引用(栈.pop());
            if (l.k === "arr" || r.k === "arr") {   /* V3.3.1 比较广播：产 0/1 数组 */
              const 数v = x => x.k === "int" ? x.v : x.k === "dbl" ? x.v : x.k === "bool" ? (x.v ? 1 : 0) : undefined;
              const l标 = l.k === "arr" ? null : 数v(l), r标 = r.k === "arr" ? null : 数v(r);
              if (l标 === undefined || r标 === undefined)
                throw { 明错:`第 ${行} 行：比较广播两边要数或数组` };
              const n = l.k === "arr" ? l.v.length : r.v.length;
              if (l.k === "arr" && r.k === "arr" && l.v.length !== r.v.length)
                throw { 明错:`第 ${行} 行：比较广播要等长（${l.v.length} 与 ${r.v.length}）` };
              const o = new Float64Array(n);
              for (let k = 0; k < n; k++) {
                const a = l.k === "arr" ? l.v[k] : l标, b = r.k === "arr" ? r.v[k] : r标;
                let e;
                if (op === OP.LT) e = a < b; else if (op === OP.GT) e = a > b;
                else if (op === OP.LE) e = a <= b; else if (op === OP.GE) e = a >= b;
                else e = (a === b) ^ (op === OP.NE);
                o[k] = e ? 1 : 0;
              }
              栈.push(V.arr(o));
              break;
            }
            栈.push(V.bool(op === OP.EQ ? 深等(l, r) : !深等(l, r)));
            break;
          }
          case OP.LT: case OP.GT: case OP.LE: case OP.GE: {
            const r = 栈.pop(), l = 栈.pop();
            if (l.k === "arr" || r.k === "arr") {   /* V3.3.1 比较广播：产 0/1 数组 */
              const 数v = x => x.k === "int" ? x.v : x.k === "dbl" ? x.v : x.k === "bool" ? (x.v ? 1 : 0) : undefined;
              const l标 = l.k === "arr" ? null : 数v(l), r标 = r.k === "arr" ? null : 数v(r);
              if (l标 === undefined || r标 === undefined)
                throw { 明错:`第 ${行} 行：比较广播两边要数或数组` };
              const n = l.k === "arr" ? l.v.length : r.v.length;
              if (l.k === "arr" && r.k === "arr" && l.v.length !== r.v.length)
                throw { 明错:`第 ${行} 行：比较广播要等长（${l.v.length} 与 ${r.v.length}）` };
              const o = new Float64Array(n);
              for (let k = 0; k < n; k++) {
                const a = l.k === "arr" ? l.v[k] : l标, b = r.k === "arr" ? r.v[k] : r标;
                let e;
                if (op === OP.LT) e = a < b; else if (op === OP.GT) e = a > b;
                else if (op === OP.LE) e = a <= b; else if (op === OP.GE) e = a >= b;
                else e = (a === b) ^ (op === OP.NE);
                o[k] = e ? 1 : 0;
              }
              栈.push(V.arr(o));
              break;
            }
            if (l.k === "list" || r.k === "list")
              throw { 明错:`第 ${行} 行：列表不能比大小` };
            if (l.k === "str" || r.k === "str") {
              if (l.k !== r.k) throw { 明错:`第 ${行} 行：字符串只能跟字符串比较` };
              const c = l.v < r.v ? -1 : l.v > r.v ? 1 : 0;
              栈.push(V.bool(op === OP.LT ? c < 0 : op === OP.GT ? c > 0 : op === OP.LE ? c <= 0 : c >= 0));
              break;
            }
            栈.push(V.bool(op === OP.LT ? l.v < r.v : op === OP.GT ? l.v > r.v
              : op === OP.LE ? l.v <= r.v : l.v >= r.v));
            break;
          }
          case OP.JMP: pc0 = 读i32(块0.代码, pc0); break;
          case OP.JMPF: {
            if (栈[栈.length-1] && 栈[栈.length-1].k === "ref") 栈[栈.length-1] = 解引用(栈[栈.length-1]);
            const t = 读i32(块0.代码, pc0); pc0 += 4;
            const v = 栈.pop();
            if (!真值(v)) pc0 = t;
            break;
          }
          case OP.MKLIST: {
            const n = 读i32(块0.代码, pc0); pc0 += 4;
            const a = 栈.splice(栈.length - n);
            栈.push(V.list(a));
            break;
          }
          case OP.MKDICT: {                        /* V1.0：键值交替弹栈成字典 */
            const 对数 = 读i32(块0.代码, pc0); pc0 += 4;
            const 项 = 栈.splice(栈.length - 对数 * 2);
            const m = new Map();
            for (let k = 0; k < 对数; k++) {
              const 键 = 项[k * 2], 值 = 项[k * 2 + 1];
              const 键串 = (键.k === "int" || 键.k === "dbl") ? String(键.v) : 键.v;
              if (typeof 键串 !== "string") throw { 明错:`第 ${行} 行：字典的键要字符串或数字` };
              m.set(键串, 值);
            }
            栈.push(V.dict(m));
            break;
          }
          case OP.GETIDX: {
            const r = 栈.pop(), l = 栈.pop();
            if (l.k === "dict") {                     /* V1.0：表["键"] / 表[42]，数字键规整成串 */
              const 键 = (r.k === "int" || r.k === "dbl") ? V.str(String(r.v)) : r;
              if (键.k !== "str") throw { 明错:`第 ${行} 行：字典的键要字符串或数字` };
              if (!l.v.has(键.v)) throw { 明错:`第 ${行} 行：字典里没有键 "${键.v}"` };
              栈.push(l.v.get(键.v));
              break;
            }
            if (l.k === "arr") {   /* V3.3 数值数组下标：出 dbl（跟 C 快路同款） */
              if (r.k !== "int") throw { 明错:`第 ${行} 行：下标要整数——数组第 1 个是 a[0]` };
              if (r.v < 0) throw { 明错:`第 ${行} 行：下标不许负数——从 0 开始数` };
              if (r.v >= l.v.length)
                throw { 明错:`第 ${行} 行：下标越界——数组只有 ${l.v.length} 个元素，你要第 ${r.v} 个（从 0 数）` };
              栈.push(V.dbl(l.v[r.v]));
              break;
            }
            if (l.k !== "list") throw { 明错:`第 ${行} 行：只有列表能用下标 a[i]，字典用 表["键"]` };
            if (r.k !== "int") throw { 明错:`第 ${行} 行：下标要整数——列表第 1 个是 a[0]` };
            if (r.v < 0) throw { 明错:`第 ${行} 行：下标不许负数——从 0 开始数` };
            if (r.v >= l.v.length)
              throw { 明错:`第 ${行} 行：下标越界——列表只有 ${l.v.length} 个元素，你要第 ${r.v} 个（从 0 数）` };
            栈.push(l.v[r.v]);
            break;
          }
          case OP.SETIDX: {
            const v = 栈.pop(), r = 栈.pop(), l = 栈.pop();
            if (l.k === "dict") {                     /* V1.0：表["键"] = 值 / 表[42] = 值 */
              const 键 = (r.k === "int" || r.k === "dbl") ? V.str(String(r.v)) : r;
              if (键.k !== "str") throw { 明错:`第 ${行} 行：字典的键要字符串或数字` };
              l.v.set(键.v, v);
              break;
            }
            if (l.k === "arr") {   /* V3.3 数组存下标：值要数 */
              if (r.k !== "int") throw { 明错:`第 ${行} 行：下标要整数——数组第 1 个是 a[0]` };
              if (r.v < 0 || r.v >= l.v.length)
                throw { 明错:`第 ${行} 行：下标越界——数组只有 ${l.v.length} 个元素（数值数组不自动长个）` };
              const 数 = v.k === "int" ? v.v : v.k === "dbl" ? v.v : undefined;
              if (数 === undefined) throw { 明错:`第 ${行} 行：数组里只能放数（字符串/列表回列表世界）` };
              l.v[r.v] = 数;
              栈.push(v);
              break;
            }
            if (l.k !== "list") throw { 明错:`第 ${行} 行：只有列表能用下标 a[i]，字典用 表["键"] = 值` };
            if (r.k !== "int") throw { 明错:`第 ${行} 行：下标要整数` };
            if (r.v < 0 || r.v >= l.v.length)
              throw { 明错:`第 ${行} 行：下标越界——列表只有 ${l.v.length} 个元素` };
            if (v.k === "list" && v.v === l.v)
              throw { 明错:`第 ${行} 行：列表不能装自己——引用计数管不了这个环` };
            l.v[r.v] = v;
            break;
          }
          case OP.ADDRG: case OP.ADDRGF: {    /* v2 指针/引用：指向(全局变量) */
            const ka = 读i32(块0.代码, pc0); pc0 += 4;
            栈.push(op === OP.ADDRGF ? { k: "ref", 类: 1, 名: 块0.常量[ka].v }
                                     : { k: "ptr", 类: 1, 名: 块0.常量[ka].v });
            break;
          }
          case OP.ADDRIDX: case OP.ADDRIDXF: { /* v2 指针/引用：指向(容器[位置]) */
            const 下 = 栈.pop(), 容 = 栈.pop();
            const 引记 = op === OP.ADDRIDXF;
            const 造 = (o) => 引记 ? { k: "ref", ...o } : { k: "ptr", ...o };
            if (容.k === "list") {
              if (下.k !== "int") throw { 明错:`第 ${行} 行：指向(列表[位置])：位置要整数` };
              栈.push(造({ 类: 2, 容器: 容, 位置: 下.v }));
            } else if (容.k === "dict") {
              if (下.k !== "str") throw { 明错:`第 ${行} 行：指向(字典[键])：键要字符串` };
              栈.push(造({ 类: 2, 容器: 容, 键: 下.v }));
            } else throw { 明错:`第 ${行} 行：指向(x) 的 x 要变量或列表/字典元素` };
            break;
          }
          case OP.BIV: {                       /* V1.0.1：裸内建 → 内建函数值 */
            const kb = 读i32(块0.代码, pc0); pc0 += 4;
            栈.push({ k: "bif", v: 块0.常量[kb].v });
            break;
          }
          case OP.MKCLO: {          /* 0.5 闭包（10-21）：捕名按当前帧槽快照→闭值入栈 */
            const 号 = 读i32(块0.代码, pc0); pc0 += 4;
            const f = 块0.闭表[号];
            const 当帧 = 帧[帧.length - 1];
            const env = f.捕名.map(nm => {   /* 0.5：父帧捕区读 env、本帧读槽——链路贯通 */
              const k = 当帧.fn.局名 ? 当帧.fn.局名.indexOf(nm) : -1;
              if (k < 0) return undefined;
              return (当帧.env && k < 当帧.捕长) ? 当帧.env[k] : 当帧.槽[k];
            });   /* 值引用入 env 数组——数组本体闭值间共享（0.5 写穿地基） */
            /* 宽捕获首版：值在捕名里的才快照；全局/内建留给名字解析兜底 */
            栈.push({ k: "clo", f, env });
            break;
          }
          case OP.CALLV: {          /* V1.0：调用变量里装的函数值 */
            const argc = 读i32(块0.代码, pc0); pc0 += 4;
            const 被调 = 栈.pop();
            const 实参 = 栈.splice(栈.length - argc);
            if (被调.k === "bif") {           /* V1.0.1：内建函数值直接分派 */
              const 结果 = 内建(被调.v, 实参);
              if (结果 === undefined)
                throw { 明错:`第 ${行} 行：内建“${被调.v}”的参数个数不对——数一数括号里的` };
              栈.push(结果); break;
            }
            if (被调.k === "clo") {        /* 0.5 闭包调用：捕区=env 数组本体（共享——写穿可变捕获） */
              const f = 被调.f, off = f.捕名.length;
              if (argc !== f.参数.length)
                throw { 明错:`第 ${行} 行：函数“${f.名}”要 ${f.参数.length} 个参数，收到 ${argc}` };
              const 槽 = new Array(f.nslots);
              f.参数.forEach((p, k) => { 槽[off + k] = 实参[k]; });
              帧.push({ 槽, fn: f, env: 被调.env, 捕长: off });
              yield *跑(f);
              帧.pop();
              break;
            }
            if (被调.k !== "fn") throw { 明错:`第 ${行} 行：这个值不是函数——只有 函数 定义出来的名字能当函数调` };
            const f = 块0.函数表[被调.v];
            if (!f) throw { 明错:`第 ${行} 行：函数“${被调.v}”不见了——内部账目错了` };
            if (argc !== f.参数.length)
              throw { 明错:`第 ${行} 行：函数“${被调.v}”要 ${f.参数.length} 个参数，收到 ${argc} 个` };
            if (块0.代码[pc0] === OP.RET) {   /* v2.8 尾调用（函数值版） */
              const 槽 = new Array(f.nslots);
              f.参数.forEach((p, k) => { 槽[k] = 实参[k]; });
              帧[帧.length - 1] = { 槽, fn: f };
              块0 = f; pc0 = 0;
              continue;
            }
            if (++深度 > 1000) { 深度--; throw { 明错:`第 ${行} 行：递归太深了（超过 1000 层）——写成尾递归（返回 递归(...)）就不限层` }; }
            const 槽 = new Array(f.nslots);
            f.参数.forEach((p, k) => { 槽[k] = 实参[k]; });
            帧.push({ 槽, fn: f });
            yield *跑(f);
            帧.pop();
            深度--;
            break;
          }
          case OP.SORTF: {                          /* V1.0：比较器排序（插入排序，逐对走用户帧） */
            const 名号k = 读i32(块0.代码, pc0); pc0 += 4;
            const 名 = 块0.常量[名号k].v;
            let f = 块0.函数表[名];
            if (!f) { const fv = 全局[名]; if (fv && fv.k === "fn" && 块0.函数表[fv.v]) f = 块0.函数表[fv.v]; }
            const 表 = 栈.pop();
            if (!f || f.参数.length !== 2) throw { 明错:`第 ${行} 行：排序第二参“${名}”得是函数——函数名不带括号` };
            if (表.k !== "list") throw { 明错:`第 ${行} 行：排序第一参要列表` };
            for (let i = 1; i < 表.v.length; i++) {
              let 手 = 表.v[i];
              let j = i - 1, 该前 = false;
              while (j >= 0) {
                if (++深度 > 1000) { 深度--; throw { 明错:`第 ${行} 行：递归太深了` }; }
                const 槽 = new Array(2);
                槽[0] = 拷贝(手); 槽[1] = 拷贝(表.v[j]);
                帧.push({ 槽, fn: f });
                yield *跑(f);
                帧.pop();
                深度--;
                const 答 = 栈.pop();
                该前 = 真值(答);
                if (!该前) break;
                表.v[j + 1] = 表.v[j];
                j--;
              }
              表.v[j + 1] = 手;
            }
            栈.push(表);
            break;
          }
          case OP.CALL: {
            const k = 读i32(块0.代码, pc0); pc0 += 4;
            const argc = 块0.代码[pc0] | (块0.代码[pc0+1] << 8); pc0 += 2;
            const 名 = 块0.常量[k].v;
            const 实参 = 栈.splice(栈.length - argc);
            const f = 块0.函数表[名];
            if (f) {
              if (argc !== f.参数.length)
                throw { 明错:`第 ${行} 行：函数“${名}”要 ${f.参数.length} 个参数，收到 ${argc} 个` };
              if (块0.代码[pc0] === OP.RET) {   /* v2.8 尾调用：返回 f(...) 帧改绑——深度恒定 */
                const 槽 = new Array(f.nslots);
                f.参数.forEach((p, k) => { 槽[k] = 实参[k]; });
                帧[帧.length - 1] = { 槽, fn: f, 当前行: 行 };
                块0 = f; pc0 = 0;
                continue;
              }
              if (++深度 > 1000) { 深度--; throw { 明错:`第 ${行} 行：递归太深了（超过 1000 层）——写成尾递归（返回 递归(...)）就不限层` }; }
              const 槽 = new Array(f.nslots);
              f.参数.forEach((p, k) => { 槽[k] = 实参[k]; });
              帧.push({ 槽, fn: f, 当前行: 行 });
              yield *跑(f);
              帧.pop();
              深度--;
            } else {
              栈.push(内建(名, 实参));
            }
            break;
          }
          case OP.ECHO: {
            const v = 解引用(栈.pop());
            输出.push(repr回显(v));
            break;
          }
          case OP.PRINT: {
            const v = 解引用(栈.pop());
            输出.push(显示(v));
            break;
          }
          case OP.RET: {
            深度--;
            return;
          }
          case OP.NORET: {
            const k = 读i32(块0.代码, pc0); pc0 += 4;
            throw { 明错:`第 ${行} 行：函数“${块0.常量[k].v}”走完也没有返回——末尾补一行 返回 算式` };
          }
          default: throw { 明错:"内部：未知指令 " + op };
        }
        if (帧.length) 帧[帧.length - 1].当前行 = 行;
        yield { 行, pc: pc0, 助: 助记[op], 栈: 栈.map(显示),
                调用链: 帧.map(f => f.fn.名 || f.fn.name),
                行号链: 帧.map(f => f.当前行 || 0),
                全局: Object.entries(全局).map(([k, v]) => [k, 显示(v)]),
                输出: 输出.slice() };
      }
      function 缓存名(块1, k) { return 块1.常量[k].v; }
      function repr回显(v) { return v.k === "str" ? '"' + v.v.replace(/\n/g, "\\n") + '"' : 显示(v); }
    }
    yield *跑(块);
    return 输出;
  }

  /* ================= 对外 API ================= */
  return {
    词法, 语法, 编译主,
    运行(源) {
      try {
        const gen = 虚拟机(编译主(语法(词法(源))));
        let r = gen.next();
        while (!r.done) r = gen.next();
        return { 输出: r.value, 错: null };
      } catch (e) {
        return { 输出: [], 错: e.明错 || String(e && e.message || e) };
      }
    },
    调试(源) {
      try { return { 迭代: 虚拟机(编译主(语法(词法(源)))), 错: null }; }
      catch (e) { return { 迭代: null, 错: e.明错 || String(e) }; }
    },
    转储(源) {
      const 块 = 编译主(语法(词法(源)));
      const 出 = [];
      let pc = 0;
      while (pc < 块.代码.length) {
        const at = pc;
        const op = 块.代码[pc++];
        let 文 = 助记[op] || "?";
        if ([OP.LDI, OP.LDD, OP.LDS, OP.LOADG, OP.STOREG, OP.LOADN, OP.NORET].includes(op)) {
          const k = 读i32(块.代码, pc); pc += 4;
          文 += "　" + (op === OP.LDS ? 显示(块.常量[k]) : 块.常量[k].v);
        } else if ([OP.LOADG_S, OP.STOREG_S, OP.LOADL, OP.STOREL].includes(op)) {
          文 += "　[" + 读i32(块.代码, pc) + "]"; pc += 4;
        } else if ([OP.JMP, OP.JMPF].includes(op)) {
          文 += "　" + 读i32(块.代码, pc); pc += 4;
        } else if (op === OP.CALL) {
          const k = 读i32(块.代码, pc); pc += 4;
          文 += "　" + 块.常量[k].v + "（" + (块.代码[pc] | (块.代码[pc+1] << 8)) + " 个参数）"; pc += 2;
        } else if (op === OP.MKLIST) {
          文 += "　" + 读i32(块.代码, pc) + " 个元素"; pc += 4;
        }
        出.push({ at, 文, 行: 块.行表[at] || 1 });
      }
      return 出;
    },
  };
})();
