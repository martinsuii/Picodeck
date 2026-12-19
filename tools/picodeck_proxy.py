#!/usr/bin/env python3
"""PicoDeck local HTTPS proxy.

The PicoPad has no TLS. This script terminates HTTPS on a PC/phone on the same
LAN and exposes a tiny token-protected HTTP endpoint:

  GET /T/<token>/ping
  GET /T/<token>/https/<host><path>
  GET /T/<token>/status

It writes PROXY.PXY (single line: host|port|token) to the current directory,
an --output directory, or a mounted SD card (--sd). Install it on the PicoPad
from SETTINGS -> WIFI -> HTTPS setup.
"""
import argparse
import hmac
import http.client
import ipaddress
import json
import os
import secrets
import socket
import ssl
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

DEFAULT_PORT = 8788
DEFAULT_ALLOW = "pico.msuii.dev"
CLIENT_IDLE_SECONDS = 60
MAX_BODY_DEFAULT = 4 * 1024 * 1024


def log(msg):
    print(time.strftime("%H:%M:%S"), msg, flush=True)


def detect_host():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("8.8.8.8", 80))
        return s.getsockname()[0]
    except OSError:
        return "127.0.0.1"
    finally:
        s.close()


def parse_simple_ini(text):
    """Parse key=value config lines (no sections, # or ; comments)."""
    out = {}
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line[0] in "#;":
            continue
        if "=" not in line:
            continue
        k, v = line.split("=", 1)
        out[k.strip().lower()] = v.strip()
    return out


def as_bool(v, default=False):
    if v is None:
        return default
    return str(v).strip().lower() in ("1", "true", "yes", "on")


def load_config(path):
    if not path:
        return {}
    p = Path(path)
    if not p.exists():
        return {}
    return parse_simple_ini(p.read_text(encoding="utf-8"))


def valid_token(tok):
    return isinstance(tok, str) and len(tok) == 16 and all(c in "0123456789abcdefABCDEF" for c in tok)


def host_allowed(host, allow_all, allowlist):
    h = host.lower().strip()
    if not h:
        return False
    if allow_all:
        return True
    for entry in allowlist:
        e = entry.lower().strip()
        if not e:
            continue
        if e.startswith("*."):
            if h.endswith(e[1:]) and len(h) > len(e) - 1:
                return True
        elif e.startswith("."):
            if h.endswith(e) or h == e[1:]:
                return True
        elif h == e:
            return True
    return False


def is_private_address(ip_text):
    try:
        ip = ipaddress.ip_address(ip_text)
    except ValueError:
        return True
    return bool(
        ip.is_private
        or ip.is_loopback
        or ip.is_link_local
        or ip.is_multicast
        or ip.is_reserved
        or ip.is_unspecified
    )


def resolve_public(host, allow_private=False):
    infos = socket.getaddrinfo(host, 443, type=socket.SOCK_STREAM)
    addrs = sorted({info[4][0] for info in infos})
    if not addrs:
        raise OSError("DNS lookup failed")
    if not allow_private:
        for a in addrs:
            if is_private_address(a):
                raise OSError("target resolves to a private/reserved address")
    return addrs[0]


def parse_auth_path(raw_path, token):
    """Return ('ping'|'status'|'fetch', host, upstream_path) or None."""
    prefix = "/T/" + token
    if not raw_path.startswith(prefix):
        return None
    rest = raw_path[len(prefix):]
    if rest == "/ping":
        return ("ping", "", "")
    if rest == "/status":
        return ("status", "", "")
    if rest.startswith("/https/"):
        target = rest[len("/https/"):]
        if not target:
            return None
        slash = target.find("/")
        if slash < 0:
            host, path = target, "/"
        else:
            host, path = target[:slash], target[slash:]
        if not host or any(c in host for c in " \t\r\n@/"):
            return None
        if not path.startswith("/"):
            path = "/" + path
        return ("fetch", host, path)
    return None


def write_auth_file(dir_path, host, port, token):
    d = Path(dir_path)
    d.mkdir(parents=True, exist_ok=True)
    f = d / "PROXY.PXY"
    f.write_text(f"{host}|{port}|{token}\n", encoding="ascii")
    return f


class ClientTracker:
    def __init__(self, idle_seconds=CLIENT_IDLE_SECONDS):
        self.lock = threading.Lock()
        self.idle = idle_seconds
        self.clients = {}

    def _prune(self, now):
        for ip in list(self.clients):
            c = self.clients[ip]
            if now - c["last"] > self.idle and not c["active"]:
                del self.clients[ip]

    def start(self, ip, target):
        now = time.time()
        with self.lock:
            self._prune(now)
            c = self.clients.get(ip)
            is_new = c is None
            if is_new:
                c = {"first": now, "last": now, "requests": 0, "bytes": 0,
                     "last_url": "", "active": 0, "connected": True}
                self.clients[ip] = c
            else:
                if now - c["last"] > self.idle:
                    c["connected"] = False
                c["connected"] = True
            c["active"] += 1
            c["last"] = now
            c["requests"] += 1
            c["last_url"] = target
        return is_new

    def finish(self, ip, sent_bytes):
        now = time.time()
        with self.lock:
            c = self.clients.get(ip)
            if not c:
                return
            c["active"] = max(0, c["active"] - 1)
            c["last"] = now
            c["bytes"] += max(0, sent_bytes)
            self._prune(now)

    def snapshot(self):
        now = time.time()
        with self.lock:
            self._prune(now)
            rows = []
            for ip, c in sorted(self.clients.items(), key=lambda kv: kv[1]["last"], reverse=True):
                connected = c["connected"] and (now - c["last"] <= self.idle or c["active"] > 0)
                rows.append({
                    "ip": ip,
                    "connected": connected,
                    "active": c["active"],
                    "requests": c["requests"],
                    "bytes": c["bytes"],
                    "last_seen": time.strftime("%H:%M:%S", time.localtime(c["last"])),
                    "last_url": c["last_url"],
                })
            return rows


def format_clients(rows):
    if not rows:
        return "No connected devices."
    lines = ["Connected devices:"]
    for r in rows:
        state = "online" if r["connected"] else "idle"
        if r["active"]:
            state = "active"
        lines.append(
            f"  {r['ip']:<15} {state:<6} req={r['requests']:<5} "
            f"bytes={r['bytes']:<8} last={r['last_seen']}  {r['last_url']}"
        )
    return "\n".join(lines)


class ProxyState:
    def __init__(self, host, port, token, allow_all, allowlist,
                 allow_private=False, max_body=MAX_BODY_DEFAULT):
        self.host = host
        self.port = port
        self.token = token
        self.allow_all = allow_all
        self.allowlist = allowlist
        self.allow_private = allow_private
        self.max_body = max_body
        self.tracker = ClientTracker()
        self.stop_event = threading.Event()


class ProxyHandler(BaseHTTPRequestHandler):
    server_version = "PicoDeckProxy/1.0"
    protocol_version = "HTTP/1.0"

    def log_message(self, fmt, *args):
        # Keep token-bearing URLs out of the default access log.
        return

    def send_plain(self, code, text, extra_headers=None):
        body = text.encode("utf-8") if isinstance(text, str) else text
        self.send_response(code)
        self.send_header("Content-Type", "text/plain; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        if extra_headers:
            for k, v in extra_headers.items():
                self.send_header(k, v)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)
        return len(body)

    def do_HEAD(self):
        self.handle_request()

    def do_GET(self):
        self.handle_request()

    def handle_request(self):
        st = self.server.state
        client = self.client_address[0]
        parsed = parse_auth_path(self.path, st.token)
        if parsed is None:
            self.send_plain(403, "Forbidden\n")
            return
        kind, host, upstream_path = parsed
        target = f"https://{host}{upstream_path}" if kind == "fetch" else f"{kind}"

        if kind == "ping":
            self.send_plain(200, "PICO-PROXY-OK\n")
            return
        if kind == "status":
            self.send_plain(200, format_clients(st.tracker.snapshot()) + "\n")
            return

        new_client = st.tracker.start(client, target)
        if not host_allowed(host, st.allow_all, st.allowlist):
            log(f"{client} BLOCKED {target}")
            st.tracker.finish(client, 0)
            if new_client:
                log(f"device connected: {client}")
                print(format_clients(st.tracker.snapshot()), flush=True)
            self.send_plain(403, "Host not allowed\n")
            return
        sent = 0
        code = 502
        try:
            resolve_public(host, st.allow_private)
            ctx = ssl.create_default_context()
            conn = http.client.HTTPSConnection(host, 443, timeout=12, context=ctx)
            try:
                conn.request(self.command if self.command == "HEAD" else "GET", upstream_path,
                             headers={"User-Agent": "PicoDeckProxy/1.0",
                                      "Accept-Encoding": "identity"})
                resp = conn.getresponse()
                body = resp.read(st.max_body + 1)
                if len(body) > st.max_body:
                    code = 413
                    sent = self.send_plain(413, "Response too large\n")
                else:
                    code = resp.status
                    self.send_response(code, resp.reason)
                    ctype = resp.getheader("Content-Type", "application/octet-stream")
                    self.send_header("Content-Type", ctype)
                    self.send_header("Content-Length", str(len(body)))
                    for h in ("Cache-Control", "ETag", "Last-Modified"):
                        v = resp.getheader(h)
                        if v:
                            self.send_header(h, v)
                    self.end_headers()
                    if self.command != "HEAD":
                        self.wfile.write(body)
                    sent = len(body)
            finally:
                conn.close()
        except Exception as e:
            code = 502
            sent = self.send_plain(502, f"Proxy error: {e}\n")

        st.tracker.finish(client, sent)
        if new_client:
            log(f"device connected: {client}")
            print(format_clients(st.tracker.snapshot()), flush=True)
        log(f"{client} {self.command} {target} -> {code} ({sent} B)")


def periodic_status(state, interval):
    last = None
    while not state.stop_event.wait(interval):
        rows = state.tracker.snapshot()
        cur = json.dumps(rows, sort_keys=True)
        if cur != last:
            last = cur
            print(format_clients(rows), flush=True)


def build_parser():
    ap = argparse.ArgumentParser(description="PicoDeck local HTTPS proxy")
    ap.add_argument("--config", default="proxy.ini", help="INI config file (default: proxy.ini)")
    ap.add_argument("--host", help="LAN IP to advertise (default: auto-detect)")
    ap.add_argument("--port", type=int, help="HTTP listen port (default: 8788)")
    ap.add_argument("--token", help="16-hex-char auth token (default: auto)")
    ap.add_argument("--allow-all", action="store_true", help="allow all public HTTPS hosts")
    ap.add_argument("--allow", action="append", default=[], help="allowlist host (repeatable)")
    ap.add_argument("--allow-private", action="store_true", help="allow private/loopback targets")
    ap.add_argument("--output", "--dir", dest="output", help="directory for PROXY.PXY (default: .)")
    ap.add_argument("--sd", help="mounted SD card root (writes PROXY.PXY there)")
    ap.add_argument("--status-interval", type=float, default=None,
                    help="seconds between connected-device status lines (0=off)")
    ap.add_argument("--no-write", action="store_true", help="do not write PROXY.PXY")
    return ap


def main(argv=None):
    args = build_parser().parse_args(argv)
    cfg = load_config(args.config)

    port = int(args.port if args.port is not None else cfg.get("port", DEFAULT_PORT))
    host = args.host or cfg.get("host") or detect_host()
    token = args.token or cfg.get("token") or "auto"
    if token == "auto":
        token = secrets.token_hex(8)
    token = token.strip()
    if not valid_token(token):
        sys.exit("error: token must be 16 hex characters (set token=auto in config)")
    allow_all = args.allow_all or as_bool(cfg.get("allow_all"), False)
    allowlist = list(args.allow) if args.allow else []
    if not allowlist:
        raw = cfg.get("allow", DEFAULT_ALLOW)
        allowlist = [x.strip() for x in raw.split(",") if x.strip()]
    allow_private = args.allow_private or as_bool(cfg.get("allow_private"), False)
    max_body = int(cfg.get("max_body", MAX_BODY_DEFAULT))
    output = args.sd or args.output or cfg.get("output") or "."
    status_interval = (args.status_interval if args.status_interval is not None
                       else float(cfg.get("status_interval", 5)))

    state = ProxyState(host, port, token, allow_all, allowlist, allow_private, max_body)
    httpd = ThreadingHTTPServer((cfg.get("bind", "0.0.0.0"), port), ProxyHandler)
    httpd.state = state

    if not args.no_write:
        f = write_auth_file(output, host, port, token)
        print(f"Wrote {f} ({host}|{port}|{token})")
    else:
        print(f"Proxy: http://{host}:{port} (no PROXY.PXY written)")
    print(f"Mode: {'allow-all public HTTPS' if allow_all else 'allowlist: ' + ', '.join(allowlist)}")
    print("Copy PROXY.PXY to the SD root, then SETTINGS -> WIFI -> HTTPS setup")
    print("Ping: http://%s:%d/T/%s/ping" % (host, port, token))
    print(format_clients([]))

    if status_interval and status_interval > 0:
        threading.Thread(target=periodic_status, args=(state, status_interval), daemon=True).start()

    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        print("\nStopping.")
    finally:
        state.stop_event.set()
        httpd.server_close()


if __name__ == "__main__":
    main()
