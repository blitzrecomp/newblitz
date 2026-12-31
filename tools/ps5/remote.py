#!/usr/bin/env python3
"""New Blitz Beta on a PS5, run from the Mac with nobody at the console (docs/PS5_HOMEBREW.md, "From the Mac").
Needs the console's ELF loader (9021) and its Web File Manager (8888), and tools/ps5/payload_sdk.sh's launch and close.
Only ever the beta (PPSA99962, /data/blitzrecomp-beta), and only when the console's owner has said it's free.

  PS5_HOST=<IP> tools/ps5/remote.py update            the newest build/ps5/app_beta eboot.bin put in, and started
  ... launch | close | state
  ... send "R3 8" +1 "UP 0.2" "SHOT"                  live commands (dev_input.cpp); +N waits; a ; joins lines sent at once
  ... log [lines] [regex] | ls <path>
live.txt has to be there before the title starts: launch and update see to it. Never delete or write anything but the beta's own."""
import json, os, re, socket, sys, time, urllib.parse as u, urllib.request as r

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
HOST = os.environ.get("PS5_HOST") or sys.exit("PS5_HOST=<the console's IP address>")
BASE, TITLE, DATA = f"http://{HOST}:8888", "PPSA99962", "/data/blitzrecomp-beta"
APP, HOME, WAITING = DATA + "/Blitz2026Recompiled", "/data/homebrew/" + TITLE, "/data/newblitz-beta-update"


def req(path, body=b"", headers={}, timeout=60):
    return json.loads(r.urlopen(r.Request(BASE + path, data=body, headers=headers, method="POST"), timeout=timeout).read())


def form(path, fields):
    return req(path, u.urlencode(fields).encode(), {"Content-Type": "application/x-www-form-urlencoded"})


def ls(path):
    return req("/api/list?" + u.urlencode({"path": path}))["entries"]


def text(path):
    for left in range(30, -1, -1):  # 409 while the file manager is busy with a copy
        try:
            t = r.urlopen(BASE + "/api/text?" + u.urlencode({"path": path}), timeout=30).read().decode(errors="replace")
            break
        except Exception as e:
            if left == 0:
                return f"! {e}"
            time.sleep(1)
    try:
        d = json.loads(t)
        return d.get("text") or d.get("content") or t
    except ValueError:
        return t


def put(folder, name, data):
    task = None
    for _ in range(30):
        try:
            task = form("/api/upload/prepare", dict(path=folder, src=name, total=len(data), count=1, rels=name, sizes=len(data))).get("task_id")
        except Exception:
            pass
        if task:
            break
        time.sleep(0.5)
    if not task:
        sys.exit("the PS5's file manager stays busy")
    req("/api/upload-file", data, {"Content-Type": "application/octet-stream", "X-WFM-Task-ID": str(task), "X-WFM-Index": "1", "X-WFM-Path": u.quote(folder, safe=""),
                                   "X-WFM-Rel": name, "X-WFM-Size": str(len(data)), "X-WFM-Overwrite": "1"}, 500)
    req("/api/upload/finish?" + u.urlencode({"task_id": task}))


def send(lines):  # a new line first each time, so the game never presses anything twice or cuts a command (watch_live_file)
    put(DATA, "live.txt", b"\n")
    time.sleep(0.05)
    put(DATA, "live.txt", ("\n" + "\n".join(lines) + "\n").encode())


def payload(kind):
    s = socket.create_connection((HOST, 9021), 5)
    with open(f"{ROOT}/build/ps5/host/{kind}-{TITLE}.elf", "rb") as f:
        s.sendall(f.read())
    s.settimeout(8)
    try:
        while b := s.recv(4000):
            print(b.decode(errors="replace").strip())
    except OSError:
        pass


def state():
    return [l for l in text("/data/shadowmount/debug.log").splitlines() if TITLE in l and ("[GAME] started" in l or "game stopped" in l)][-2:]


def running():
    s = state()
    return bool(s) and "started" in s[-1]


def wait_task(task, what):
    for _ in range(80):
        t = [k for k in req("/api/tasks")["tasks"] if k["id"] == task]
        if not t or t[0]["state"] not in ("running", "queued", "pending", "preparing"):
            return
        time.sleep(0.5)
    sys.exit(what + ": still going")


def update():
    with open(f"{ROOT}/build/ps5/app_beta/{TITLE}/eboot.bin", "rb") as f:
        data = f.read()
    size = lambda folder, name: next((e["size"] for e in ls(folder) if e["name"] == name), 0)
    if not size("/data", os.path.basename(WAITING)):
        req("/api/mkdir?" + u.urlencode({"path": "/data", "name": os.path.basename(WAITING)}))
    put(WAITING, "eboot.bin", data)
    if size(WAITING, "eboot.bin") != len(data):
        sys.exit("it didn't arrive whole")
    if running():
        payload("close")
        time.sleep(3)
        if running():
            sys.exit("the beta is still open: not touched")
    req("/api/rename?" + u.urlencode({"path": HOME + "/eboot.bin", "name": "eboot.prev"}))
    wait_task(form("/api/move", dict(paths=WAITING + "/eboot.bin", dst=HOME, overwrite="0"))["task_id"], "move")
    wait_task(form("/api/chmod", dict(paths=HOME + "/eboot.bin", mode="0777", recursive="0"))["task_id"], "chmod")
    if size(HOME, "eboot.bin") != len(data):
        req("/api/rename?" + u.urlencode({"path": HOME + "/eboot.prev", "name": "eboot.bin"}))
        sys.exit("the move failed: the old one is back")
    wait_task(form("/api/delete", dict(paths=HOME + "/eboot.prev\n" + WAITING))["task_id"], "tidy")
    print("installed", len(data), "bytes")
    launch()


def launch():
    if not any(e["name"] == "live.txt" for e in ls(DATA)):
        put(DATA, "live.txt", b"\n")
    payload("launch")
    time.sleep(2)
    print("\n".join(state()))


if __name__ == "__main__":
    what, args = (sys.argv[1:2] or ["help"])[0], sys.argv[2:]
    if what == "update": update()
    elif what == "launch": launch()
    elif what == "close": payload("close"); time.sleep(2); print("\n".join(state()))
    elif what == "state": print("\n".join(state()))
    elif what == "send":
        for a in args:
            time.sleep(float(a[1:])) if a[0] == "+" else send(a.split(";"))
    elif what == "log":
        find = re.compile(args[1], re.I) if len(args) > 1 else None
        lines = [l for l in text(APP + "/blitz.log").splitlines() if not find or find.search(l)]
        print("\n".join(l[:420] for l in lines[-int(args[0]) if args else -20:]))
    elif what == "ls":
        for e in ls(args[0]): print(e["type"], e["size"], e["mtime"], e["name"])
    else: print(__doc__)
