#!/bin/bash
# 通宵：配额恢复→补齐15件→重判分（不动 py 侧）
cd "$(dirname "$0")"
while true; do
  z-ai chat -p "OK" -o /tmp/守探.json >/dev/null 2>&1
  if grep -q '"content"' /tmp/守探.json 2>/dev/null; then
    echo "$(date +%m-%d\ %H:%M) 配额恢复——补齐" >> 守护.log
    bash 补缺.sh >> 守护.log 2>&1
    python3 判分.py > 结果.txt 2>&1
    echo "$(date +%m-%d\ %H:%M) 终判完成：$(grep 一次通过 结果.txt | tr '\n' ' ')" >> 守护.log
    exit 0
  fi
  sleep 600
done
