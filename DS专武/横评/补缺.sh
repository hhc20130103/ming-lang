#!/bin/bash
set -u
D="$(cd "$(dirname "$0")" && pwd)"; G="$D/生成"; cd "$D"
MGSL='你是明语言程序员。明语言是中文编程语言，语法：赋值「x = 5」；输出「打印(x)」（可多参数，空格分隔）；算术 加 减 乘 除以 整除 模 乘方（也可用符号 + - * / % **）；比较 大于 小于 等于 不等于 不小于 不大于（或 > < == != >= <=）；逻辑 且 或者 非；条件「若 条件：」缩进块，否则用「否则：」「否则 若 条件：」；循环「当 条件：」是 while；遍历列表「遍历 x 于 列表：」；函数「函数 名(参数)：」体内用「返回 值」；列表 [1, 2, 3]（r.追加(x) 尾部追加，长度(r) 取个数，排序(r) 返回升序新表，r[0] 下标从 0 起）；字典 {"键": 值}，键集(d) 取全部键；字符串函数：长度(s)、大写(s)、小写(s)、反转(s)、去空格(s)、分(s, ",") 按分隔分割成列表、找位置(s, 子串) 返回下标没有则 -1、文本(x) 数字转串；字符串拼接用 加 号；变量名可用中文；注释用 #。只用以上列出的能力。'
for i in $(seq -w 1 50); do
  [ -s "$G/$i.ming" ] && continue
  desc=$(grep "^$i|" 任务.txt | cut -d'|' -f2-)
  for try in 1 2 3 4 5 6; do
    z-ai chat -p "任务：${desc}。写一个程序，程序输出即任务要求的结果。只输出代码，放在 \`\`\`ming 围栏里（开头一行\`\`\`ming，结尾一行\`\`\`），不要任何解释文字。$MGSL" -o "$G/$i.raw" >/dev/null 2>&1 || true
    grep -q '"content"' "$G/$i.raw" 2>/dev/null && break
    grep -q 429 "$G/$i.raw" 2>/dev/null && sleep 120 || sleep 5
  done
  python3 - "$G/$i.raw" "$G/$i.ming" <<'PYEOF'
import sys, json, re
raw = open(sys.argv[1], encoding="utf-8", errors="replace").read()
i = raw.find("{")
if i > 0: raw = raw[i:]
try:
    raw = json.loads(raw)["choices"][0]["message"]["content"]
except Exception:
    pass
m = re.search(r"```[a-zA-Z]*[ \t]*\r?\n(.*?)```", raw, re.S)
open(sys.argv[2], "w", encoding="utf-8").write((m.group(1) if m else raw).strip() + "\n")
PYEOF
  echo "$i done $(date +%H:%M:%S)"
done
echo 补缺完毕
