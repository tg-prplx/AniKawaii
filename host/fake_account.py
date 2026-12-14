#!/usr/bin/env python3
"""Local stand-in for the AniLiberty account API, for tests without a real account.
Account endpoints are played from memory in the documented formats; everything else is forwarded to the real API.
usage: fake_account.py PORT CERT.pem KEY.pem        POST /fake/{accept,reset,state,expire,down} steers it."""
import json, re, ssl, sys, time, urllib.parse, urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from datetime import datetime, timezone

REAL = "https://anilibria.top"
TYPES = {"PLANNED", "WATCHED", "WATCHING", "POSTPONED", "ABANDONED"}
S = {}
def reset():
    S.clear()
    S.update(otp={}, tokens={}, favs=[], marks={}, coll={}, log=[], down=False, busy=0, ttl=300, n=0)
reset()
cache, episodes = {}, {}
iso = lambda t: datetime.fromtimestamp(t, timezone.utc).strftime("%Y-%m-%dT%H:%M:%S+00:00")

def real(path):
    if path not in cache:
        rq = urllib.request.Request(REAL + path, headers={"Accept": "application/json", "User-Agent": "AniKawaii tests"})
        with urllib.request.urlopen(rq, timeout=20) as r: cache[path] = (r.status, r.headers.get("Content-Type", ""), r.read())
    return cache[path]
def release(i):
    r = json.loads(real(f"/api/v1/anime/releases/{i}?include=id,name,poster.src,year,episodes.id,episodes.ordinal,episodes.duration")[2])
    for e in r.get("episodes") or []: episodes[e["id"]] = (r, e)
    return r
def pick(o, paths):  # the server's include=a,b.c filter
    if isinstance(o, list): return [pick(x, paths) for x in o]
    if not isinstance(o, dict): return o
    out = {}
    for p in paths:
        k, _, rest = p.partition(".")
        if k in o:
            if not rest: out[k] = o[k]
            else:
                sub = [q.partition(".")[2] for q in paths if q.startswith(k + ".")]
                out[k] = pick(o[k], sub)
    return out

class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def handle(self):
        try: super().handle()
        except OSError: pass  # the client went away
    def send(self, code, o=None, ctype="application/json", raw=None):
        b = raw if raw is not None else json.dumps(o).encode()
        self.send_response(code); self.send_header("Content-Type", ctype); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def page(self, items, q):
        n, p = int(q.get("limit", ["15"])[0]), int(q.get("page", ["1"])[0])
        if n > 50: return self.send(422, {"errors": {"limit": ["too big"]}})
        inc = q.get("include", [""])[0].split(",")
        part = items[(p - 1) * n:p * n]
        self.send(200, {"data": pick(part, inc) if inc != [""] else part, "meta": {"pagination": {"total": len(items), "count": len(part), "per_page": n, "current_page": p, "total_pages": max(1, -(-len(items) // n))}}})
    def do_GET(self): self.go("GET")
    def do_POST(self): self.go("POST")
    def do_DELETE(self): self.go("DELETE")
    def go(self, m):
        u = urllib.parse.urlparse(self.path); q = urllib.parse.parse_qs(u.query); p = u.path.replace("/api/v1", "", 1)
        n = int(self.headers.get("Content-Length") or 0); raw = self.rfile.read(n) if n else b""
        try: body = json.loads(raw) if raw else None
        except ValueError: return self.send(400, {"message": "bad json"})
        if p.startswith("/fake/"): return self.fake(p[6:], body)
        if S["busy"]:
            S["busy"] -= 1
            self.send_response(429); self.send_header("Retry-After", "1"); self.send_header("Content-Length", "0"); self.end_headers(); return
        if S["down"]: return self.send(503, {"message": "down"})
        user = S["tokens"].get((self.headers.get("Authorization") or "").replace("Bearer ", "", 1))
        if p.startswith("/accounts/") or p.endswith("/episodes/timecodes"): S["log"].append(f"{m} {p}")
        elif self.headers.get("Authorization"): S["log"].append(f"LEAK {p}")  # the key must only go to account calls
        if p == "/accounts/otp/get":
            S["n"] += 1; code = f"{S['n']:06d}"
            S["otp"][code] = dict(dev=body["device_id"], user=None, until=time.time() + S["ttl"])
            return self.send(200, {"otp": {"code": code, "user_id": None, "device_id": body["device_id"], "expired_at": iso(time.time() + S["ttl"])}, "remaining_time": S["ttl"] - .5})
        if p == "/accounts/otp/login":
            o = S["otp"].get(body["code"])
            if not o or o["dev"] != body["device_id"] or o["until"] < time.time(): return self.send(404, {"message": "Not found."})
            if not o["user"]: return self.send(401, {"code": "CODE_IS_NOT_ACCEPTED", "message": "-"})
            t = f"token-{len(S['tokens']) + 1}-" + "x" * 180; S["tokens"][t] = o["user"]; del S["otp"][body["code"]]
            return self.send(200, {"token": t})
        if p == "/accounts/users/auth/login":
            if body != {"login": "tester", "password": "p@ss \"word\""}: return self.send(401, {"message": "-"})
            t = f"token-{len(S['tokens']) + 1}"; S["tokens"][t] = 777; return self.send(200, {"token": t})
        mt = re.fullmatch(r"/anime/releases/(\d+)/episodes/timecodes", p)
        if p.startswith("/accounts/") or mt:
            if not user: return self.send(403, {"message": "This action is unauthorized."})
            return self.account(m, p, q, body, user, mt)
        if m != "GET": return self.send(405, {})
        try: s, c, b = real(self.path)
        except urllib.error.HTTPError as e: return self.send(e.code, {"message": str(e)})
        except Exception as e: return self.send(502, {"message": str(e)})
        self.send(s, ctype=c, raw=b)
    def account(self, m, p, q, body, user, mt):
        if mt:
            release(int(mt[1])); return self.send(200, [dict(v, release_episode_id=k, user_id=user, id=1) for k, v in S["marks"].items() if k in episodes and episodes[k][0]["id"] == int(mt[1])])
        p = p.replace("/accounts/users", "")
        if p == "/auth/logout": S["tokens"] = {k: v for k, v in S["tokens"].items() if "Bearer " + k != self.headers["Authorization"]}; return self.send(200, {"token": None})
        if p == "/me/profile": return self.send(200, pick({"id": user, "login": "tester", "nickname": "Тестер" if user == 777 else None, "email": "x"}, q["include"][0].split(",")))
        if p == "/me/favorites/releases": return self.page([release(i) for i in S["favs"]], q)
        if p == "/me/favorites":
            ids = [int(x["release_id"]) for x in body]; assert ids
            S["favs"] = [i for i in S["favs"] if i not in ids]
            if m == "POST": S["favs"] = ids + S["favs"]
            return self.send(200, S["favs"])
        if p == "/me/collections/ids": return self.send(200, [[k, v] for k, v in S["coll"].items()])
        if p == "/me/collections/releases":
            t = q["type_of_collection"][0]; assert t in TYPES
            return self.page([release(k) for k, v in S["coll"].items() if v == t], q)
        if p == "/me/collections":
            for x in body:
                if m == "DELETE": S["coll"].pop(x["release_id"], None)
                elif x["type_of_collection"] in TYPES: S["coll"][x["release_id"]] = x["type_of_collection"]
                else: return self.send(422, {})
            return self.send(200, [[k, v] for k, v in S["coll"].items()])
        if p == "/me/views/history":
            v = sorted(S["marks"].items(), key=lambda kv: kv[1]["updated_at"], reverse=True)
            return self.page([dict(x, id=1, user_id=user, release_episode_id=k, release_episode=dict(episodes[k][1], release=episodes[k][0])) for k, x in v if k in episodes], q)
        if p == "/me/views/timecodes" and m == "POST":
            for x in body:
                if set(x) != {"time", "is_watched", "release_episode_id"} or not re.fullmatch(r"[0-9a-f-]{36}", x["release_episode_id"]): return self.send(422, {})
                S["marks"][x["release_episode_id"]] = {"time": x["time"], "is_watched": x["is_watched"], "updated_at": iso(time.time())}
            return self.send(200, None)
        self.send(404, {"message": "Not found."})
    def fake(self, cmd, body):
        body = body or {}
        if cmd == "reset": reset()
        if cmd == "accept":
            for o in S["otp"].values(): o["user"] = body.get("user", 777)
        if cmd == "revoke": S["tokens"].clear()
        if cmd == "set":
            for k, v in body.items(): S[k] = v
        if cmd == "fav": release(body["id"]); S["favs"].insert(0, body["id"])
        if cmd == "mark":  # progress made on "another device"
            r = release(body["id"]); e = [x for x in r["episodes"] if x["ordinal"] == body["ep"]][0]
            S["marks"][e["id"]] = {"time": body["time"], "is_watched": body.get("seen", False), "updated_at": iso(time.time() + body.get("ago", 0) * -1)}
        self.send(200, dict(favs=S["favs"], coll=S["coll"], log=S["log"], tokens=len(S["tokens"]), marks={f"{episodes[k][0]['id']}:{episodes[k][1]['ordinal']:g}": [v["time"], v["is_watched"]] for k, v in S["marks"].items() if k in episodes}))

s = ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1])), H)
c = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); c.load_cert_chain(sys.argv[2], sys.argv[3]); s.socket = c.wrap_socket(s.socket, server_side=True)
print("ready", flush=True); s.serve_forever()
