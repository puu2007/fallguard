#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
sim_alerts.py — ยิงแจ้งเตือนปลอมเข้า server.py เพื่อทดสอบแอปโดยไม่ต้องมีบอร์ด

    python app/sim_alerts.py                      สถานการณ์เต็ม (ล้ม → ไม่ตอบ → ยกระดับ)
    python app/sim_alerts.py --scenario resolved   ลุกขึ้นเองก่อนถึงขั้นแจ้ง
    python app/sim_alerts.py --scenario offline    หยุดส่งสัญญาณชีพ (ทดสอบ watchdog)
    python app/sim_alerts.py --scenario degraded   อัตราสุ่มตก คุณภาพหลักฐานต่ำ
    python app/sim_alerts.py --speed 10            เร่งเวลา 10 เท่า

⚠ ตัวเลขทุกตัวในไฟล์นี้แต่งขึ้นเพื่อทดสอบ *แอป* ไม่ใช่ผลการวัดจากบอร์ดจริง
   รูปแบบของ payload คัดลอกมาจาก notifySend() ใน firmware/FallGuard/outputs.cpp
   ถ้าฟิลด์ในเฟิร์มแวร์เปลี่ยน ต้องแก้ไฟล์นี้ให้ตรงกันด้วย
"""
import argparse
import json
import sys
import time
import urllib.request

for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass

BASE = {
    "device": "node-livingroom-01",
    "zone": "ห้องนั่งเล่น",
    "seq": 0,
    "level": "heartbeat",
    "immobile_s": 0,
    "prompted": False,      # บอร์ด S3 เปล่า ถามไม่ได้ — ตรงกับ CHAL_SILENT
    "rate_hz": 98.4,
    "jitter_ms": 1.8,
    "max_gap_ms": 42,
    "rssi": -57,
    "dropped": 3,
    "reconnects": 0,
    "sense_q": 0.98,
    "rest_zones": 3,
    "learning": False,
    "uptime_h": 76,
    "note": "",
}

# (หน่วงก่อนส่ง (วินาทีของโลกจริง), ระดับ, เวลานิ่ง (วินาที), หมายเหตุ)
SCENARIOS = {
    # ล้มในห้องนั่งเล่น ไม่ตอบสนอง แล้วไต่บันไดขึ้นไปจนถึงขั้นแนะนำให้โทร 1669
    "fall": [
        (0,   "heartbeat",     0,    "online"),
        (6,   "suspect",       120,  "เริ่มขั้นตอนยืนยันด้วยเสียง"),
        (10,  "no_response",   152,  "ไม่ตอบสนองการยืนยัน"),
        (3,   "notify_family", 155,  "ยกระดับถึงขั้นแจ้งลูกหลาน"),
        (25,  "notify_carer",  1200, "ไม่ตอบสนอง 20 นาที"),
        (20,  "urge_ems",      2700, "แนะนำให้มนุษย์ติดต่อ 1669"),
        (15,  "long_lie",      3600, "ระยะเวลานิ่งถึงเกณฑ์ 60 นาทีของนิยาม Long Lie"),
    ],
    # นิ่งจนระบบสงสัย แล้วลุกขึ้นเดินเอง — เคสที่ต้องไม่ปลุกใคร
    "resolved": [
        (0,  "heartbeat", 0,   "online"),
        (6,  "suspect",   120, "เริ่มขั้นตอนยืนยันด้วยเสียง"),
        (12, "resolved",  148, "ผู้ใช้ลุกขึ้นเดินระหว่างการยืนยัน"),
        (5,  "heartbeat", 0,   "online"),
    ],
    # อัตราสุ่มตกลงมาต่ำกว่าที่ต้องใช้ — หลักฐานอ่อนลง ต้องบอกผู้ใช้ตามจริง
    "degraded": [
        (0,  "heartbeat", 0, "online"),
        (5,  "degraded",  0, "CSI หยุดไหล"),
        (8,  "heartbeat", 0, "degraded"),
    ],
    # ส่งสัญญาณชีพสองครั้งแล้วเงียบหายไป — ทดสอบว่าแอปจับความเงียบได้
    "offline": [
        (0, "heartbeat", 0, "online"),
        (5, "heartbeat", 0, "online"),
    ],
}


def post(url, token, body):
    req = urllib.request.Request(
        url, data=json.dumps(body, ensure_ascii=False).encode("utf-8"),
        headers={"Content-Type": "application/json",
                 "Authorization": "Bearer " + token})
    with urllib.request.urlopen(req, timeout=8) as r:
        return r.status


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--url", default="http://localhost:8080/event")
    ap.add_argument("--token", default="REPLACE_WITH_YOUR_TOKEN")
    ap.add_argument("--scenario", default="fall", choices=sorted(SCENARIOS))
    ap.add_argument("--speed", type=float, default=1.0)
    ap.add_argument("--heartbeat", type=float, default=0,
                    help="ส่งสัญญาณชีพทุกกี่วินาทีหลังจบสถานการณ์ (0 = ไม่ส่ง)")
    a = ap.parse_args()

    seq = 0
    print("ยิงสถานการณ์ '%s' ไปที่ %s" % (a.scenario, a.url))
    for delay, level, immobile, note in SCENARIOS[a.scenario]:
        time.sleep(delay / a.speed)
        seq += 1
        body = dict(BASE, seq=seq, level=level, immobile_s=immobile, note=note)
        if a.scenario == "degraded":
            body.update(rate_hz=21.5, sense_q=0.22, jitter_ms=18.4, max_gap_ms=380)
        try:
            code = post(a.url, a.token, body)
            print("  %-14s immobile=%-5s → HTTP %s" % (level, immobile, code))
        except Exception as e:
            print("  ส่งไม่สำเร็จ:", e)
            return 1

    if a.heartbeat > 0:
        print("ส่งสัญญาณชีพต่อทุก %.0f วินาที (Ctrl+C เพื่อหยุด)" % a.heartbeat)
        try:
            while True:
                time.sleep(a.heartbeat)
                seq += 1
                post(a.url, a.token, dict(BASE, seq=seq, note="online"))
        except KeyboardInterrupt:
            pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
