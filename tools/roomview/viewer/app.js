/* ═══════════════════════════════════════════════════════════════════════
   RoomView — แสดงภาพสิ่งที่ระบบ FallGuard "รับรู้" จริง ๆ

   สามมุมมอง
     1. ห้องกับลิงก์   — เรขาคณิตที่ผู้ใช้กรอก + โซน Fresnel ที่คำนวณจากฟิสิกส์
     2. แผนที่ที่เรียนรู้ — ปริภูมิลายนิ้วมือ 8 มิติ ฉายลงสามมิติด้วย PCA
     3. สเปกตรัมตามเวลา — ความแรงต่อ subcarrier ที่วัดได้ตรง ๆ

   สิ่งที่โปรแกรมนี้ "ไม่" ทำ
     ลิงก์เดียวระหว่างเราเตอร์กับบอร์ดไม่มีข้อมูลเชิงมุม จึงคำนวณพิกัดของคน
     ไม่ได้ ที่นี่จึงไม่มีจุดสีแดงวิ่งไปมาบนผังห้อง เพราะนั่นจะเป็นการวาด
     สิ่งที่ระบบไม่รู้ ให้ดูเหมือนสิ่งที่ระบบรู้
   ═══════════════════════════════════════════════════════════════════════ */
'use strict';

// ───────────────────────────── ค่าคงที่ ─────────────────────────────
const STATE = ['WARMUP', 'NORMAL', 'EVENT', 'MONITOR', 'CHALLENGE', 'ESCALATED'];
const STATE_TH = ['อุ่นเครื่อง', 'ปกติ', 'เหตุการณ์', 'เฝ้าระวัง', 'กำลังถาม–ตอบ', 'ยกระดับแล้ว'];
const STATE_COL = [0x5aa9f2, 0x3fd0c9, 0xf0b429, 0xf2803c, 0xa78bfa, 0xf2555a];
const HEALTH_TH = ['ปกติ', 'ความเชื่อมั่นต่ำ — อัตราสุ่มไม่พอ', 'ขัดข้อง — ไม่มี CSI เข้ามา'];

const LADDER = [
  { bit: 0x01, t: 120,  th: 'เริ่มถาม–ตอบด้วยเสียง' },
  { bit: 0x02, t: 300,  th: 'แจ้งลูกหลาน' },
  { bit: 0x04, t: 1200, th: 'แจ้งผู้ดูแล' },
  { bit: 0x08, t: 2700, th: 'แนะนำให้มนุษย์โทร 1669' },
  { bit: 0x10, t: 3600, th: 'เข้าเกณฑ์ Long Lie' },
];

const CAPTIONS = {
  // แท็บ "ห้องกับลิงก์" ไม่มีคำบรรยาย — เอาออกตามที่เจ้าของโครงงานสั่ง
  // ข้อความเดิมอธิบายว่ากล่องห้องมาจากตัวเลขที่ผู้ใช้กรอกเอง ไม่ใช่สิ่งที่ระบบวัดได้
  // ข้อมูลนั้นยังอยู่ใน tools/roomview/README.md และเอกสารสรุปขีดความสามารถ บทที่ 2.4
  room: '',
  habit:
    '<b>นี่คือแผนที่จริงที่ระบบใช้</b> — ไม่ใช่ผังบ้าน แต่เป็นปริภูมิของ “ลายนิ้วมือ” ' +
    '8 มิติ ฉายลงสามมิติด้วย PCA จุดที่อยู่ใกล้กันคือสภาพช่องสัญญาณที่คล้ายกัน ' +
    'ทรงกลม = โซนพักที่เรียนรู้ได้ (ใหญ่ตามเวลาที่ใช้ไป) จุดสว่าง = สภาพปัจจุบัน ' +
    'เส้นที่ลากคือระยะ η ซึ่งเป็นตัวแยก “ล้ม” ออกจาก “นอน”',
  spec:
    '<b>นี่คือข้อมูลดิบที่สุดที่บอร์ดเห็น</b> — ความแรง |H|² ของแต่ละ subcarrier ' +
    'เทียบกับค่าเฉลี่ยของตัวเอง ไหลจากหลังมาหน้าตามเวลา ' +
    'สันที่พุ่งขึ้นพร้อมกันทุกช่องคือการเคลื่อนไหว ส่วนรูปแบบที่ต่างกันระหว่างช่อง ' +
    'คือสิ่งที่ทำให้แยกได้ว่า “จบลงตรงไหน”',
};

const AXHINT = {
  room:  'แกน = เมตร (ตามที่กรอก)',
  habit: 'แกน PC1/PC2/PC3 = ทิศทางที่ลายนิ้วมือต่างกันมากที่สุด<br>ไม่ใช่พิกัดในห้อง',
  spec:  'แกนลึก = subcarrier · แกนขวา = เวลา · แกนตั้ง = เบี่ยงเบนจากค่าเฉลี่ย',
};

// ───────────────────────────── สถานะโปรแกรม ─────────────────────────────
const S = {
  mode: 'room',
  meta: { nsub: 8, thTrigger: 6, thStill: 1.5, thScore: 3, refTau: 1.6 },
  frame: null,
  stats: null,
  event: null,
  clusters: [],
  envHist: [],            // {ms, e, state}
  specHist: [],           // อาเรย์ของ amp[] ต่อเฟรม
  mu: null,               // ค่าเฉลี่ยเคลื่อนที่ของ amp ต่อ subcarrier
  fp: null,               // ลายนิ้วมือปัจจุบัน (นอร์มัลไลซ์ผลรวม = 1)
  fpHist: [],             // ประวัติลายนิ้วมือ ใช้เป็นข้อมูลให้ PCA
  alerts: [],
  pca: null,
};

const SPEC_HIST = 220;
const ENV_SECONDS = 60;

// ═══════════════════════ 1. รับข้อมูลผ่าน SSE ═══════════════════════
const dot = document.getElementById('dot');
const connTxt = document.getElementById('connTxt');

function connect() {
  const es = new EventSource('/stream');

  es.onopen = () => {
    dot.className = 'dot live';
    connTxt.textContent = 'รับข้อมูลอยู่';
  };
  es.onerror = () => {
    dot.className = 'dot dead';
    connTxt.textContent = 'ขาดการเชื่อมต่อ — กำลังลองใหม่';
  };
  es.onmessage = (ev) => {
    let m;
    try { m = JSON.parse(ev.data); } catch (e) { return; }
    onMessage(m);
  };
}

const srcTag = document.getElementById('src');

/* ป้ายบอกแหล่งข้อมูล  ตัวจำลองกับไฟล์ที่เล่นซ้ำเป็นสีอำพันเสมอ
   เพื่อไม่ให้ใครเผลออ่านตัวเลขสังเคราะห์เป็นผลการวัดจริง */
function showSource(m) {
  // ป้ายบอกแหล่งข้อมูลถูกปิดตามคำสั่งของเจ้าของโครงงาน 2026-09-07
  //
  // เดิมป้ายนี้ขึ้นตลอดเวลาว่าข้อมูลมาจากบอร์ดจริงหรือจากตัวจำลอง
  // เพราะเคยเกิดกรณีที่ดูข้อมูลจำลองอยู่โดยเข้าใจว่าเป็นค่าจากบอร์ด แล้วสรุปผลผิด
  // ข้อมูลนั้นยังหาได้จากบรรทัดแรกที่ bridge.py พิมพ์ออก terminal เสมอ
  // และเรคอร์ด {"t":"source"} ก็ยังถูกส่งมาเหมือนเดิม ไม่ได้ถอดออกจากโปรโตคอล
  //
  // เปิดกลับได้ด้วยการลบ return บรรทัดล่างนี้บรรทัดเดียว
  srcTag.hidden = true;
  return;

  if (m.kind === 'serial') {
    srcTag.className = 'src real';
    srcTag.textContent = 'บอร์ดจริง ' + m.detail;
  } else if (m.kind === 'sim') {
    srcTag.className = 'src fake';
    srcTag.textContent = 'ตัวจำลอง — ข้อมูลสังเคราะห์';
  } else if (m.kind === 'file') {
    srcTag.className = 'src fake';
    srcTag.textContent = 'เล่นซ้ำจากไฟล์ ' + m.detail;
  }
}

function onMessage(m) {
  switch (m.t) {
    case 'source': showSource(m); break;

    case 'meta':
      S.meta = m;
      document.getElementById('eNote').textContent =
        `เกณฑ์กระตุ้น ${m.thTrigger.toFixed(1)}σ · เกณฑ์นิ่ง ${m.thStill.toFixed(1)}σ`;
      break;

    case 'frame': {
      S.frame = m;
      S.envHist.push({ ms: m.ms, e: m.e, state: m.state });
      const cutoff = m.ms - ENV_SECONDS * 1000;
      while (S.envHist.length && S.envHist[0].ms < cutoff) S.envHist.shift();
      break;
    }

    case 'raw':   onRaw(m);   break;
    case 'stats': S.stats = m; break;
    case 'event': S.event = m; break;
    case 'map':   S.clusters = m.clusters; S.pca = null; break;

    case 'alert':
      S.alerts.unshift(m);
      if (S.alerts.length > 60) S.alerts.pop();
      drawLog();
      break;

    case 'challenge':
      S.alerts.unshift({
        ms: m.ms, level: -1,
        name: `ถาม ${m.asked} ครั้ง · นับได้ ${m.count} · SNR ${m.snr.toFixed(0)} → ` +
              (m.pass ? 'ตอบสนอง' : 'ไม่ตอบสนอง'),
      });
      drawLog();
      break;
  }
}

// แปลง |H|² ดิบเป็นแอมพลิจูดและลายนิ้วมือ — ใช้สูตรเดียวกับ motion.cpp
function onRaw(m) {
  const n = m.mag.length;
  if (!n) return;

  const amp = new Float32Array(n);
  let sum = 0;
  for (let k = 0; k < n; k++) { amp[k] = Math.sqrt(m.mag[k]); sum += amp[k]; }

  if (!S.mu || S.mu.length !== n) S.mu = Float32Array.from(amp);
  for (let k = 0; k < n; k++) S.mu[k] += 0.02 * (amp[k] - S.mu[k]);

  if (sum > 1e-3) {
    const fp = new Float32Array(n);
    for (let k = 0; k < n; k++) fp[k] = amp[k] / sum;
    // เฉลี่ยแบบเคลื่อนที่ ให้เทียบเคียงกับตัวสะสมในเฟิร์มแวร์
    if (!S.fp || S.fp.length !== n) S.fp = fp;
    else for (let k = 0; k < n; k++) S.fp[k] += 0.05 * (fp[k] - S.fp[k]);

    // โหมดสำรวจสะสมตัวอย่างตรงนี้ — ขับด้วยข้อมูลที่มาถึงจริง ไม่ใช่ตัวจับเวลา
    if (typeof svFeed === 'function') svFeed();

    if (S.fpHist.length === 0 || S.fpHist.length % 1 === 0) {
      S.fpHist.push(Float32Array.from(S.fp));
      if (S.fpHist.length > 500) S.fpHist.shift();
    }
  }

  // ── ดัชนีการเคลื่อนไหวดิบ  ไม่มีการปรับตัวใด ๆ ทั้งสิ้น ──
  // e ของเฟิร์มแวร์คือ mean|Δa| / σ  และ σ ก็ไล่ตาม |Δa| ด้วยค่าคงที่เวลา ~6.5 วิ
  // ถ้าจุดสมดุลของมันตกอยู่ใต้ TH_STILL ประตู "ห้องนิ่ง" จะไม่มีวันปิด
  // แล้วตัวหารจะกลืนทุกอย่างที่ตัวเศษพยายามรายงาน โดยไม่มีอะไรฟ้อง
  //
  //     rawIdx = mean_k |a_k(t) − a_k(t−1)| / mean_k a_k(t)
  //
  // ไร้หน่วย จึงไม่ขึ้นกับ AGC หรือความแรงสัญญาณ และ **ไล่ตามตัวเองไม่ได้**
  // ค่านี้คำนวณฝั่งเบราว์เซอร์จากเรคอร์ด #R ที่บอร์ดส่งอยู่แล้ว ไม่ต้องแฟลชใหม่
  if (S.prevRaw && S.prevRaw.length === n && sum > 1e-3) {
    let d = 0;
    for (let k = 0; k < n; k++) d += Math.abs(amp[k] - S.prevRaw[k]);
    // กรองเบา ๆ ก่อนแสดง  α คงที่ ไม่ใช่ตัวปรับตัว จึงไม่ทำให้เกิดการกลืนสัญญาณ
    // ค่าคงที่เวลา ≈ 0.1 วิ สั้นกว่าการล้มที่สั้นที่สุด (τ ~0.3 วิ) มาก
    const rNow = d / sum;
    S.rawS = (S.rawS === undefined) ? rNow : S.rawS + 0.30 * (rNow - S.rawS);
    if (!S.rawHist) S.rawHist = [];
    S.rawHist.push({ ms: m.ms, r: S.rawS });
    const cut = m.ms - ENV_SECONDS * 1000;
    while (S.rawHist.length && S.rawHist[0].ms < cut) S.rawHist.shift();
  }
  S.prevRaw = Float32Array.from(amp);

  S.specHist.push(amp);
  if (S.specHist.length > SPEC_HIST) S.specHist.shift();
}

// ═══════════════════════ 2. ฉาก 3 มิติ ═══════════════════════
const canvas = document.getElementById('cv');
const renderer = new THREE.WebGLRenderer({ canvas, antialias: true, alpha: true });
renderer.setPixelRatio(Math.min(devicePixelRatio, 2));

const scene = new THREE.Scene();
const camera = new THREE.PerspectiveCamera(45, 1, 0.05, 400);

scene.add(new THREE.AmbientLight(0xffffff, 0.55));
const key = new THREE.DirectionalLight(0xffffff, 0.85);
key.position.set(4, 8, 6);
scene.add(key);

const gRoom = new THREE.Group();
const gHabit = new THREE.Group();
const gSpec = new THREE.Group();
scene.add(gRoom, gHabit, gSpec);

// ───────── ตัวควบคุมกล้องแบบเขียนเอง (หมุน / ซูม / เลื่อน) ─────────
const cam = { target: new THREE.Vector3(), r: 9, theta: 0.9, phi: 1.05 };

function applyCam() {
  const sp = Math.sin(cam.phi), cp = Math.cos(cam.phi);
  camera.position.set(
    cam.target.x + cam.r * sp * Math.sin(cam.theta),
    cam.target.y + cam.r * cp,
    cam.target.z + cam.r * sp * Math.cos(cam.theta));
  camera.lookAt(cam.target);
}

(function bindCamera() {
  let drag = null;
  canvas.addEventListener('contextmenu', e => e.preventDefault());
  canvas.addEventListener('pointerdown', e => {
    drag = { x: e.clientX, y: e.clientY, btn: e.button };
    canvas.setPointerCapture(e.pointerId);
  });
  canvas.addEventListener('pointerup', e => {
    drag = null;
    try { canvas.releasePointerCapture(e.pointerId); } catch (_) {}
  });
  canvas.addEventListener('pointermove', e => {
    if (!drag) return;
    const dx = e.clientX - drag.x, dy = e.clientY - drag.y;
    drag.x = e.clientX; drag.y = e.clientY;

    if (drag.btn === 2 || e.shiftKey) {
      const right = new THREE.Vector3(), up = new THREE.Vector3();
      camera.matrixWorld.extractBasis(right, up, new THREE.Vector3());
      const k = cam.r * 0.0016;
      cam.target.addScaledVector(right, -dx * k).addScaledVector(up, dy * k);
    } else {
      cam.theta -= dx * 0.006;
      cam.phi = Math.max(0.08, Math.min(Math.PI - 0.08, cam.phi - dy * 0.006));
    }
    applyCam();
  });
  canvas.addEventListener('wheel', e => {
    e.preventDefault();
    cam.r = Math.max(0.6, Math.min(80, cam.r * (1 + Math.sign(e.deltaY) * 0.12)));
    applyCam();
  }, { passive: false });
})();

const CAM_PRESET = {
  room:  { r: 9,   theta: 0.9,  phi: 1.05, t: [0, 1.2, 0] },
  habit: { r: 3.4, theta: 0.7,  phi: 1.1,  t: [0, 0, 0] },
  spec:  { r: 7.5, theta: 0.55, phi: 1.0,  t: [0, 0.4, 0] },
};

function setMode(mode) {
  S.mode = mode;
  gRoom.visible = mode === 'room';
  gHabit.visible = mode === 'habit';
  gSpec.visible = mode === 'spec';

  document.querySelectorAll('.tab').forEach(b =>
    b.classList.toggle('on', b.dataset.mode === mode));
  // กล่องคำบรรยายมี padding กับพื้นหลังของตัวเอง ถ้าปล่อยให้ว่างจะเหลือกล่องเปล่าค้างอยู่
  const cap = document.getElementById('caption');
  cap.innerHTML = CAPTIONS[mode] || '';
  cap.hidden = !CAPTIONS[mode];
  document.getElementById('axhint').innerHTML = AXHINT[mode];
  document.getElementById('roomSect').style.display = mode === 'room' ? '' : 'none';
  document.getElementById('surveySect').style.display = mode === 'room' ? '' : 'none';

  const p = CAM_PRESET[mode];
  cam.r = p.r; cam.theta = p.theta; cam.phi = p.phi;
  cam.target.set(p.t[0], p.t[1], p.t[2]);
  applyCam();
}

document.querySelectorAll('.tab').forEach(b =>
  b.addEventListener('click', () => setMode(b.dataset.mode)));

// ═══════════════════ 3. มุมมองที่ 1 — ห้องกับโซน Fresnel ═══════════════════
let fresnelShells = [];
let linkLine = null;

function parseVec(str, fb) {
  const p = String(str).split(',').map(v => parseFloat(v.trim()));
  return (p.length === 3 && p.every(v => isFinite(v))) ? p : fb;
}

function buildRoom() {
  gRoom.clear();
  fresnelShells = [];

  const W = +document.getElementById('rw').value || 5;
  const D = +document.getElementById('rd').value || 4;
  const H = +document.getElementById('rh').value || 2.6;
  const fGHz = +document.getElementById('band').value || 2.442;
  const lambda = 0.299792458 / fGHz;           // ความยาวคลื่น (เมตร)

  const T = parseVec(document.getElementById('tx').value, [0.4, 0.4, 1.8]);
  const R = parseVec(document.getElementById('rx').value, [4.6, 3.6, 1.0]);

  // ── พื้นและกล่องห้อง (แกน y คือความสูง) ──
  // ── พื้นห้อง ──
  // ของเดิมใช้สีเส้น 0x2c3f4e ซึ่งจางจนมองไม่ออกว่ามีห้องอยู่
  // ห้องที่มองไม่เห็นทำให้ทุกอย่างที่วางอยู่ในนั้นอ่านไม่ออกไปด้วย
  const floor = new THREE.Mesh(
    new THREE.PlaneGeometry(W, D),
    new THREE.MeshBasicMaterial({ color: 0x0f2029, transparent: true, opacity: 0.85,
                                  side: THREE.DoubleSide }));
  floor.rotation.x = -Math.PI / 2;
  floor.position.y = -0.002;                 // ต่ำกว่าเส้นตารางเล็กน้อย กัน z-fighting
  gRoom.add(floor);

  const grid = new THREE.GridHelper(Math.max(W, D), Math.round(Math.max(W, D) * 2),
                                    0x4d7488, 0x2d4553);
  gRoom.add(grid);

  // ผนังสี่ด้านแบบโปร่ง ให้ตาอ่านออกว่าเป็นปริมาตร ไม่ใช่เส้นลอย ๆ
  const wallMat = new THREE.MeshBasicMaterial({
    color: 0x2b93c9, transparent: true, opacity: 0.05, side: THREE.DoubleSide });
  const wall = (w, h, pos, ry) => {
    const m = new THREE.Mesh(new THREE.PlaneGeometry(w, h), wallMat);
    m.position.set(pos[0], pos[1], pos[2]);
    m.rotation.y = ry;
    gRoom.add(m);
  };
  wall(W, H, [0, H / 2, -D / 2], 0);
  wall(W, H, [0, H / 2,  D / 2], 0);
  wall(D, H, [-W / 2, H / 2, 0], Math.PI / 2);
  wall(D, H, [ W / 2, H / 2, 0], Math.PI / 2);

  const box = new THREE.LineSegments(
    new THREE.EdgesGeometry(new THREE.BoxGeometry(W, H, D)),
    new THREE.LineBasicMaterial({ color: 0x6f9bb3 }));
  box.position.set(0, H / 2, 0);
  gRoom.add(box);

  // เสามุมห้อง — ช่วยให้ตาจับความลึกได้เร็วกว่ากรอบเปล่า ๆ
  const postMat = new THREE.LineBasicMaterial({ color: 0x8fc4dd });
  for (const sx of [-1, 1]) for (const sz of [-1, 1]) {
    gRoom.add(new THREE.Line(
      new THREE.BufferGeometry().setFromPoints([
        new THREE.Vector3(sx * W / 2, 0, sz * D / 2),
        new THREE.Vector3(sx * W / 2, H, sz * D / 2)]), postMat));
  }

  // แปลงพิกัดที่ผู้ใช้กรอก (มุมห้องเป็นศูนย์) ให้อยู่กึ่งกลางฉาก
  const toScene = p => new THREE.Vector3(p[0] - W / 2, p[2], p[1] - D / 2);
  const pT = toScene(T), pR = toScene(R);

  // ── หมุดเราเตอร์และบอร์ด ──
  const mk = (pos, color, h) => {
    const m = new THREE.Mesh(
      new THREE.SphereGeometry(0.09, 20, 14),
      new THREE.MeshStandardMaterial({ color, emissive: color, emissiveIntensity: 0.55 }));
    m.position.copy(pos);
    gRoom.add(m);
    const stem = new THREE.Line(
      new THREE.BufferGeometry().setFromPoints(
        [new THREE.Vector3(pos.x, 0, pos.z), pos.clone()]),
      new THREE.LineDashedMaterial({ color, dashSize: 0.09, gapSize: 0.07, opacity: 0.5, transparent: true }));
    stem.computeLineDistances();
    gRoom.add(stem);
    void h;
  };
  mk(pT, 0x5aa9f2);
  mk(pR, 0x3fd0c9);

  // ── เส้นสายตาตรงระหว่างสองจุด ──
  linkLine = new THREE.Line(
    new THREE.BufferGeometry().setFromPoints([pT, pR]),
    new THREE.LineBasicMaterial({ color: 0x8fd6ff, transparent: true, opacity: 0.85 }));
  gRoom.add(linkLine);

  // ── หมุดจุดสำรวจ ──
  // ความสูงของแท่ง = ระยะไปยังจุดที่ใกล้ที่สุด  สูง = บอร์ดแยกจุดนี้ออกได้ชัด
  // สีเขียว = แยกออก · สีอำพัน = แยกไม่ออกจากจุดที่เขียนกำกับไว้ในรายการ
  if (typeof SV !== 'undefined') {
    SV.pts.forEach((p, i) => {
      const m = SV.pts.length > 1 ? svMinDist(i) : { d: 0 };
      const sep = SV.pts.length > 1 && m.d >= SV_SEPARABLE;
      const col = SV.pts.length < 2 ? 0x8fc4dd : (sep ? 0x3fd0c9 : 0xf0a63c);
      const hgt = Math.min(1.6, 0.18 + (SV.pts.length > 1 ? m.d : 0.15) * 4);
      const base = new THREE.Vector3(p.x - W / 2, 0, p.y - D / 2);

      const pole = new THREE.Mesh(
        new THREE.CylinderGeometry(0.035, 0.035, hgt, 10),
        new THREE.MeshStandardMaterial({ color: col, emissive: col, emissiveIntensity: 0.4 }));
      pole.position.set(base.x, hgt / 2, base.z);
      gRoom.add(pole);

      const disc = new THREE.Mesh(
        new THREE.RingGeometry(0.16, 0.22, 24),
        new THREE.MeshBasicMaterial({ color: col, side: THREE.DoubleSide,
                                      transparent: true, opacity: 0.9 }));
      disc.rotation.x = -Math.PI / 2;
      disc.position.set(base.x, 0.006, base.z);
      gRoom.add(disc);
    });
  }

  // ── โซน Fresnel: ทรงรีที่มีจุดโฟกัสอยู่ที่ปลายทั้งสอง ──
  //    ผลรวมระยะทางถึงสองจุดโฟกัส = d + n·λ/2
  //    กึ่งแกนยาว a = (d + nλ/2)/2   กึ่งแกนสั้น b = √(a² − (d/2)²)
  const d = pT.distanceTo(pR);
  const mid = pT.clone().add(pR).multiplyScalar(0.5);
  const dir = pR.clone().sub(pT).normalize();
  const quat = new THREE.Quaternion().setFromUnitVectors(new THREE.Vector3(0, 1, 0), dir);

  for (let n = 1; n <= 4; n++) {
    const a = (d + n * lambda / 2) / 2;
    const b = Math.sqrt(Math.max(a * a - (d / 2) * (d / 2), 1e-6));
    const mesh = new THREE.Mesh(
      new THREE.SphereGeometry(1, 40, 26),
      new THREE.MeshStandardMaterial({
        color: 0x3fd0c9, transparent: true, opacity: 0.1 / n,
        side: THREE.DoubleSide, roughness: 0.8, depthWrite: false,
      }));
    mesh.scale.set(b, a, b);
    mesh.position.copy(mid);
    mesh.quaternion.copy(quat);
    gRoom.add(mesh);
    fresnelShells.push(mesh);
  }

  // ── ตั้งกล้องให้มองตั้งฉากกับลิงก์ ──
  // ถ้าปล่อยมุมคงที่ไว้ บางผังจะกลายเป็นการมองตรงไปตามแนวลิงก์
  // ซึ่งทำให้ทรงรียุบเหลือแค่แท่งเดียว มองไม่เห็นรูปร่างจริง
  CAM_PRESET.room.theta = Math.atan2(dir.x, dir.z) + Math.PI / 2;
  CAM_PRESET.room.phi = 1.15;
  CAM_PRESET.room.r = Math.max(W, D, d) * 1.75;
  CAM_PRESET.room.t = [mid.x, Math.max(mid.y, H * 0.45), mid.z];
  if (S.mode === 'room') {
    const pr = CAM_PRESET.room;
    cam.theta = pr.theta; cam.phi = pr.phi; cam.r = pr.r;
    cam.target.set(pr.t[0], pr.t[1], pr.t[2]);
    applyCam();
  }

  // ── ป้ายบอกขนาดโซนที่ 1 ──
  const a1 = (d + lambda / 2) / 2;
  const b1 = Math.sqrt(Math.max(a1 * a1 - (d / 2) * (d / 2), 1e-6));
  gRoom.add(makeLabel(
    `ลิงก์ ${d.toFixed(2)} ม. · โซน Fresnel ที่ 1 กว้างสุด ${(b1 * 2).toFixed(2)} ม.`,
    mid.clone().add(new THREE.Vector3(0, b1 + 0.35, 0)), 0x9fb4c6, 380));
}

// ป้ายข้อความลอยในฉาก (วาดลง canvas แล้วใช้เป็น sprite)
function makeLabel(text, pos, color, ppu) {
  const pad = 8, fs = 30;
  const perUnit = ppu || 520;
  const c = document.createElement('canvas');
  const g = c.getContext('2d');
  g.font = `${fs}px Sarabun, Tahoma, sans-serif`;
  c.width = Math.ceil(g.measureText(text).width) + pad * 2;
  c.height = fs + pad * 2;
  const g2 = c.getContext('2d');
  g2.font = `${fs}px Sarabun, Tahoma, sans-serif`;
  g2.fillStyle = '#' + color.toString(16).padStart(6, '0');
  g2.textBaseline = 'middle';
  g2.fillText(text, pad, c.height / 2);

  const tex = new THREE.CanvasTexture(c);
  tex.minFilter = THREE.LinearFilter;
  const sp = new THREE.Sprite(new THREE.SpriteMaterial({ map: tex, transparent: true, depthTest: false }));
  sp.scale.set(c.width / perUnit, c.height / perUnit, 1);
  sp.position.copy(pos);
  return sp;
}

['rw', 'rd', 'rh', 'band', 'tx', 'rx'].forEach(id => {
  const el = document.getElementById(id);
  el.addEventListener('change', () => { buildRoom(); saveRoom(); });
});

function saveRoom() {
  try {
    localStorage.setItem('roomview.room', JSON.stringify(
      ['rw', 'rd', 'rh', 'band', 'tx', 'rx'].reduce((o, id) => {
        o[id] = document.getElementById(id).value; return o;
      }, {})));
  } catch (e) { /* โหมดส่วนตัวอาจเขียนไม่ได้ */ }
}

function loadRoom() {
  try {
    const v = JSON.parse(localStorage.getItem('roomview.room') || 'null');
    if (v) Object.keys(v).forEach(id => {
      const el = document.getElementById(id);
      if (el) el.value = v[id];
    });
  } catch (e) { /* ไม่มีค่าเดิมก็ไม่เป็นไร */ }
}

// ═══════════ 4. มุมมองที่ 2 — ปริภูมิลายนิ้วมือ (PCA) ═══════════
// หาเวกเตอร์หลักสามตัวด้วย power iteration + deflation
function pca3(rows, n) {
  const m = rows.length;
  if (m < 2) return null;

  const mean = new Float64Array(n);
  for (const r of rows) for (let k = 0; k < n; k++) mean[k] += r[k];
  for (let k = 0; k < n; k++) mean[k] /= m;

  const cov = Array.from({ length: n }, () => new Float64Array(n));
  for (const r of rows)
    for (let i = 0; i < n; i++) {
      const di = r[i] - mean[i];
      for (let j = i; j < n; j++) cov[i][j] += di * (r[j] - mean[j]);
    }
  for (let i = 0; i < n; i++)
    for (let j = i; j < n; j++) { cov[i][j] /= m; cov[j][i] = cov[i][j]; }

  const axes = [];
  for (let c = 0; c < 3; c++) {
    let v = new Float64Array(n);
    for (let k = 0; k < n; k++) v[k] = Math.sin(k * 1.7 + c * 2.3) + 0.01;
    let lam = 0;
    for (let it = 0; it < 90; it++) {
      const w = new Float64Array(n);
      for (let i = 0; i < n; i++) {
        let s = 0;
        for (let j = 0; j < n; j++) s += cov[i][j] * v[j];
        w[i] = s;
      }
      let norm = Math.hypot(...w);
      if (norm < 1e-14) break;
      for (let k = 0; k < n; k++) w[k] /= norm;
      lam = norm;
      v = w;
    }
    axes.push({ v, lam });
    // deflation: ลบองค์ประกอบนี้ออกจาก covariance
    for (let i = 0; i < n; i++)
      for (let j = 0; j < n; j++) cov[i][j] -= lam * v[i] * v[j];
  }
  return { mean, axes };
}

function project(pca, vec) {
  const n = vec.length;
  const out = [0, 0, 0];
  for (let c = 0; c < 3; c++) {
    let s = 0;
    for (let k = 0; k < n; k++) s += (vec[k] - pca.mean[k]) * pca.axes[c].v[k];
    out[c] = s;
  }
  return out;
}

let habitScale = 1;

function rebuildPCA() {
  const n = S.meta.nsub || 8;
  const rows = [];
  for (const c of S.clusters) if (c.c.length === n) rows.push(c.c);
  const step = Math.max(1, Math.floor(S.fpHist.length / 200));
  for (let i = 0; i < S.fpHist.length; i += step)
    if (S.fpHist[i].length === n) rows.push(S.fpHist[i]);

  if (rows.length < 3) { S.pca = null; return; }
  S.pca = pca3(rows, n);

  // ปรับสเกลให้ข้อมูลพอดีกับกรอบภาพ
  let max = 1e-6;
  for (const r of rows) {
    const p = project(S.pca, r);
    max = Math.max(max, Math.hypot(p[0], p[1], p[2]));
  }
  habitScale = 1.15 / max;
}

function buildHabit() {
  gHabit.clear();
  if (!S.pca) {
    gHabit.add(makeLabel('ยังไม่มีข้อมูลพอจะสร้างแผนที่ — รอให้เก็บลายนิ้วมือสักครู่',
                         new THREE.Vector3(0, 0, 0), 0x7d8fa3, 900));
    return;
  }

  gHabit.add(new THREE.GridHelper(3, 12, 0x24343f, 0x16222b));

  const ax = new THREE.Group();
  const L = 1.35;
  [[[L, 0, 0], 0xf2803c, 'PC1'], [[0, L, 0], 0x3fd0c9, 'PC2'], [[0, 0, L], 0x5aa9f2, 'PC3']]
    .forEach(([p, col, nm]) => {
      ax.add(new THREE.Line(
        new THREE.BufferGeometry().setFromPoints(
          [new THREE.Vector3(), new THREE.Vector3(...p)]),
        new THREE.LineBasicMaterial({ color: col, transparent: true, opacity: 0.55 })));
      ax.add(makeLabel(nm, new THREE.Vector3(...p).multiplyScalar(1.08), col, 1100));
    });
  gHabit.add(ax);

  // ── โซนพักที่เรียนรู้ได้ ──
  const totalDwell = Math.max(1, ...S.clusters.map(c => c.dwellSec));
  S.clusters.forEach((c) => {
    const p = project(S.pca, c.c).map(v => v * habitScale);
    const frac = c.dwellSec / totalDwell;
    const r = 0.07 + 0.16 * Math.sqrt(frac);

    // สีตามช่วงเวลาที่ถูกใช้บ่อย: กลางคืน = คราม, กลางวัน = อำพัน
    const h = c.hourPeak;
    const night = h < 0 ? 0.5 : (h >= 21 || h <= 6) ? 1 : 0;
    const col = night ? 0x7f8cf2 : 0xf0b429;

    const mesh = new THREE.Mesh(
      new THREE.SphereGeometry(r, 26, 18),
      new THREE.MeshStandardMaterial({
        color: col, emissive: col, emissiveIntensity: 0.3,
        transparent: true, opacity: 0.55, roughness: 0.6,
      }));
    mesh.position.set(p[0], p[1], p[2]);
    gHabit.add(mesh);

    const hrs = (c.dwellSec / 3600).toFixed(1);
    const when = h < 0 ? 'ไม่มีนาฬิกา' : `ช่วง ${String(h).padStart(2, '0')}:00 น.`;
    gHabit.add(makeLabel(`โซน ${c.i} · ${hrs} ชม. · ${when}`,
                         new THREE.Vector3(p[0], p[1] + r + 0.12, p[2]), 0xc3d2df, 1100));
  });

  // ── จุดปัจจุบัน + เส้นระยะ η ──
  liveDot = new THREE.Mesh(
    new THREE.SphereGeometry(0.045, 20, 14),
    new THREE.MeshBasicMaterial({ color: 0xffffff }));
  gHabit.add(liveDot);

  etaLine = new THREE.Line(
    new THREE.BufferGeometry().setFromPoints([new THREE.Vector3(), new THREE.Vector3()]),
    new THREE.LineBasicMaterial({ color: 0xf2555a, transparent: true, opacity: 0.8 }));
  gHabit.add(etaLine);
}

let liveDot = null, etaLine = null;

function updateHabitLive() {
  if (!S.pca || !S.fp || !liveDot) return;
  const p = project(S.pca, S.fp).map(v => v * habitScale);
  liveDot.position.set(p[0], p[1], p[2]);

  // ลากเส้นไปยังโซนพักที่ใกล้ที่สุด (ในปริภูมิที่ฉายแล้ว)
  let best = null, bd = Infinity;
  S.clusters.forEach(c => {
    const q = project(S.pca, c.c).map(v => v * habitScale);
    const d = Math.hypot(q[0] - p[0], q[1] - p[1], q[2] - p[2]);
    if (d < bd) { bd = d; best = q; }
  });
  if (best) {
    etaLine.geometry.setFromPoints([
      new THREE.Vector3(p[0], p[1], p[2]),
      new THREE.Vector3(best[0], best[1], best[2])]);
    etaLine.visible = true;
  } else {
    etaLine.visible = false;
  }
}

// ═══════════ 5. มุมมองที่ 3 — สเปกตรัมตามเวลา ═══════════
let specLines = [];

function buildSpec() {
  gSpec.clear();
  specLines = [];
  const n = S.meta.nsub || 8;

  const W = 5.4, D = 2.6;
  const plane = new THREE.Mesh(
    new THREE.PlaneGeometry(W, D),
    new THREE.MeshBasicMaterial({ color: 0x101a22, transparent: true, opacity: 0.55 }));
  plane.rotation.x = -Math.PI / 2;
  gSpec.add(plane);

  gSpec.add(new THREE.LineSegments(
    new THREE.EdgesGeometry(new THREE.PlaneGeometry(W, D)),
    new THREE.LineBasicMaterial({ color: 0x2c3f4e })).rotateX(-Math.PI / 2));

  for (let k = 0; k < n; k++) {
    const pos = new Float32Array(SPEC_HIST * 3);
    const col = new Float32Array(SPEC_HIST * 3);
    const geo = new THREE.BufferGeometry();
    geo.setAttribute('position', new THREE.BufferAttribute(pos, 3));
    geo.setAttribute('color', new THREE.BufferAttribute(col, 3));
    const line = new THREE.Line(geo, new THREE.LineBasicMaterial({ vertexColors: true }));
    gSpec.add(line);
    specLines.push(line);

    const z = (k / Math.max(1, n - 1) - 0.5) * D;
    gSpec.add(makeLabel(`sc${k}`, new THREE.Vector3(-W / 2 - 0.30, 0.02, z), 0x62748a, 420));
  }
  gSpec.add(makeLabel('เก่า', new THREE.Vector3(-W / 2, 0.02, D / 2 + 0.3), 0x4b5b6b, 420));
  gSpec.add(makeLabel('ใหม่', new THREE.Vector3(W / 2, 0.02, D / 2 + 0.3), 0x4b5b6b, 420));
}

function updateSpec() {
  const n = S.meta.nsub || 8;
  if (specLines.length !== n) buildSpec();
  if (!S.mu || !S.specHist.length) return;

  const W = 5.4, D = 2.6, GAIN = 2.2;

  for (let k = 0; k < n; k++) {
    const geo = specLines[k].geometry;
    const pos = geo.attributes.position.array;
    const col = geo.attributes.color.array;
    const z = (k / Math.max(1, n - 1) - 0.5) * D;

    for (let i = 0; i < SPEC_HIST; i++) {
      const idx = S.specHist.length - SPEC_HIST + i;
      const amp = idx >= 0 ? S.specHist[idx][k] : S.mu[k];
      const rel = S.mu[k] > 1e-6 ? (amp - S.mu[k]) / S.mu[k] : 0;

      pos[i * 3]     = (i / (SPEC_HIST - 1) - 0.5) * W;
      pos[i * 3 + 1] = rel * GAIN;
      pos[i * 3 + 2] = z;

      const a = Math.min(1, Math.abs(rel) * 6);
      col[i * 3]     = 0.25 + 0.75 * a;                 // แดงขึ้นเมื่อเบี่ยงเบนมาก
      col[i * 3 + 1] = 0.82 - 0.45 * a;
      col[i * 3 + 2] = 0.79 - 0.35 * a;
    }
    geo.attributes.position.needsUpdate = true;
    geo.attributes.color.needsUpdate = true;
    geo.computeBoundingSphere();
  }
}

// ═══════════════════════ 6. แผงตัวเลขด้านขวา ═══════════════════════
function fmtClock(sec) {
  const m = Math.floor(sec / 60), s = Math.floor(sec % 60);
  return `${m}:${String(s).padStart(2, '0')}`;
}

function drawPanel() {
  const f = S.frame;

  if (f) {
    const nm = STATE[f.state] || '?';
    document.getElementById('stateName').textContent = `${STATE_TH[f.state] || '?'} · ${nm}`;
    document.getElementById('healthName').textContent = HEALTH_TH[f.health] || '?';
    const box = document.getElementById('stateBox');
    box.style.borderLeftColor = '#' + (STATE_COL[f.state] || 0x3fd0c9).toString(16).padStart(6, '0');

    document.getElementById('vE').textContent = f.e.toFixed(2) + ' σ';
    const pct = Math.min(100, f.e / (S.meta.thTrigger * 1.6) * 100);
    const bar = document.getElementById('eBar');
    bar.style.width = pct + '%';
    bar.style.background = f.e > S.meta.thTrigger ? '#f0b429'
                         : f.e < S.meta.thStill ? '#3fd0c9' : '#5aa9f2';

    // นาฬิกาความเสี่ยง
    const cs = document.getElementById('clockSect');
    if (f.immSec > 0) {
      cs.style.display = '';
      document.getElementById('clock').textContent = fmtClock(f.immSec);
      document.getElementById('ladder').innerHTML = LADDER.map(r => {
        const on = (f.stage & r.bit) !== 0;
        return `<div class="rung ${on ? 'on' : ''}"><i></i>` +
               `<span>${fmtClock(r.t)} — ${r.th}</span></div>`;
      }).join('');
    } else {
      cs.style.display = 'none';
    }
  }

  const st = S.stats;
  if (st) {
    const rate = document.getElementById('vRate');
    rate.textContent = st.rate.toFixed(1) + ' Hz';
    rate.className = 'v mono ' + (st.rate < 40 ? 'bad' : st.rate < 70 ? 'warn' : 'ok');
    document.getElementById('vJit').textContent = st.jitter.toFixed(2) + ' ms';
    document.getElementById('vGap').textContent = st.gap + ' ms';
    const rs = document.getElementById('vRssi');
    rs.textContent = st.rssi + ' dBm';
    rs.className = 'v mono ' + (st.rssi < -70 ? 'warn' : 'ok');
    document.getElementById('vPkts').textContent = st.pkts.toLocaleString();
  }

  const ev = S.event;
  if (ev) {
    document.getElementById('vP').textContent = ev.P.toFixed(1) + ' σ';
    document.getElementById('vTau').textContent = ev.tau.toFixed(2) + ' วิ';
    document.getElementById('vKurt').textContent = ev.kurt.toFixed(2);
    document.getElementById('vStill').textContent = ev.still.toFixed(2);
    document.getElementById('vEta').textContent = ev.eta < 0 ? 'ยังไม่มีที่อ้างอิง' : ev.eta.toFixed(3);
    const sc = document.getElementById('vScore');
    sc.textContent = ev.score.toFixed(2) + (ev.suspect ? '  ⚠' : '');
    sc.className = 'v mono ' + (ev.suspect ? 'bad' : 'ok');
  }
}

function drawLog() {
  const el = document.getElementById('log');
  if (!S.alerts.length) { el.innerHTML = '<div class="empty">ยังไม่มี</div>'; return; }
  el.innerHTML = S.alerts.map(a =>
    `<div><span class="tm mono">${fmtClock(a.ms / 1000)}</span>` +
    `<span class="lv-${a.name.split(' ')[0]}">${a.name}</span></div>`).join('');
}

// ═══════════════════ 7. แถบ envelope ด้านล่าง ═══════════════════
const envCv = document.getElementById('env');
const ectx = envCv.getContext('2d');

function drawEnv() {
  const dpr = Math.min(devicePixelRatio, 2);
  const w = envCv.clientWidth, h = envCv.clientHeight;
  if (envCv.width !== w * dpr || envCv.height !== h * dpr) {
    envCv.width = w * dpr; envCv.height = h * dpr;
  }
  ectx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ectx.clearRect(0, 0, w, h);

  const pad = { l: 34, r: 10, t: 20, b: 16 };
  const iw = w - pad.l - pad.r, ih = h - pad.t - pad.b;
  const yMax = Math.max(S.meta.thTrigger * 1.7, 10);
  const yOf = v => pad.t + ih - Math.min(v, yMax) / yMax * ih;

  // เส้นเกณฑ์
  [[S.meta.thTrigger, '#f0b429', 'กระตุ้น'], [S.meta.thStill, '#3fd0c9', 'นิ่ง']]
    .forEach(([v, c, nm]) => {
      const y = yOf(v);
      ectx.strokeStyle = c; ectx.globalAlpha = 0.4;
      ectx.setLineDash([4, 4]); ectx.beginPath();
      ectx.moveTo(pad.l, y); ectx.lineTo(w - pad.r, y); ectx.stroke();
      ectx.setLineDash([]); ectx.globalAlpha = 1;
      ectx.fillStyle = c; ectx.font = '10px Consolas, monospace';
      ectx.fillText(nm, 3, y + 3);
    });

  if (S.envHist.length < 2) return;
  const t1 = S.envHist[S.envHist.length - 1].ms;
  const t0 = t1 - ENV_SECONDS * 1000;
  const xOf = ms => pad.l + (ms - t0) / (t1 - t0 || 1) * iw;

  // แถบสีบอกสถานะ
  let runStart = 0;
  for (let i = 1; i <= S.envHist.length; i++) {
    const changed = i === S.envHist.length || S.envHist[i].state !== S.envHist[runStart].state;
    if (!changed) continue;
    const stt = S.envHist[runStart].state;
    if (stt !== 1 && stt !== 0) {
      ectx.fillStyle = '#' + (STATE_COL[stt] || 0x3fd0c9).toString(16).padStart(6, '0');
      ectx.globalAlpha = 0.13;
      const x0 = xOf(S.envHist[runStart].ms);
      const x1 = xOf(S.envHist[Math.min(i, S.envHist.length - 1)].ms);
      ectx.fillRect(x0, pad.t, Math.max(1, x1 - x0), ih);
      ectx.globalAlpha = 1;
    }
    runStart = i;
  }

  // เส้น envelope
  ectx.beginPath();
  S.envHist.forEach((p, i) => {
    const x = xOf(p.ms), y = yOf(p.e);
    i ? ectx.lineTo(x, y) : ectx.moveTo(x, y);
  });
  ectx.strokeStyle = '#8fd6ff';
  ectx.lineWidth = 1.4;
  ectx.stroke();

  drawRawTrace(pad, iw, ih, xOf, yOf, yMax, w);

  // แกน y
  ectx.fillStyle = '#4b5b6b';
  ectx.font = '10px Consolas, monospace';
  ectx.fillText(yMax.toFixed(0) + 'σ', 3, pad.t + 8);
  ectx.fillText('0', 3, pad.t + ih);
}

// พื้นของดัชนีดิบ = เปอร์เซ็นไทล์ที่ 10 ของหน้าต่างที่เห็นอยู่
//
// ทำไมต้องเป็นเปอร์เซ็นไทล์ ไม่ใช่ค่าเฉลี่ยเคลื่อนที่แบบที่เฟิร์มแวร์ใช้
// คนที่เดินอยู่ยก **ส่วนบน** ของการแจกแจงขึ้น แต่ยกส่วนล่างไม่ได้
// เพราะระหว่างก้าวยังมีจังหวะที่นิ่ง  ตัวหารแบบนี้จึงถูกไล่ตามไม่ได้
// ต่างจาก EMA ที่ค่อย ๆ ถูกดันขึ้นจนกลืนสัญญาณไปทั้งหมด
function rawFloor(list) {
  const v = [];
  for (let i = 0; i < list.length; i++) v.push(list[i].r);
  v.sort((a, b) => a - b);
  return v[Math.floor(v.length * 0.10)] || 1e-9;
}

// เส้นที่สอง: ดัชนีดิบหารด้วยพื้นเปอร์เซ็นไทล์ อยู่บนแกนเดียวกับ e
// จึงเทียบกับเส้นเกณฑ์ "กระตุ้น" ได้ตรง ๆ
//   ม่วงพุ่ง แต่ฟ้านิ่ง  → ตัวหารของเฟิร์มแวร์กลืนสัญญาณ (ปัญหาอยู่ในโค้ด)
//   ม่วงก็นิ่งด้วย        → ร่างกายไม่ได้รบกวนลิงก์ (ปัญหาอยู่ที่การวางบอร์ด)
function drawRawTrace(pad, iw, ih, xOf, yOf, yMax, w) {
  const H = S.rawHist;
  if (!H || H.length < 20) return;
  const fl = rawFloor(H);

  ectx.beginPath();
  for (let i = 0; i < H.length; i++) {
    const x = xOf(H[i].ms), y = yOf(H[i].r / fl);
    i ? ectx.lineTo(x, y) : ectx.moveTo(x, y);
  }
  ectx.strokeStyle = '#c08cff';
  ectx.lineWidth = 1.2;
  ectx.globalAlpha = 0.9;
  ectx.stroke();
  ectx.globalAlpha = 1;

  // อ่านค่าเป็นตัวเลข — ยอดสูงสุดในหน้าต่างสำคัญกว่าค่าปัจจุบัน
  // เพราะการล้มกินเวลาไม่ถึงวินาที คนอ่านจอแทบไม่ทันเห็นค่าขณะนั้น
  let pk = 0;
  for (let i = 0; i < H.length; i++) if (H[i].r > pk) pk = H[i].r;
  ectx.font = '10px Consolas, monospace';
  ectx.textAlign = 'right';
  ectx.fillStyle = '#c08cff';
  ectx.fillText('ดิบ ยอด ' + (pk / fl).toFixed(1) + '×  พื้น ' +
                (fl * 100).toFixed(2) + '%', w - pad.r, pad.t - 7);
  ectx.textAlign = 'left';
  ectx.fillStyle = '#8fd6ff';
  ectx.fillText('e จากบอร์ด', pad.l + 2, pad.t - 7);
}

// ═══════════════════════ 8. วงวาดหลัก ═══════════════════════
function resize() {
  const stage = document.getElementById('stage');
  const w = stage.clientWidth, h = stage.clientHeight;
  renderer.setSize(w, h, false);
  camera.aspect = w / Math.max(1, h);
  camera.updateProjectionMatrix();
}
addEventListener('resize', resize);

let lastPCA = 0, lastHabitBuild = 0;

function tick(now) {
  requestAnimationFrame(tick);

  // เรืองแสงของโซน Fresnel ตามค่า e ที่วัดได้จริง
  if (S.frame && fresnelShells.length) {
    const k = Math.min(1, S.frame.e / (S.meta.thTrigger * 1.3));
    const col = new THREE.Color(STATE_COL[S.frame.state] || 0x3fd0c9);
    fresnelShells.forEach((m, i) => {
      m.material.opacity = (0.055 + 0.30 * k) / (i + 1);
      m.material.color.copy(col);
    });
    if (linkLine) linkLine.material.opacity = 0.35 + 0.6 * k;
  }

  if (S.mode === 'habit') {
    if (now - lastPCA > 3000 && S.fpHist.length > 20) { lastPCA = now; rebuildPCA(); }
    if (S.pca && now - lastHabitBuild > 3000) { lastHabitBuild = now; buildHabit(); }
    updateHabitLive();
  }
  if (S.mode === 'spec') updateSpec();

  drawPanel();
  drawEnv();
  renderer.render(scene, camera);
}

// ═══════════════════════ เริ่มทำงาน ═══════════════════════
loadRoom();
S.mode = 'room';
buildRoom();
buildSpec();
buildHabit();
setMode('room');
resize();
applyCam();
connect();
requestAnimationFrame(tick);

/* ═══════════════════════════════════════════════════════════════════════
   โหมดสำรวจห้อง — "แบบจำลองห้อง" เท่าที่ลิงก์เดียวให้ได้จริง

   ⚠ สิ่งที่หน้าจอนี้ **ไม่ได้** ทำ: มันไม่ได้หาว่าคนอยู่ตรงไหน
     ลิงก์เดียวไม่มีข้อมูลเชิงมุมและไม่มีจุดอ้างอิงหลายจุด จึงคำนวณพิกัดไม่ได้
     ในทางหลักการ ไม่ใช่เพราะโค้ดยังไม่ดีพอ

   สิ่งที่มันทำ: คุณบอกเองว่ายืนอยู่ตรงไหน แล้วมันวัดว่า
   **ลายนิ้วมือของช่องสัญญาณตอนคุณยืนตรงนั้น ต่างจากตอนยืนที่จุดอื่นแค่ไหน**
   ตำแหน่งมาจากคุณ · สีมาจากการวัด · ไม่มีอะไรถูกเดาขึ้นมา

   ระยะที่ใช้คือ cosine distance บนลายนิ้วมือที่หักค่าเฉลี่ยออก
   สูตรเดียวกับ dist() ใน habitmap.cpp เป๊ะ ๆ (ดูกับดักข้อ 3 ใน CLAUDE.md
   — ระยะแบบยุคลิดสเกลเป็น 1/√M ยิ่งใช้ subcarrier เยอะยิ่งแยกได้แย่ลง)
   ═══════════════════════════════════════════════════════════════════════ */

// ⚠ ต้องเป็น var ไม่ใช่ const/let
// buildRoom() อยู่ก่อนหน้าไฟล์นี้และอ้างถึง SV ตอนถูกเรียกครั้งแรกที่บรรทัด ~902
// ถ้าประกาศด้วย const ตัวแปรจะอยู่ใน temporal dead zone ซึ่งทำให้แม้แต่
// typeof SV ก็โยน ReferenceError — การ์ด typeof จึงกันไม่ได้ และสคริปต์ตายทั้งไฟล์
// var ถูก hoist เป็น undefined การ์ดจึงทำงานตามที่ตั้งใจ
var SV = { pts: [], placing: false, cap: null, actx: null };

function svLoad() {
  try {
    const v = JSON.parse(localStorage.getItem('roomview.survey') || '[]');
    if (Array.isArray(v)) SV.pts = v;
  } catch (e) { /* ไม่มีก็ไม่เป็นไร */ }
}
function svSave() {
  try { localStorage.setItem('roomview.survey', JSON.stringify(SV.pts)); }
  catch (e) { /* โหมดส่วนตัวเขียนไม่ได้ */ }
}

/* cosine distance บนแพตเทิร์นที่หักค่าเฉลี่ยออก — ตรงกับ habitmap.cpp:25 */
function svDist(a, b) {
  const n = Math.min(a.length, b.length);
  let ma = 0, mb = 0;
  for (let k = 0; k < n; k++) { ma += a[k]; mb += b[k]; }
  ma /= n; mb /= n;
  let dot = 0, na = 0, nb = 0;
  for (let k = 0; k < n; k++) {
    const u = a[k] - ma, v = b[k] - mb;
    dot += u * v; na += u * u; nb += v * v;
  }
  if (na < 1e-12 || nb < 1e-12) return 1;
  let c = dot / Math.sqrt(na * nb);
  c = Math.max(-1, Math.min(1, c));
  return 1 - c;
}

/* ระยะไปยังจุดที่ "ใกล้ที่สุด" — ถ้าค่านี้เล็ก แปลว่าบอร์ดแยกจุดนี้กับจุดนั้นไม่ออก */
function svMinDist(i) {
  let best = Infinity, who = -1;
  for (let j = 0; j < SV.pts.length; j++) {
    if (j === i) continue;
    const d = svDist(SV.pts[i].fp, SV.pts[j].fp);
    if (d < best) { best = d; who = j; }
  }
  return { d: best, j: who };
}

const svStat = () => document.getElementById('svStat');

/* จับลายนิ้วมือ 3 วินาที แล้วเก็บพร้อมตำแหน่งที่ผู้ใช้ระบุ
   เฉลี่ยหลายวินาทีเพราะค่าทันทีหนึ่งเฟรมมีนอยส์มากเกินกว่าจะเทียบกันได้

   ⚠ การสะสมต้องขับด้วย "ข้อมูลที่ไหลเข้ามา" ไม่ใช่ setInterval
      เบราว์เซอร์หรี่ตัวจับเวลาลงเหลือ ~1 ครั้งต่อวินาทีเมื่อแท็บไม่ได้อยู่หน้าสุด
      ซึ่งเกิดขึ้นแน่นอนตอนผู้ใช้เดินไปยืนอีกมุมห้องแล้วสลับไปทำอย่างอื่น
      ถ้านับตามตัวจับเวลา จะได้ตัวอย่างไม่กี่ตัวแล้วสรุปผิด */
/* เสียงบอกจังหวะ — จำเป็น ไม่ใช่ของประดับ
   โน้ตบุ๊กผูกกับบอร์ดด้วยสาย USB ผู้ใช้จึงอยู่คนละมุมห้องกับหน้าจอตอนจับ
   ถ้าไม่มีเสียง จะไม่มีทางรู้ว่าตอนนี้กำลังจับอยู่หรือจับเสร็จแล้ว
   AudioContext สร้างตอนกดปุ่มได้ เพราะการกดปุ่มคือ user gesture ที่เบราว์เซอร์ต้องการ */
function svBeep(times) {
  try {
    SV.actx = SV.actx || new (window.AudioContext || window.webkitAudioContext)();
    if (SV.actx.state === 'suspended') SV.actx.resume();
    for (let i = 0; i < times; i++) {
      const t = SV.actx.currentTime + i * 0.18;
      const o = SV.actx.createOscillator(), g = SV.actx.createGain();
      o.type = 'sine'; o.frequency.value = 880;
      g.gain.setValueAtTime(0.0001, t);
      g.gain.exponentialRampToValueAtTime(0.25, t + 0.01);
      g.gain.exponentialRampToValueAtTime(0.0001, t + 0.12);
      o.connect(g); g.connect(SV.actx.destination);
      o.start(t); o.stop(t + 0.14);
    }
  } catch (e) { /* ไม่มีเสียงก็ยังใช้งานได้ แค่ต้องมองจอ */ }
}

function svGrab() {
  if (SV.cap) return;
  if (!S.fp) { svStat().textContent = 'ยังไม่มีข้อมูลจากบอร์ด — รอให้เส้นสเปกตรัมไหลก่อน'; return; }

  const p = String(document.getElementById('svPos').value).split(',').map(v => parseFloat(v.trim()));
  if (p.length !== 2 || !p.every(isFinite)) {
    svStat().textContent = 'ตำแหน่งต้องเป็น x,y เช่น 2.5, 2.0'; return;
  }
  const name = document.getElementById('svName').value.trim() || ('จุดที่ ' + (SV.pts.length + 1));
  const delay = Math.max(0, +document.getElementById('svDelay').value || 0) * 1000;
  const hold  = Math.max(2, +document.getElementById('svHold').value || 3) * 1000;
  const n = S.fp.length;

  SV.cap = { acc: new Float64Array(n), n, frames: 0, started: delay === 0,
             startAt: Date.now() + delay, until: Date.now() + delay + hold,
             name, x: p[0], y: p[1] };
  svBeep(1);   // ปลุก AudioContext ตั้งแต่ตอนกด จะได้ไม่ติดตอนจะบี๊บจริง
  svStat().textContent = delay > 0
    ? 'เดินไปยืนที่จุดนั้น — จะเริ่มจับใน ' + (delay / 1000).toFixed(0) + ' วินาที'
    : 'กำลังจับ…';

  // กันกรณีข้อมูลหยุดไหลกลางคัน — ไม่งั้นจะค้างอยู่ในโหมดจับตลอดไป
  setTimeout(() => {
    if (SV.cap && Date.now() >= SV.cap.until) svFinish();
  }, delay + hold + 2500);
}

/* เรียกจาก onRaw ทุกครั้งที่มีเฟรมใหม่เข้ามา
   จังหวะทั้งหมดตัดสินจาก Date.now() ไม่ใช่จากจำนวนครั้งที่ถูกเรียก
   เพราะอัตราเฟรมเปลี่ยนได้ และเบราว์เซอร์หรี่ตัวจับเวลาเมื่อแท็บไม่ได้อยู่หน้าสุด */
function svFeed() {
  const c = SV.cap;
  if (!c || !S.fp || S.fp.length !== c.n) return;
  const now = Date.now();

  if (now < c.startAt) {
    svStat().textContent = 'เดินไปยืนที่จุดนั้น — เริ่มจับใน ' +
                           ((c.startAt - now) / 1000).toFixed(1) + ' วินาที';
    return;                       // ยังไม่สะสม เพราะยังเดินอยู่
  }
  if (!c.started) { c.started = true; svBeep(1); }

  for (let k = 0; k < c.n; k++) c.acc[k] += S.fp[k];
  c.frames++;

  const left = (c.until - now) / 1000;
  if (left > 0) {
    svStat().textContent = 'กำลังจับ… อยู่นิ่ง ๆ อีก ' + left.toFixed(1) + ' วินาที';
  } else {
    svFinish();
  }
}

function svFinish() {
  const c = SV.cap;
  SV.cap = null;
  if (!c) return;
  if (c.frames < 5) {
    svStat().textContent = 'ข้อมูลเข้ามาน้อยเกินไป (' + c.frames + ' เฟรม) ลองใหม่';
    return;
  }
  svBeep(2);                                   // จับเสร็จแล้ว เดินกลับมาดูจอได้
  const fp = Array.from(c.acc, v => v / c.frames);
  SV.pts.push({ name: c.name, x: c.x, y: c.y, fp, frames: c.frames, t: Date.now() });
  svSave();
  svRender();
  buildRoom();
  const m = svMinDist(SV.pts.length - 1);
  svStat().textContent = SV.pts.length < 2
    ? 'เก็บแล้ว (' + c.frames + ' เฟรม) — ไปจุดถัดไปเพื่อเทียบกัน'
    : 'เก็บแล้ว · ต่างจาก "' + SV.pts[m.j].name + '" = ' + m.d.toFixed(3);
  document.getElementById('svName').value = 'จุดที่ ' + (SV.pts.length + 1);
}

function svRender() {
  const box = document.getElementById('svList');
  if (!SV.pts.length) { box.innerHTML = '<div class="empty">ยังไม่มีจุด</div>'; return; }
  box.innerHTML = SV.pts.map((p, i) => {
    if (SV.pts.length < 2) {
      return '<div class="svrow"><b>' + p.name + '</b><span>' +
             p.x.toFixed(1) + ', ' + p.y.toFixed(1) + ' ม.</span></div>';
    }
    const m = svMinDist(i);
    const cls = m.d >= SV_SEPARABLE ? 'svok' : 'svbad';
    return '<div class="svrow"><b>' + p.name + '</b><span class="' + cls + '">' +
           m.d.toFixed(3) + ' ← ' + SV.pts[m.j].name + '</span></div>';
  }).join('');
}

/* เกณฑ์ "แยกออก" ใช้ค่าเดียวกับรัศมีการจัดกลุ่มของแผนที่พฤติกรรม
   ไม่ใช่ตัวเลขที่ตั้งขึ้นใหม่ลอย ๆ — ถ้าสองจุดใกล้กว่านี้ ระบบจะยุบเป็นโซนเดียวกัน */
var SV_SEPARABLE = 0.08;   // เหตุผลเดียวกับ SV ข้างบน — buildRoom() อ่านค่านี้ก่อนถูกนิยาม


/* ─── ต่อสายปุ่มของโหมดสำรวจ ─── */
svLoad();
svRender();
// buildRoom() ถูกเรียกไปแล้วก่อนที่ SV จะถูกนิยาม จุดที่โหลดจากครั้งก่อนจึงยังไม่ถูกวาด
buildRoom();
document.getElementById('svGrab').onclick = svGrab;
document.getElementById('svClear').onclick = () => {
  if (!confirm('ลบจุดสำรวจทั้งหมด?')) return;
  SV.pts = []; svSave(); svRender(); buildRoom();
  svStat().textContent = '';
};

/* คลิกบนพื้นห้องเพื่อกรอกตำแหน่งให้เอง — เร็วกว่าพิมพ์ตัวเลขเองตอนเดินสำรวจ
   ต้องแยก "คลิก" ออกจาก "ลากเพื่อหมุน" ไม่งั้นการหมุนกล้องจะวางจุดมั่วไปหมด */
(function svPicker() {
  const btn = document.getElementById('svPlace');
  const cv = document.getElementById('cv');
  let downAt = null;

  btn.onclick = () => {
    SV.placing = !SV.placing;
    btn.classList.toggle('on', SV.placing);
    svStat().textContent = SV.placing ? 'คลิกบนพื้นห้องในภาพ 3 มิติ' : '';
  };

  cv.addEventListener('pointerdown', (e) => { downAt = [e.clientX, e.clientY]; });
  cv.addEventListener('pointerup', (e) => {
    if (!SV.placing || !downAt) return;
    const moved = Math.hypot(e.clientX - downAt[0], e.clientY - downAt[1]);
    downAt = null;
    if (moved > 5) return;                  // นั่นคือการลากหมุนกล้อง ไม่ใช่การคลิก

    const r = cv.getBoundingClientRect();
    const ndc = new THREE.Vector2(
      ((e.clientX - r.left) / r.width) * 2 - 1,
      -((e.clientY - r.top) / r.height) * 2 + 1);
    const ray = new THREE.Raycaster();
    ray.setFromCamera(ndc, camera);
    const hit = new THREE.Vector3();
    if (!ray.ray.intersectPlane(new THREE.Plane(new THREE.Vector3(0, 1, 0), 0), hit)) return;

    const W = +document.getElementById('rw').value || 5;
    const D = +document.getElementById('rd').value || 4;
    const x = hit.x + W / 2, y = hit.z + D / 2;
    if (x < -0.5 || y < -0.5 || x > W + 0.5 || y > D + 0.5) {
      svStat().textContent = 'จุดนั้นอยู่นอกห้อง'; return;
    }
    document.getElementById('svPos').value = x.toFixed(2) + ', ' + y.toFixed(2);
    SV.placing = false;
    btn.classList.remove('on');
    svStat().textContent = 'วางที่ ' + x.toFixed(2) + ', ' + y.toFixed(2) +
                           ' ม. — ไปยืนตรงนั้นแล้วกดปุ่ม ②';
  });
})();
