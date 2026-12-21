r"""Local stand-in for a release page, to try Visual Library's downloads by hand or from a script.
   python Tests/release_server.py <packages folder> [--port 8765] [--kbps 4000] [--cut BYTES --cuts N]
With builds\releases as folder it also stands for a GitHub repository: use http://127.0.0.1:8765/releases as source.
Listens only on 127.0.0.1, answers ranges, limits the speed and drops the first N package downloads after BYTES."""
import argparse, http.server, json, os, time
p = argparse.ArgumentParser(); p.add_argument("dir"); p.add_argument("--port", type=int, default=8765); p.add_argument("--kbps", type=int, default=0)
p.add_argument("--cut", type=int, default=0); p.add_argument("--cuts", type=int, default=0); a = p.parse_args()

class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        url = self.path.split("?")[0].strip("/").split("/")
        if url == ["releases"]:
            b = json.dumps([{"tag_name": t, "draft": False, "prerelease": t.endswith("beta")} for t in os.listdir(a.dir)]).encode()
            self.send_response(200); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b); return
        path = os.path.join(a.dir, *[os.path.basename(p) for p in (url[-2:] if url[:2] == ["releases", "download"] else url[-1:])])
        if not os.path.isfile(path): self.send_error(404); return
        size = os.path.getsize(path); rng = self.headers.get("Range"); start = int(rng[6:].split("-")[0]) if rng else 0
        self.send_response(206 if rng else 200); self.send_header("Content-Length", str(size - start))
        if rng: self.send_header("Content-Range", f"bytes {start}-{size - 1}/{size}")
        self.end_headers(); left = size - start
        if a.cuts > 0 and path.endswith((".cab", ".exe")) and left > a.cut: a.cuts -= 1; left = a.cut
        with open(path, "rb") as f:
            f.seek(start)
            while left > 0:
                b = f.read(min(65536, left)); left -= len(b); self.wfile.write(b)
                if a.kbps: time.sleep(len(b) / 1024 / a.kbps)
    def log_message(self, fmt, *args): print(self.path, self.headers.get("Range", "-"), args[1] if len(args) > 1 else "", flush=True)
http.server.ThreadingHTTPServer(("127.0.0.1", a.port), H).serve_forever()
