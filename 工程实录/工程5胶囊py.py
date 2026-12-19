# 时间胶囊·记事本·工作台 —— Python 后端（stdlib only，同轴对比）
# 端口 8092；存储 /tmp/胶囊工作台92.json；API 与明语言版逐一同名
import json, os, datetime
from http.server import HTTPServer, BaseHTTPRequestHandler

FILE = "/tmp/胶囊工作台92.json"

def 载库():
    if os.path.exists(FILE):
        with open(FILE, encoding="utf-8") as f:
            return json.load(f)
    return {"笔记": [], "胶囊": [], "任务": []}

def 存库(库):
    with open(FILE, "w", encoding="utf-8") as f:
        json.dump(库, f, ensure_ascii=False)

def 下一号(列表):
    return max((项["id"] for 项 in 列表), default=0) + 1

class 服(BaseHTTPRequestHandler):
    def _答(self, 对象, 码=200):
        体 = json.dumps(对象, ensure_ascii=False).encode()
        self.send_response(码)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(体)))
        self.send_header("Access-Control-Allow-Origin", "*")
        self.end_headers()
        self.wfile.write(体)

    def do_GET(self):
        库 = 载库()
        if self.path == "/api/notes":
            self._答(库["笔记"])
        elif self.path == "/api/capsules":
            今 = datetime.date.today().isoformat()
            出 = []
            for 每 in 库["胶囊"]:
                if 每["揭示日"] > 今:
                    出.append({**每, "内容": "🔒 未到揭示日", "锁": 1})
                else:
                    每["锁"] = 0
                    出.append(每)
            self._答(出)
        elif self.path == "/api/tasks":
            self._答(库["任务"])
        else:
            self._答({"错": "没有这个路径"}, 404)

    def do_POST(self):
        长 = int(self.headers.get("Content-Length", 0))
        项 = json.loads(self.rfile.read(长))
        库 = 载库()
        if self.path == "/api/notes":
            记 = {"id": 下一号(库["笔记"]), "标题": 项["标题"], "内容": 项["内容"],
                  "时间": datetime.date.today().isoformat()}
            库["笔记"].append(记)
            存库(库)
            self._答(记)
        elif self.path == "/api/capsules":
            记 = {"id": 下一号(库["胶囊"]), "标题": 项["标题"], "内容": 项["内容"],
                  "揭示日": 项["揭示日"]}
            库["胶囊"].append(记)
            存库(库)
            self._答(记)
        elif self.path == "/api/tasks":
            if "id" in 项:
                for 每 in 库["任务"]:
                    if 每["id"] == 项["id"]:
                        每["状态"] = 项["状态"]
            else:
                库["任务"].append({"id": 下一号(库["任务"]), "标题": 项["标题"],
                                   "状态": 项["状态"]})
            存库(库)
            self._答({"好": 1})
        else:
            self._答({"错": "没有这个路径"}, 404)

    def do_DELETE(self):
        库 = 载库()
        if self.path.startswith("/api/notes/"):
            号 = int(self.path[len("/api/notes/"):])
            库["笔记"] = [每 for 每 in 库["笔记"] if 每["id"] != 号]
            存库(库)
            self._答({"好": 1})
        else:
            self._答({"错": "没有这个路径"}, 404)

    def log_message(self, *a):
        pass

print("Python 后端听 8092")
HTTPServer(("0.0.0.0", 8092), 服).serve_forever()
