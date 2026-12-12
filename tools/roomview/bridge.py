#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
bridge.py — ตัวกลางระหว่างเฟิร์มแวร์ FallGuard กับหน้าจอ RoomView

อ่านบรรทัดที่ขึ้นต้นด้วย '#' จากแหล่งใดแหล่งหนึ่ง แล้วส่งต่อให้เบราว์เซอร์
ผ่าน Server-Sent Events  ใช้ไลบรารีมาตรฐานของ Python ล้วน
(ยกเว้นโหมด --serial ที่ต้องมี pyserial)

    python bridge.py --sim "./sim_stream --speed 5"     ไม่ต้องมีบอร์ด
    python bridge.py --serial COM3                      ต่อบอร์ดจริง
    python bridge.py --serial COM3 --record run1.log    ดูไปบันทึกไป
    python bridge.py --file run1.log                    เล่นซ้ำที่บันทึกไว้

แล้วเปิด  http://localhost:8765

⚠ ข้อมูลที่ส่งผ่านตัวนี้คือค่าที่อุปกรณ์วัดได้เท่านั้น
   ลิงก์เดียวไม่มีข้อมูลเชิงมุม จึงบอกพิกัดของคนไม่ได้
   ตัวกลางนี้ไม่เพิ่มเติมหรือเดาค่าใด ๆ ทั้งสิ้น
"""
import argparse
import json
import os
import queue
import shlex
import socket
import subprocess
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

# console ของ Windows มักเป็น cp874 ซึ่งเข้ารหัสสัญลักษณ์หลายตัวไม่ได้
# บังคับเป็น UTF-8 ตั้งแต่ต้น ไม่งั้นแค่ print ก็ทำให้โปรแกรมตาย
for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass

HERE = os.path.dirname(os.path.abspath(__file__))
VIEWER = os.path.join(HERE, "viewer")

# ─────────────────────── สถานะที่ใช้ร่วมกันทุกเธรด ───────────────────────
_clients = []           # คิวของผู้ชมแต่ละราย
_clients_lock = threading.Lock()

# แหล่งข้อมูลของรอบนี้ ส่งให้หน้าจอทุกครั้งที่มีคนเปิด เพื่อไม่ให้ใคร
# เผลอดูข้อมูลจำลองแล้วเข้าใจว่าเป็นค่าจากบอร์ดจริง
_source = {"t": "source", "kind": "?", "detail": ""}

_latest = {             # เก็บของล่าสุดไว้ส่งให้คนที่เพิ่งเปิดหน้าจอ
    "meta": None,       # เรคอร์ด #V
    "clusters": [],     # ชุด #C ล่าสุด
    "stats": None,      # #S ล่าสุด
    "event": None,      # #E ล่าสุด
    "alerts": [],       # #A / #Q ย้อนหลัง
}
_latest_lock = threading.Lock()


def broadcast(obj):
    """ส่งข้อความหนึ่งชิ้นให้ผู้ชมทุกราย (ทิ้งของถ้าคิวเต็ม)"""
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


# ───────────────────────────── ตัวแยกบรรทัด ─────────────────────────────
def _f(x):
    try:
        return float(x)
    except ValueError:
        return 0.0


def _i(x):
    try:
        return int(float(x))
    except ValueError:
        return 0


_pending_map = {"want": 0, "rows": []}


def parse(line):
    """แปลงหนึ่งบรรทัดโปรโตคอลเป็น dict  คืน None ถ้าไม่ใช่ข้อมูล"""
    p = line.split()
    if not p or not p[0].startswith("#"):
        return None
    k = p[0][1:]

    try:
        if k == "V":
            return {"t": "meta", "ver": _i(p[1]), "nsub": _i(p[2]),
                    "thTrigger": _f(p[3]), "thStill": _f(p[4]),
                    "thScore": _f(p[5]), "refTau": _f(p[6])}

        if k == "F":
            return {"t": "frame", "ms": _i(p[1]), "e": _f(p[2]),
                    "state": _i(p[3]), "health": _i(p[4]),
                    "immSec": _i(p[5]), "stage": _i(p[6])}

        if k == "R":
            return {"t": "raw", "ms": _i(p[1]),
                    "mag": [_i(v) for v in p[2:]]}

        # ฟิลด์ท้ายสุดของ #S และ #E เพิ่มเข้ามาทีหลัง จึงต้องอ่านแบบมีค่าปริยาย
        # เพื่อให้เล่นไฟล์บันทึกเก่าที่ยังไม่มีฟิลด์เหล่านี้ได้ต่อไป
        if k == "S":
            return {"t": "stats", "ms": _i(p[1]), "rate": _f(p[2]),
                    "jitter": _f(p[3]), "gap": _i(p[4]), "rssi": _i(p[5]),
                    "zones": _i(p[6]), "learning": _i(p[7]) == 1,
                    "pkts": _i(p[8]),
                    "dropped": _i(p[9]) if len(p) > 9 else 0}

        if k == "E":
            return {"t": "event", "ms": _i(p[1]), "P": _f(p[2]),
                    "tau": _f(p[3]), "kurt": _f(p[4]), "still": _f(p[5]),
                    "eta": _f(p[6]), "score": _f(p[7]),
                    "suspect": _i(p[8]) == 1,
                    # ฐานของหน้าต่าง — P เพียงลำพังตีความไม่ได้ ต้องดูคู่กันเสมอ
                    "floor": _f(p[9]) if len(p) > 9 else 0.0}

        if k == "A":
            return {"t": "alert", "ms": _i(p[1]), "level": _i(p[2]),
                    "name": p[3] if len(p) > 3 else "?"}

        if k == "Q":
            return {"t": "challenge", "ms": _i(p[1]), "round": _i(p[2]),
                    "asked": _i(p[3]), "count": _i(p[4]), "snr": _f(p[5]),
                    "freq": _f(p[6]), "pass": _i(p[7]) == 1}

        # แผนที่มาเป็นชุด: #M บอกจำนวน แล้วตามด้วย #C เท่านั้น
        if k == "M":
            _pending_map["want"] = _i(p[1])
            _pending_map["rows"] = []
            return None if _pending_map["want"] else {"t": "map", "clusters": []}

        if k == "C":
            _pending_map["rows"].append({
                "i": _i(p[1]), "dwellSec": _i(p[2]), "visits": _i(p[3]),
                "hourPeak": _i(p[4]), "c": [_f(v) for v in p[5:]],
            })
            if len(_pending_map["rows"]) >= _pending_map["want"]:
                rows = _pending_map["rows"]
                _pending_map["want"] = 0
                _pending_map["rows"] = []
                return {"t": "map", "clusters": rows}
            return None
    except IndexError:
        return None
    return None


def handle_line(line):
    msg = parse(line)
    if msg is None:
        return
    with _latest_lock:
        if msg["t"] == "meta":
            _latest["meta"] = msg
        elif msg["t"] == "map":
            _latest["clusters"] = msg["clusters"]
        elif msg["t"] == "stats":
            _latest["stats"] = msg
        elif msg["t"] == "event":
            _latest["event"] = msg
        elif msg["t"] in ("alert", "challenge"):
            _latest["alerts"].append(msg)
            del _latest["alerts"][:-40]
    broadcast(msg)


# ─────────────────────────── แหล่งข้อมูลทั้งสามแบบ ───────────────────────────
def reader_thread(src, record_path, echo):
    rec = open(record_path, "a", encoding="utf-8") if record_path else None
    try:
        for raw in src:
            if raw is None:
                break
            line = raw.rstrip("\r\n")
            if rec and line.startswith("#"):
                rec.write(line + "\n")
                rec.flush()
            if echo and not line.startswith("#"):
                print(line, flush=True)   # ข้อความมนุษย์อ่านจากเฟิร์มแวร์
            handle_line(line)
    finally:
        if rec:
            rec.close()
    print("[bridge] แหล่งข้อมูลปิดแล้ว", flush=True)


def src_process(cmd):
    args = shlex.split(cmd, posix=False) if os.name == "nt" else shlex.split(cmd)
    if not args:
        sys.exit("--sim ว่างเปล่า")
    args[0] = args[0].strip('"')

    # บน Windows ชื่อไฟล์เปล่า ๆ จะไม่ถูกหาจากโฟลเดอร์ปัจจุบัน — แปลงเป็นพาธเต็มเอง
    if not os.path.isabs(args[0]):
        for base in (os.getcwd(), HERE, os.path.dirname(HERE)):
            for name in (args[0], args[0] + ".exe"):
                cand = os.path.normpath(os.path.join(base, name))
                if os.path.isfile(cand):
                    args[0] = cand
                    break
            else:
                continue
            break

    if not os.path.isfile(args[0]):
        sys.exit("หาโปรแกรมไม่เจอ: %s\n"
                 "คอมไพล์ก่อนด้วย:\n"
                 "  g++ -std=c++17 -O2 -I firmware/sim -I firmware/FallGuard \\\n"
                 "      firmware/sim/sim_stream.cpp -o tools/roomview/sim_stream"
                 % args[0])

    print("[bridge] รัน: %s" % " ".join(args), flush=True)
    p = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         bufsize=1, universal_newlines=True,
                         encoding="utf-8", errors="replace")
    return p.stdout


# ข้อความยืนยันจากเฟิร์มแวร์ (telemetry.cpp) ที่บอกว่าการกด 'v' ไปทางไหน
#
# ⚠ ต้องมี "[telem] " นำหน้าด้วย  ถ้าตัดออก สายที่บอกว่า "เปิด" จะมีคำว่า "ปิด"
#   เป็นสตริงย่อยอยู่ข้างใน (เ+ปิด) แล้วการตรวจสองเงื่อนไขนี้จะสลับกันได้
TELEM_ON = "[telem] เปิดการส่งข้อมูล RoomView"
TELEM_OFF = "[telem] ปิดการส่งข้อมูล RoomView"


def src_serial(port, baud, auto_v=True):
    """อ่านจากบอร์ดจริง

    สองเรื่องที่ต้องระวัง และเป็นสาเหตุที่ RoomView เคยขึ้นว่างเปล่าทั้งที่ทำครบทุกขั้น

    ๑ **การเปิดพอร์ตทำให้บอร์ดรีเซ็ต** วงจร auto-reset ของบอร์ด ESP32 ผูกอยู่กับ
      สาย DTR/RTS และ pyserial ยกทั้งสองเส้นขึ้นตอนเปิดพอร์ตโดยปริยาย
      บอร์ดจึงบูตใหม่ทันทีที่ bridge ต่อเข้ามา แล้ว **สถานะที่กด 'v' ไว้หายไปด้วย**
      แก้ด้วยการสั่งไม่ให้ยกสองเส้นนี้ก่อนเปิดพอร์ต

    ๒ **'v' เป็นปุ่มสลับ ไม่ใช่ปุ่มเปิด** จะส่งไปดื้อ ๆ ไม่ได้ เพราะถ้าบอร์ดเปิดอยู่แล้ว
      จะกลายเป็นสั่งปิด  ที่นี่จึงส่งหนึ่งครั้งแล้ว **อ่านคำยืนยันที่เฟิร์มแวร์พิมพ์กลับมา**
      ถ้ามันบอกว่าเพิ่งปิดไป ค่อยส่งซ้ำ กลายเป็นการจับมือที่ลงเอยที่ "เปิด" เสมอ
      ไม่ว่าสถานะเดิมจะเป็นอะไร  ปิดพฤติกรรมนี้ได้ด้วย --no-auto-v
    """
    try:
        import serial       # pyserial
    except ImportError:
        sys.exit("ต้องติดตั้ง pyserial ก่อน:  pip install pyserial")
    print("[bridge] เปิดพอร์ต %s ที่ %d baud" % (port, baud), flush=True)

    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = 1
    ser.dtr = False          # ดูข้อ ๑ — อย่ายกสองเส้นนี้ ไม่งั้นบอร์ดรีเซ็ต
    ser.rts = False
    ser.open()

    def gen():
        buf = b""
        sent = 0             # ส่ง 'v' ไปแล้วกี่ครั้ง
        settled = False      # เห็นคำยืนยันว่า "เปิด" แล้วหรือยัง
        t_last = time.time()
        while True:
            chunk = ser.read(4096) or b""
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                text = line.decode("utf-8", "replace")
                if auto_v and not settled:
                    if TELEM_ON in text:
                        settled = True
                        print("[bridge] บอร์ดเปิดการส่งข้อมูลแล้ว", flush=True)
                    elif TELEM_OFF in text and sent < 3:
                        ser.write(b"v"); sent += 1; t_last = time.time()
                yield text

            # บอร์ดอาจกำลังบูตอยู่ตอนที่ส่งครั้งแรก จึงลองซ้ำได้ไม่กี่ครั้ง
            if auto_v and not settled and sent < 3 and time.time() - t_last > 2.0:
                if sent == 0:
                    print("[bridge] สั่งเปิดการส่งข้อมูลที่บอร์ด (กด 'v' ให้อัตโนมัติ)",
                          flush=True)
                ser.write(b"v"); sent += 1; t_last = time.time()
    return gen()



def src_file(path, speed):
    """เล่นซ้ำไฟล์ที่บันทึกไว้ ตามเวลาจริงที่อ่านได้จากฟิลด์เวลาในบรรทัด"""
    print("[bridge] เล่นซ้ำ %s (x%.1f)" % (path, speed), flush=True)

    def gen():
        t_prev = None
        wall0 = time.time()
        base = None
        with open(path, encoding="utf-8", errors="replace") as fh:
            for line in fh:
                p = line.split()
                if len(p) > 1 and p[0] in ("#F", "#R", "#S", "#E", "#A", "#Q"):
                    try:
                        ms = int(float(p[1]))
                    except ValueError:
                        ms = None
                    if ms is not None:
                        if base is None:
                            base = ms
                        target = (ms - base) / 1000.0 / max(speed, 0.01)
                        lag = target - (time.time() - wall0)
                        if lag > 0.001:
                            time.sleep(min(lag, 2.0))
                        t_prev = ms
                yield line.rstrip("\n")
        _ = t_prev
    return gen()


# ──────────────────────────── เว็บเซิร์ฟเวอร์ ────────────────────────────
MIME = {".html": "text/html; charset=utf-8", ".js": "application/javascript",
        ".css": "text/css; charset=utf-8", ".json": "application/json"}


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass                      # เงียบไว้ ไม่งั้นล้น console

    def do_GET(self):
        path = self.path.split("?")[0]

        if path == "/stream":
            return self._sse()

        rel = "index.html" if path == "/" else path.lstrip("/")
        full = os.path.normpath(os.path.join(VIEWER, rel))
        if not full.startswith(VIEWER) or not os.path.isfile(full):
            self.send_error(404)
            return

        with open(full, "rb") as fh:
            body = fh.read()
        ext = os.path.splitext(full)[1].lower()
        self.send_response(200)
        self.send_header("Content-Type", MIME.get(ext, "application/octet-stream"))
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        try:
            self.wfile.write(body)
        except OSError:
            # เบราว์เซอร์ปิดแท็บหรือกดรีเฟรชระหว่างที่ยังส่งไฟล์ไม่จบ
            # ไม่ใช่ความผิดพลาด แต่ถ้าไม่จับไว้ Python จะพ่น traceback ยาว
            # ออก terminal ซึ่งตอนสาธิตจะดูเหมือนระบบพัง (_sse จับไว้แล้วที่ล่าง)
            pass

    def _sse(self):
        q = queue.Queue(maxsize=2000)
        with _clients_lock:
            _clients.append(q)

        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream; charset=utf-8")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Connection", "keep-alive")
        self.end_headers()

        # ส่งสถานะล่าสุดให้ทันที ผู้ชมที่เพิ่งเปิดจะได้ไม่ต้องรอ
        # แหล่งข้อมูลต้องเป็นชิ้นแรกเสมอ เพื่อให้ป้ายบนหัวจอถูกต้องตั้งแต่วินาทีแรก
        with _latest_lock:
            hello = [x for x in (_latest["meta"], _latest["stats"],
                                 _latest["event"]) if x]
            if _latest["clusters"]:
                hello.append({"t": "map", "clusters": _latest["clusters"]})
            hello.extend(_latest["alerts"])
        try:
            self._send_event(json.dumps(_source, ensure_ascii=False))
            for m in hello:
                self._send_event(json.dumps(m, ensure_ascii=False))
            last_ping = time.time()
            while True:
                try:
                    self._send_event(q.get(timeout=1.0))
                except queue.Empty:
                    if time.time() - last_ping > 10:
                        last_ping = time.time()
                        self.wfile.write(b": ping\n\n")
                        self.wfile.flush()
        except (BrokenPipeError, ConnectionResetError, OSError):
            pass
        finally:
            with _clients_lock:
                if q in _clients:
                    _clients.remove(q)

    def _send_event(self, data):
        self.wfile.write(b"data: " + data.encode("utf-8") + b"\n\n")
        self.wfile.flush()


def main():
    ap = argparse.ArgumentParser(description="ตัวกลาง FallGuard → RoomView")
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--serial", metavar="PORT", help="พอร์ตอนุกรมของบอร์ด เช่น COM3")
    g.add_argument("--sim", metavar="CMD", help="คำสั่งรันตัวจำลอง")
    g.add_argument("--file", metavar="PATH", help="ไฟล์ที่บันทึกไว้")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--speed", type=float, default=1.0, help="ตัวคูณความเร็วตอนเล่นซ้ำ")
    ap.add_argument("--record", metavar="PATH", help="บันทึกข้อมูลดิบไปด้วย")
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--quiet", action="store_true", help="ไม่ต้องพิมพ์ข้อความจากเฟิร์มแวร์")
    ap.add_argument("--no-auto-v", action="store_true",
                    help="ไม่ต้องสั่งเปิดการส่งข้อมูลให้ จะกด 'v' เองใน Serial Monitor")
    a = ap.parse_args()

    if a.serial:
        _source.update(kind="serial", detail=a.serial)
        src = src_serial(a.serial, a.baud, auto_v=not a.no_auto_v)
    elif a.sim:
        _source.update(kind="sim", detail=a.sim)
        src = src_process(a.sim)
    else:
        _source.update(kind="file", detail=os.path.basename(a.file))
        src = src_file(a.file, a.speed)

    threading.Thread(target=reader_thread,
                     args=(src, a.record, not a.quiet), daemon=True).start()

    # ── กันการรัน bridge ซ้อนกันสองตัว ──
    # บน Windows ThreadingHTTPServer ตั้ง SO_REUSEADDR ไว้ ทำให้ตัวที่สอง
    # "ผูกพอร์ตสำเร็จ" ได้ทั้งที่มีตัวแรกฟังอยู่แล้ว  ผลคือเบราว์เซอร์ยังคุยกับ
    # ตัวเก่าอยู่ แต่หน้าจอ terminal ของตัวใหม่บอกว่าพร้อมแล้ว
    # กลายเป็นการดูข้อมูลจำลองทั้งที่สั่ง --serial ไปโดยไม่มีอะไรฟ้อง
    probe = socket.socket()
    probe.settimeout(0.6)
    busy = probe.connect_ex(("127.0.0.1", a.port)) == 0
    probe.close()
    if busy:
        sys.exit(
            "\n  พอร์ต %d มี bridge ตัวอื่นใช้อยู่แล้ว\n"
            "  ปิดหน้าต่างนั้นก่อน (Ctrl+C) แล้วค่อยรันใหม่\n"
            "  หรือใช้ --port 8766 ถ้าตั้งใจจะเปิดสองตัวพร้อมกัน\n" % a.port)

    srv = ThreadingHTTPServer(("127.0.0.1", a.port), Handler)
    srv.daemon_threads = True
    print("\n  RoomView พร้อมแล้ว ->  http://localhost:%d\n" % a.port, flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        print("\n[bridge] ปิด", flush=True)


if __name__ == "__main__":
    main()
