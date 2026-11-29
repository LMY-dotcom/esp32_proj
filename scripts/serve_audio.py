"""ESP32 音频用的静态 HTTP 服务。

为什么不用 `python -m http.server`：
  - 它是单线程的，ESP32 长时间占着连接时其它请求会被阻塞；
  - 默认 HTTP/1.0 + Connection: close，音频库会周期性重连并打出 slow stream；
  - 不支持 Range / Accept-Ranges，seek 相关的路径走不通。

本服务改为 ThreadingHTTPServer + HTTP/1.1，并显式处理 Range 请求，
返回 Accept-Ranges: bytes，让 ESP32-audioI2S 走标准的 WEBFILE 流程。

用法：
    python serve_audio.py [--root DIR] [--port 8000] [--bind 0.0.0.0]
"""

from __future__ import annotations

import argparse
import mimetypes
import os
import re
import sys
from email.utils import formatdate, parsedate_to_datetime
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

RANGE_RE = re.compile(r"^bytes=(\d*)-(\d*)$")

mimetypes.add_type("audio/mpeg", ".mp3")
mimetypes.add_type("audio/aac", ".aac")
mimetypes.add_type("audio/flac", ".flac")
mimetypes.add_type("audio/wav", ".wav")


class AudioHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "esp32-audio/1.0"

    # 由 main() 注入
    root: str = "."
    verbose: bool = False

    def log_message(self, fmt: str, *args) -> None:
        if self.verbose:
            sys.stderr.write("[%s] %s\n" % (self.address_string(), fmt % args))

    def _resolve(self) -> str | None:
        rel = self.path.split("?", 1)[0].split("#", 1)[0].lstrip("/")
        # 只允许读取 root 下的文件，挡掉 ../ 穿越
        candidate = os.path.realpath(os.path.join(self.root, rel))
        if not candidate.startswith(os.path.realpath(self.root)):
            return None
        return candidate if os.path.isfile(candidate) else None

    def _send_body(self, path: str, start: int, end: int) -> None:
        remaining = end - start + 1
        with open(path, "rb") as fh:
            fh.seek(start)
            while remaining > 0:
                chunk = fh.read(min(64 * 1024, remaining))
                if not chunk:
                    break
                self.wfile.write(chunk)
                remaining -= len(chunk)

    def _respond(self, send_body: bool) -> None:
        path = self._resolve()
        if not path:
            self.send_error(HTTPStatus.NOT_FOUND, "File not found")
            return

        size = os.path.getsize(path)
        # 让文件修改时间只精确到秒，避免 If-Modified-Since 判定抖
        mtime = int(os.path.getmtime(path))
        last_modified = formatdate(mtime, usegmt=True)

        ims = self.headers.get("If-Modified-Since")
        if ims and not self.headers.get("Range"):
            try:
                if parsedate_to_datetime(ims).timestamp() >= mtime:
                    self.send_response(HTTPStatus.NOT_MODIFIED)
                    self.send_header("Accept-Ranges", "bytes")
                    self.end_headers()
                    return
            except (TypeError, ValueError):
                pass

        start, end = 0, size - 1
        status = HTTPStatus.OK
        rng = self.headers.get("Range")
        if rng:
            m = RANGE_RE.match(rng.strip())
            if not m:
                self.send_error(HTTPStatus.BAD_REQUEST, "Bad Range")
                return
            first, last = m.group(1), m.group(2)
            if first == "":  # bytes=-N 表示最后 N 字节
                if last == "":
                    self.send_error(HTTPStatus.BAD_REQUEST, "Bad Range")
                    return
                start = max(0, size - int(last))
            else:
                start = int(first)
                if last != "":
                    end = min(int(last), size - 1)
            if start > end or start >= size:
                self.send_response(HTTPStatus.REQUESTED_RANGE_NOT_SATISFIABLE)
                self.send_header("Content-Range", f"bytes */{size}")
                self.send_header("Content-Length", "0")
                self.end_headers()
                return
            status = HTTPStatus.PARTIAL_CONTENT

        length = end - start + 1
        ctype = mimetypes.guess_type(path)[0] or "application/octet-stream"
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(length))
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Last-Modified", last_modified)
        if status == HTTPStatus.PARTIAL_CONTENT:
            self.send_header("Content-Range", f"bytes {start}-{end}/{size}")
        self.end_headers()

        if send_body:
            self._send_body(path, start, end)

    def do_GET(self) -> None:
        self._respond(True)

    def do_HEAD(self) -> None:
        self._respond(False)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=".")
    ap.add_argument("--port", type=int, default=8000)
    ap.add_argument("--bind", default="0.0.0.0")
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()

    root = os.path.realpath(args.root)
    if not os.path.isdir(root):
        sys.stderr.write(f"not a directory: {root}\n")
        return 1

    AudioHandler.root = root
    AudioHandler.verbose = args.verbose

    httpd = ThreadingHTTPServer((args.bind, args.port), AudioHandler)
    httpd.daemon_threads = True
    print(f"serving {root} on http://{args.bind}:{args.port}/", flush=True)
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        httpd.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())