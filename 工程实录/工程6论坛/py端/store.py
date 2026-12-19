# 论坛·存储层 —— Python 端多文件之一
import json, os, datetime

FILE = "/tmp/论坛92.json"

def 载库():
    if os.path.exists(FILE):
        with open(FILE, encoding="utf-8") as f:
            return json.load(f)
    return {"帖子": [], "回帖": []}

def 存库(库):
    with open(FILE, "w", encoding="utf-8") as f:
        json.dump(库, f, ensure_ascii=False)

def 下一号(列表):
    return max((项["id"] for 项 in 列表), default=0) + 1

def 现日():
    return datetime.datetime.now().strftime("%Y-%m-%d %H:%M")
