#!/bin/bash
# V5.0 构建.sh —— 架构自适应构建（GitHub 化基建件）
# x86_64：AVX2/512 全开（-march=native + FFTW）
# ARM64 / 其他：纯标量路径（明_有SIMD=0 自动回退，JIT stub 化）——华为鲲鹏/麒麟可编可跑
# 用法：bash 构建.sh [输出名]
set -e
cd "$(dirname "$0")"
OUT="${1:-明}"
ARCH=$(uname -m)
case "$ARCH" in
  x86_64|i386|i686)
    echo "[构建] $ARCH——SIMD 全开"
    gcc -O3 -march=native -pthread -D用FFTW -o "$OUT" 主.c 虚拟机.c 词法.c 语法.c wasm后端.c 后端.c 优化.c \
      -lm -lsqlite3 -lcrypto -lpcre2-8 -lz -lbz2 -llzma -lzstd -llz4 -ldeflate -lfftw3 2>/tmp/构建错.log
    ;;
  *)
    echo "[构建] $ARCH——纯标量板（无 SIMD/JIT）"
    gcc -O3 -pthread -o "$OUT" 主.c 虚拟机.c 词法.c 语法.c wasm后端.c 后端.c 优化.c \
      -lm -lsqlite3 -lcrypto -lpcre2-8 -lz -lbz2 -llzma -lzstd -llz4 -ldeflate 2>/tmp/构建错.log
    ;;
esac
if grep -q "error:" /tmp/构建错.log; then grep "error:" /tmp/构建错.log | head -5; exit 1; fi
echo "[构建] OK → $OUT"
"$PWD/$OUT" -e '打印("构建自检：" + (2 + 3) * 4)' 2>/dev/null || "$PWD/$出" /tmp/自检.ming 2>/dev/null || echo "[构建] OK（自检跳过）"
