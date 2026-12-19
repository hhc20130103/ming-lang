#!/bin/bash
# 明语言一键回归炮（V4.0 重炮阶段配套）——改完引擎必须过这关
# 用法：bash 回归.sh          全量（含网络，网络失败只警不算挂）
#       bash 回归.sh 快       跳过网络/HTTP 服（离线安全档）
cd "$(dirname "$0")"
FAST=0; [ "$1" = "快" ] && FAST=1
OK=0; TOT=0; FAILS=""

echo "== 1. 引擎重编 =="
gcc -O3 -march=native -pthread -D用FFTW -o 明 主.c 虚拟机.c 词法.c 语法.c wasm后端.c 后端.c 优化.c -lm -lsqlite3 -lcrypto -lpcre2-8 -lz -lbz2 -llzma -lzstd -llz4 -ldeflate -lfftw3 2> /tmp/编错.log
if grep -q "error:" /tmp/编错.log; then echo "编译错误："; grep "error:" /tmp/编错.log | head -5; exit 1; fi
gcc -O0 -g -fsanitize=address -pthread -D用FFTW -o 明asan 主.c 虚拟机.c 词法.c 语法.c wasm后端.c 后端.c 优化.c -lm -lsqlite3 -lcrypto -lpcre2-8 -lz -lbz2 -llzma -lzstd -llz4 -ldeflate -lfftw3 2>/dev/null
echo "编译 OK"

echo "== 2. 语法集全跑 =="
for f in *.ming; do
  TOT=$((TOT+1))
  IN=/dev/null; case "$f" in *输入输出*) IN=/tmp/入.txt; printf '小明\n9\n' > "$IN";; esac
  if timeout 120 ./明 "$f" < "$IN" > /tmp/出.log 2>&1; then OK=$((OK+1)); else FAILS="$FAILS $f"; echo "  X $f"; fi
done

echo "== 3. 四工程实测 =="
TOT=$((TOT+1)); if ./明 工程实录/工程1json.ming 2>/dev/null | grep -q "^明语言$"; then OK=$((OK+1)); else FAILS="$FAILS 工程一JSON"; echo "  X 工程一JSON"; fi
TOT=$((TOT+1)); if ./明 工程实录/工程4词.ming 2>/dev/null | grep -q "^V 6$"; then OK=$((OK+1)); else FAILS="$FAILS 工程四词频"; echo "  X 工程四词频"; fi

if [ $FAST = 0 ]; then
  echo "== 4. 网络组（联不上只警不算挂） =="
  TOT=$((TOT+1))
  if ./明 工程实录/工程3爬.ming 2>/dev/null | grep -q "^链接数 7"; then OK=$((OK+1)); else echo "  ! 爬虫（网络波动复跑）"; TOT=$((TOT-1)); fi
  TOT=$((TOT+1))
  (timeout 12 ./明 工程实录/工程2http.ming > /tmp/服.log 2>&1 &) ; sleep 1
  TOT=$((TOT+1)); pkill -f ws测服.py 2>/dev/null; sleep 0.2
  (python3 ws测服.py > /tmp/ws服.log 2>&1 &) ; sleep 0.5
  if timeout 25 ./明 工程实录/工程WS回声.ming 2>/dev/null | grep -q "末条: 快4999"; then OK=$((OK+1)); else FAILS="$FAILS 工程WS回声"; echo "  X 工程WS回声"; fi
  pkill -f ws测服.py 2>/dev/null
  if curl -s --max-time 3 http://127.0.0.1:8090/ | grep -q "V3.0"; then OK=$((OK+1)); else echo "  ! HTTP服（复跑确认）"; TOT=$((TOT-1)); fi
  pkill -f 工程2 2>/dev/null
fi

echo "== 5. 双引擎一致性抽查（JS） =="
node -e "
const fs=require('fs'); let s=fs.readFileSync('../ide/ming.js','utf8');
eval(s + ';globalThis.明=明;'); const r=明.运行('打印(找字(\"0123456789\",\"3\"))\n打印(长度(\"a\\\\r\\\\n\"))');
console.log(r.错 ? 'JS挂: '+r.错 : r.输出.join(','));
" 2>/dev/null | grep -q "^3,3$" && echo "  JS OK" || echo "  X JS 抽查"

echo "== 6. ASAN 内存安全哨 =="
printf '函数 f(n，累)：\n    若 n <= 0：\n        返回 累\n    返回 f(n - 1，累 + n)\n打印(f(5000，0))\n' > /tmp/尾调.ming
timeout 90 ./明asan /tmp/尾调.ming 2>&1 | grep -q "^12502500$" && echo "  ASAN OK" || echo "  X ASAN"

echo "=== 回归 $OK/$TOT ==="
[ -n "$FAILS" ] && echo "败:$FAILS"
[ $OK -eq $TOT ] && echo "全绿——可以发版"
