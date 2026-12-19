# 明语言 国产大模型专武蓝图 V1.3（原 DS 专武，11-11 扩编+实逛修正 · 11-23 二扫校准）

> 2026-11-09 立（DS）· 11-11 扩编（GLM/Qwen/Kimi）+ 深夜实逛修正（TA 抓包：初版用了过时摘要，未逛 GitHub——本版全部以 GitHub org 页 11 月实况为准）· **11-23 首次例行周扫（V1.3）：四家 org 按 updated 重逛 + 版本号全部以 releases.atom/commits.atom 核实，修正 11-11 基线三处错账（见修正记录）**
> 军令来源：TA「帮场子」令——「谁打大辽我都帮场子」：让 DeepSeek/GLM/Qwen/Kimi 用明语言开发更顺畅、更牛逼、更省 token

---

## 〇、定位（一句话）

**不做第二个 Triton，做 AI 原生开发语言的空位王**：所有 AI 基建语言（Triton/CuTe DSL/TileLang/Mojo）都是「给人用的 Python 嵌入」——没有一门语言是**为 LLM 生成代码而设计**的。明语言抢这个空位：国产大模型 + 明语法 + 文法约束生成 = AI 写码零语法错误率，同时吃中文语义红利与 token 经济学。**一份文法，四家通吃；一个 REPL，四处插桩**。

---

## 一、四家情报基线（2026-11-11 GitHub 实逛 · 11-23 二扫校准，★/版本均 atom 实核）

### 家底总表（版本号已实校，括号内为 11-23 二扫值）

| 家 | 旗舰（GitHub 实况） | 规模/许可 | 上下文 | 自家 coding agent（★=明接入位） | 对明的接入点 |
|---|---|---|---|---|---|
| DS | **V4.1 + V4.1-Flash**（未变；chat-demo 默认模型名出现 `deepseek-flash`，待核是否新 API 代） | MIT | — | **DeepSeek Harness**（TypeScript，**285.9k★**，12 天 +43k；v0.2.3-alpha 11-22：插件市场收 Git 仓源+MCP OAuth+飞书/钉钉/企微连接器）★ | Harness 插件位（**Git 仓即插件源——明插件仓可直接挂**）+EBNF 约束生成（DeepInfer `so_args`） |
| 智谱 GLM | **GLM-5.3（744B-A40B）+ GLM-5.3-Flash（320B-A18B）均为开源权重**（11-11 基线写错，见修正记录；GLM-5 仓 08-27 提交「update GLM-5.3」后无新模型提交） | MIT | **1M** | **ZCode**（TypeScript，**8.9k★**，**v4.0.0 于 11-23 早 08:14 发**，无 release notes；仓内含 Agent CLI+运行时源码 apps/zcode-cli/）+ **ZCode Plugins Marketplace**（新增 UI Plugin 需在 PR 声明）★ | ZCode 插件市场位+Claude Code 兼容 |
| 阿里 Qwen | **Qwen3.8 代**（Flash 125B MoE 开源）+ Qwen4-Max 预览（**仍仅 API，org 下无 Qwen4 开源仓**） | Apache 2.0 | **1M**（Qwen4-Max 输出 393K） | **qwen-code**（**v1.0.0-preview 11-11 当天发**：合并 Qoder agent 能力、macOS/Linux/Windows 免 Node 原生包；主线继续 **v0.28.4，11-22**：微信/QQ/邮件通道、Mods 插件系统、TypeScript SDK v0.1.35）+ Qwen-MM-Plugins（3.2k★）★ | qwen-code Mods 位+TS SDK+Ollama 本地 |
| 月之暗面 Kimi | **K3.1 Pro**（10-24，3 万亿级，**仍仅 API，无开源仓**）+ K3（2.8T，7 月开源，9.1k★）+ Kimi Linear 注意力（FlashKDA 1.3k★，CUTLASS 上盖） | 修改 MIT | **1M** | **kimi-code CLI**（TypeScript MIT，8.3k★，**CLI 2.7.2 于 11-20**，三天连发 2.7.0→2.7.2；Desktop 1.4.2/1.5.0-canary 11-23）+ **kha**（11-09 新建，Go：Kimi Hosted Agents 官方 SDK/CLI）★ | kimi-code `--environment` 环境注入+kha setup 脚本装明二进制 |

### GitHub 实逛发现（比版本号更值钱的四条）

1. **四家全都自建 coding agent harness，且全是 TypeScript**：DS Harness（**285.9k★**，12 天 +43k）/ kimi-code（8.3k★）/ ZCode（8.9k★）/ qwen-code（30.9k★）——**插件/工具生态是四家共同的开放式战场**。明 REPL 做成 harness 插件/工具，四处插桩，不用动模型本体——这是比 EBNF 更轻的接入位（应用层 vs 推理层）。**11-23 补：四家 harness 两周内全在加「环境注入」与「插件分发」能力**——DS Harness 插件市场收 Git 仓源、kimi-code 2.5.0 `--environment`（SSH/Docker/自定义命令，创建会话时装环境）、qwen-code Mods 插件系统、ZCode 4.0——明二进制的安装位正被四家同时打开。
2. **TileLang 成三家共同内核语言**：DS TileKernels（2.1k★）、Qwen FlashQLA（764★，README 自述 built on TileLang，2-3× over FLA Triton）、Kimi minitriton（Triton 系）/ FlashKDA（CUTLASS 上盖）——**TileLang v0.1.15（09-30）已原生支持昇腾 950**（端到端 NPU 后端：`tilelang.ascend.language`、`target="ascend"`、Bisheng 编译、Cube/Vector 自动调度），CUDA/ROCm/昇腾三平台同源——若日后做算子层，TileLang 是共同对手/底座。
3. **昇腾生态全面铺开**：DeepGEMM-Ascend、EP-Ascend、**Clangd for Ascend**（昇腾版 clangd 补全！）、**DeepJIT**（DS 的 xPU kernel JIT 库正名：header-only C++20，CUDA+昇腾双后端同一套 compile/load/launch，昇腾侧走 Bisheng+ld.lld，11-23 仍在推）、K3 华为昇腾适配、GLM-5 七大国产芯片（昇腾/摩尔线程/海光/寒武纪/昆仑芯/天数/燧原）、CANN 9.2 的 KDA/SMLA/MegaMoe 融合算子点名 Kimi-K3/GLM5.2 提速 20%——**国产算力生态是四家共同底座**，明语言 ARM64/C 后端的天然盟友。
4. **Qwen-AgentWorld**（11 月初开源，35B-A3B/397B-A17B）：语言世界模型，单一模型覆盖 MCP/Search/Terminal/SWE/Web/OS/Android 七环境，AgentWorldBench 超 GPT-5.4/Claude Opus 4.8/Gemini 3.1 Pro——agent 编排 DSL 的需求被官方验证。
   - 另：DS **dsh-superagent-prototype**（10-31 建，24.3k★，MIT）：单 GitHub 仓的主动式 coding agent 研究原型，DeepSeek Harness bundle 形态，监听 GitHub+飞书——「agent 自主跑整仓」是 DS 的下一步方向。

### AI 基建语言与昇腾工具链基线（11-23 二扫新立，版本日期均 atom 实核）

| 件 | 实核版本 | 与明的关系 |
|---|---|---|
| **Mojo** | **1.0.0 已于 08-11 随 MAX 26.5 发布**（11-09 基线只记了 Apache 2.0、漏了 1.0），09-17 1.1.0/MAX 26.6，**10-22 1.2.0/MAX 26.7**；Mojo 编译器开始接受社区贡献；MAX 26.4 起 Gemma 4 支持 grammar-enforced 结构化输出 | 军令里的「Mojo 1.0 插报」触发项实际早已发生——基线漏记，如实补账；对明定位无影响（Mojo 仍是给人用的系统语言，不是为 LLM 生成设计） |
| **Triton** | **3.9.0（10-27）**：aggregate 类型公开 API（`@triton.aggregate`）、链式比较 `0 <= x <= 8`、FpSan/GSan/ConSan 三消毒器、**out-of-tree 扩展**（第三方包可注册自定义 Triton 方言） | 内核语言在「更像 Python」和「可被外部包扩展」两头走——前者印证「给人用」路线，后者是远期明算子层可借的插桩位 |
| **TileLang** | **v0.1.15（09-30）**：原生昇腾 950 后端、自动 CUDA warp specialization、统一 block-scaled GEMM、Python 前端支持 enumerate/zip/推导式 | 见上条第 2 |
| **CUTLASS / CuTe DSL** | 4.8.1 稳定（10-21）、4.9.0 dev（11-23） | FlashKDA/DeepGEMM 的共同底座，内核层不碰 |
| **昇腾 CANN** | **9.2.0 官方页 10-22 更新**：Ascend 950PR/950DT 上 Matmul/FA/SFA/BSA 8bit、Matmul/GroupedMatmul/BSA 4bit 低精度；KDA/SMLA/MegaMoe 融合算子（K3/GLM5.2 +20%）；**PyPTO Pro** Tile 编程模式、**CATLASS 支持 Python 风格内核函数**、SIMD/SIMT 双模式、Inductor AutoFuse、算子支持 Batch 一致性计算；PyACL 开源；配套 **torch_npu v26.3.0-beta.1（11-19）**、vllm-ascend v0.32.0rc1（11-10） | P4 昇腾 C 路的目标链已具体化：CANN 9.2 + Bisheng；Batch 一致性与 DeepInfer 的 Batch-invariant 推理同向 |
| **AscendNPU IR** | 昇腾 org 镜像 gitcode.com/Ascend/AscendNPU-IR：**MLIR 底座的昇腾 IR**，多级抽象接口封装计算/搬数/同步指令，自动识别硬件架构，Apache 2.0，11-23 仍在更 | 昇腾在 IR 层开口——长线若明走 LLVM/MLIR 后端，这是一个可对话的工业级 IR，比黑盒工具链友好 |
| **昇腾 MindStudio 件** | mskl（Kernel Launcher）、msopgen（算子生成器）、mssanitizer、msdebug、msprof-analyze、mstx/mspti 等 30 仓（木兰协议） | 昇腾版 sanitizer/debugger/profiler 开源——P4 验证期的排雷工具现成 |

### 修正记录（诚实账）

- 11-11 白天版用的 GLM-4.6/Qwen3-Coder/Kimi K2 全是**过时一代半**（搜索摘要缓存），TA 抓包后实逛修正：GLM→5.2、Qwen→3.8+Qwen4 预览、Kimi→K3.1 Pro、DS→+Harness 243k★（初版完全漏了这个庞然大物）。
- 教训入 AGENTS：**情报必须 GitHub 实逛 org repos 按更新排序，不许拿搜索摘要充数**。
- **11-23 二扫再修三处（自己抓自己）**：①**GLM-5.3 并非「仅 API 代」**——GLM-5 仓 08-27 已提交「update GLM-5.3」，README 列 5.3/5.3-Flash 开源权重（744B-A40B / 320B-A18B，昇腾适配 vLLM-Ascend/xLLM/SGLang）；基线写的「5.2 11-01 开源」在提交记录里**找不到对应提交**（08-27 后仅文档提交），日期存疑撤下。②**Mojo 1.0.0 早在 08-11 已发**，基线漏记——「Mojo 1.0 插报」触发项已过期。③**TileLang 原生昇腾 950 后端（09-30）基线未记**，只笼统写「双平台算子」。
- **11-23 方法论补刀（入 TOOLS.md 情报军规）**：web_reader 读到的 GitHub 页面**自带缓存**——kimi-code releases 页停在 2.5.2（实为 2.7.2）、qwen-code 页停在 v1.0.0-preview（实已到 v0.28.4）、GLM-5 commits 页停在 5 月。**版本号/日期一律以 `releases.atom`/`commits/main.atom`（curl 直拉）为准**，正文页只取 README 语义。

---

## 二、战场判断（诚实版）

### 能赢的地方（发力）
1. **AI 代码生成层（主攻）**：DS 模型中文 tokenizer 原生——中文关键词/标识符是高概率 token；明语法小（操作码集 60 项 vs Python 庞杂）；DeepInfer 已内建 EBNF 约束生成，我们出**明.ebnf 文法包**即可接入其管线 → 语法合法率冲 100%。Python 的缩进敏感+上下文相关文法让严格 EBNF 约束很难做好——明语法小得多，这是代差。**11-23 实核接入 API（DeepInfer README 原文）**：`SamplingParams(..., so_args={"schema_type": <regex|json_schema|ebnf>, "schema": ...})` 三型任选——明.ebnf 走 `schema_type="ebnf"`；昇腾侧 DeepInfer 要求 CANN 9.2。P3 从「知道有」变「知道怎么调」。**约束生成上游同期动向**：xgrammar v0.2.9（11-09）新增「structural tag 文法格式支持 Lark 语法」（#1015）+ 可选 JIT 文法编译（#1017）+ 专门修 DeepSeek V4.1 自动工具调用边界——明.ebnf 是 Lark 系文法，xgrammar 这条 Lark 口是否吃得下明.ebnf 是下期验证题（未验，不记成能用）。
2. **token 经济学（实测制）**：明代码总字符数显著少于 Python（无 def/return/lambda 冗词、无分号括号）→ 省 token = 生成更快更便宜。**必须用 deepseek-recipe 实测计数**，不吹不编。（11-15 实测已判不成立，见 P0-3；11-23 学术侧补证：arXiv 2611.13607 实测 Qwen3.8 中文维基 **3.84 字节/token、64% 为单字 token**——中文被 BPE 切碎是我们「中文关键词 2-3 token」败因的外部印证；arXiv 2611.14459 提出「byte premium」——UTF-8 对 CJK 收 3 字节/字的隐性税，中文/韩文等信息密集文字**显著受益于压缩式编码**，结论「编码应是按语言的设计决策而非全局默认」——这条给「中文思维直达」叙事提供学术背书，但不改变我们省 token 叙事已撤的判定。）
3. **胶水/基建层**：Python 胶水脚本是 DS 栈的大头（调度外围/测试/数据处理/运维）——明已证胜 Python（速度军令账），C 后端出独立 ELF、ARM64 双栖。
4. **昇腾双栖**：DS 已押昇腾 950；明 ARM64 纯标量板 + C 后端可携 → 长线对 CANN 工具链。**11-23 补：CANN 9.2.0 目标链实核**（PyPTO Pro / CATLASS Python 风格内核 / AscendNPU IR 开源 / mssanitizer+msdebug 排雷件），DS DeepJIT 已证 Bisheng+ld.lld 路可做运行时编译——明 JIT 支线若上昇腾有现成参照。
5. **自举链=LLM 可完整持有**：语言自举说明全语法+编译器规模在上下文窗口内——LLM 能「装下整门语言」，这是 Python/C++ 做不到的。

### 打不过的地方（不碰，如实记账）
- **内核层**：FlashMLA/DeepGEMM 是 SM100+昇腾 950 极限工程，明语言近期不碰内核——打不过就是打不过。长线经 C 后端发 CUDA C 试试探路，不设硬指标。
- **训练栈**：PyTorch 生态位，不碰。
- **Rust 位**：deepseek-recipe 已占，不碰。

---

## 三、五期规划

### P0 专武地基（0.6 版前后，与自举链并行）
1. **✅ 明 REPL 四家 harness 插件位（11-14 晨落地）**：`./明 --mcp` 即完整 MCP stdio server（零依赖单二进制）——工具 `ming_run(code, timeout_ms)`，fork 沙箱+超时杀+输出截断。DS Harness / ZCode / Qwen Code / kimi-code 四家通吃（MCP 全支持）。验收：握手/工具表/调用全绿+agent 闭环三连（错码→修码→新任务）+回归 42/42。接入文档 `DS专武/MCP接入.md`。**下步：至少 1 家真 harness 实装跑通**——11-23 实核两条最省力的安装路：①DS Harness v0.2.3 插件市场可直接挂 Git 仓源（明插件仓=一个 MCP 配置+二进制下载脚本）；②kimi-code 2.5.0 `--environment` 建会话时装 SSH/Docker/自定义命令环境，kha（Kimi Hosted Agents）环境支持 apt/pip/npm/go/cargo+setup 脚本——明二进制走 setup 脚本即入云端 agent 环境
2. **明.ebnf 文法包（✅ 11-10 已落地，47/47 绿；✅ 11-28 xgrammar 实测吃下）**：Lark/DeepInfer 同族 EBNF——深水区武器，约束生成零语法错误。**11-23 接入面实核**：DeepInfer 以 `so_args={"schema_type":"ebnf","schema":明.ebnf 全文}` 喂 SamplingParams 即约束；上游 xgrammar v0.2.9 开了 Lark 语法口（structural tag 格式）。**11-28 必答题已答（0.5.11）**：`DS专武/明.xg.ebnf`（剥 %declare/_INDENT/_DEDENT+NUMBER 显式 [0-9] 两处方言修）过 `Grammar.from_lark → compile → match` **全链通，41 件全收**（含自举 724 行）+ 坏程序拒收。分层执法方案：缩进合法性留 VM 词法层，生成侧 _NL 正则宽松。**Lark 成 API 级标准信号：OpenAI custom tool grammar 也收 Lark**。下一格：四家真 tokenizer（vocab）进 TokenizerInfo 编译
3. **token 实测台（✅ 11-15 落地·如实记败）**：`DS专武/token实测台.py`（本地四家 tokenizer 零 API：DS-DeepSeek-V3 / GLM-4.6 / Qwen2.5 / Kimi-K2 tiktoken）。**20 任务对结果：明全词式 +18.2%~+27.3%（DS 最友好、Qwen 最费），胜局 1~1.5/20——token 经济学叙事不成立，如实标败**。亏损主因=中文语法词（函数/遍历/大于等于/除以）切 2-3 token vs Python 符号 1-2 token；符号式明（≤→<=、乘→*）只扳回 ~6%（中文关键词+中文变量名仍是大头）。**专武价值主张修正：不主打省 token，主打生成正确率+歧义少+中文思维直达**；token 友好写法规范（能符号处用符号）入教程附录
4. **AI 生成正确率横评（✅ 11-16 终数：明 60% vs py 96%·如实记败）**：50 任务全生成+本地判分+修锚终判。**败 36pp**。败因解剖：**冒号相关 11/20=55%（遍历/若/当 忘行尾冒号——挂账「块头自动补冒号」词法容错，缩进制下冒号本冗余）**；自造内建 2（模型编 整数()/跳出()——EBNF 约束生成正面对论据）；函数未调 2；其他 5。**评测驱动修复闭环首例**：反转() 补字符串支持（0.5.8）当场 +2。下步提分路径：冒号容错（预计 +9~11 件）→ prompt 内建清单强调 → EBNF 约束生成对照版。引擎全可复跑（`DS专武/横评/`）。四家真生成器版挂账

### P1 C FFI 破壁（0.7 线）
- `外联` 内建：明直调 C 库（dlopen/dlsym 或直编声明）——先通 libm/libc，后 CUDA runtime
- 验收：明程序调 C 函数跑通；性能无损（非装箱桥）

### P2 明包管理器（0.8 线）
- `明包` 件：单文件可 import、中心仓（先 git 仓起步）——DS 工程多文件版已验，补分发层

### P3 生态桥（1.0 线）
- vLLM/DeepInfer 插件位：EBNF 文法包 + few-shot 提示包 + 沙箱 REPL API（agent 调用）。**11-23 接口实核**：DeepInfer 结构化输出三型 `SamplingParams(so_args={"schema_type": "regex"|"json_schema"|"ebnf", "schema": ...})`，Apache 2.0，目前只跑 V4.1-Flash，昇腾需 CANN 9.2；前置实测题=明.ebnf 过 xgrammar v0.2.9（四家 vLLM/SGLang 栈的公共约束引擎）
- **GLM 位**：Claude Code/Cline 兼容 CLI 的工具脚本用明写（CC-Bench 主战场的 agent 外围）+ MCP 工具位（ZCode 插件市场）
- **Kimi 位**：K2 长链 agent（200-300 连续工具调用）的编排脚本用明写（OpenAI/Anthropic 兼容 API 直连）；**11-23 补：kimi-code `--environment` + kha（Go SDK）setup 脚本 = 明二进制进 Kimi Hosted Agents 的官方路**
- **Qwen 位**：本地 Ollama 部署位的明 REPL（零依赖单二进制，arm64/x86 双栖）；qwen-code Mods + TypeScript SDK（v0.1.35）
- JSON/字典/通道原生已齐——agent 编排 DSL 实战件

### P4 昇腾 C 路（长线）
- C 后端对 CANN C 工具链编译验证（借 P1 FFI 底子）——鲲鹏/麒麟先验，昇腾后接
- **11-23 目标链实核**：CANN 9.2.0（Bisheng 编译器 + PyACL 开源 + Batch 一致性算子）；昇腾开源 **AscendNPU IR**（MLIR 底座，Apache 2.0）——长线 LLVM/MLIR 后端有可对话的工业 IR；排雷件现成（mssanitizer / msdebug / msprof-analyze / 昇腾版 clangd）；DS DeepJIT 证明 Bisheng+ld.lld 运行时编译路可行

### 验收军令（沿用铁律）
- 速度：凡与 Python 对跑的件，**必须赢才算赢**，输的如实标败
- token 与正确率：实测数记档，不编数
- 每件：确认→写→测→汇报+收据；回归全绿才发版

---

### ✅ P0 首件已落地（11-10 深夜）：明.ebnf V1.0

- **交付**：`DS专武/明.ebnf`（Lark/DeepInfer 同族 EBNF，可直接喂 guidance 约束生成）+ `DS专武/验证器.py`（Lark LALR + Indenter 基准）
- **验收收据**：全库 **47/47 绿**——编译器 40 例（含全语句演示 38 类语句、自举三连 560+ 行自吃）+ 工程实录 7 例（含论坛多文件版 `纳` 导入）
- **对齐要点（真语义，非纸面文法）**：汉字名不吞数字（模3=模·3）；块头冒号全/半角双形；括号/花括/方括全角家族；半角串 `\"` 转义；`打印(x)` 单参走「打印+括号原子」无歧义路径（带括号形=多参专用）；注释收进文法（%ignore 会吞块首注释行→Indenter 丢缩进）；else 链间注释用 `comment_line*` 单路径
- **挂账**：全角数字/科学计数（词法层归一化，DS 生成用半角规范形即可）；字符串插值 `{名}` 已核实为**串内语义层迷你解析**（语法.c 插值链），EBNF 的 STRING 字面天然覆盖——文法层无挂账
- **下一步（P0 续·四家版）**：token 经济学实测台（明 vs Python 源码喂 **DS/GLM/Qwen/Kimi 四家 tokenizer** 对拍）+ AI 生成正确率横评

---

## 六、周扫日志（倒序追加，最新在上）

- **2026-11-28（必答题收官·非例行扫）**：上周扫三必答第一题已答——**明.ebnf 喂 xgrammar v0.2.9 全链通**（from_lark→compile→match，41 件全收含自举 724 行，坏程序拒收）。方言修两处：剥 %declare/_INDENT/_DEDENT（DEDENT 否定性语义纯文法不可表达→分层执法：VM 词法层执法缩进、生成侧 _NL 正则宽松）；NUMBER 显式 [0-9]（ERE \d 纯 ASCII vs Python re Unicode 化——Lark 过全角数字 xgrammar 拒）。**新情报：OpenAI custom tool 的 grammar 字段收 Lark 语法**（#1015 讨论串援引 OpenAI API 文档）——Lark 语法获 OpenAI+xgrammar 双背书，明.ebnf 选 Lark 路线押对。剩两题挂账：`deepseek-flash` 是否新 API 代；ZCode 4.0 变更内容。

- **2026-11-23（V1.3·首次例行周扫，21:04 CST 起扫）**：四家 org 各 40+7/40+13/40+5/40+4 仓按 updated 实拉，版本号全部 atom 复核。
  - **四家版本**：DS Harness ★285.9k（12 天 +43k）v0.2.3-alpha（11-22，插件市场收 Git 仓源/MCP OAuth/飞书钉钉企微连接器）；DeepInfer 无正式 release（11-19 仍在推）；新建 **chat-demo**（11-12，5.3k★，默认模型名 `deepseek-flash` 走 Anthropic 兼容 API——是否新 API 代待核）。GLM：**5.3/5.3-Flash 均开源**（基线错账已修）；**ZCode v4.0.0（11-23 08:14，无 notes）**，3.18.x 两周三版。Qwen：**qwen-code v1.0.0-preview（11-11，合并 Qoder+免 Node 原生包）→ v0.28.4（11-22，Mods/微信QQ邮件通道/TS SDK v0.1.35）**，30.9k★；Qwen4-Max 仍无开源仓；新建 Qwen-Live-Harness（实时 Omni API agent harness，300★）/Qwen-Live-Delivery-Plugin（11-14）。Kimi：**kimi-code CLI 2.7.2（11-20，三天三版）**，Desktop 1.5.0-canary；**kha（11-09 建，Go，Kimi Hosted Agents 官方 SDK/CLI）**；FlashKDA 1.3k★；K3.1 仍无开源仓；kimi-cli 归档。
  - **约束生成**：DeepInfer README 实核结构化输出 API `so_args={"schema_type","schema"}`（regex/JSON schema/EBNF）；**xgrammar v0.2.9（11-09）**：structural tag 格式支持 Lark 语法（#1015）+ 可选 JIT 文法编译（#1017）+ 修 DeepSeek V4.1 自动工具调用边界；outlines 转向 .txt 商业化早期访问；llguidance 无 release；MAX 26.4 起 Gemma 4 支持 grammar-enforced 输出。
  - **AI 基建语言**：**Mojo 1.0.0（08-11）→ 1.2.0（10-22）**，编译器接受社区贡献；**Triton 3.9.0（10-27）** aggregate 类型/链式比较/三消毒器/out-of-tree 方言扩展；**TileLang v0.1.15（09-30）原生昇腾 950 后端**；CUTLASS 4.8.1（10-21）/4.9.0 dev（11-23）。
  - **昇腾**：**CANN 9.2.0**（官方页 10-22：950PR/950DT 8bit/4bit 低精度、KDA/SMLA/MegaMoe 融合算子、PyPTO Pro、CATLASS Python 风格内核、SIMD/SIMT 双模、Batch 一致性算子、PyACL 开源）；**AscendNPU IR**（MLIR 底座，Apache 2.0，gitcode 镜像）；MindStudio 30 仓（mskl/msopgen/mssanitizer/msdebug/msprof-analyze…）；torch_npu v26.3.0-beta.1（11-19）、vllm-ascend v0.32.0rc1（11-10）；DS **DeepJIT**（C++20 header-only CUDA+昇腾 JIT，Bisheng+ld.lld）。
  - **tokenizer 经济学三论**（arXiv 原页核实）：①**2611.14459**《When does text encoding matter for language modeling?》（11-10，Northeastern/EleutherAI）——「byte premium」：UTF-8 对 CJK 隐性收 3 字节/字；中文/韩文等信息密集文字显著受益于压缩式编码，格鲁吉亚/泰米尔等低密度文字无差；提出 Aether 混合编码；结论「编码应按语言设计」。②**2611.13607**《One Byte, One Token》（11-10）——Qwen3.8-27B 词表 248,320→384 字节级；中文维基 3.84 字节/token、64% 单字 token；字符级任务大涨（CUTE 75.2→84.0）但吞吐 1/4、汉字查表知识掉。③**2610.19139**《Online Tokenization with Optimal Delay in Linear Time》（10-13）——近线性时间+最优延迟，TTFT 比 tiktoken 快 7.9×–34.8×、内存近常数——明本地 tokenizer 若做流式可参考。
  - **判定**：**无翻盘级变局，主攻不变**；空位论加强（Mojo/Triton/TileLang 三家两周内全在「更像 Python」，无一家转向「为 LLM 生成设计」）。正文 V1.2→V1.3 校准：家底总表四行全改、新立「AI 基建语言与昇腾工具链基线」表、P0-1/P0-2/P3/P4 补实核接入路、修正记录补三处自纠。**下期必答题**：明.ebnf 能否零改过 xgrammar v0.2.9（四家公共约束引擎）；`deepseek-flash` 是否新 API 代；ZCode 4.0 变更内容（发 notes 后补）。
- **2026-11-11（V1.1 扩编·TA「谁打大辽都帮场子」令）**：GLM-4.6（MIT/200K/Claude Code 兼容/MCP 原生）、Qwen3-Coder（Apache 2.0/256K/Ollama 本地王）、Kimi K2（1T MoE/Cursor Composer 2 底座/200-300 连续工具调用）三家入列。核心发现：四家推理栈同源 vLLM/SGLang → **明.ebnf 一稿四投零适配**；tokenizer 分家各异 → 实测台分家四跑。蓝图改题「国产大模型专武」。
- **2026-11-09（V1.0 立案）**：初扫入基线——DeepInfer 开源（10-20）、TileLang 双平台算子、昇腾 950 入列、deepseek-recipe（Rust）、EBNF 约束原生、Mojo Apache 2.0。判定：AI 原生生成层空位成立，主攻不变。

---

## 四、周扫机制（军令已接）

- **每周一扫**：LLM 约束生成/文法约束解码新进展、AI 基建语言动向（Mojo/Triton/TileLang/CuTe）、**四家动态（DS/GLM/Qwen/Kimi 新开源件与模型版）**、昇腾/CANN 工具链、tokenizer 经济学新论——扫完更新本蓝图「六、周扫日志」（倒序置顶）
- 触发：定时任务（周一 21:17）；发现重大变局（如四家出「为 LLM 生成设计」的新语言、约束生成成为 harness 原生默认、Qwen4/K3.1 开源）随时插报
- **扫描军法（11-23 首扫沉淀，每期照做）**：①四家 org 用 API `?sort=updated&per_page=40` 拉两页，立刻落 json（匿名 60 次/时会被同 IP 吃光）；②**版本号/日期只认 `releases.atom` 与 `commits/main.atom`**（curl 直拉，不占配额），web_reader 的 GitHub 页面有缓存只能取 README 语义；③arXiv 论文读 abs 原页核日期与作者；④原始收据落 `蓝图/周扫收据/`；⑤无翻盘级变局只记日志+校准正文，有变局才另发简报

---

## 五、与主线的关系

自举链（北极星）不动摇——**自举本身就是专武论据**（语言规模在上下文内=LLM 能完整持有）。顺序：自举链收口 → P0 文法包/token 实测台（0.6 前后）→ FFI → 慢慢做。蓝图 44 卷主线照跑，本蓝图是作战地图不是替代。

---

## 附录 A：周扫日志（已并入「六、周扫日志」倒序维护，此处仅存 V1.0 立案原始条目）

- **2026-11-09（V1.0 立案）**：初扫入基线——DeepInfer 开源（10-20）、TileLang 双平台算子、昇腾 950 入列、deepseek-recipe（Rust）、EBNF 约束原生、Mojo Apache 2.0。判定：AI 原生生成层空位成立，主攻不变。（11-23 补注：本条「TileLang 双平台」实为 CUDA/ROCm，昇腾 950 原生后端在 v0.1.15 09-30；「Mojo Apache 2.0」时 Mojo 1.0.0 已于 08-11 发——见修正记录）
