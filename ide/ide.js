// ide.js —— 明语言 IDE v0.1：编辑引擎 + 统计补全 + 括号配对 + 工程文件管理
// 设计参照 VS Code / Trae：深色主题、文件树、标签页、底部面板、状态栏。

"use strict";

/* ================= 工程文件 ================= */

const 示例文件 = {
  "闭包链演示.ming":
`# 闭包链演示.ming —— 0.5 多层嵌套闭包（三机引擎同构）
# 函数体里再定义函数，内层捕获外层变量——跨层引用。
# 浏览器引擎已移植闭包（0.5 对齐 10-21）：点运行直接看 6。
函数 外(甲)：
    函数 内(乙)：
        函数 里(丙)：
            返回 甲 + 乙 + 丙
        返回 里
    返回 内
一步 = 外(1)
二步 = 一步(2)
打印(二步(3))          # 6（VM 与 C 后端同值）
`,
  "闭拍.ming":
`# 闭拍.ming —— 一层闭包对拍（0.5 三机收录）
函数 外(甲)：
    函数 内(乙)：
        返回 甲 + 乙
    返回 内(10)
打印(外(5))            # 15
`,
  "全语句演示.ming":
`# 全语句演示.ming —— V0.4 全部语句类型一览（所有示例均为真实输出）
半径 = 5                          # 赋值（中文变量名）
打印 半径 乘 半径 乘 3.14          # 打印语句
打印 2^10                         # 乘方（右结合）
打印 3 大于 2                     # 中文比较词
打印 若 3 > 2 则 10 否则 20       # 单行若（表达式）
函数 立方(x) = x 乘 x 乘 x        # 单表达式函数定义
打印 立方(9)
函数 阶乘(n)：                    # 多行函数体（冒号块）
    若 n ≤ 1：
        返回 1
    返回 n 乘 阶乘(n - 1)         # 递归
打印 阶乘(15)
s = 0                            # 当循环（高斯求和）
j = 1
当 j ≤ 100：
    s = s + j
    j = j + 1
打印 s
k = 0                            # 直到 + 跳过 + 停
当 真：
    k = k + 1
    若 k > 10：
        停
    若 k % 2 == 0：
        跳过
    打印 k
`,
  "常量折叠演示.ming":
`# 常量折叠：纯常量在编译期就算掉——纸带上只剩答案
# 点右上「转储」看字节码：第一行只有一条「压入 3」
打印(1 + 2)
打印("文" + "本" + "合一")
打印(2 + 3 * 4)
# 除零不折：留给运行时诚实报错（铁律）
打印(1 / 0)
`,
  "尾递归演示.ming":
`# 尾递归：返回 递归(...) 的写法享受尾调用优化——帧改绑，深度恒定
# 这个十万层递归在旧版会报「递归太深（超过 1000 层）」，现在直接跑完
函数 倒数(甲)：
    若 甲 == 0：
        返回 0
    返回 倒数(甲 - 1)
打印(倒数(100000))
打印("十万层递归跑完，一次都没爆栈")
`,
  "高斯求和.ming":
`# 1 加到 100 = 5050
合计 = 0
j = 1
当 j ≤ 100：
    合计 = 合计 + j
    j = j + 1
打印 合计
`,
  "斐波那契.ming":
`# 迭代版斐波那契：第 20 项 = 6765
a = 1
b = 1
计 = 2
直到 计 >= 20：
    下一个 = a + b
    a = b
    b = 下一个
    计 = 计 + 1
打印 b
`,
  "递归阶乘.ming":
`# 阶乘：V0.2 起可定义，720 是明的纪念坐标
函数 阶乘(n) = 若 n ≤ 1 则 1 否则 n 乘 阶乘(n - 1)
打印 阶乘(6)
打印 阶乘(15)
`,
  "奇数打印.ming":
`# 打印 10 以内奇数：停 + 跳过 配合 当 真
k = 0
当 真：
    k = k + 1
    若 k > 10：
        停
    若 k % 2 == 0：
        跳过
    打印 k
`,  "数值数组演示.ming":
`# 数值数组演示.ming —— V3.3 数值数组+广播算术（浏览器里真跑，与终端同语义）
甲 = 转数组([1, 2, 3, 4])            # 列表 → 数值数组（一块内存、不装箱）
打印(甲)
打印(甲 * 2.5)                       # 数组 × 数：广播（逐元素）
打印(甲 + 转数组([10, 20, 30, 40]))   # 等长数组+数组
打印(甲 > 2)                         # 比较广播产 0/1 数组
打印(求和(甲 > 2))                    # 超过 2 的个数
甲[2] = 9                            # 数组下标存取（只能放数）
打印(甲[2])
打印(余弦(转数组([0.0, 1.5707963267948966, 3.141592653589793])))  # 批量三角`,
  "FOC演示.ming":
`# FOC演示.ming —— V3.3 电机控制四件（克拉克/帕克/逆帕克/SVPWM，浏览器真跑）
角 = 0.5
a = 余弦(角)
b = 余弦(角 - 2.0943951023931953)
c = 余弦(角 + 2.0943951023931953)
克 = 克拉克变([a], [b], [c])        # 等幅值 abc→αβ
打印("克拉克：α=", 克[0][0], " β=", 克[1][0])
帕 = 帕克变(克[0], 克[1], [角])      # αβ→dq（θ 同步出直流）
打印("帕克：d=", 帕[0][0], " q=", 帕[1][0], "（θ 同步时 d=幅值、q≈0——FOC 的魔法）")
逆 = 逆帕克变(帕[0], 帕[1], [角])
打印("逆帕克回：α=", 逆[0][0], " β=", 逆[1][0])
sv = SVPWM([1.0], [0.0], 12.0)     # 零序注入等效七段式
打印("SVPWM：Ta=", sv[0][0], " Tb=", sv[1][0], " Tc=", sv[2][0], " 扇区=", sv[3][0])
# 重件（FFT/频谱/FIR/IIR/卡尔曼）浏览器没有那颗心脏——回终端版跑`,
};


const 存储 = window.localStorage;
let 工程文件 = {};
try { 工程文件 = JSON.parse(存储.getItem("ming_文件") || "null") || {}; } catch (e) { 工程文件 = {}; }
/* v3.3（10-08）：首启不再强塞示例——给别人用时人家不看那种演示；
 * 想看的人点「载示例」钮一键载入（示例功能保留、默认不打扰）。 */
let 首启 = !Object.keys(工程文件).length;
let 当前文件 = 存储.getItem("ming_当前") || "";
if (!工程文件[当前文件]) 当前文件 = Object.keys(工程文件)[0] || "";

function 存工程() {
  存储.setItem("ming_文件", JSON.stringify(工程文件));
  存储.setItem("ming_当前", 当前文件);
}

/* ================= 词频统计 ================= */

let 学习计数 = {};
try { 学习计数 = JSON.parse(存储.getItem("ming_学习") || "null") || {}; } catch (e) { 学习计数 = {}; }

function 工程词频() {
  const 计 = {};
  const re = /[\u4e00-\u9fffA-Za-z_][\u4e00-\u9fffA-Za-z_0-9]*/g;
  for (const 内容 of Object.values(工程文件)) {
    for (const w of 内容.match(re) || []) 计[w] = (计[w] || 0) + 1;
  }
  return 计;
}
let 工程计数 = 工程词频();

function 词频(w) { return (词频种子[w] || 0) + (学习计数[w] || 0) + (工程计数[w] || 0); }

/* ================= DOM 引用 ================= */

const $ = (id) => document.getElementById(id);
const 编辑器 = $("编辑器"), 高亮层 = $("高亮层"), 行号层 = $("行号层"),
      补全框 = $("补全框"), 标签栏 = $("标签栏"), 文件树 = $("文件树"),
      面板 = $("面板"), 面板内容 = $("面板内容"), 状态栏 = $("状态栏"),
      迷你地图 = $("迷你地图"), 面包屑 = $("面包屑");

/* ---------- v0.3：活动栏（VS Code 左侧图标列） ---------- */
document.querySelectorAll(".活项").forEach((项) => {
  项.onclick = () => {
    document.querySelectorAll(".活项").forEach((x) => x.classList.remove("选中"));
    项.classList.add("选中");
    const act = 项.dataset.act;
    if (act === "调试") 面板开到("调试");
    else if (act === "资源") { 侧栏切到("资源视图"); }
    else if (act === "搜索") { 侧栏切到("搜索视图"); $("搜索框").focus(); }
    else 刷状态提示(`「${项.title}」下版上——资源管理器继续当班`);
  };
});
/* ---------- v0.9：全局搜索页（跨文件搜，VS Code 手感） ---------- */
function 侧栏切到(视图) {
  $("资源视图").style.display = 视图 === "资源视图" ? "" : "none";
  $("搜索视图").style.display = 视图 === "搜索视图" ? "" : "none";
  if (视图 === "资源视图") 渲染文件树();
  if (视图 === "搜索视图") { $("搜索框").value = ""; $("搜索统计").textContent = ""; $("搜索结果").innerHTML = ""; }
}
function 跳到行(行号) {                      /* 1-based：选中该行并滚到视野中央 */
  const 行们 = 编辑器.value.split("\n");
  let 位 = 0;
  for (let k = 0; k < 行号 - 1 && k < 行们.length; k++) 位 += 行们[k].length + 1;
  const 行长 = (行们[行号 - 1] || "").length;
  编辑器.focus();
  编辑器.setSelectionRange(位, 位 + 行长);
  const 行高 = 21, 目标 = (行号 - 1) * 行高 - 编辑器.clientHeight / 2;
  编辑器.scrollTop = Math.max(0, 目标);
  渲染全部();
}
function 全局搜索(词) {
  const 出 = $("搜索结果");
  出.innerHTML = "";
  if (!词) { $("搜索统计").textContent = ""; return; }
  let 文件数 = 0, 命中数 = 0;
  for (const [名, 内容] of Object.entries(工程文件)) {
    const 行们 = 内容.split("\n");
    const 文命中 = [];
    行们.forEach((行, i) => {
      let 起 = 0, 索;
      const 片 = [];
      while ((索 = 行.indexOf(词, 起)) !== -1 && 片.length < 20) { 片.push(索); 起 = 索 + 词.length; }
      if (片.length) {
        命中数 += 片.length;
        文命中.push({ 行: i + 1, 文本: 行, 片 });
      }
    });
    if (!文命中.length) continue;
    文件数++;
    const 组 = document.createElement("div");
    组.innerHTML = `<div style="padding:6px 8px 2px;color:#89b4fa;font-weight:600;font-size:12px">📄 ${名} <span style="color:#6c7086;font-weight:400">(${文命中.length})</span></div>`;
    文命中.forEach((m) => {
      const 行 = document.createElement("div");
      let html = 转义(m.文本);
      html = html.split(转义(词)).join(`<mark style="background:#f9e2af;color:#1e1e2e;border-radius:2px">${转义(词)}</mark>`);
      行.innerHTML = `<div style="padding:2px 8px 2px 20px;cursor:pointer;font-size:12px;color:#a6adc8;white-space:nowrap;overflow:hidden;text-overflow:ellipsis" onmouseover="this.style.background='#313244'" onmouseout="this.style.background=''"><span style="color:#6c7086;margin-right:6px">${m.行}</span>${html}</div>`;
      行.querySelector("div").onclick = () => { 打开文件(名); setTimeout(() => 跳到行(m.行), 30); };
      组.appendChild(行);
    });
    出.appendChild(组);
  }
  $("搜索统计").textContent = 命中数 ? `${命中数} 个结果 · ${文件数} 个文件` : "没搜到——换个词试试";
}
$("搜索框").addEventListener("input", () => 全局搜索($("搜索框").value.trim()));

/* ---------- v0.9.1：自定义代码可视化（对标图码 totuma.cn）----------
 * 左：代码区当前行高亮 · 右：变量实时面板 · 上：步骤字幕 · 底：播放/暂停/上一步/下一步/进度条 */
let 可视态 = null;    /* {步列表, i, 播放器} */
function 可视采步() {
  保存当前();
  const 行码 = (工程文件[当前文件] || "").split("\n");
  const 步列表 = [];
  let 上行 = null, 全局 = [], 输出 = [], 错 = null;
  try {
    const 迭代 = 明.调试(工程文件[当前文件] || "").迭代;
    let r;
    while (!(r = 迭代.next()).done) {
      const v = r.value;
      if (v.输出) 输出 = v.输出;
      if (上行 === null || v.行 !== 上行) {         /* 首条 yield = 该行执行前现场 */
        上行 = v.行;
        全局 = v.全局;
        步列表.push({ 行: v.行, 变量: v.全局.map(([k, x]) => [k, String(x)]), 输出: [...输出],
                      调用链: v.调用链 || [], 行号链: v.行号链 || [] });
      }
    }
  } catch (e) { 错 = e.明错 || e.message; }
  步列表.push({ 行: null, 变量: 全局.map(([k, x]) => [k, String(x)]), 输出: [...输出], 完: true, 错 });
  return { 步列表, 行码 };
}
function 可视字幕(i, 步) {
  const 前 = 可视态.步列表[i - 1];
  let 话 = `第 ${i}/${可视态.步列表.length - 1} 步`;
  if (!步.完) {
    const 行文 = (可视态.行码[步.行 - 1] || "").trim().slice(0, 40);
    话 += ` · 即将执行第 ${步.行} 行：${行文}`;
  } else 话 += ` · 程序结束`;
  if (前) {
    const 旧 = new Map(前.变量), 变化 = [];
    for (const [k, x] of 步.变量) if (旧.get(k) !== x) 变化.push(`${k} ← ${x}`);
    if (前.输出.length < 步.输出.length) 变化.push(`打印了「${步.输出[步.输出.length - 1]}」`);
    if (变化.length) 话 += `　⟶ 刚发生：${变化.join("，")}`;
  }
  return 话;
}
function 可视刷() {
  const { 步列表, 行码 } = 可视态, i = 可视态.i, 步 = 步列表[i];
  /* 代码区 */
  const 代码区 = 面板内容.querySelector("#可视代码");
  代码区.innerHTML = 行码.map((行, k) =>
    `<div style="padding:1px 8px;white-space:pre;font-family:Consolas,monospace;font-size:12.5px;${k + 1 === 步.行 ? "background:#f9e2af33;border-left:3px solid #f9e2af;color:#f9e2af;" : "border-left:3px solid transparent;color:#a6adc8;"}">${转义(行) || " "}</div>`).join("");
  const 当前 = 代码区.children[步.行 ? 步.行 - 1 : 行码.length - 1];
  if (当前) 当前.scrollIntoView({ block: "nearest" });
  /* 调用栈面板（图码对标：递归栈看得见） */
  const 栈链 = (步.调用链 || []).slice().reverse();
  面板内容.querySelector("#可视栈").innerHTML = 栈链.length
    ? 栈链.map((名, k) => `<div style="padding:2px 10px;font-size:12px;border-left:3px solid ${k === 0 ? "#f9e2af" : "#89b4fa"};color:#cdd6f4">${k === 0 ? "▶ " : "　".repeat(k) + "↳ "}<span style="color:#89b4fa">${转义(名)}</span>${(步.行号链 && 步.行号链[栈链.length - 1 - k]) ? ` <span style="color:#6c7086">第 ${步.行号链[栈链.length - 1 - k]} 行</span>` : ""}</div>`).join("")
    : `<div style="color:#6c7086;font-size:12px;padding:6px 10px">（顶层执行）</div>`;
  /* 变量面板 */
  面板内容.querySelector("#可视变量").innerHTML = 步.变量.length
    ? 步.变量.map(([k, x]) => `<div style="display:flex;justify-content:space-between;padding:3px 10px;border-bottom:1px solid #313244;font-size:12.5px"><span style="color:#89b4fa">${转义(k)}</span><span style="color:#a6e3a1;font-family:Consolas,monospace">${转义(x).slice(0, 40)}</span></div>`).join("")
    : `<div style="color:#6c7086;font-size:12px;padding:10px">（还没变量）</div>`;
  /* 输出与字幕 */
  面板内容.querySelector("#可视输出").textContent = 步.输出.length ? 步.输出.join("\n") : "（无输出）";
  面板内容.querySelector("#可视字幕").textContent = 可视字幕(i, 步) + (步.错 ? `　✕ ${步.错}` : "");
  /* 控件状态 */
  面板内容.querySelector("#可视进度").value = i;
  面板内容.querySelector("#可视播放").textContent = 可视态.播放器 ? "⏸ 暂停" : "▶ 播放";
}
function 可视跳(d) {
  可视态.i = Math.max(0, Math.min(可视态.步列表.length - 1, 可视态.i + d));
  可视刷();
}
function 可视播放切() {
  if (可视态.播放器) { clearInterval(可视态.播放器); 可视态.播放器 = null; }
  else 可视态.播放器 = setInterval(() => {
    if (可视态.i >= 可视态.步列表.length - 1) { clearInterval(可视态.播放器); 可视态.播放器 = null; 可视刷(); return; }
    可视态.i++; 可视刷();
  }, 750);
  可视刷();
}
function 渲染可视化() {
  面板.style.height = "62%";                 /* 图码式要大舞台 */
  保存当前();
  let 采;
  try { 采 = 可视采步(); }
  catch (e) {
    面板内容.innerHTML = `<div class="面板标题">🎬 自定义代码可视化</div><div class="问题">✕ ${e.明错 || e.message}</div>`;
    return;
  }
  可视态 = { 步列表: 采.步列表, 行码: 采.行码, i: 0, 播放器: null };
  面板内容.innerHTML =
    `<div class="面板标题">🎬 自定义代码可视化 · ${当前文件} <span class="统计">（对标图码：代码执行过程逐步动画）</span></div>` +
    `<div style="display:flex;gap:8px;height:300px">` +
      `<div style="flex:1.4;overflow:auto;background:#11111b;border:1px solid #45475a;border-radius:6px" id="可视代码"></div>` +
      `<div style="flex:1;display:flex;flex-direction:column;gap:6px">` +
        `<div style="height:28%;overflow:auto;background:#11111b;border:1px solid #45475a;border-radius:6px" id="可视栈"></div>` +
        `<div style="flex:1;overflow:auto;background:#11111b;border:1px solid #45475a;border-radius:6px" id="可视变量"></div>` +
        `<div style="height:26%;overflow:auto;background:#11111b;border:1px solid #45475a;border-radius:6px;padding:6px 10px;font-family:Consolas,monospace;font-size:12px;color:#a6e3a1" id="可视输出"></div>` +
      `</div>` +
    `</div>` +
    `<div style="color:#f9e2af;font-size:12.5px;padding:6px 2px;min-height:20px" id="可视字幕"></div>` +
    `<div style="display:flex;gap:8px;align-items:center">` +
      `<button class="按钮" id="可视上步">⏮ 上一步</button>` +
      `<button class="按钮" id="可视播放">▶ 播放</button>` +
      `<button class="按钮" id="可视下步">⏭ 下一步</button>` +
      `<input type="range" id="可视进度" min="0" max="${采.步列表.length - 1}" value="0" style="flex:1">` +
    `</div>`;
  面板内容.querySelector("#可视上步").onclick = () => 可视跳(-1);
  面板内容.querySelector("#可视下步").onclick = () => 可视跳(1);
  面板内容.querySelector("#可视播放").onclick = 可视播放切;
  面板内容.querySelector("#可视进度").oninput = (e) => { 可视态.i = +e.target.value; 可视刷(); };
  可视刷();
}

function 刷状态提示(话) {
  const 原 = 状态栏.innerHTML;
  状态栏.innerHTML = `<span>${话}</span><span class="增长"></span><span>明 v3.0</span>`;
  setTimeout(() => { if (状态栏.innerHTML.includes(话)) 状态栏.innerHTML = 原; }, 2500);
}

/* ---------- v0.3：面包屑（文件路径 + 光标行） ---------- */
function 渲染面包屑() {
  const 至 = 编辑器.selectionStart;
  const 行 = 编辑器.value.slice(0, 至).split("\n").length;
  面包屑.innerHTML =
    `<span class="路">明语言 ›</span>` +
    `<span class="节">${当前文件 || "未命名.ming"}</span>` +
    `<span class="路">›</span><span class="光标行">第 ${行} 行</span>`;
}

/* ---------- v0.3：迷你地图（右缘缩略图，点哪跳哪） ---------- */
function 渲染迷你地图() {
  const c = 迷你地图, ctx = c.getContext("2d");
  const 行们 = 编辑器.value.split("\n");
  const 行高 = 3, 总高 = 行们.length * 行高 + 20;
  if (c.height !== 总高) c.height = Math.max(总高, 50);
  ctx.clearRect(0, 0, c.width, c.height);
  ctx.fillStyle = "rgba(212,162,78,.55)";           // 明金棕笔触
  行们.forEach((s, i) => {
    const w = Math.min(c.width - 10, s.replace(/\s+$/, "").length * 1.1);
    if (w > 1) ctx.fillRect(5, 8 + i * 行高, w, 1.6);
  });
  // 视口指示条
  const 视 = 编辑器.parentElement;
  const 比例 = 视.clientHeight ? 编辑器.scrollHeight / 视.clientHeight : 1;
  if (比例 > 1) {
    const 顶 = 编辑器.scrollTop / 编辑器.scrollHeight * c.height;
    const 高 = c.height / 比例;
    ctx.fillStyle = "rgba(255,255,255,.12)";
    ctx.fillRect(0, 顶, c.width, Math.max(高, 12));
  }
}
迷你地图.onclick = (e) => {
  const r = 迷你地图.getBoundingClientRect();
  const 比例 = (e.clientY - r.top) / Math.max(编辑器.scrollHeight, 1);
  编辑器.scrollTop = 比例 * 编辑器.scrollHeight * 1.0 - 80;
  编辑器.focus();
};

/* ================= 高亮 ================= */

function 转义(s) { return s.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;"); }

const 标识符re = /[\u4e00-\u9fffA-Za-z_][\u4e00-\u9fffA-Za-z_0-9]*/y;

function 高亮(源) {
  let out = "", i = 0;
  const n = 源.length;
  while (i < n) {
    const c = 源[i];
    if (c === "#") {                                  // 注释
      let j = 源.indexOf("\n", i); if (j < 0) j = n;
      out += `<span class="t注释">${转义(源.slice(i, j))}</span>`; i = j; continue;
    }
    if (c === '"' || c === "“") {                     // 字符串（V0.5 预留高亮）
      let j = i + 1;
      while (j < n && 源[j] !== (c === '"' ? '"' : "”") && 源[j] !== "\n") j++;
      if (j < n && 源[j] !== "\n") j++;
      out += `<span class="t字符串">${转义(源.slice(i, j))}</span>`; i = j; continue;
    }
    if (/[0-9０-９]/.test(c)) {                       // 数字
      let j = i + 1;
      while (j < n && /[0-9０-９.]/.test(源[j])) j++;
      out += `<span class="t数字">${转义(源.slice(i, j))}</span>`; i = j; continue;
    }
    if (/[\u4e00-\u9fffA-Za-z_]/.test(c)) {           // 标识符/关键词
      标识符re.lastIndex = i;
      const m = 标识符re.exec(源);
      const w = m[0], 之后 = 源.slice(m.index + w.length).match(/^[ \t]*/)[0];
      let cls = "t变量";
      if (保留字集.has(w)) cls = "t保留字";
      else if (运算词集.has(w)) cls = "t运算词";
      else if (内建集.has(w) || 源[m.index + w.length + 之后.length] === "(") cls = "t函数";
      out += `<span class="${cls}">${转义(w)}</span>`; i = m.index + w.length; continue;
    }
    if ("+-*/%^<>=!≤≥≠()（）[]{}，,:：".includes(c)) {  // 运算符与标点
      out += `<span class="t符号">${转义(c)}</span>`; i++; continue;
    }
    out += 转义(c); i++;
  }
  return out + "\n";
}

/* ================= 渲染 ================= */

let 缩进用Tab = false;

function 渲染行号(文本) {
  const 行数 = 文本.split("\n").length;
  let html = "";
  for (let i = 1; i <= 行数; i++) html += i + "\n";
  行号层.textContent = html;
}

function 渲染全部() {
  高亮层.innerHTML = 高亮(编辑器.value);
  渲染行号(编辑器.value);
  渲染状态栏();
  渲染面包屑();
  渲染迷你地图();
}

function 渲染状态栏() {
  const 至 = 编辑器.selectionStart;
  const 前 = 编辑器.value.slice(0, 至);
  const 行 = 前.split("\n").length;
  const 列 = 至 - 前.lastIndexOf("\n");
  const 学过 = Object.values(学习计数).reduce((a, b) => a + b, 0);
  状态栏.innerHTML =
    `<span>${当前文件}</span><span class="增长"></span>` +
    `<span>行 ${行}，列 ${列}</span><span class="增长"></span>` +
    `<span>明 v3.0</span><span class="增长"></span>` +
    `<span>词库 ${词库.length} 词 · 语料统计 ${Object.keys(工程计数).length} 词 · 学习 ${学过} 次</span>`;
}

/* ================= 文件树与标签页 ================= */

/* ---------- V1.0.1：打开 / 保存到电脑（File API） ---------- */
function 保存到电脑(名, 内容) {
  const 团 = new Blob([内容], { type: "text/plain;charset=utf-8" });
  const a = document.createElement("a");
  a.href = URL.createObjectURL(团);
  a.download = 名.endsWith(".ming") ? 名 : 名 + ".ming";
  document.body.appendChild(a); a.click();
  setTimeout(() => { URL.revokeObjectURL(a.href); a.remove(); }, 400);
  刷状态提示(`已保存 ${a.download} 到你的电脑（下载目录）`);
}
document.getElementById("保存文件钮").onclick = () => {
  保存当前();
  保存到电脑(当前文件, 工程文件[当前文件] || "");
};
document.getElementById("打开文件钮").onclick = () => document.getElementById("打开输入").click();
document.getElementById("打开输入").onchange = (e) => {
  const 文件们 = [...e.target.files];
  let 待读 = 文件们.length;
  文件们.forEach((f) => {
    const 读手 = new FileReader();
    读手.onload = () => {
      工程文件[f.name] = String(读手.result);
      存工程(); 工程计数 = 工程词频();
      打开文件(f.name);
      if (--待读 === 0) { 渲染文件树(); 刷状态提示(`已打开 ${文件们.length} 个文件`); }
    };
    读手.readAsText(f, "utf-8");
  });
  e.target.value = "";
};

function 渲染文件树() {
  文件树.innerHTML = "";
  for (const 名 of Object.keys(工程文件)) {
    const d = document.createElement("div");
    d.className = "文件项" + (名 === 当前文件 ? " 选中" : "");
    d.textContent = 名;
    d.onclick = () => { 打开文件(名); };
    文件树.appendChild(d);
  }
}

function 渲染标签页() {
  标签栏.innerHTML = "";
  const t = document.createElement("div");
  t.className = "标签 选中";
  t.innerHTML = `<span>${当前文件}</span><span class="关闭">×</span>`;
  t.querySelector(".关闭").onclick = (e) => {
    e.stopPropagation();
    delete 工程文件[当前文件];
    存工程(); 工程计数 = 工程词频();
    当前文件 = Object.keys(工程文件)[0] || "";
    if (!当前文件) { 新建文件("未命名.ming"); return; }
    打开文件(当前文件);
  };
  标签栏.appendChild(t);
}

function 打开文件(名) {
  保存当前(); 当前文件 = 名;
  编辑器.value = 工程文件[名];
  存工程(); 渲染文件树(); 渲染标签页(); 渲染全部(); 隐藏补全();
  编辑器.focus();
}
function 保存当前() { if (当前文件) 工程文件[当前文件] = 编辑器.value; }

function 新建文件(名) {
  if (!名) return;
  if (!名.endsWith(".ming")) 名 += ".ming";
  if (!工程文件[名]) 工程文件[名] = "# " + 名 + "\n";
  保存当前(); 当前文件 = 名;
  存工程(); 工程计数 = 工程词频();
  渲染文件树(); 渲染标签页(); 渲染全部();
  编辑器.focus();
}

$("新建文件").onclick = () => {
  const 名 = prompt("文件名（自动补 .ming）：");
  if (名) 新建文件(名);
};

$("载示例钮").onclick = () => {
  保存当前();
  for (const [名, 内容] of Object.entries(示例文件))
    if (!工程文件[名]) 工程文件[名] = 内容;
  当前文件 = Object.keys(示例文件)[0];
  存工程(); 工程计数 = 工程词频();
  编辑器.value = 工程文件[当前文件] || "";
  渲染文件树(); 渲染标签页(); 渲染全部();
  刷状态提示("示例已载入——不要就右键删，不影响别人");
};

/* ================= 补全引擎 ================= */

const 拼音表 = 词库.map(x => ({ w: x.w, cat: x.cat, py: x.py, 首字母: "" }));
const 首字母表 = {
  若:"r", 则:"z", 否则:"fz", 函数:"hs", 返回:"fh", 真:"z", 假:"j", 当:"d",
  直到:"zd", 停:"t", 跳过:"tg", 打印:"dy", 且:"q", 并且:"bq", 或:"h",
  或者:"hz", 非:"f", 加:"j", 减:"j", 乘:"c", 除以:"cy", 整除:"zc",
  模:"m", 乘方:"cf", 大于:"dy", 小于:"xy", 等于:"dy", 不等于:"bdy",
  不大于:"bdy", 不小于:"bxy", 阶乘:"jc", 半径:"bj", 立方:"lf", 分级:"fj",
  最大:"zd", 绝对值:"jdz", 斜边:"xb", 合计:"hj", 计:"j", 下一个:"xyg",
  斐波那契:"fbnq", 平方:"pf", 奇数:"qs", 质数:"zs", 结果:"jg", 计数:"js",
};
for (const x of 拼音表) x.首字母 = 首字母表[x.w] || x.py[0] || "";

let 补全态 = null;   // {项列表, 选中, 起点}

function 当前前缀() {
  const 至 = 编辑器.selectionStart;
  const 前 = 编辑器.value.slice(0, 至);
  const m = 前.match(/[\u4e00-\u9fffA-Za-z_][\u4e00-\u9fffA-Za-z_0-9]*$/);
  return m ? { 文本: m[0], 起点: 至 - m[0].length } : null;
}

function 候选(查询) {
  const q = 查询.文本;
  const 表 = [];
  for (const x of 拼音表) {
    if (x.w === q) continue;                          // 已打完整的词不用补自己
    let s = 0;
    if (x.w.startsWith(q)) s = 100;                   // 词前缀
    else if (x.py.startsWith(q)) s = 80;              // 全拼
    else if (x.首字母.startsWith(q)) s = 70;          // 拼音首字母：j → 阶乘
    else if (q.length >= 2 && x.w.includes(q)) s = 40; // 包含
    if (s === 0) continue;
    const f = 词频(x.w);
    表.push({ w: x.w, cat: x.cat, py: x.py, f, s });
  }
  表.sort((a, b) => (b.s - a.s) || (b.f - a.f) || (a.w.length - b.w.length));
  return 表.slice(0, 8);
}

function 显示补全() {
  const q = 当前前缀();
  if (!q) { 隐藏补全(); return; }
  const 表 = 候选(q);
  if (!表.length) { 隐藏补全(); return; }
  补全态 = { 项列表: 表, 选中: 0, 起点: q.起点 };
  补全框.innerHTML = 表.map((x, i) =>
    `<div class="补全项${i === 0 ? " 选中" : ""}" data-i="${i}">` +
    `<span class="词">${x.w}</span><span class="拼音">${x.py}</span>` +
    `<span class="类 ${x.cat}">${x.cat}</span>` +
    `<span class="频"><i style="width:${Math.min(100, x.f * 3)}px"></i>${x.f}</span></div>`
  ).join("");
  const { x, y } = 光标坐标(q.起点);
  补全框.style.left = Math.min(x, 编辑器.parentElement.clientWidth - 300) + "px";
  补全框.style.top = (y + 22) + "px";
  补全框.classList.remove("隐藏");
  补全框.querySelectorAll(".补全项").forEach(el => {
    el.onmousedown = (e) => { e.preventDefault(); 采纳补全(+el.dataset.i); };
  });
}
function 隐藏补全() { 补全态 = null; 补全框.classList.add("隐藏"); }

function 移动选中(d) {
  if (!补全态) return;
  补全态.选中 = (补全态.选中 + d + 补全态.项列表.length) % 补全态.项列表.length;
  补全框.querySelectorAll(".补全项").forEach((el, i) =>
    el.classList.toggle("选中", i === 补全态.选中));
  补全框.querySelector(".补全项.选中")?.scrollIntoView({ block: "nearest" });
}

function 采纳补全(i) {
  if (!补全态) return;
  const 项 = 补全态.项列表[i ?? 补全态.选中];
  const 起点 = 补全态.起点, 终点 = 编辑器.selectionStart;
  编辑器.focus();
  编辑器.setSelectionRange(起点, 终点);
  document.execCommand("insertText", false, 项.w);
  学习计数[项.w] = (学习计数[项.w] || 0) + 1;        // 统计学习：越用越靠前
  存储.setItem("ming_学习", JSON.stringify(学习计数));
  隐藏补全(); 渲染全部();
}

/* 光标像素坐标（镜像法） */
const 镜像 = document.createElement("div");
镜像.className = "镜像";
document.body.appendChild(镜像);
function 光标坐标(至) {
  const s = getComputedStyle(编辑器);
  镜像.style.font = s.font; 镜像.style.lineHeight = s.lineHeight;
  镜像.style.width = 编辑器.clientWidth + "px";
  镜像.style.whiteSpace = "pre"; 镜像.style.wordWrap = "normal";
  镜像.textContent = 编辑器.value.slice(0, 至 === undefined ? 编辑器.selectionStart : 至);
  const sp = document.createElement("span");
  sp.textContent = "\u200b"; 镜像.appendChild(sp);
  return { x: sp.offsetLeft - 编辑器.scrollLeft, y: sp.offsetTop - 编辑器.scrollTop };
}

/* ================= 括号配对与缩进 ================= */

const 配对 = { "(": ")", "[": "]", "{": "}", "（": "）", "“": "”", '"': '"' };
const 闭集 = { ")": 1, "]": 1, "}": 1, "）": 1, "”": 1, '"': 1 };

function 行缩进(文本, 位置) {
  const 行首 = 文本.lastIndexOf("\n", 位置 - 1) + 1;
  const m = 文本.slice(行首, 位置).match(/^[ \t]*/);
  return m ? m[0] : "";
}

function 处理按键(e) {
  if (补全态) {
    if (e.key === "ArrowDown") { e.preventDefault(); 移动选中(1); return; }
    if (e.key === "ArrowUp")   { e.preventDefault(); 移动选中(-1); return; }
    if (e.key === "Enter" || e.key === "Tab") { e.preventDefault(); 采纳补全(); return; }
    if (e.key === "Escape")    { 隐藏补全(); return; }
  }
  if (e.ctrlKey && e.key === " ") { e.preventDefault(); CtrlSpace补全(); return; }
  if (e.ctrlKey && e.key === "`") { e.preventDefault(); 切换面板(); return; }

  const t = 编辑器, 有选 = t.selectionStart !== t.selectionEnd;

  // Tab / Shift+Tab：缩进
  if (e.key === "Tab") {
    e.preventDefault();
    const s = t.selectionStart, en = t.selectionEnd;
    if (e.shiftKey || (有选 && t.value.slice(s, en).includes("\n"))) {
      const 行首 = t.value.lastIndexOf("\n", s - 1) + 1;
      const 行尾 = t.value.indexOf("\n", en) < 0 ? t.value.length : t.value.indexOf("\n", en);
      const 块 = t.value.slice(行首, 行尾).split("\n")
        .map(l => e.shiftKey ? l.replace(/^ {1,4}/, "") : "    " + l).join("\n");
      t.setSelectionRange(行首, 行尾);
      document.execCommand("insertText", false, 块);
      t.setSelectionRange(行首, 行首 + 块.length);
    } else {
      document.execCommand("insertText", false, "    ");
    }
    渲染全部(); return;
  }

  // 括号/引号自动配对
  if (配对[e.key] && !e.ctrlKey && !e.altKey) {
    e.preventDefault();
    const 闭 = 配对[e.key];
    if (有选) {
      const s = t.selectionStart, en = t.selectionEnd;
      const 段 = t.value.slice(s, en);
      t.setSelectionRange(s, en);
      document.execCommand("insertText", false, e.key + 段 + 闭);
      t.setSelectionRange(s + 1, s + 1 + 段.length);   // 选中包住的内容
    } else {
      document.execCommand("insertText", false, e.key + 闭);
      t.selectionStart = t.selectionEnd = t.selectionStart - 1;
    }
    渲染全部(); return;
  }
  // 输闭括号：与下一字符相同则跨过
  if (闭集[e.key] && !有选 && t.value[t.selectionStart] === e.key) {
    e.preventDefault();
    t.selectionStart = t.selectionEnd = t.selectionStart + 1;
    return;
  }
  // 空对间退格：一起删
  if (e.key === "Backspace" && !有选 && t.selectionStart > 0) {
    const 前 = t.value[t.selectionStart - 1], 后 = t.value[t.selectionStart];
    if (配对[前] && 配对[前] === 后) {
      e.preventDefault();
      t.selectionStart = t.selectionStart - 1;
      t.selectionEnd = t.selectionStart + 2;
      document.execCommand("insertText", false, "");
      渲染全部(); return;
    }
  }
  // 回车：自动缩进 + 括号间开新行
  if (e.key === "Enter" && !e.ctrlKey && !e.altKey) {
    const s = t.selectionStart;
    const 前 = t.value[s - 1], 后 = t.value[s];
    let 缩 = 行缩进(t.value, s);
    const 当前行首 = t.value.lastIndexOf("\n", s - 1) + 1;
    const 当前行 = t.value.slice(当前行首, s);
    if (/[：:{(（]$/.test(当前行.trimEnd())) 缩 += "    ";
    let 插入;
    if (配对[前] && 配对[前] === 后) {
      插入 = "\n" + 缩 + "\n" + 行缩进(t.value, s);
      e.preventDefault();
      document.execCommand("insertText", false, 插入);
      t.selectionStart = t.selectionEnd = s + 1 + 缩.length;
    } else {
      e.preventDefault();
      document.execCommand("insertText", false, "\n" + 缩);
    }
    渲染全部(); return;
  }
}

function CtrlSpace补全() {
  const 表 = 拼音表.map(x => ({ ...x, f: 词频(x.w) }))
    .sort((a, b) => (b.f - a.f) || (a.w.length - b.w.length)).slice(0, 8);
  补全态 = { 项列表: 表, 选中: 0, 起点: 编辑器.selectionStart };
  补全框.innerHTML = 表.map((x, i) =>
    `<div class="补全项${i === 0 ? " 选中" : ""}" data-i="${i}">` +
    `<span class="词">${x.w}</span><span class="拼音">${x.py}</span>` +
    `<span class="类 ${x.cat}">${x.cat}</span>` +
    `<span class="频"><i style="width:${Math.min(100, x.f * 3)}px"></i>${x.f}</span></div>`
  ).join("");
  const { x, y } = 光标坐标();
  补全框.style.left = Math.min(x, 编辑器.parentElement.clientWidth - 300) + "px";
  补全框.style.top = (y + 22) + "px";
  补全框.classList.remove("隐藏");
  补全框.querySelectorAll(".补全项").forEach(el => {
    el.onmousedown = (e) => { e.preventDefault(); 采纳补全(+el.dataset.i); };
  });
}

/* ================= 检查器 ================= */

function 检查(源) {
  const 问题 = [];
  const 栈 = [];
  const 对闭 = { ")": "(", "]": "[", "}": "}", "）": "（" };
  const 开名 = { "(": "小括号 (", "[": "方括号 [", "{": "花括号 {", "（": "全角括号 （" };
  const 行 = (i) => 源.slice(0, i).split("\n").length;
  for (let i = 0; i < 源.length; i++) {
    const c = 源[i];
    if (c === "#") { const j = 源.indexOf("\n", i); i = j < 0 ? 源.length : j; continue; }
    if (c === "(" || c === "[" || c === "{" || c === "（") 栈.push({ c, i });
    else if (对闭[c]) {
      if (!栈.length || 栈[栈.length - 1].c !== 对闭[c]) {
        问题.push(`第 ${行(i)} 行：多余的闭括号 ${c} —— 删掉它，或检查上面是不是漏了开括号`);
        栈.length = 0; break;
      }
      栈.pop();
    }
  }
  if (栈.length) {
    const u = 栈[栈.length - 1];
    问题.push(`第 ${行(u.i)} 行：${开名[u.c]} 没有闭合 —— 补上它的另一半`);
  }
  return 问题;
}

function 跑检查器() {
  保存当前();
  const 问题 = 检查(工程文件[当前文件] || "");
  面板内容.innerHTML =
    `<div class="面板标题">检查器 · ${当前文件}</div>` +
    (问题.length
      ? 问题.map(p => `<div class="问题">✗ ${p}</div>`).join("")
      : `<div class="没问题">✓ 括号全部配对，未发现问题</div>`) +
    `<div class="面板标题" style="margin-top:14px">语料统计</div>` +
    `<div class="统计">本文件 ${(工程文件[当前文件] || "").length} 字符 · ` +
    `工程 ${Object.keys(工程文件).length} 个文件 · ` +
    `统计到 ${Object.keys(工程计数).length} 个不同的词</div>`;
}

/* ================= 底部面板 ================= */

let 面板页 = "运行";
let 调试器 = null;   /* {迭代, 纸带, 行号表, 输出} */

function 编当前() {
  保存当前();
  return 明.编译主(明.语法(明.词法(工程文件[当前文件] || "")));
}

function 切换面板() {
  面板.classList.toggle("隐藏");
  if (!面板.classList.contains("隐藏")) 刷面板();
}
function 面板开到(页) {                    /* v0.3：活动栏直达某页 */
  if (页 !== "可视化") 面板.style.height = "";  /* 离开可视化恢复常规高度 */
  if (面板.classList.contains("隐藏")) 面板.classList.remove("隐藏");
  面板页 = 页;
  document.querySelectorAll(".面板页签").forEach((x) =>
    x.classList.toggle("选中", x.dataset.page === 页));
  刷面板();
}
function 刷面板() {
  if (面板页 === "检查") 跑检查器();
  else if (面板页 === "运行") 渲染运行页();
  else if (面板页 === "调试") 渲染调试页();
  else if (面板页 === "可视化") 渲染可视化(); else {
    面板内容.innerHTML =
      `<div class="面板标题">IDE 更新日志</div>` +
      `<div class="统计">ide v2.0（对应明 v2.0）<br>` +
      `· 📂 打开 / 💾 保存——.ming 文件进真电脑，不再是只进不出<br>` +
      `· 补全词库补齐标准库 185 内建（含网络卷）· 尾调用不限层（读/读数/排序/拼合……打 du 出 读）· 积木视图退役<br>` +
      `· 🎬 自定义代码可视化：当前行高亮 × 变量面板 × 递归调用栈 × 步骤字幕 × 播放控制（对标图码）<br>` +
      `· 🔍 全局搜索 · 🧩 积木视图 · 字典全套 · 标准库 185 内建（含网络卷）· 尾调用不限层 · 字符串插值 · 函数当值<br>` +
      `ide v0.4（对应明 v0.9）<br>` +
      `· VS Code 化：活动栏（图标列）、面包屑、迷你地图（点哪跳哪）<br>` +
      `· 状态栏改标准 VS Code 蓝；活动栏可直达调试面板<br>` +
      `ide v0.2（对应明 v0.6）<br>` +
      `· 单步调试 × 命令面板<br>` +
      `ide v0.1（对应明 v0.4）<br>` +
      `· 括号/引号自动配对；统计补全；词频学习；冒号自动缩进；文件树</div>`;
  }
}
function 渲染运行页() {
  const t0 = performance.now();
  const r = 明.运行(工程文件[当前文件] || "");
  const 毫 = (performance.now() - t0).toFixed(1);
  面板内容.innerHTML =
    `<div class="面板标题">▶ 运行 · ${当前文件} <span class="统计">（浏览器内 JS 引擎 0.5 · ${毫}ms｜闭包链已移植）</span></div>` +
    `<pre class="输出区" id="运行输出"></pre>` +
    (r.错 ? `<div class="问题">✕ ${r.错}</div>` : `<div class="统计">✓ 程序结束，共 ${r.输出.length} 行输出</div>`) +
    `<button class="按钮" id="再跑">▶ 再跑一次</button>`;
  面板内容.querySelector("#运行输出").textContent = r.输出.join("\n") || "（无输出）";
  面板内容.querySelector("#再跑").onclick = 渲染运行页;
}

function 渲染调试页() {
  保存当前();
  调试器 = null;
  面板内容.innerHTML =
    `<div class="面板标题">⨂ 单步调试 · ${当前文件}</div>` +
    `<div class="调试工具条">
       <button class="按钮" id="调重置">⟲ 重置</button>
       <button class="按钮" id="调单步">⏭ 单步（执行一条指令）</button>
       <button class="按钮" id="调百步">⏩ 跑 100 条</button>
     </div>` +
    `<div class="统计" id="调状态">点"重置"开始；每条指令执行后可查看栈与全局变量</div>` +
    `<div class="调试三栏">
       <div><div class="面板标题" style="font-size:11px">纸带（-b 同款）</div><pre class="纸带区" id="调纸带"></pre></div>
       <div><div class="面板标题" style="font-size:11px">栈（顶在上）</div><pre class="纸带区" id="调栈"></pre></div>
       <div><div class="面板标题" style="font-size:11px">全局变量</div><pre class="纸带区" id="调全局"></pre></div>
     </div>` +
    `<div class="统计" id="调输出"></div>`;
  面板内容.querySelector("#调重置").onclick = () => { 调试器 = null; 渲染调试页(); };
  面板内容.querySelector("#调单步").onclick = () => 调步(1);
  面板内容.querySelector("#调百步").onclick = () => 调步(100);
  调刷();
}

function 调步(n) {
  if (!调试器) {
    try {
      const 块 = 编当前();
      const 纸 = 明.转储(工程文件[当前文件] || "");
      调试器 = { 迭代: 明.调试(工程文件[当前文件] || "").迭代, 纸, 完成: false, 输出: [] };
    } catch (e) {
      面板内容.querySelector("#调状态").textContent = "✕ " + (e.明错 || e.message);
      return;
    }
  }
  let 最后 = null;
  try {
    for (let k = 0; k < n; k++) {
      const r = 调试器.迭代.next();
      if (r.done) { 调试器.完成 = true; break; }
      最后 = r.value;
    }
  } catch (e) { 调试器.完成 = true; 最后 = { 错: e.明错 || e.message }; }
  if (最后 && 最后.输出) 调试器.输出 = 最后.输出;
  调刷(最后);
}

function 调刷(步) {
  const 纸带区 = 面板内容.querySelector("#调纸带");
  if (!纸带区) return;
  if (!调试器) { 纸带区.textContent = "（点重置开始）"; return; }
  纸带区.innerHTML = 调试器.纸.map(x =>
    (步 && !步.错 && 步.pc === x.at + 1
      ? `<div class="纸带行 当前">▶ ${x.at}  ${x.文}</div>`
      : `<div class="纸带行">　 ${x.at}  ${x.文}</div>`)).join("");
  面板内容.querySelector("#调栈").textContent = (步 && 步.栈 && 步.栈.length) ? 步.栈.slice().reverse().join("\n") : "（空）";
  面板内容.querySelector("#调全局").textContent = (步 && 步.全局 && 步.全局.length)
    ? 步.全局.map(([k, v]) => k + " = " + v).join("\n") : "（空）";
  const 状态 = 面板内容.querySelector("#调状态");
  if (步 && 步.错) 状态.textContent = "✕ " + 步.错;
  else if (调试器.完成) 状态.textContent = "✓ 程序结束";
  else if (步) 状态.textContent = `已执行 · 当前行 ${步.行} · 指令 ${步.助}`;
  面板内容.querySelector("#调输出").textContent = "输出(" + 调试器.输出.length + "行): " + (调试器.输出.join(" ⏎ ") || "（暂无）");
}

/* ---------- 命令面板（Ctrl+Shift+P，VS Code 同款） ---------- */
const 命令 = [
  { 名: "▶ 运行当前文件", 动: () => { 面板页 = "运行"; 同步页签(); 刷面板(); } },
  { 名: "⨂ 单步调试当前文件", 动: () => { 面板页 = "调试"; 同步页签(); 刷面板(); } },
  { 名: "🔍 检查器", 动: () => { 面板页 = "检查"; 同步页签(); 刷面板(); } },
  { 名: "／ 显示所有命令", 动: () => {} },
];
function 同步页签() {
  document.querySelectorAll(".面板页签").forEach(x =>
    x.classList.toggle("选中", x.dataset.page === 面板页));
}
function 命令面板() {
  if ($("命令面板")) { $("命令面板").remove(); return; }
  const 遮 = document.createElement("div");
  遮.id = "命令面板";
  遮.innerHTML = `<div class="命令框"><input id="命令输入" placeholder="输入命令…" autocomplete="off">
    <div id="命令列表"></div></div>`;
  document.body.appendChild(遮);
  const 输入 = 遮.querySelector("#命令输入"), 列表 = 遮.querySelector("#命令列表");
  let 选中 = 0;
  function 刷列表() {
    const q = 输入.value.trim();
    const 匹 = 命令.filter(c => !q || c.名.includes(q));
    列表.innerHTML = 匹.map((c, k) =>
      `<div class="命令项${k === 选中 ? " 选中" : ""}" data-k="${命令.indexOf(c)}">${c.名}</div>`).join("")
      || `<div class="命令项">（没有匹配命令）</div>`;
    列表.querySelectorAll(".命令项").forEach(el => {
      el.onclick = () => { const c = 命令[+el.dataset.k]; 遮.remove(); c.动(); };
    });
  }
  输入.oninput = () => { 选中 = 0; 刷列表(); };
  输入.onkeydown = e => {
    const 匹 = 命令.filter(c => !输入.value.trim() || c.名.includes(输入.value.trim()));
    if (e.key === "ArrowDown") { 选中 = Math.min(选中 + 1, 匹.length - 1); 刷列表(); e.preventDefault(); }
    else if (e.key === "ArrowUp") { 选中 = Math.max(选中 - 1, 0); 刷列表(); e.preventDefault(); }
    else if (e.key === "Enter") { if (匹[选中]) { 遮.remove(); 匹[选中].动(); } }
    else if (e.key === "Escape") 遮.remove();
  };
  刷列表();
  输入.focus();
}
document.addEventListener("keydown", e => {
  if (e.ctrlKey && e.shiftKey && (e.key === "P" || e.key === "p")) { e.preventDefault(); 命令面板(); }
});

document.querySelectorAll(".面板页签").forEach(b => {
  b.onclick = () => {
    document.querySelectorAll(".面板页签").forEach(x => x.classList.remove("选中"));
    面板页 = b.dataset.page;
    b.classList.add("选中");
    面板页 = b.dataset.page;
    面板.classList.remove("隐藏");
    刷面板();
  };
});

/* ================= 编辑器事件接线 ================= */

let 合成中 = false;
编辑器.addEventListener("compositionstart", () => { 合成中 = true; });
编辑器.addEventListener("compositionend", () => {
  合成中 = false; 渲染全部();
  const q = 当前前缀(); if (q && q.文本.length >= 1) 显示补全();
});
编辑器.addEventListener("input", () => {
  保存当前();
  渲染全部();
  if (!合成中) 显示补全();
});
编辑器.addEventListener("keydown", 处理按键);
编辑器.addEventListener("click", () => { 隐藏补全(); 渲染状态栏(); });
编辑器.addEventListener("scroll", () => {
  高亮层.scrollTop = 编辑器.scrollTop; 高亮层.scrollLeft = 编辑器.scrollLeft;
  行号层.scrollTop = 编辑器.scrollTop;
});
编辑器.addEventListener("blur", () => setTimeout(隐藏补全, 120));

/* ================= 启动 ================= */

if (首启 && !当前文件) 新建文件("未命名.ming");
编辑器.value = 工程文件[当前文件] || "";
渲染文件树(); 渲染标签页(); 渲染全部();
面板.classList.add("隐藏");
编辑器.focus();
