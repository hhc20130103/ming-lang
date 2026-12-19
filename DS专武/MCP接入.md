# 明语言 MCP 沙箱——四家 coding agent 接入指南

> 明语言 v0.5.7 · `./明 --mcp` 即是完整 MCP stdio server（零依赖单二进制，无需 Node/Python 环境）
> 工具：`ming_run(code, timeout_ms)` —— 运行明语言代码，返回全部输出（含人话报错与行号）

## 一、协议一句话

标准 MCP（Model Context Protocol）stdio 传输：换行分隔 JSON-RPC 2.0。握手 `initialize` → `tools/list` → `tools/call`。沙箱每调用 fork 独立子进程（崩溃不伤 server、超时强杀、输出超长自动截断）。

## 二、四家配置样例

四家（DS Harness / ZCode / Qwen Code / kimi-code）全支持 MCP stdio server，配置文件里加 `mcpServers` 条目即可（路径按实际安装位置改）：

```json
{
  "mcpServers": {
    "ming": {
      "command": "/home/z/my-project/明语言/编译器/明",
      "args": ["--mcp"]
    }
  }
}
```

- **DS Harness**：Settings → MCP Servers，或 `.harness/settings.json` 加上述字段
- **ZCode**（智谱）：插件市场设置 / 配置文件 `zcode.json` 同款字段
- **Qwen Code**：`~/.qwen/settings.json` 或项目级 `.qwen/mcp.json`
- **kimi-code**：`kimi-code mcp add ming -- /path/to/明 --mcp`

## 三、命令行自测（不进 harness 也能验）

```bash
printf '%s\n%s\n%s\n' \
 '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{}}' \
 '{"jsonrpc":"2.0","method":"notifications/initialized"}' \
 '{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"ming_run","arguments":{"code":"打印(1 加 2)"}}}' \
 | ./明 --mcp
```

## 四、给 agent 的明语言速览（已内置在工具 description 里）

```明
甲 = 5                        # 赋值（中文变量名）
打印("甲 =", 甲)               # 输出
若 甲 > 3：                    # 条件（缩进块）
    打印("大于")
否则：
    打印("不大于")
当 甲 < 10：                   # while
    甲 = 甲 + 1
遍历 x 于 [1, 2, 3]：          # for-each
    打印(x)
函数 平方(n)：                 # 函数定义
    返回 n 乘 n
打印(平方(9))                  # 81
```

运算词：加减乘除以/整除/模/乘方；比较：大于/小于/等于/不等于/不小于/不大于（或 ≤ ≥ ≠）；逻辑：且/或者/非。
容器：列表 `[1,2]`、字典 `{"键": 值}`；下标 `r[0]`、`r[1][2]`。

## 五、沙箱保障

| 保障 | 行为 |
|---|---|
| 进程隔离 | 每次调用 fork 独立子进程——代码崩溃只报错，不伤 server |
| 超时 | `timeout_ms` 参数（默认 10s，上限 60s）——死循环强杀，退出码 124 |
| 输出截断 | >8KB 保留头尾各 4KB；收流上限 1MB |
| 报错人话 | 语法/运行错误带行号与修法提示（如「括号要配对、逗号后要有算式」） |

## 六、验收记录（2026-11-14）

- initialize / notifications / tools/list / tools/call 四连一次全绿
- \uXXXX 转义中文代码（`打印(1 加 2)`→3）✓
- 语法错误 → isError:true + 人话报错 ✓
- 死循环 1.2s 超时强杀（alarm+SIGKILL）✓
- 狂打印 1MB 收流上限 + 8KB 截断 ✓
