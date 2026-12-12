# -*- coding: utf-8 -*-
"""ทดสอบเส้นทางแจ้งเตือนทั้งสาย — นับถอยหลัง 10 วินาที แล้วจำลองว่าล้มและนิ่ง

    python app/server.py                 หน้าต่างที่ 1
    python app/test10.py                 หน้าต่างที่ 2

สิ่งที่สคริปต์นี้ทดสอบคือ **ชั้นแจ้งเตือน** ตั้งแต่ payload ที่บอร์ดจะส่ง
ไปจนถึงเสียงที่ดังบนมือถือ  มันไม่ได้ทดสอบว่า CSI ตรวจจับการล้มได้จริงหรือไม่
เรื่องนั้นตอบได้เฉพาะบนบอร์ดจริงเท่านั้น

ทุก payload พก ``drill: true`` ไปด้วย ใบแจ้งเตือนจึงขึ้นว่า "[ซ้อม]"
และปุ่มโทร 1669 ถูกปิดไว้ — ปลุกจริงทุกอย่าง แต่ไม่ปลอมตัวเป็นเหตุจริง
และไม่ทำให้ประวัติเหตุการณ์ของบ้านมีเหตุปลอมปนอยู่
"""
import argparse
import io
import json
import os
import socket
import sys
import time
import urllib.error
import urllib.request

try:
    sys.stdout.reconfigure(encoding="utf-8")   # console ของ Windows เป็น cp874
except Exception:
    pass

HERE = os.path.dirname(os.path.abspath(__file__))

# payload ชุดเดียวกับที่ notifySend() ในเฟิร์มแวร์ประกอบขึ้น
BASE = {
    "device": "node-livingroom-01",
    "zone": "ห้องนั่งเล่น",
    "seq": 0,
    "level": "heartbeat",
    "immobile_s": 0,
    "prompted": False,     # บอร์ด S3 เปล่าไม่มีลำโพง ถามไม่ได้ — ตรงกับ CHAL_SILENT
    "rate_hz": 103.1,      # ค่าที่วัดได้จริงจากบอร์ด
    "jitter_ms": 2.1,
    "max_gap_ms": 38,
    "rssi": -29,           # ค่าที่วัดได้จริงจากบอร์ด
    "dropped": 2,
    "reconnects": 0,
    "sense_q": 0.97,
    "rest_zones": 3,
    "learning": False,
    "uptime_h": 1,
    "note": "",
}

# (หน่วงก่อนส่ง (วินาทีจริง), ระดับ, เวลานิ่งที่จำลอง (วินาที), หมายเหตุ)
#
# เวลานิ่งในคอลัมน์ที่สามคือ **เวลาของโลกที่จำลอง** ไม่ใช่เวลาจริงที่ผ่านไป
# บันไดยกระดับจริงคือ 2 / 5 / 20 / 45 / 60 นาที การซ้อมจึงย่นเวลาจริงลง
# แต่ตัวเลขที่ส่งออกไปยังตรงกับขั้นของบันไดนั้นเสมอ ไม่ได้แต่งขึ้นใหม่
LADDER = [
    (0.0, "heartbeat",     0,   "online"),
    (0.0, "suspect",       120, "นิ่งครบ 2 นาที เริ่มขั้นตอนยืนยัน"),
    (2.0, "no_response",   152, "ไม่ตอบสนองการยืนยัน"),
    (2.0, "notify_family", 300, "นิ่งครบ 5 นาที ยกระดับถึงขั้นแจ้งลูกหลาน"),
]


def lan_ip():
    """ที่อยู่ในวงแลนที่โทรศัพท์ต้องใช้ — ไม่ใช่ 127.0.0.1 ซึ่งมือถือเข้าไม่ถึง"""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("8.8.8.8", 80))      # ไม่ได้ส่งอะไรออกไป แค่ให้ OS เลือก interface
        return s.getsockname()[0]
    except Exception:
        return "127.0.0.1"
    finally:
        s.close()


def post(url, token, body):
    req = urllib.request.Request(
        url, data=json.dumps(body).encode("utf-8"),
        headers={"Content-Type": "application/json",
                 "Authorization": "Bearer " + token})
    with urllib.request.urlopen(req, timeout=6) as r:
        return r.status


def get_json(url, timeout=4):
    with urllib.request.urlopen(url, timeout=timeout) as r:
        return json.load(r)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="localhost")
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--token", default=None,
                    help="ค่าเริ่มต้นอ่านจาก app/config.json")
    ap.add_argument("--wait", type=float, default=10.0,
                    help="วินาทีก่อนจำลองการล้ม (ค่าเริ่มต้น 10)")
    ap.add_argument("--no-drill", action="store_true",
                    help="ไม่ติดป้ายซ้อม — จะถูกบันทึกเป็นเหตุการณ์จริงในประวัติ")
    a = ap.parse_args()

    base = "http://%s:%d" % (a.host, a.port)
    token = a.token
    if token is None:
        try:
            token = json.load(io.open(os.path.join(HERE, "config.json"),
                                      encoding="utf-8"))["token"]
        except Exception as e:
            sys.exit("อ่านโทเคนจาก app/config.json ไม่ได้: %s" % e)

    # ── ตรวจว่าเซิร์ฟเวอร์เปิดอยู่ก่อน ไม่งั้นนับถอยหลังไปก็เสียเวลาเปล่า ──
    try:
        h = get_json(base + "/api/health")
    except Exception:
        sys.exit("\n  ต่อ %s ไม่ได้\n"
                 "  เปิดอีกหน้าต่างแล้วรัน:  python app/server.py\n" % base)

    ip = lan_ip()
    print()
    print("  เซิร์ฟเวอร์พร้อม  %s" % base)
    print("  ที่อยู่สำหรับมือถือ  %s:%d" % (ip, a.port))
    print("  โทเคน  %s" % token)
    print()
    print("  ตรวจก่อนเริ่ม")
    print("    [ ] มือถืออยู่ Wi-Fi วงเดียวกับเครื่องนี้")
    print("    [ ] ในแอปกรอกที่อยู่ %s:%d และโทเคนตรงกับด้านบน" % (ip, a.port))
    print("    [ ] เปิดสวิตช์เฝ้าระวังในแอปแล้ว และ**ปิดหน้าจอมือถือ**")
    print("        (ปิดจอคือประเด็นของการทดสอบ — บริการเบื้องหน้าต้องยังทำงาน)")
    print()
    try:
        input("  พร้อมแล้วกด Enter เพื่อเริ่มนับถอยหลัง...")
    except EOFError:
        pass

    if not a.no_drill:
        BASE["drill"] = True
    seq = 0

    print()
    seq += 1
    post(base + "/event", token, dict(BASE, seq=seq, level="heartbeat",
                                      immobile_s=0, note="online"))
    print("  ส่งสัญญาณชีพแล้ว — แอปควรขึ้นว่าปกติ")
    print()

    for k in range(int(a.wait), 0, -1):
        sys.stdout.write("\r  จำลองการล้มในอีก %2d วินาที   " % k)
        sys.stdout.flush()
        time.sleep(1.0)
    sys.stdout.write("\r  " + " " * 40 + "\r")

    print("  ── จำลองว่าล้มแล้วนิ่งอยู่กับพื้น ──")
    print()
    for delay, level, imm, note in LADDER[1:]:
        time.sleep(delay)
        seq += 1
        body = dict(BASE, seq=seq, level=level, immobile_s=imm, note=note)
        try:
            code = post(base + "/event", token, body)
        except urllib.error.HTTPError as e:
            code = e.code
            if code == 401:
                sys.exit("\n  โทเคนไม่ตรงกับที่เซิร์ฟเวอร์ใช้อยู่ "
                         "(ดู app/config.json แล้วรีสตาร์ต server.py)")
        print("  %-14s  นิ่ง %4d วินาที  →  HTTP %s   %s"
              % (level, imm, code, note))

    print()
    time.sleep(1.0)
    st = get_json(base + "/api/state")
    inc = st.get("incident")
    if not inc:
        print("  ⚠ เซิร์ฟเวอร์ไม่ได้เปิดเหตุการณ์ — ตรวจ log ของ server.py")
        return 1

    print("  เหตุการณ์ที่เปิดอยู่")
    print("    ระดับ       %s" % inc.get("level"))
    print("    เวลานิ่ง    %s วินาที" % inc.get("immobile_s"))
    print("    ป้ายซ้อม    %s" % ("ใช่" if inc.get("drill") else "ไม่ใช่"))
    print("    ถามหรือยัง  %s" % ("ถามแล้ว" if inc.get("prompted")
                                  else "ไม่ได้ถาม (บอร์ดไม่มีลำโพง)"))
    print()
    print("  บนมือถือควรได้")
    print("    · ใบแจ้งเตือนเต็มจอ สั่น และเสียงดังแม้ปิดจออยู่")
    print("    · หัวเรื่องขึ้นต้นด้วย [ซ้อม]" if not a.no_drill else
          "    · ไม่มีป้ายซ้อม เพราะสั่ง --no-drill")
    print("    · ยิงซ้ำทุก ๆ ราว 25 วินาทีจนกว่าจะกดรับทราบ")
    print("    · นาฬิกาบนใบแจ้งเตือนเดินต่อจาก 5 นาที")
    print()
    print("  กดรับทราบในแอปเพื่อจบการทดสอบ")
    print("  หรือปิดเหตุการณ์จากหน้าเว็บที่ %s" % base)
    return 0


if __name__ == "__main__":
    sys.exit(main())
