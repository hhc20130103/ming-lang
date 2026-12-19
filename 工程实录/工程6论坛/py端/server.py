# 论坛·HTTP 服务器 —— Python 端多文件之三（薄壳：只管收发，逻辑在 api.py）
import json
from http.server import HTTPServer, BaseHTTPRequestHandler
from api import 处理请求

class 服(BaseHTTPRequestHandler):
    def _答(self, 码, 对象):
        体 = json.dumps(对象, ensure_ascii=False).encode()
        self.send_response(码)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(体)))
        self.send_header("Access-Control-Allow-Origin", "*")
        self.send_header("Access-Control-Allow-Methods", "GET, POST, DELETE, OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "Content-Type")
        self.end_headers()
        self.wfile.write(体)

    def _走(self, 方法):
        长 = int(self.headers.get("Content-Length", 0))
        体 = json.loads(self.rfile.read(长)) if 长 else {}
        码, 对象 = 处理请求(方法, self.path, 体)
        self._答(码, 对象)

    def do_GET(self): self._走("GET")
    def do_POST(self): self._走("POST")
    def do_DELETE(self): self._走("DELETE")
    def do_OPTIONS(self): self._答(200, {})

    def log_message(self, *a): pass

print("Python 论坛后端听 8092（多文件版）")
HTTPServer(("0.0.0.0", 8092), 服).serve_forever()
