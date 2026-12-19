#!/bin/bash
# AI 生成正确率横评 V1（0.5.7c）· 批式生成：5 任务/调用 → 20 次调用（省 80%）
# 串行 + 429 长退避。用法：bash 横评.sh 生成|判分
set -u
D="$(cd "$(dirname "$0")" && pwd)"
G="$D/生成"
mkdir -p "$G"
cd "$D"

MGSL='你是明语言程序员。明语言是中文编程语言，语法：赋值「x = 5」；输出「打印(x)」（可多参数，空格分隔）；算术 加 减 乘 除以 整除 模 乘方（也可用符号 + - * / % **）；比较 大于 小于 等于 不等于 不小于 不大于（或 > < == != >= <=）；逻辑 且 或者 非；条件「若 条件：」缩进块，否则用「否则：」「否则 若 条件：」；循环「当 条件：」是 while；遍历列表「遍历 x 于 列表：」；函数「函数 名(参数)：」体内用「返回 值」；列表 [1, 2, 3]（r.追加(x) 尾部追加，长度(r) 取个数，排序(r) 返回升序新表，r[0] 下标从 0 起）；字典 {"键": 值}，键集(d) 取全部键；字符串函数：长度(s)、大写(s)、小写(s)、反转(s)、去空格(s)、分(s, ",") 按分隔分割成列表、找位置(s, 子串) 返回下标没有则 -1、文本(x) 数字转串；字符串拼接用 加 号；变量名可用中文；注释用 #。只用以上列出的能力。'

PYSL='你是 Python 程序员。'

gen_batch() {  # $1=起始号(01) $2=末号(05) $3=lang(ming|py) $4=速览 $5=围栏标记
  local a="$1" b="$2" lang="$3" sys="$4" tag="$5" f="$G/batch_${a}_${lang}.raw" try
  # 全批已有产物则跳过
  local ok=1
  for i in $(seq -w "$a" "$b"); do [ -s "$G/$i.$lang" ] || ok=0; done
  [ "$ok" = 1 ] && return 0
  local tlist=""
  for i in $(seq -w "$a" "$b"); do
    tlist="${tlist}$(printf 'T%s：%s\n' "$i" "$(grep "^$i|" 任务.txt | cut -d'|' -f2-)")"
  done
  for try in $(seq 1 10); do
    z-ai chat -p "依次完成以下 ${b}-${a}+1 个完全独立的编程任务（${b}-${a}+1 个任务序号是 T${a} 到 T${b}）。每个任务写一个独立程序，程序输出即任务要求的结果。
${tlist}
输出格式：每个任务的完整程序分别放在独立的 \`\`\`${tag} 围栏中（共 ${b}-${a}+1 个围栏，按 T${a}…T${b} 顺序），围栏前一行写 #T任务号。不要任何解释文字。${sys}" -o "$f" >/dev/null 2>&1 || true
    grep -q '"content"' "$f" 2>/dev/null && break
    grep -q "429" "$f" 2>/dev/null && sleep 120 || sleep 5
  done
  python3 - "$f" "$G" "$a" "$b" "$lang" <<'PYEOF'
import sys, json, re, os
rawf, G, a, b, lang = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), sys.argv[5]
raw = open(rawf, encoding="utf-8", errors="replace").read()
i = raw.find("{")
if i > 0: raw = raw[i:]
try:
    raw = json.loads(raw)["choices"][0]["message"]["content"]
except Exception:
    sys.exit(1)
块 = re.findall(r"#\s*T\s*(\d+)[^\n]*\n\s*```[a-zA-Z]*[ \t]*\r?\n(.*?)```", raw, re.S)
if not 块:
    块 = [(str(n), c) for n, c in enumerate(re.findall(r"```[a-zA-Z]*[ \t]*\r?\n(.*?)```", raw, re.S), a)]
for 号, 代码 in 块:
    n = int(号)
    if a <= n <= b:
        open(os.path.join(G, f"{n:02d}.{lang}"), "w", encoding="utf-8").write(代码.strip() + "\n")
PYEOF
}
export -f gen_batch
export D G

case "${1:-}" in
生成)
  for st in 1 6 11 16 21 26 31 36 41 46; do
    en=$((st + 4))
    printf '%02d %02d ming %s ming\n' "$st" "$en" "$MGSL"
    printf '%02d %02d py %s python\n' "$st" "$en" "$PYSL"
  done > /tmp/横评批队列.tsv
  xargs -P 1 -L 1 bash -c 'gen_batch "$@"' _ < /tmp/横评批队列.tsv
  echo "生成完毕：$(ls $G/*.ming $G/*.py 2>/dev/null | wc -l)/100"
  ;;
判分)
  python3 判分.py
  ;;
esac
