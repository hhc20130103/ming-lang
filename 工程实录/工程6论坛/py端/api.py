# 论坛·API 层 —— Python 端多文件之二（纯逻辑，不碰 socket）
from store import 载库, 存库, 下一号, 现日

def 帖列表(库):
    出 = []
    for 每 in 库["帖子"]:
        数 = sum(1 for 回 in 库["回帖"] if 回["帖id"] == 每["id"])
        出.append({**每, "回帖数": 数})
    return 出

def 处理请求(方法, 路径, 体):
    库 = 载库()
    if 方法 == "GET" and 路径 == "/api/posts":
        return 200, 帖列表(库)
    if 方法 == "POST" and 路径 == "/api/posts":
        记 = {"id": 下一号(库["帖子"]), **体, "时间": 现日()}
        库["帖子"].append(记)
        存库(库)
        return 200, 记
    if 方法 == "GET" and 路径.startswith("/api/posts/"):
        号 = int(路径[len("/api/posts/"):])
        for 每 in 库["帖子"]:
            if 每["id"] == 号:
                回列 = [回 for 回 in 库["回帖"] if 回["帖id"] == 号]
                return 200, {"帖": 每, "回帖": 回列}
        return 404, {"错": "没有这个帖子"}
    if 方法 == "POST" and "/replies" in 路径:
        号 = int(路径[len("/api/posts/"):-len("/replies")])
        记 = {"id": 下一号(库["回帖"]), "帖id": 号, **体, "时间": 现日()}
        库["回帖"].append(记)
        存库(库)
        return 200, 记
    if 方法 == "DELETE" and 路径.startswith("/api/posts/"):
        号 = int(路径[len("/api/posts/"):])
        库["帖子"] = [每 for 每 in 库["帖子"] if 每["id"] != 号]
        库["回帖"] = [回 for 回 in 库["回帖"] if 回["帖id"] != 号]
        存库(库)
        return 200, {"好": 1}
    return 404, {"错": "没有这个路径：" + 路径}
