/* ════════════════════════════════════════════════════════════════════════
   app.js — ตรรกะฝั่งหน้าจอของแอปเฝ้าบ้าน FallGuard

   สิ่งที่ไฟล์นี้ระวังเป็นพิเศษ
     · นาฬิกาเดินต่อฝั่งเบราว์เซอร์ได้ก็ต่อเมื่อยังได้ยินเสียงจากบ้าน
       ทันทีที่ลิงก์ขาด นาฬิกาต้อง **หยุดและเปลี่ยนเป็นสีจาง** พร้อมบอกว่า
       ค่าล่าสุดมาจากเมื่อไร  การปล่อยให้นาฬิกาเดินต่อคือการรายงานเท็จ
     · คำว่า "ล้ม" ไม่ถูกใช้เป็นข้อสรุปที่ไหนเลย ระบบวัดได้แค่ระยะเวลานิ่ง
     · ฟิลด์ prompted บอกว่าบอร์ดตัวนั้น "ถามได้หรือไม่"
       ถ้าถามไม่ได้ ห้ามเขียนว่าผู้สูงอายุ "ไม่ตอบ" เพราะไม่เคยมีคำถามถูกส่งออกไป
   ════════════════════════════════════════════════════════════════════════ */
'use strict';

const $ = (id) => document.getElementById(id);
const ROOT = document.documentElement;

/* บันไดยกระดับ — ต้องตรงกับ CLK_* ใน firmware/FallGuard/config.h */
const LADDER = [
  { m: 2,  what: 'อุปกรณ์เริ่มขั้นตอนตรวจการตอบสนอง' },
  { m: 5,  what: 'แจ้งลูกหลาน — แอปนี้ส่งเสียงเตือน' },
  { m: 20, what: 'แจ้งผู้ดูแล' },
  { m: 45, what: 'แนะนำให้มนุษย์ติดต่อ 1669' },
  { m: 60, what: 'เข้าเกณฑ์ Long Lie ที่ใช้อ้างอิง' },
];

const LEVEL_TH = {
  heartbeat: 'สัญญาณชีพปกติ', suspect: 'ระบบเริ่มสงสัย',
  no_response: 'ไม่พบการตอบสนอง', notify_family: 'แจ้งลูกหลาน',
  notify_carer: 'แจ้งผู้ดูแล', urge_ems: 'แนะนำให้โทร 1669',
  long_lie: 'นิ่งนานถึงเกณฑ์ Long Lie', resolved: 'ลุกขึ้นเองแล้ว',
  degraded: 'อุปกรณ์ทำงานไม่เต็มที่',
};

const LABEL_TH = {
  fall: 'ล้มจริง', incident: 'ผิดปกติ แต่ไม่ได้ล้ม',
  false_alarm: 'ไม่มีอะไรเกิดขึ้น', unknown: 'ไม่ทราบ',
};

let S = null;          // สแนปช็อตล่าสุดจากเซิร์ฟเวอร์
let skewMs = 0;        // นาฬิกาเซิร์ฟเวอร์ − นาฬิกาเครื่องนี้
let phase = 'boot';
let alarmOn = false;
/* ที่เก็บของเบราว์เซอร์ล้มได้จริง — หน้าต่างส่วนตัว การตั้งค่าที่บล็อกข้อมูลเว็บ
   หรือหน้าที่ถูกเปิดแบบ data: URL จะ *โยนข้อผิดพลาด* ตั้งแต่บรรทัดแรกที่เรียก
   ถ้าไม่ห่อไว้ สคริปต์ทั้งไฟล์จะตายก่อนวาดอะไรเลย แล้วหน้าจอจะค้างขาว */
const LS = {
  get(k) { try { return localStorage.getItem(k); } catch (e) { return null; } },
  set(k, v) { try { localStorage.setItem(k, v); } catch (e) { /* ข้ามไป */ } },
  del(k) { try { localStorage.removeItem(k); } catch (e) { /* ข้ามไป */ } },
};

let who = LS.get('fg.who') || '';
// การกดเงียบตอนลิงก์ขาดเก็บไว้เฉพาะในหน่วยความจำของแท็บนี้ ไม่ผูกกับเซิร์ฟเวอร์
// และถูกล้างทันทีที่ได้ยินเสียงจากบ้านอีกครั้ง — จะได้ไม่มีใครเผลอเงียบไว้ถาวร
let offlineHushed = false;

const serverNow = () => (Date.now() + skewMs) / 1000;

/* ───────────────────────────── เสียงและการสั่น ───────────────────────────── */
/* เบราว์เซอร์ปิดเสียงทุกอย่างจนกว่าผู้ใช้จะแตะหน้าจอ  ถ้าไม่ปลดล็อกไว้ล่วงหน้า
   เสียงเตือนจะเงียบสนิทในนาทีที่ต้องการมันที่สุด  จึงมีหน้ากั้นตอนเปิดแอป */
const Sound = {
  ctx: null, timer: null,
  unlock() {
    try {
      this.ctx = new (window.AudioContext || window.webkitAudioContext)();
      const b = this.ctx.createBuffer(1, 1, 22050);
      const s = this.ctx.createBufferSource();
      s.buffer = b; s.connect(this.ctx.destination); s.start(0);
      LS.set('fg.sound', '1');
      return true;
    } catch (e) { return false; }
  },
  chirp() {
    if (!this.ctx) return;
    if (this.ctx.state === 'suspended') this.ctx.resume();
    const t0 = this.ctx.currentTime;
    // สองโน้ตสั้นไล่ขึ้น ซ้ำสองชุด — ดังพอให้ตื่น แต่ไม่ใช่เสียงหวอที่ทำให้ตกใจ
    [[0, 740], [0.16, 988], [0.52, 740], [0.68, 988]].forEach(([dt, f]) => {
      const o = this.ctx.createOscillator(), g = this.ctx.createGain();
      o.type = 'triangle'; o.frequency.value = f;
      g.gain.setValueAtTime(0.0001, t0 + dt);
      g.gain.exponentialRampToValueAtTime(0.32, t0 + dt + 0.02);
      g.gain.exponentialRampToValueAtTime(0.0001, t0 + dt + 0.14);
      o.connect(g); g.connect(this.ctx.destination);
      o.start(t0 + dt); o.stop(t0 + dt + 0.16);
    });
  },
  start() {
    if (this.timer) return;
    this.chirp();
    this.timer = setInterval(() => {
      this.chirp();
      if (navigator.vibrate) navigator.vibrate([420, 180, 420]);
    }, 2600);
    if (navigator.vibrate) navigator.vibrate([420, 180, 420]);
  },
  stop() { clearInterval(this.timer); this.timer = null; if (navigator.vibrate) navigator.vibrate(0); },
};

let wakeLock = null;
async function keepAwake(on) {
  try {
    if (on && !wakeLock && navigator.wakeLock) {
      wakeLock = await navigator.wakeLock.request('screen');
      wakeLock.addEventListener('release', () => { wakeLock = null; });
    } else if (!on && wakeLock) { await wakeLock.release(); wakeLock = null; }
  } catch (e) { /* ไม่รองรับก็ไม่เป็นไร */ }
}

/* ───────────────────────────── รูปแบบตัวเลข ───────────────────────────── */
function dur(sec) {
  sec = Math.max(0, Math.round(sec));
  const h = Math.floor(sec / 3600), m = Math.floor((sec % 3600) / 60), s = sec % 60;
  if (h > 0) return h + ':' + String(m).padStart(2, '0') + ':' + String(s).padStart(2, '0');
  return m + ':' + String(s).padStart(2, '0');
}
function ago(sec) {
  sec = Math.max(0, Math.round(sec));
  if (sec < 60) return sec + ' วินาที';
  if (sec < 3600) return Math.round(sec / 60) + ' นาที';
  return (sec / 3600).toFixed(1) + ' ชั่วโมง';
}
const clock = (ts) => new Date(ts * 1000).toLocaleTimeString('th-TH', { hour: '2-digit', minute: '2-digit' });
const stamp = (ts) => new Date(ts * 1000).toLocaleString('th-TH', { day: 'numeric', month: 'short', hour: '2-digit', minute: '2-digit' });

/* ───────────────────────────── การเชื่อมต่อ ───────────────────────────── */
let es = null;
function connect() {
  // ตะขอสำหรับไฟล์สาธิตแบบหน้าเดียว (app/make-demo.py) ซึ่งป้อนสแนปช็อตเอง
  // โดยไม่มีเซิร์ฟเวอร์  ตรรกะการวาดหน้าจอทั้งหมดยังเป็นชุดเดียวกับของจริง
  if (window.FG_DEMO) return window.FG_DEMO(apply);
  if (es) es.close();
  es = new EventSource('/api/stream');
  es.onmessage = (e) => {
    try { apply(JSON.parse(e.data)); } catch (err) { console.error(err); }
  };
  es.onerror = () => { setTimeout(() => { if (!es || es.readyState === 2) connect(); }, 3000); };
}

function apply(s) {
  if (s.t !== 'state') return;
  S = s;
  skewMs = s.server_now * 1000 - Date.now();
  render();
}

/* ───────────────────────────── ตรรกะสถานะ ───────────────────────────── */
function primary() {
  if (!S || !S.devices.length) return null;
  if (S.incident) {
    const d = S.devices.find((x) => x.device === S.incident.device);
    if (d) return d;
  }
  return S.devices[0];
}

function phaseOf() {
  const d = primary();
  if (!d) return 'boot';
  const inc = S.incident;
  // เกณฑ์มาจากเซิร์ฟเวอร์ ไม่ฝังเลขไว้ที่นี่ (ดูหมายเหตุใน server.py)
  const alarmSev = S.alarm_sev || 3;
  if (inc && inc.sev >= alarmSev) return 'alarm';
  if (d.link === 'offline') return 'offline';
  if (inc && inc.sev >= 1) return 'watch';
  if (d.link === 'degraded') return 'degraded';
  return 'ok';
}

/* เวลานิ่ง ณ ตอนนี้ — เดินต่อได้เฉพาะตอนที่ยังได้ยินเสียงจากบ้าน */
function immobileNow(inc, dev) {
  if (!inc) return null;
  const live = dev && dev.link !== 'offline';
  const upto = live ? serverNow() : dev.last_seen;
  return {
    sec: inc.immobile_s + Math.max(0, upto - inc.immobile_at),
    live,
    age: serverNow() - inc.immobile_at,
  };
}

/* ───────────────────────────── การวาดหน้าจอ ───────────────────────────── */
function render() {
  if (!S) return;
  const d = primary();
  const inc = S.incident;
  const p = phaseOf();

  $('homeName').textContent = S.home || 'บ้าน';
  $('elderName').textContent = S.elder || 'ผู้สูงอายุ';
  $('emsNum').textContent = S.emergency || '1669';
  $('btnWho').textContent = who || 'ใส่ชื่อ';

  if (S.elder_phone) $('callElder').href = 'tel:' + S.elder_phone;
  else { $('callElder').removeAttribute('href'); $('callElder').style.opacity = .5; }
  const near = (S.contacts || [])[1] || (S.contacts || [])[0];
  if (near) {
    $('nearName').textContent = near.name + (near.phone ? ' · ' + near.phone : ' · ยังไม่ได้ใส่เบอร์');
    if (near.phone) $('callNear').href = 'tel:' + near.phone;
    else { $('callNear').removeAttribute('href'); $('callNear').style.opacity = .5; }
  }

  // ── สกินของทั้งหน้า ──
  if (p !== phase) {
    phase = p;
    ROOT.dataset.phase = p;
    document.querySelector('meta[name=theme-color]')
      .setAttribute('content', p === 'alarm' ? '#2A0F0D' : '#0B1220');
  }

  const beacon = $('beacon');
  beacon.className = 'beacon ' + ({ ok: 'live', degraded: 'warn', watch: 'warn', alarm: 'crit', offline: '' }[p] || '');

  if (d && d.link !== 'offline') offlineHushed = false;
  $('offlineAct').hidden = !(p === 'offline' && offlineTooLong(d));

  drawFace(p, d, inc);
  drawActions(p, inc);
  drawQuality(d);
  drawDetails(d);
  drawHistory();
  drawBanner(d, inc);
  driveAlarm(p, inc);
  tick();
}

function drawFace(p, d, inc) {
  const face = $('face');
  const zone = d ? (d.zone || d.device) : '';
  $('faceZone').textContent = zone ? zone + ' · ' + d.device : '—';
  $('drillChip').hidden = !(inc && inc.drill);

  let tone = 'ok', title = 'ปกติ', sub = '';

  if (p === 'boot') {
    tone = 'dead'; title = 'ยังไม่มีข้อมูล';
    sub = 'ยังไม่เคยได้รับสัญญาณจากอุปกรณ์ในบ้านเลย ตรวจว่าเปิดเครื่องแล้วและตั้ง ALERT_URL ถูกต้อง';
  } else if (p === 'offline') {
    tone = 'dead'; title = 'ขาดการติดต่อ';
    sub = 'ไม่ได้ยินสัญญาณจากบ้านมา ' + ago(serverNow() - d.last_seen) +
          ' — อาจเป็นไฟดับ เน็ตหลุด หรืออุปกรณ์ค้าง ระหว่างนี้ไม่มีใครเฝ้าบ้านอยู่' +
          (inc ? ' และยังมีเหตุการณ์ค้างอยู่ตั้งแต่ ' + clock(inc.opened_at) : '');
  } else if (p === 'alarm') {
    tone = 'crit';
    title = inc.sev >= 5 ? 'ควรติดต่อหน่วยฉุกเฉิน' : 'ต้องการให้คุณไปดูเดี๋ยวนี้';
    sub = describe(inc, d);
    // ลิงก์ขาดระหว่างเหตุการณ์ไม่ได้ทำให้เรื่องเบาลง มันแปลว่าเราหยุดรู้ตั้งแต่ตอนนั้น
    if (d.link === 'offline') {
      sub += ' และตั้งแต่ ' + clock(d.last_seen) + ' เป็นต้นมา ' +
             'อุปกรณ์เงียบไป — หลังจากนั้นระบบไม่รู้อะไรอีกเลย';
    }
  } else if (p === 'watch') {
    tone = 'watch'; title = 'กำลังเฝ้าดูอยู่';
    sub = describe(inc, d);
  } else if (p === 'degraded') {
    tone = 'watch'; title = 'เฝ้าอยู่ แต่ไม่เต็มที่';
    sub = 'อุปกรณ์ยังส่งสัญญาณชีพอยู่ แต่คุณภาพการรับรู้ต่ำกว่าที่ควรจะเป็น ' +
          'ผลที่ได้ในช่วงนี้เชื่อถือได้น้อยลง';
  } else {
    tone = 'ok'; title = 'ปกติ';
    sub = 'ได้ยินสัญญาณจากบ้านล่าสุดเมื่อ ' + ago(serverNow() - d.last_seen) + 'ที่แล้ว' +
          (d.learning ? ' · อุปกรณ์ยังอยู่ในช่วงเรียนรู้บ้าน' : '') +
          (d.rest_zones ? ' · รู้จักโซนพักแล้ว ' + d.rest_zones + ' จุด' : '');
  }

  face.dataset.tone = tone;
  $('faceTitle').textContent = title;
  $('faceSub').textContent = sub;

  $('clockWrap').hidden = !(inc && inc.immobile_s !== undefined);
  $('ladder').hidden = !inc;
  if (inc) drawLadder(inc, d);
}

/* คำบรรยายเหตุการณ์ — ต้องพูดเฉพาะสิ่งที่ระบบวัดได้จริง */
function describe(inc, d) {
  const bits = [];
  bits.push('อุปกรณ์ตรวจพบการเคลื่อนไหวแรงหนึ่งครั้ง แล้วหลังจากนั้นไม่มีการเคลื่อนไหวอีกเลย ' +
            'ในบริเวณที่ไม่ใช่โซนพักประจำ');
  if (inc.prompted === false) {
    // ห้ามเขียนว่า "ไม่ตอบ" — บอร์ดนี้ไม่มีลำโพง คำถามไม่เคยถูกส่งออกไป
    bits.push('อุปกรณ์ตัวนี้ไม่มีลำโพง จึงถามผู้สูงอายุไม่ได้ ' +
              'หลักฐานที่ใช้แทนคือจังหวะการเคลื่อนไหว ซึ่งอ่อนกว่าการถามแล้วได้คำตอบ');
  } else if (inc.level === 'no_response') {
    bits.push('อุปกรณ์ถามด้วยเสียงแล้ว แต่ไม่พบการตอบสนองภายในเวลาที่รอ');
  }
  return bits.join(' ');
}

function drawLadder(inc, d) {
  const im = immobileNow(inc, d);
  const mins = im ? im.sec / 60 : 0;
  const ol = $('ladder');
  ol.innerHTML = '';
  let cur = -1;
  LADDER.forEach((r, i) => { if (mins >= r.m) cur = i; });
  LADDER.forEach((r, i) => {
    const li = document.createElement('li');
    if (i < cur) li.className = 'done';
    else if (i === cur) li.className = 'now';
    li.innerHTML = '<span class="t">' + r.m + ' นาที</span>' + r.what;
    ol.appendChild(li);
  });
}

function drawActions(p, inc) {
  const show = !!inc;
  $('actions').hidden = !show;
  if (!show) return;

  const acked = !!inc.acked_by;
  $('btnAck').hidden = acked;
  $('ackState').hidden = !acked;
  if (acked) {
    $('ackState').textContent = inc.acked_by + ' รับเรื่องแล้วเมื่อ ' + clock(inc.acked_at) +
      ' — คนอื่นในครอบครัวเห็นข้อความนี้เหมือนกัน';
  }
  $('ackHint').textContent = inc.unattended
    ? 'ยังไม่มีใครรับเรื่องมาแล้ว ' + ago(serverNow() - inc.opened_at) + ' — ส่งต่อไปยังผู้ติดต่อคนถัดไปแล้ว'
    : 'คนอื่นในครอบครัวจะเห็นว่าคุณรับเรื่องแล้ว';

  // การซ้อมต้องไม่มีทางทำให้เกิดสายจริงเข้าศูนย์ฉุกเฉิน
  const ems = $('callEms');
  ems.disabled = !!inc.drill;
  $('emsHint').textContent = inc.drill ? 'ปิดไว้ระหว่างการซ้อม' : 'กดค้างไว้ 1 วินาที';
}

function drawQuality(d) {
  $('quality').hidden = !d;
  if (!d) return;
  const q = d.sense_q != null ? d.sense_q : 0;
  $('qFill').style.width = Math.round(q * 100) + '%';
  $('qFill').style.background = q >= 0.8 ? 'var(--signal)' : q >= 0.5 ? 'var(--warn)' : 'var(--crit)';
  $('qNum').textContent = (d.rate_hz || 0).toFixed(1) + ' Hz · ' + Math.round(q * 100) + '%';
  $('qWord').textContent = q >= 0.8 ? 'รับรู้ได้เต็มที่' : q >= 0.5 ? 'รับรู้ได้บางส่วน' : 'รับรู้ได้น้อย';
  if (d.link === 'offline') {
    // ค่าคุณภาพระหว่างที่ขาดการติดต่อคือค่าค้างจากอดีต ไม่ใช่สภาพปัจจุบัน
    $('qWord').textContent = 'ไม่ทราบ (ขาดการติดต่อ)';
    $('qNum').textContent = 'ล่าสุด ' + $('qNum').textContent;
    $('qFill').style.background = 'var(--ink-3)';
    $('qHint').textContent = 'ตัวเลขข้างบนคือค่าล่าสุดก่อนอุปกรณ์เงียบไปเมื่อ ' +
      clock(d.last_seen) + ' ไม่ใช่สภาพของบ้านตอนนี้';
    return;
  }
  $('qHint').textContent = q >= 0.8
    ? 'อัตราการรับข้อมูลถึงเป้าที่ออกแบบไว้ ผลที่รายงานอยู่ในเงื่อนไขที่ระบบทำงานได้ตามที่ตั้งใจ'
    : 'อัตราการรับข้อมูลต่ำกว่าเป้า ระบบยังทำงาน แต่การเคลื่อนไหวสั้น ๆ อาจหลุดไปได้ ' +
      'มักแก้ได้ที่เราเตอร์ — ดูส่วนที่ ๐๒ ของคู่มือ';
}

function drawDetails(d) {
  const kv = $('kv');
  if (!d) { kv.innerHTML = ''; return; }
  const rows = [
    ['อุปกรณ์', d.device],
    ['บริเวณ', d.zone || '—'],
    ['สถานะลิงก์', { online: 'ปกติ', degraded: 'ไม่เต็มที่', offline: 'ขาดการติดต่อ' }[d.link]],
    ['ได้ยินล่าสุด', ago(serverNow() - d.last_seen) + 'ที่แล้ว'],
    ['อัตราสุ่ม', (d.rate_hz || 0).toFixed(1) + ' Hz'],
    ['ความสั่นของคาบ', (d.jitter_ms || 0).toFixed(1) + ' ms'],
    ['ช่องว่างที่นานสุด', (d.max_gap_ms || 0) + ' ms'],
    ['ความแรงสัญญาณ', (d.rssi || 0) + ' dBm'],
    ['แพ็กเก็ตที่ทิ้ง', d.dropped || 0],
    ['ต่อใหม่', (d.reconnects || 0) + ' ครั้ง'],
    ['โซนพักที่รู้จัก', (d.rest_zones || 0) + ' จุด'],
    ['ยังเรียนรู้อยู่', d.learning ? 'ใช่' : 'ไม่'],
    ['ถามผู้ใช้ได้', d.prompted ? 'ได้' : 'ไม่ได้ (บอร์ดไม่มีลำโพง)'],
    ['เปิดมาแล้ว', (d.uptime_h || 0) + ' ชั่วโมง'],
    ['แจ้งเตือนที่หายไป', (d.missed || 0) + ' ข้อความ'],
  ];
  kv.innerHTML = rows.map(([k, v]) => '<dt>' + k + '</dt><dd>' + v + '</dd>').join('');
}

function drawHistory() {
  const h = (S.history || []).filter((x) => x.sev >= 1);
  $('histCard').hidden = !h.length;
  $('hist').innerHTML = h.slice(0, 12).map((x) => {
    const lasted = x.closed_at ? ago(x.closed_at - x.opened_at) : '—';
    const tag = [
      x.drill ? 'ซ้อม' : null,
      LEVEL_TH[x.level] || x.level,
      x.acked_by ? x.acked_by + ' รับเรื่อง' : 'ไม่มีใครกดรับทราบ',
      x.label ? LABEL_TH[x.label] || x.label : null,
    ].filter(Boolean).join(' · ');
    return '<li><div class="h-top"><span>' + (x.zone || x.device) +
           '</span><span class="h-when">' + stamp(x.opened_at) + '</span></div>' +
           '<div class="h-tag">' + tag + ' · นาน ' + lasted + '</div></li>';
  }).join('');
}

function drawBanner(d, inc) {
  const b = $('sysBanner');
  const msgs = [];
  if (d && d.missed) msgs.push('<b>แจ้งเตือน ' + d.missed + ' ข้อความไม่เคยมาถึง</b> — ลำดับที่อุปกรณ์ส่งมามีช่องว่าง');
  if (d && d.link === 'offline' && phase === 'alarm') msgs.push('<b>ขาดการติดต่อกับอุปกรณ์</b> — เหตุการณ์นี้ยังไม่ถูกปิด แต่ระบบหยุดรับข้อมูลไปแล้ว');
  if (d && d.link === 'degraded' && phase !== 'degraded') msgs.push('<b>อุปกรณ์ทำงานไม่เต็มที่</b> — คุณภาพการรับรู้ต่ำกว่าเป้า');
  if (inc && inc.unattended && !inc.acked_by) msgs.push('<b>ยังไม่มีใครรับเรื่อง</b> — ระบบส่งต่อไปยังผู้ติดต่อคนถัดไปแล้ว');
  b.hidden = !msgs.length;
  b.innerHTML = msgs.join('<br>');
}

/* ───────────────────────────── เสียงเตือน ───────────────────────────── */
let titleFlip = null;
function offlineTooLong(d) {
  if (!d || d.link !== 'offline') return false;
  return (serverNow() - d.last_seen) > (S.offline_alarm_s || 900);
}

function driveAlarm(p, inc) {
  const want = (p === 'alarm' && !(inc && inc.acked_by)) ||
               (p === 'offline' && offlineTooLong(primary()) && !offlineHushed);
  if (want === alarmOn) return;
  alarmOn = want;

  if (want) {
    // ในแอป Android เสียง การสั่น และการแจ้งเตือนเป็นของ WatchService ทั้งหมด
    // ถ้าหน้าเว็บส่งเสียงด้วย จะได้ยินซ้อนกันสองชุด และเสียงชุดนี้จะเงียบทันที
    // ที่ผู้ใช้ปิดหน้าจอ ทำให้เข้าใจผิดว่าแอปหยุดเตือนแล้ว
    if (!window.FG_NATIVE) { Sound.start(); notify(inc); }
    keepAwake(true);
    let on = false;
    titleFlip = setInterval(() => {
      on = !on;
      document.title = on ? '⚠ ต้องการให้คุณไปดู' : 'FallGuard';
    }, 1000);
  } else {
    Sound.stop();
    keepAwake(false);
    clearInterval(titleFlip); titleFlip = null;
    document.title = 'FallGuard เฝ้าบ้าน';
  }
}

function notify(inc) {
  if (!('Notification' in window) || Notification.permission !== 'granted') return;
  const title = inc
    ? (inc.drill ? '[ซ้อม] ' : '') + (S.elder || 'ผู้สูงอายุ') + ' อาจต้องการความช่วยเหลือ'
    : 'ขาดการติดต่อกับ' + (S.home || 'บ้าน');
  const body = inc
    ? 'ไม่มีการเคลื่อนไหวนอกโซนพักมา ' + dur(inc.immobile_s) + ' ที่ ' + (inc.zone || 'บ้าน')
    : 'อุปกรณ์เงียบไปนานแล้ว ระหว่างนี้ไม่มีใครเฝ้าบ้านอยู่';
  try {
    new Notification(title, {
      body: body, tag: 'fallguard-' + (inc ? inc.id : 'link'),
      renotify: true, requireInteraction: true,
    });
  } catch (e) { /* บางเบราว์เซอร์ต้องใช้ service worker */ }
}

/* ───────────────────────────── นาฬิกาเดินทุกวินาที ───────────────────────────── */
function tick() {
  if (!S) return;
  const d = primary(), inc = S.incident;
  if (!inc || !d) return;
  const im = immobileNow(inc, d);
  $('clockValue').textContent = dur(im.sec);
  $('clockWrap').classList.toggle('stale', !im.live);
  $('clockNote').textContent = !im.live
    ? 'หยุดนับแล้ว — ค่านี้คือค่า ณ ตอนที่ได้ยินเสียงจากบ้านครั้งสุดท้าย เวลา ' + clock(d.last_seen)
    : (im.age > 90
        ? 'ประมาณต่อจากค่าที่อุปกรณ์รายงานเมื่อ ' + ago(im.age) + 'ที่แล้ว'
        : 'อุปกรณ์รายงานค่านี้เมื่อ ' + ago(im.age) + 'ที่แล้ว');
  drawLadder(inc, d);
}
setInterval(() => {
  tick();
  // ลิงก์ขาดเป็นเรื่องที่เวลาเป็นคนตัดสิน ไม่ใช่ข้อความจากเซิร์ฟเวอร์
  // จึงต้องคำนวณใหม่ทุกวินาทีฝั่งนี้ด้วย ไม่ใช่รอให้เซิร์ฟเวอร์บอก
  if (S && phaseOf() !== phase) render();
}, 1000);

/* ───────────────────────────── การกระทำของผู้ใช้ ───────────────────────────── */
async function api(path, body) {
  if (window.FG_API) return window.FG_API(path, body || {});
  try {
    const r = await fetch(path, {
      method: 'POST', headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(body || {}),
    });
    return r.ok;
  } catch (e) { return false; }
}

function askWho() {
  const names = (S && S.contacts || []).map((c) => c.name).join(' / ');
  const v = prompt('คุณคือใคร ' + (names ? '(' + names + ')' : ''), who || '');
  if (v && v.trim()) { who = v.trim(); LS.set('fg.who', who); render(); }
  return who;
}

$('btnWho').onclick = askWho;

$('btnAck').onclick = async () => {
  if (!who && !askWho()) return;
  Sound.stop();                       // หยุดเสียงทันที ไม่รอเซิร์ฟเวอร์ตอบ
  alarmOn = false;
  await api('/api/ack', { who });
};

$('btnQuietOffline').onclick = () => {
  offlineHushed = true;
  Sound.stop(); alarmOn = false;
  render();
};

$('btnResolve').onclick = () => { $('sheet').hidden = false; };
$('sheetCancel').onclick = () => { $('sheet').hidden = true; };
document.querySelectorAll('[data-label]').forEach((b) => {
  b.onclick = async () => {
    $('sheet').hidden = true;
    await api('/api/resolve', { who: who || 'ไม่ระบุชื่อ', label: b.dataset.label });
  };
});

/* — ซ้อมแจ้งเตือน —
   ยืนยันสองจังหวะในหน้าเว็บเอง ไม่ใช้ confirm() ของเบราว์เซอร์
   เพราะ WebView ของแอป Android ไม่ได้ตั้ง WebChromeClient ไว้
   confirm() จึงคืนค่า false เงียบ ๆ แล้วปุ่มนี้จะไม่ทำอะไรเลยบนมือถือ

   หน่วง 10 วินาทีมีไว้เพื่อการทดสอบจากมือถือโดยเฉพาะ — กดแล้ว **ล็อกหน้าจอ**
   สิ่งที่ทดสอบคือบริการเบื้องหน้ายังปลุกได้ตอนจอดับหรือไม่
   ถ้ายิงทันที จะได้ทดสอบแค่ตอนที่แอปเปิดค้างอยู่หน้าจอ ซึ่งไม่ใช่ประเด็น */
const DRILL_DELAY_S = 10;

(function drillButton() {
  const b = $('btnDrill');
  const label = b.textContent;
  let armed = 0, tick = 0;

  const reset = () => {
    clearInterval(tick); armed = 0;
    b.textContent = label; b.classList.remove('armed');
  };

  b.onclick = async () => {
    if (!armed) {
      armed = 1;
      let left = 5;
      b.classList.add('armed');
      b.textContent = 'กดอีกครั้งเพื่อเริ่มซ้อม (' + left + ')';
      tick = setInterval(() => {
        if (--left <= 0) return reset();
        b.textContent = 'กดอีกครั้งเพื่อเริ่มซ้อม (' + left + ')';
      }, 1000);
      return;
    }

    clearInterval(tick); armed = 0;
    b.classList.remove('armed');
    b.disabled = true;

    try {
      await api('/api/drill', { delay: DRILL_DELAY_S });
    } catch (e) {
      b.disabled = false; b.textContent = label;
      return;
    }

    let left = DRILL_DELAY_S;
    const show = () => { b.textContent = 'ล็อกหน้าจอได้เลย — อีก ' + left + ' วินาที'; };
    show();
    tick = setInterval(() => {
      if (--left <= 0) {
        clearInterval(tick); b.disabled = false; b.textContent = label; return;
      }
      show();
    }, 1000);
  };
})();

/* ปุ่มโทรหน่วยฉุกเฉิน — ต้องกดค้าง ป้องกันการโทรผิดโดยไม่ตั้งใจ */
(function holdToCall() {
  const btn = $('callEms'), fill = $('holdFill');
  const HOLD = 1000;
  let t0 = 0, raf = 0;
  const stop = () => { cancelAnimationFrame(raf); fill.style.right = '100%'; t0 = 0; };
  const step = () => {
    if (!t0) return;
    const k = Math.min(1, (performance.now() - t0) / HOLD);
    fill.style.right = (100 - k * 100) + '%';
    if (k >= 1) { stop(); location.href = 'tel:' + (S && S.emergency || '1669'); return; }
    raf = requestAnimationFrame(step);
  };
  btn.addEventListener('pointerdown', (e) => {
    if (btn.disabled) return;
    e.preventDefault(); t0 = performance.now(); raf = requestAnimationFrame(step);
  });
  ['pointerup', 'pointerleave', 'pointercancel'].forEach((ev) => btn.addEventListener(ev, stop));
})();

/* ธีม */
$('btnTheme').onclick = () => {
  const cur = ROOT.dataset.theme;
  const next = cur === 'dark' ? 'light' : cur === 'light' ? '' : 'dark';
  if (next) { ROOT.dataset.theme = next; LS.set('fg.theme', next); }
  else { delete ROOT.dataset.theme; LS.del('fg.theme'); }
};
if (LS.get('fg.theme')) ROOT.dataset.theme = LS.get('fg.theme');

/* ───────────────────────────── เริ่มทำงาน ───────────────────────────── */
function boot() {
  if ('Notification' in window && Notification.permission === 'default') Notification.requestPermission();
  connect();
}

/* แอป Android เรียกฟังก์ชันนี้หลังโหลดหน้าเสร็จ เพื่อบอกว่ากำลังรันในแอป
   หน้ากั้น "เปิดเสียง" จึงไม่จำเป็น — เสียงมาจากระบบปฏิบัติการ ไม่ใช่จากหน้าเว็บ */
window.fgNativeReady = function () {
  const g = $('gate');
  if (g && !g.hidden) { g.hidden = true; boot(); }
  Sound.stop();
};

if (window.FG_NATIVE || LS.get('fg.sound')) {
  if (!window.FG_NATIVE) Sound.unlock();
  boot();
} else {
  $('gate').hidden = false;
  $('gateBtn').onclick = () => { Sound.unlock(); Sound.chirp(); $('gate').hidden = true; boot(); };
  $('gateSkip').onclick = () => { $('gate').hidden = true; boot(); };
}

// กลับมาที่แท็บนี้แล้วให้ต่อสายใหม่ทันที ไม่ต้องรอ timeout
document.addEventListener('visibilitychange', () => {
  if (!document.hidden && (!es || es.readyState === 2)) connect();
});
