#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
make-demo.py — รวมแอปเป็นไฟล์ HTML ไฟล์เดียวที่เปิดได้โดยไม่ต้องมีเซิร์ฟเวอร์

    python app/make-demo.py            สร้าง app/demo.html

ใช้ตอนไหน
─────────
ตอนต้องเอาไปให้อาจารย์หรือเพื่อนดูบนโทรศัพท์ทันที โดยไม่อยากให้เขาต้อง
ติดตั้ง Python และไม่อยากให้เขาต้องอยู่ในวงแลนเดียวกับบอร์ด

สิ่งที่ต่างจากของจริงมีอย่างเดียว
─────────────────────────────────
ตัวรับข้อมูลถูกแทนด้วยบทที่เขียนไว้ล่วงหน้า (`window.FG_DEMO`)
**ตรรกะการวาดหน้าจอ ข้อความ สี บันได และเงื่อนไขทุกข้อ เป็นไฟล์เดียวกับของจริง**
สคริปต์นี้ไม่ได้เขียนหน้าจอขึ้นใหม่ มันแค่อ่าน app/web/ มาแปะรวมกัน
ถ้าแก้ `app/web/app.js` แล้วรันใหม่ ไฟล์สาธิตจะเปลี่ยนตาม

และมีแถบ "โหมดสาธิต" ค้างอยู่บนหัวตลอดเวลา เพื่อไม่ให้ใครเข้าใจผิดว่า
ตัวเลขบนหน้าจอมาจากบ้านจริง
"""
import io
import os
import re
import sys

for _s in (sys.stdout, sys.stderr):
    try:
        _s.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass

HERE = os.path.dirname(os.path.abspath(__file__))
WEB = os.path.join(HERE, "web")
OUT = os.path.join(HERE, "demo.html")

DEMO_JS = r"""
/* ── บทสาธิต ──────────────────────────────────────────────────────────────
   ป้อนสแนปช็อตชุดเดียวกับที่ server.py ส่งจริง แต่สร้างขึ้นในเบราว์เซอร์
   ตัวเลขทั้งหมดในนี้แต่งขึ้นเพื่อแสดงหน้าจอ ไม่ใช่ค่าที่วัดได้จากบ้านจริง  */
(function () {
  var t0 = Date.now() / 1000;
  var push = null;

  var dev = {
    device: 'node-livingroom-01', zone: 'ห้องนั่งเล่น', seq: 1,
    last_seen: t0, link: 'online', age_s: 0,
    immobile_s: 0, immobile_at: t0, prompted: false,
    sense_q: 0.98, rate_hz: 98.4, jitter_ms: 1.8, max_gap_ms: 42,
    rssi: -57, dropped: 3, reconnects: 0, rest_zones: 3,
    learning: false, uptime_h: 76, missed: 0, note: 'online',
  };
  var inc = null, history = [], nextId = 1;

  /* (วินาทีนับจากเปิดหน้า, ระดับ, เวลานิ่ง, หมายเหตุ) */
  var SCRIPT = [
    [8,  'suspect',       120,  'เริ่มขั้นตอนยืนยันด้วยเสียง'],
    [16, 'no_response',   152,  'ไม่ตอบสนองการยืนยัน'],
    [21, 'notify_family', 155,  'ยกระดับถึงขั้นแจ้งลูกหลาน'],
    [70, 'notify_carer',  1200, 'ไม่ตอบสนอง 20 นาที'],
  ];
  var SEV = { suspect: 1, no_response: 2, notify_family: 3, notify_carer: 4,
              urge_ems: 5, long_lie: 6 };
  var done = 0, closed = false;

  function feed(level, immobile, note, drill) {
    var t = Date.now() / 1000;
    dev.immobile_s = immobile; dev.immobile_at = t; dev.note = note;
    if (!inc) {
      inc = { id: nextId++, device: dev.device, zone: dev.zone, opened_at: t,
              sev: 0, level: level, acked_by: null, acked_at: null,
              drill: !!drill, escalated_to: 0, label: null, trail: [] };
    }
    inc.level = level;
    inc.sev = Math.max(inc.sev, SEV[level] || 1);
    inc.immobile_s = immobile; inc.immobile_at = t;
    inc.prompted = dev.prompted; inc.sense_q = dev.sense_q; inc.note = note;
  }

  function close(label, who) {
    if (!inc) return;
    inc.closed_at = Date.now() / 1000;
    inc.label = label || null;
    history.unshift(inc);
    inc = null;
    closed = true;
  }

  function snap() {
    var t = Date.now() / 1000;
    dev.last_seen = t; dev.age_s = 0;
    var i = null;
    if (inc) {
      i = JSON.parse(JSON.stringify(inc));
      i.unattended = i.sev >= 3 && !i.acked_by && (t - i.opened_at) > 45;
    }
    return {
      t: 'state', server_now: t,
      home: 'บ้านคุณยาย', elder: 'คุณยาย', elder_phone: '',
      emergency: '1669',
      contacts: [{ name: 'ลูกคนโต', phone: '' }, { name: 'เพื่อนบ้าน', phone: '' }],
      ack_timeout_s: 45, watchdog_s: 180, offline_alarm_s: 900,
      devices: [JSON.parse(JSON.stringify(dev))],
      incident: i, history: history.slice(0, 20),
    };
  }

  window.FG_DEMO = function (apply) {
    push = apply;
    setInterval(function () {
      var el = Date.now() / 1000 - t0;
      if (!closed) {
        while (done < SCRIPT.length && el >= SCRIPT[done][0]) {
          feed(SCRIPT[done][1], SCRIPT[done][2], SCRIPT[done][3]);
          done++;
        }
      }
      dev.seq++;
      push(snap());
    }, 1000);
    push(snap());
  };

  window.FG_API = function (path, body) {
    var t = Date.now() / 1000;
    if (path === '/api/ack' && inc) { inc.acked_by = body.who || 'ไม่ระบุชื่อ'; inc.acked_at = t; }
    if (path === '/api/resolve') close(body.label, body.who);
    if (path === '/api/drill') { closed = true; feed('notify_family', 300, 'ซ้อมแจ้งเตือน', true); }
    push(snap());
    return Promise.resolve(true);
  };
})();
"""

DEMO_BAR = """<div class="demo-bar">โหมดสาธิต — ตัวเลขบนหน้าจอนี้แต่งขึ้นเพื่อแสดงการทำงาน
ไม่ได้มาจากอุปกรณ์จริง</div>"""

DEMO_CSS = """
.demo-bar {
  position: sticky; top: 0; z-index: 40;
  padding: 7px 16px; text-align: center;
  font-size: 12px; font-weight: 600; line-height: 1.4;
  background: var(--ink); color: var(--paper);
}
.bar { top: 30px; }
"""


def main():
    html = io.open(os.path.join(WEB, "index.html"), encoding="utf-8").read()
    css = io.open(os.path.join(WEB, "style.css"), encoding="utf-8").read()
    js = io.open(os.path.join(WEB, "app.js"), encoding="utf-8").read()

    html = html.replace('<link rel="stylesheet" href="style.css">',
                        "<style>\n" + css + DEMO_CSS + "\n</style>")
    html = html.replace('<script src="app.js"></script>',
                        "<script>" + DEMO_JS + "</script>\n<script>\n" + js + "\n</script>")
    html = html.replace("<body>\n", "<body>\n" + DEMO_BAR + "\n", 1)

    if "<style>" not in html or "FG_DEMO" not in html:
        print("แปะไม่สำเร็จ — โครงของ index.html เปลี่ยนไปจากที่สคริปต์นี้คาดไว้")
        return 1

    io.open(OUT, "w", encoding="utf-8", newline="\n").write(html)
    print("เขียน %s  (%.0f KB)" % (OUT, os.path.getsize(OUT) / 1024))

    # แอป Android ฝังไฟล์สาธิตไว้ใน assets เพื่อให้กดดูได้โดยไม่ต้องมีเซิร์ฟเวอร์
    # ก๊อบตามไปให้เลย จะได้ไม่มีวันที่สองไฟล์นี้ไม่ตรงกัน
    assets = os.path.join(os.path.dirname(HERE), "mobile", "app", "src", "main", "assets")
    if os.path.isdir(assets):
        io.open(os.path.join(assets, "demo.html"), "w",
                encoding="utf-8", newline="\n").write(html)
        print("ก๊อบไปที่ mobile/app/src/main/assets/demo.html แล้ว")
    return 0


if __name__ == "__main__":
    sys.exit(main())
