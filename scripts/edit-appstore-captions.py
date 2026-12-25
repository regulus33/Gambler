#!/usr/bin/env python3
"""Opens a local web page for editing the text on the App Store screenshots.

Edits save to packaging/appstore/captions.js as you type. "Regenerate images" runs
scripts/render-appstore-screenshots.sh. Only reachable from this Mac. Stop it with Ctrl-C.

    ./scripts/edit-appstore-captions.py [--port 8790] [--no-open]
"""
import argparse, functools, http.server, json, os, subprocess, threading, webbrowser
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
KIT = ROOT / "packaging/appstore"
COUNT = 9
render_lock = threading.Lock()


def clean(data):
    """Checks the page sent whole captions, so a bad request can't damage the file."""
    if not isinstance(data, list) or len(data) != COUNT:
        raise ValueError(f"expected {COUNT} captions")
    out = []
    for c in data:
        item = {k: c[k] for k in ("kicker", "title", "sub")}
        if "pills" in c:
            item["pills"] = list(c["pills"])
        if not all(isinstance(v, str) for v in [item["kicker"], item["title"], item["sub"], *item.get("pills", [])]):
            raise ValueError("captions must be text")
        out.append(item)
    return out


class Handler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *args): pass

    def end_headers(self):
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def local(self):
        port = self.server.server_port
        hosts = {f"127.0.0.1:{port}", f"localhost:{port}"}
        origin = self.headers.get("Origin")
        return self.headers.get("Host") in hosts and (origin is None or origin.split("//")[-1] in hosts)

    def do_GET(self):
        path = Path(self.translate_path(self.path)).resolve()  # decoded, with any .. worked out
        if not self.local() or not any(folder in path.parents for folder in (KIT, ROOT / "web/fonts")):
            return self.send_error(404)
        super().do_GET()

    def do_HEAD(self):
        self.send_error(405)

    def do_POST(self):
        if not self.local() or self.headers.get("Content-Type") != "application/json":
            return self.send_error(403)
        try:
            body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or "null")
            if self.path == "/save":
                text = "window.CAPTIONS = " + json.dumps(clean(body), indent=2, ensure_ascii=False) + ";\n"
                tmp = KIT / "captions.js.tmp"
                tmp.write_text(text, encoding="utf-8")
                os.replace(tmp, KIT / "captions.js")
                return self.reply(200, "Saved")
            if self.path == "/render":
                with render_lock:
                    run = subprocess.run([str(ROOT / "scripts/render-appstore-screenshots.sh")],
                                         capture_output=True, text=True)
                return self.reply(200 if run.returncode == 0 else 500, (run.stdout + run.stderr)[-2000:])
        except (ValueError, KeyError, TypeError) as error:
            return self.reply(400, str(error))
        self.send_error(404)

    def reply(self, status, text):
        body = text.encode()
        self.send_response(status)
        self.send_header("Content-Type", "text/plain; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


if __name__ == "__main__":
    args = argparse.ArgumentParser()
    args.add_argument("--port", type=int, default=8790)
    args.add_argument("--no-open", action="store_true")
    args = args.parse_args()
    server = http.server.ThreadingHTTPServer(("127.0.0.1", args.port), functools.partial(Handler, directory=str(ROOT)))
    url = f"http://127.0.0.1:{args.port}/packaging/appstore/editor.html"
    print(f"Caption editor: {url}  (Ctrl-C to stop)", flush=True)
    if not args.no_open:
        webbrowser.open(url)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
