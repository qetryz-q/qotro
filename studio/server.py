#!/usr/bin/env python3
import json
import os
import subprocess
import tempfile
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
QOTRO_BIN = os.path.join(ROOT, "qotro")
EXAMPLES_DIR = os.path.join(ROOT, "examples")
INDEX_HTML = os.path.join(os.path.dirname(os.path.abspath(__file__)), "index.html")


def run_qotro(path: str, use_jit: bool, stdin_data: str):
    cmd = [QOTRO_BIN, "--jit", path] if use_jit else [QOTRO_BIN, "--vm", path]
    t0 = time.perf_counter()
    try:
        p = subprocess.run(
            cmd,
            input=stdin_data,
            capture_output=True,
            encoding="utf-8",
            errors="replace",
            timeout=5.0,
            cwd=ROOT,
        )
        ms = round((time.perf_counter() - t0) * 1000.0, 2)
        return {
            "stdout": p.stdout,
            "stderr": p.stderr,
            "code": p.returncode,
            "ms": ms,
        }
    except subprocess.TimeoutExpired:
        return {
            "stdout": "",
            "stderr": "Превышен лимит времени (5 сек) — возможно, бесконечный цикл.",
            "code": -1,
            "ms": 5000.0,
        }


class StudioHandler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass

    def _send_json(self, obj, status=200):
        data = json.dumps(obj, ensure_ascii=False).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.path == "/" or self.path.startswith("/?"):
            with open(INDEX_HTML, "rb") as f:
                data = f.read()
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return

        if self.path == "/api/examples":
            items = {}
            if os.path.isdir(EXAMPLES_DIR):
                for name in sorted(os.listdir(EXAMPLES_DIR)):
                    if name.endswith(".qo"):
                        with open(os.path.join(EXAMPLES_DIR, name), "r", encoding="utf-8") as f:
                            items[name] = f.read()
            self._send_json(items)
            return

        self.send_error(404)

    def do_POST(self):
        if self.path != "/api/run":
            self.send_error(404)
            return
        length = int(self.headers.get("Content-Length", "0"))
        body = json.loads(self.rfile.read(length).decode("utf-8") or "{}")
        code = body.get("code", "")
        mode = body.get("mode", "jit")
        stdin_data = body.get("stdin", "")

        if not os.path.isfile(QOTRO_BIN):
            self._send_json({"error": "Бинарник ./qotro не найден. Выполни make в ~/qotro."}, 500)
            return

        with tempfile.NamedTemporaryFile("w", suffix=".qo", delete=False, encoding="utf-8") as tf:
            tf.write(code)
            tmp_path = tf.name

        try:
            res = {}
            if mode in ("jit", "both"):
                res["jit"] = run_qotro(tmp_path, True, stdin_data)
            if mode in ("vm", "both"):
                res["vm"] = run_qotro(tmp_path, False, stdin_data)
            self._send_json(res)
        finally:
            try:
                os.unlink(tmp_path)
            except OSError:
                pass


class ReusableServer(ThreadingHTTPServer):
    allow_reuse_address = True


if __name__ == "__main__":
    host, port = "127.0.0.1", 8765
    print(f"Q'otro Studio запущен -> http://{host}:{port}")
    print("Открой эту ссылку в браузере (Ctrl+C чтобы остановить)")
    ReusableServer((host, port), StudioHandler).serve_forever()
