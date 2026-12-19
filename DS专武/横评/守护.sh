#!/bin/bash
# 配额恢复即自动跑完横评（每10分钟一探，探针最小化耗额）
cd "$(dirname "$0")"
while true; do
  z-ai chat -p "OK" -o /tmp/守探.json >/dev/null 2>&1
  if grep -q '"content"' /tmp/守探.json 2>/dev/null; then
    echo "$(date +%H:%M:%S) 配额恢复——开跑" > 守护.log
    bash 横评.sh 生成 >> 守护.log 2>&1
    bash 横评.sh 判分 > 结果.txt 2>&1
    echo "$(date +%H:%M:%S) 完成：$(head -3 结果.txt | tr '\n' ' ')" >> 守护.log
    exit 0
  fi
  echo "$(date +%H:%M:%S) 仍限流" >> 守护.log
  sleep 600
done
