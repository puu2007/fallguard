#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
server.py — ตัวรับแจ้งเตือนของ FallGuard และเสิร์ฟแอปให้ลูกหลาน

    python app/server.py                 เปิดที่ http://0.0.0.0:8080
    python app/server.py --port 9000
    python app/server.py --token abc123  ตั้งโทเคนให้ตรงกับ ALERT_TOKEN ในเฟิร์มแวร์

บอร์ดยิง POST มาที่ /event  (คือค่า ALERT_URL ใน firmware/FallGuard/config.h)
แอปในโทรศัพท์เปิด /  แล้วรับสถานะสดผ่าน Server-Sent Events ที่ /api/stream

═══════════════════════════════════════════════════════════════════════════
 หน้าที่ของชั้นนี้ — สิ่งที่บอร์ดทำเองไม่ได้
═══════════════════════════════════════════════════════════════════════════
บอร์ดรู้แค่ว่า "ยิง HTTP ออกไปแล้วได้ 200 กลับมา" มันไม่มีทางรู้ว่า
*มีมนุษย์เห็นหรือยัง*  ระบบเฝ้าระวังที่ยิงแจ้งเตือนเข้าไปในความว่างเปล่า
แล้วนับว่าตัวเองทำงานสำเร็จ คือระบบที่ล้มเหลวโดยไม่มีใครรู้

ชั้นนี้จึงรับผิดชอบสามอย่างที่เฟิร์มแวร์รับผิดชอบไม่ได้

  1. **การรับทราบของมนุษย์**  ถ้าไม่มีใครกด "รับทราบ" ภายใน ack_timeout_s
     เหตุการณ์จะถูกทำเครื่องหมายว่า *ไม่มีคนรับ* แล้วส่งต่อไปยังผู้ติดต่อคนถัดไป
     บันไดของเฟิร์มแวร์เดินตามเวลา  บันไดของชั้นนี้เดินตามคน

  2. **ความเงียบคือความผิดปกติ**  ถ้าสัญญาณชีพขาดเกิน watchdog_s
     แปลว่าไฟดับ เราเตอร์ล่ม หรือบอร์ดค้าง  ทั้งสามกรณีคือ "บ้านไม่ถูกเฝ้าแล้ว"
     ซึ่งต้องบอกผู้ใช้ ไม่ใช่ปล่อยให้หน้าจอค้างอยู่ที่คำว่า "ปกติ"

  3. **ความจริงของเวลานิ่ง**  บอร์ดส่ง immobile_s ณ วินาทีที่ส่ง
     ชั้นนี้เก็บ "เวลาที่ได้รับ" คู่กันไว้เสมอ แอปจึงเดินนาฬิกาต่อได้อย่างซื่อสัตย์
     และ **หยุดเดินทันทีที่ลิงก์ขาด** เพราะหลังจากนั้นเราไม่รู้อะไรอีกแล้ว

═══════════════════════════════════════════════════════════════════════════
 ขอบเขตที่ต้นแบบนี้ยังไปไม่ถึง — อย่าอ้างเกินนี้
═══════════════════════════════════════════════════════════════════════════
* การแจ้งเตือนไปถึงเครื่องได้เฉพาะตอนที่แอปเปิดอยู่ (Notification API)
  การส่งถึงเครื่องที่ปิดแอปแล้วต้องใช้ push จริง (FCM/APNs) ซึ่งไม่ได้ทำในนี้
  ช่องทางสำรองที่ทำได้จริงตอนนี้คือ webhook ขาออกของผู้ติดต่อแต่ละคน
* ไม่มี TLS และไม่มีระบบบัญชีผู้ใช้ — ใช้ในวงแลนหรือหลังพร็อกซีเท่านั้น
* โทเคนเป็นค่าเดียวร่วมกันทั้งระบบ เท่ากับที่เฟิร์มแวร์ทำ ไม่ได้แข็งแรงไปกว่ากัน
"""
import argparse
import io
import json
import os
import queue
import sys
import threading
import time
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

# console ของ Windows เป็น cp874 ซึ่งเข้ารหัสสัญลักษณ์หลายตัวไม่ได้
for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass

HERE = os.path.dirname(os.path.abspath(__file__))
WEB = os.path.join(HERE, "web")
DATA = os.path.join(HERE, "data")

# ─────────────────────────── ระดับการแจ้งเตือน ───────────────────────────
# ค่าตัวเลขในนี้คือ "ความเร่งด่วนสำหรับมนุษย์" ไม่ใช่ค่า enum ของเฟิร์มแวร์
# (AL_RESOLVED กับ AL_DEGRADED มีค่า enum สูงแต่ไม่ใช่เรื่องด่วน)
SEV = {
    "heartbeat":     0,
    "resolved":      0,
    "degraded":      0,
    "suspect":       1,
    "no_response":   2,
    "notify_family": 3,
    "notify_carer":  4,
    "urge_ems":      5,
    "long_lie":      6,
}
# ระดับที่ทำให้แอปส่งเสียงและยึดหน้าจอ  ต่ำกว่านี้แจ้งแบบเงียบ
ALARM_SEV = 3

DEFAULT_CONFIG = {
    "token": "REPLACE_WITH_YOUR_TOKEN",
    "home_name": "บ้านคุณยาย",
    "elder_name": "คุณยาย",
    "elder_phone": "",
    "emergency_number": "1669",
    "ack_timeout_s": 120,
    "watchdog_s": 180,
    "offline_alarm_s": 900,
    "quiet_hours": [22, 7],
    "contacts": [
        {"name": "ลูกคนโต", "phone": "", "webhook": ""},
        {"name": "เพื่อนบ้าน", "phone": "", "webhook": ""},
    ],
}


def load_config(path):
    if not os.path.exists(path):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        io.open(path, "w", encoding="utf-8").write(
            json.dumps(DEFAULT_CONFIG, ensure_ascii=False, indent=2))
        print("สร้างไฟล์ตั้งค่าเริ่มต้นที่", path)
    cfg = dict(DEFAULT_CONFIG)
    try:
        cfg.update(json.load(io.open(path, encoding="utf-8")))
    except Exception as e:
        print("อ่านไฟล์ตั้งค่าไม่ได้ ใช้ค่าเริ่มต้นแทน:", e)
    return cfg


# ─────────────────────── สถานะที่ใช้ร่วมกันทุกเธรด ───────────────────────
_lock = threading.RLock()
_clients = []
_clients_lock = threading.Lock()

CFG = {}
DEVICES = {}        # device_id -> ข้อมูลล่าสุดของโหนดนั้น
INCIDENTS = {}      # device_id -> เหตุการณ์ที่ยังเปิดอยู่ (หรือไม่มีคีย์)
HISTORY = []        # เหตุการณ์ที่ปิดแล้ว เรียงใหม่สุดขึ้นก่อน (เก็บในหน่วยความจำ 100 รายการ)
_next_id = [1]


def now():
    return time.time()


def load_history():
    """อ่านเหตุการณ์ที่ปิดแล้วกลับมาตอนเริ่มโปรแกรม

    ถ้าไม่ทำข้อนี้ ประวัติจะหายทุกครั้งที่รีสตาร์ตเซิร์ฟเวอร์
    ซึ่งแปลว่าหลักฐานว่า "เคยเตือนผิดกี่ครั้ง" หายไปด้วย — เป็นข้อมูลที่ทิ้งไม่ได้
    """
    path = os.path.join(DATA, "incidents.jsonl")
    if not os.path.exists(path):
        return
    rows = []
    for line in io.open(path, encoding="utf-8"):
        line = line.strip()
        if not line:
            continue
        try:
            rows.append(json.loads(line))
        except Exception:
            continue
    rows.sort(key=lambda r: r.get("opened_at", 0), reverse=True)
    HISTORY.extend(rows[:100])
    if rows:
        _next_id[0] = max(int(r.get("id", 0)) for r in rows) + 1
    print("อ่านประวัติเดิม %d เหตุการณ์" % len(HISTORY))


def log_jsonl(name, obj):
    os.makedirs(DATA, exist_ok=True)
    with io.open(os.path.join(DATA, name), "a", encoding="utf-8") as f:
        f.write(json.dumps(obj, ensure_ascii=False) + "\n")


def broadcast(obj):
    data = json.dumps(obj, ensure_ascii=False)
    with _clients_lock:
        dead = []
        for q in _clients:
            try:
                q.put_nowait(data)
            except queue.Full:
                dead.append(q)
        for q in dead:
            _clients.remove(q)


# ────────────────────────────── ภาพรวมสถานะ ──────────────────────────────
def link_state(dev, t):
    """ลิงก์ยังมีชีวิตอยู่ไหม — ตัดสินจากเวลาที่ได้ยินเสียงครั้งล่าสุดเท่านั้น"""
    age = t - dev["last_seen"]
    if age > CFG["watchdog_s"]:
        return "offline"
    if dev.get("health") == "degraded" or dev.get("sense_q", 1.0) < 0.6:
        return "degraded"
    return "online"


def worst_incident():
    """เหตุการณ์ที่เปิดอยู่และหนักที่สุด — แอปแสดงทีละหนึ่งเรื่องเสมอ"""
    best = None
    for inc in INCIDENTS.values():
        if best is None or inc["sev"] > best["sev"] or (
                inc["sev"] == best["sev"] and inc["opened_at"] < best["opened_at"]):
            best = inc
    return best


def snapshot():
    t = now()
    devs = []
    for did, d in sorted(DEVICES.items()):
        e = dict(d)
        e["device"] = did
        e["link"] = link_state(d, t)
        e["age_s"] = round(t - d["last_seen"], 1)
        devs.append(e)

    inc = worst_incident()
    if inc:
        inc = dict(inc)
        # ผู้รับคนแรกยังไม่กดรับทราบภายในเวลาที่กำหนดหรือยัง
        inc["unattended"] = bool(
            inc["sev"] >= ALARM_SEV and not inc["acked_by"] and
            (t - inc["opened_at"]) > CFG["ack_timeout_s"])

    return {
        "t": "state",
        "server_now": t,
        "home": CFG["home_name"],
        "elder": CFG["elder_name"],
        "elder_phone": CFG["elder_phone"],
        "emergency": CFG["emergency_number"],
        "contacts": CFG["contacts"],
        # เกณฑ์ตัดสินเดินทางไปกับสแนปช็อตเสมอ ไม่ให้ปลายทางฝังค่าเดียวกันซ้ำ
        # ตอนนี้มีสามปลายทางที่อ่านค่านี้ — app/web/app.js, mobile WatchService.kt
        # และสคริปต์ทดสอบ  ถ้าใครฝังเลข 3 ไว้เอง วันหนึ่งจะเพี้ยนกันเงียบ ๆ
        "alarm_sev": ALARM_SEV,
        "ack_timeout_s": CFG["ack_timeout_s"],
        "watchdog_s": CFG["watchdog_s"],
        "offline_alarm_s": CFG["offline_alarm_s"],
        "devices": devs,
        "incident": inc,
        "history": HISTORY[:40],
    }


def push_state():
    broadcast(snapshot())


# ───────────────────────── ช่องทางสำรองขาออก ─────────────────────────
def forward(contact, inc, why):
    """ยิง webhook ของผู้ติดต่อ  ทำในเธรดแยกเพื่อไม่ให้บล็อกการรับ POST จากบอร์ด"""
    url = (contact or {}).get("webhook") or ""
    if not url:
        return
    body = json.dumps({
        "text": "%s: %s ที่ %s นิ่งมา %d วินาที (%s)" % (
            why, CFG["elder_name"], inc.get("zone", "-"),
            inc.get("immobile_s", 0), inc.get("level", "-")),
        "incident": inc,
    }, ensure_ascii=False).encode("utf-8")

    def go():
        try:
            req = urllib.request.Request(
                url, data=body, headers={"Content-Type": "application/json"})
            with urllib.request.urlopen(req, timeout=6) as r:
                ok, code = True, r.status
        except Exception as e:
            ok, code = False, str(e)
        log_jsonl("events.jsonl", {"ts": now(), "kind": "forward",
                                  "to": contact.get("name"), "ok": ok, "code": code})
        print("[fwd] %s → %s" % (contact.get("name"), code))

    threading.Thread(target=go, daemon=True).start()


# ───────────────────────────── รับจากบอร์ด ─────────────────────────────
def close_incident(did, reason, label=None, who=None):
    inc = INCIDENTS.pop(did, None)
    if not inc:
        return
    inc["closed_at"] = now()
    inc["close_reason"] = reason
    if label:
        inc["label"] = label
    if who:
        inc["closed_by"] = who
    HISTORY.insert(0, inc)
    del HISTORY[100:]
    log_jsonl("incidents.jsonl", inc)


def on_event(ev):
    """ประมวลผลเรคอร์ดหนึ่งชิ้นจากบอร์ด — เรียกโดยถือ _lock อยู่แล้ว"""
    t = now()
    did = ev.get("device") or "unknown"
    lvl = ev.get("level") or "unknown"
    sev = SEV.get(lvl, 1)

    dev = DEVICES.setdefault(did, {"first_seen": t, "missed": 0, "seq": 0})
    prev_seq = dev.get("seq", 0)
    seq = int(ev.get("seq", 0) or 0)
    # ลำดับที่หายไป = แจ้งเตือนที่ไม่เคยมาถึง  ผู้ใช้ต้องรู้ว่ามีรูโหว่
    # (บอร์ดรีบูตแล้วนับใหม่จาก 1 ไม่นับเป็นของหาย)
    if prev_seq and seq > prev_seq + 1:
        dev["missed"] = dev.get("missed", 0) + (seq - prev_seq - 1)
    dev.update({
        "seq": seq,
        "zone": ev.get("zone", ""),
        "last_seen": t,
        "last_level": lvl,
        "immobile_s": int(ev.get("immobile_s", 0) or 0),
        "immobile_at": t,
        "prompted": bool(ev.get("prompted", False)),
        "sense_q": float(ev.get("sense_q", 1.0) or 0.0),
        "rate_hz": float(ev.get("rate_hz", 0.0) or 0.0),
        "jitter_ms": float(ev.get("jitter_ms", 0.0) or 0.0),
        "max_gap_ms": int(ev.get("max_gap_ms", 0) or 0),
        "rssi": int(ev.get("rssi", 0) or 0),
        "dropped": int(ev.get("dropped", 0) or 0),
        "reconnects": int(ev.get("reconnects", 0) or 0),
        "rest_zones": int(ev.get("rest_zones", 0) or 0),
        "learning": bool(ev.get("learning", False)),
        "uptime_h": int(ev.get("uptime_h", 0) or 0),
        "note": ev.get("note", ""),
    })
    if lvl == "degraded":
        dev["health"] = "degraded"
    elif lvl == "heartbeat":
        dev["health"] = ev.get("note", "") or "online"

    log_jsonl("events.jsonl", dict(ev, ts=t, kind="event"))

    # ── เหตุการณ์จบแล้ว ──
    if lvl == "resolved":
        close_incident(did, "อุปกรณ์รายงานว่าผู้ใช้ลุกขึ้นเองแล้ว")
        return
    if sev == 0:
        return          # heartbeat / degraded ไม่เปิดเหตุการณ์

    # ── เปิดหรืออัปเดตเหตุการณ์ ──
    inc = INCIDENTS.get(did)
    if inc is None:
        inc = {
            "id": _next_id[0], "device": did, "zone": dev["zone"],
            "opened_at": t, "sev": 0, "level": lvl,
            # ธงซ้อมมากับเหตุการณ์ ไม่ได้ตั้งจากฝั่งเซิร์ฟเวอร์
            # เฟิร์มแวร์จริงไม่เคยส่งฟิลด์นี้ ค่าจึงเป็น false เสมอในการใช้งานจริง
            # ตัวทดสอบส่ง drill=true มา เพื่อให้ใบแจ้งเตือนบนมือถือขึ้น "[ซ้อม]"
            # และปุ่มโทร 1669 ถูกปิดไว้ — ปลุกจริง แต่ไม่ปลอมเป็นเหตุจริง
            "acked_by": None, "acked_at": None, "drill": bool(ev.get("drill")),
            "escalated_to": 0, "label": None, "trail": [],
        }
        _next_id[0] += 1
        INCIDENTS[did] = inc

    rising = sev > inc["sev"]
    if ev.get("drill"):
        inc["drill"] = True
    inc["level"] = lvl
    inc["sev"] = max(inc["sev"], sev)
    inc["immobile_s"] = dev["immobile_s"]
    inc["immobile_at"] = t
    inc["prompted"] = dev["prompted"]
    inc["sense_q"] = dev["sense_q"]
    inc["note"] = dev["note"]
    inc["trail"].append({"ts": t, "level": lvl, "immobile_s": dev["immobile_s"]})
    del inc["trail"][30:]

    # ระดับที่สูงขึ้นคือเรื่องใหม่เสมอ — ปลุกซ้ำแม้เพิ่งกดรับทราบไป
    if rising and sev >= ALARM_SEV:
        inc["acked_by"] = None
        inc["acked_at"] = None
        if CFG["contacts"]:
            forward(CFG["contacts"][0], inc, "แจ้งเตือน")


# ──────────────────────── การซ้อมแจ้งเตือน ────────────────────────
# บันไดเดียวกับของจริง (2 / 5 นาที) ย่นเวลาจริงลงเหลือไม่กี่วินาที
# ตัวเลข immobile_s ยังตรงกับขั้นของบันไดเสมอ ไม่ได้แต่งขึ้นใหม่
# — หลักการ "เวลานิ่งที่รายงานออกไปต้องเป็นความจริงเสมอ" ใช้กับการซ้อมด้วย
DRILL_LADDER = [
    (0.0, "suspect",       120, "ซ้อม — นิ่งครบ 2 นาที เริ่มขั้นตอนยืนยัน"),
    (2.0, "no_response",   152, "ซ้อม — ไม่ตอบสนองการยืนยัน"),
    (2.0, "notify_family", 300, "ซ้อม — นิ่งครบ 5 นาที ยกระดับถึงขั้นแจ้งลูกหลาน"),
]


def drill_step(did, level, immobile_s, note):
    """ยิงหนึ่งขั้นของการซ้อม  ผู้เรียกต้องถือ _lock อยู่แล้ว"""
    dev = DEVICES.setdefault(did, {"first_seen": now(), "missed": 0, "seq": 0})
    on_event({"device": did, "zone": dev.get("zone") or "—",
              "seq": dev.get("seq", 0) + 1, "level": level,
              "immobile_s": immobile_s, "prompted": False, "sense_q": 1.0,
              "rate_hz": 100.0, "note": note, "drill": True})


def run_drill(did, delay):
    """นับถอยหลังแล้วเดินบันไดให้ครบ  รันในเธรดของตัวเอง"""
    with _lock:
        drill_step(did, "heartbeat", 0, "ซ้อม — เริ่มนับถอยหลัง")
        push_state()
    print("[drill] เริ่มซ้อมในอีก %.0f วินาที" % delay)
    time.sleep(delay)
    for wait, level, immobile_s, note in DRILL_LADDER:
        time.sleep(wait)
        with _lock:
            drill_step(did, level, immobile_s, note)
            push_state()
        print("[drill] %-14s immobile=%ss" % (level, immobile_s))


# ──────────────────────── เธรดเฝ้าเวลา (ตัวที่ทำให้ความเงียบดังขึ้น) ────────────────────────
def watchdog():
    was = {}
    while True:
        time.sleep(1.0)
        t = now()
        changed = False
        with _lock:
            for did, d in DEVICES.items():
                st = link_state(d, t)
                if was.get(did) != st:
                    was[did] = st
                    changed = True
                    log_jsonl("events.jsonl",
                              {"ts": t, "kind": "link", "device": did, "state": st})
                    print("[link] %s → %s" % (did, st))

            for inc in list(INCIDENTS.values()):
                if inc["sev"] < ALARM_SEV or inc["acked_by"]:
                    continue
                waited = t - inc["opened_at"]
                # ส่งต่อไปยังผู้ติดต่อคนถัดไปทุกครั้งที่ครบรอบเวลารับทราบ
                want = int(waited // max(CFG["ack_timeout_s"], 10))
                if want > inc["escalated_to"] and want < len(CFG["contacts"]) + 1:
                    inc["escalated_to"] = want
                    changed = True
                    if want < len(CFG["contacts"]):
                        forward(CFG["contacts"][want], inc,
                                "ไม่มีใครรับทราบ ส่งต่อ")
                    log_jsonl("events.jsonl", {"ts": t, "kind": "unattended",
                                               "incident": inc["id"], "step": want})
        # นาฬิกาบนหน้าจอเดินฝั่งเบราว์เซอร์ ที่นี่ส่งเฉพาะตอนสถานะเปลี่ยนจริง
        if changed:
            with _lock:
                push_state()


# ───────────────────────────── เว็บเซิร์ฟเวอร์ ─────────────────────────────
MIME = {".html": "text/html; charset=utf-8", ".js": "application/javascript; charset=utf-8",
        ".css": "text/css; charset=utf-8", ".json": "application/json; charset=utf-8",
        ".svg": "image/svg+xml", ".png": "image/png", ".webmanifest": "application/manifest+json"}


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "FallGuard/1.0"

    def log_message(self, *a):
        pass

    # ── ตัวช่วย ──
    def _json(self, obj, code=200):
        b = json.dumps(obj, ensure_ascii=False).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(b)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(b)

    def _body(self):
        n = int(self.headers.get("Content-Length") or 0)
        raw = self.rfile.read(n) if n else b""
        try:
            return json.loads(raw.decode("utf-8"))
        except Exception:
            return None

    def _authed(self):
        want = "Bearer " + CFG["token"]
        return self.headers.get("Authorization", "") == want

    # ── GET ──
    def do_GET(self):
        path = self.path.split("?", 1)[0]
        if path == "/api/stream":
            return self._sse()
        if path == "/api/state":
            with _lock:
                return self._json(snapshot())
        if path == "/api/health":
            return self._json({"ok": True, "devices": len(DEVICES)})

        rel = "index.html" if path == "/" else path.lstrip("/")
        full = os.path.normpath(os.path.join(WEB, rel))
        if not full.startswith(WEB) or not os.path.isfile(full):
            return self._json({"error": "not found"}, 404)
        data = io.open(full, "rb").read()
        self.send_response(200)
        self.send_header("Content-Type",
                         MIME.get(os.path.splitext(full)[1], "application/octet-stream"))
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    # ── POST ──
    def do_POST(self):
        path = self.path.split("?", 1)[0]

        if path == "/event":
            if CFG["token"] and not self._authed():
                return self._json({"error": "unauthorized"}, 401)
            ev = self._body()
            if not isinstance(ev, dict):
                return self._json({"error": "bad json"}, 400)
            with _lock:
                on_event(ev)
                push_state()
            print("[event] %-14s %-14s immobile=%ss sense_q=%s" % (
                ev.get("device", "?"), ev.get("level", "?"),
                ev.get("immobile_s", "?"), ev.get("sense_q", "?")))
            return self._json({"ok": True})

        b = self._body() or {}
        with _lock:
            if path == "/api/ack":
                inc = worst_incident()
                if not inc:
                    return self._json({"error": "no active incident"}, 409)
                inc["acked_by"] = b.get("who") or "ไม่ระบุชื่อ"
                inc["acked_at"] = now()
                log_jsonl("events.jsonl", {"ts": now(), "kind": "ack",
                                           "incident": inc["id"], "who": inc["acked_by"]})
                push_state()
                return self._json({"ok": True})

            if path == "/api/resolve":
                inc = worst_incident()
                if not inc:
                    return self._json({"error": "no active incident"}, 409)
                # ป้ายกำกับที่คนกดคือ ground truth ชิ้นเดียวที่โครงการนี้มี
                close_incident(inc["device"], "ผู้ใช้แอปปิดเหตุการณ์เอง",
                               label=b.get("label"), who=b.get("who"))
                push_state()
                return self._json({"ok": True})

            if path == "/api/drill":
                # ซ้อมแจ้งเตือน — เดินทั้งสายเหมือนของจริง แต่ติดป้ายไว้ทุกที่
                did = b.get("device") or (next(iter(DEVICES)) if DEVICES else "drill-node")
                DEVICES.setdefault(did, {"first_seen": now(), "missed": 0, "seq": 0})

                # หน่วงเวลาก่อนเริ่ม — มีไว้เพื่อการทดสอบจากมือถือโดยเฉพาะ
                # คนกดปุ่มบนมือถือแล้วต้อง **ล็อกหน้าจอ** ให้ทัน
                # เพราะประเด็นที่ทดสอบคือบริการเบื้องหน้ายังปลุกได้ตอนจอดับหรือไม่
                # ถ้ายิงทันทีเหมือนเดิม จะได้ทดสอบแค่ตอนที่แอปเปิดอยู่หน้าจอ
                delay = b.get("delay")
                try:
                    delay = max(0.0, min(120.0, float(delay)))
                except (TypeError, ValueError):
                    delay = 0.0

                if delay <= 0:
                    drill_step(did, "notify_family", 300, "ซ้อมแจ้งเตือน")
                    push_state()
                    return self._json({"ok": True, "delay": 0})

                threading.Thread(target=run_drill, args=(did, delay),
                                 daemon=True).start()
                return self._json({"ok": True, "delay": delay})

        return self._json({"error": "not found"}, 404)

    # ── SSE ──
    def _sse(self):
        q = queue.Queue(maxsize=64)
        with _clients_lock:
            _clients.append(q)
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream; charset=utf-8")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Connection", "keep-alive")
        self.send_header("X-Accel-Buffering", "no")
        self.end_headers()
        try:
            with _lock:
                first = json.dumps(snapshot(), ensure_ascii=False)
            self.wfile.write(("data: %s\n\n" % first).encode("utf-8"))
            self.wfile.flush()
            while True:
                try:
                    msg = q.get(timeout=15)
                except queue.Empty:
                    self.wfile.write(b": keepalive\n\n")   # กัน proxy ตัดสาย
                    self.wfile.flush()
                    continue
                self.wfile.write(("data: %s\n\n" % msg).encode("utf-8"))
                self.wfile.flush()
        except Exception:
            pass
        finally:
            with _clients_lock:
                if q in _clients:
                    _clients.remove(q)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--config", default=os.path.join(HERE, "config.json"))
    ap.add_argument("--token", help="ทับค่า token ในไฟล์ตั้งค่า")
    a = ap.parse_args()

    global CFG
    CFG = load_config(a.config)
    if a.token:
        CFG["token"] = a.token

    load_history()
    threading.Thread(target=watchdog, daemon=True).start()
    srv = ThreadingHTTPServer((a.host, a.port), Handler)
    srv.daemon_threads = True
    print("FallGuard — ตัวรับแจ้งเตือน")
    print("  แอป      http://localhost:%d" % a.port)
    print("  ALERT_URL ที่ต้องใส่ในเฟิร์มแวร์   http://<ไอพีเครื่องนี้>:%d/event" % a.port)
    print("  โทเคน    %s" % ("(ปิดการตรวจ)" if not CFG["token"] else CFG["token"]))
    print("  ข้อมูล   %s" % DATA)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        print("\nปิดเซิร์ฟเวอร์")
    return 0


if __name__ == "__main__":
    sys.exit(main())
