// ════════════════════════════════════════════════════════════════════════════
//  world.h — โลกจำลองของซิมูเลเตอร์ + ฮาร์ดแวร์ปลอม + เฟิร์มแวร์จริง
//
//  แยกออกมาจาก sim_main.cpp เพื่อให้ชุดทดสอบ (sim_main.cpp)
//  กับตัวสตรีมข้อมูลสำหรับ RoomView (sim_stream.cpp)
//  ใช้โลกจำลองชุดเดียวกัน ไม่ต้องดูแลสองที่
// ════════════════════════════════════════════════════════════════════════════
#pragma once
#include "Arduino.h"
#include "WiFi.h"

// ───────────────────────── สถานะโลกจำลอง ─────────────────────────
uint32_t   g_ms       = 0;
bool       g_quiet    = false;
FakeSerial Serial;
int        g_wifiStatus = WL_CONNECTED;
int        g_httpPosts  = 0;
char       g_lastBody[1024] = {0};
int        g_restarts   = 0;
EspClass   ESP;
void EspClass::restart() { g_restarts++; }

WiFiClass WiFi;
#include "HTTPClient.h"

// ───────────── โค้ดอัลกอริทึมจริง ไม่ได้แก้อะไรเลย ─────────────
#include "motion.cpp"
#include "habitmap.cpp"
#include "challenge.cpp"
#include "telemetry.cpp"
#include "recorder.cpp"   // บอร์ดจำลองไม่มี PSRAM จึงเป็นค่าว่างทั้งไฟล์

// ═══════════════════ แบบจำลองสภาพแวดล้อมและคน ═══════════════════
enum Zone { Z_BED, Z_SOFA, Z_FLOOR, Z_KITCHEN };

// รูปแบบความแรงพื้นฐานต่อ subcarrier ของแต่ละตำแหน่ง
// ความต่างนี้คือสิ่งที่แผนที่พฤติกรรมใช้แยก "จบตรงไหน"
// สร้างรูปแบบของแต่ละตำแหน่งแบบสุ่มที่กำหนดผลได้ (deterministic)
// เพื่อให้ใช้ได้กับ N_SUBC ทุกค่า และให้แต่ละตำแหน่งแทบไม่สัมพันธ์กัน
// ซึ่งตรงกับ multipath จริง — ร่างกายที่อยู่คนละที่ทำให้เส้นทางสะท้อนเปลี่ยนคนละแบบ
static float ZONE_BASE[4][N_SUBC];
static void buildZones() {
  for (int z = 0; z < 4; ++z)
    for (int k = 0; k < N_SUBC; ++k) {
      const float ph = 1.7f * z + 0.9f * k + 2.3f * z * k;
      ZONE_BASE[z][k] = 40.0f + 4.0f * sinf(ph) + 2.5f * sinf(2.7f * ph + 1.1f);
    }
}

// A_WAVE ใช้ความแรง 9.0 เท่ากับแบบจำลองการโบกมือตอบคำถามที่มีอยู่เดิม
// ไม่ได้ตั้งค่าใหม่เพื่อให้ผ่านการทดสอบ
enum Act { A_QUIET, A_WALK, A_FALL, A_LIE, A_FAN, A_WAVE };

struct Segment {
  float durS;
  Act   act;
  Zone  zone;
};

static std::vector<Segment> g_script;
static size_t   g_segIdx   = 0;
static uint32_t g_segStart = 0;

// วงจรถาม–ตอบแบบปิด: คนจำลองตอบตามจำนวนที่อุปกรณ์ขอจริง
static bool     g_canRespond   = false;   // คนตอบได้หรือไม่ (สถานการณ์กำหนด)
static int      g_askedWaves   = 0;
static uint32_t g_waveStartMs  = 0;
static uint32_t g_waveEndMs    = 0;
static int      g_wavesGiven   = 0;

static float frand() { return (float)rand() / RAND_MAX - 0.5f; }

// พัดลมที่หมุนทับกิจกรรมอื่น ใช้ทดสอบว่าโหมดเงียบแยก "จังหวะเก่า" ออกได้ไหม
static bool g_fanOn = false;

// ─────────── สร้างค่ามอดูเลชันการเคลื่อนไหว ณ เวลาปัจจุบัน ───────────
static float motionAt(uint32_t t, Zone &zoneOut) {
  // การตอบสนองต่อคำถามมาก่อนเสมอ
  if (g_askedWaves && t >= g_waveStartMs && t < g_waveEndMs) {
    const float tau = (t - g_waveStartMs) / 1000.0f;
    zoneOut = Z_FLOOR;
    return 9.0f * sinf(2.0f * (float)M_PI * 0.9f * tau);
  }
  if (g_askedWaves && t >= g_waveEndMs) { g_wavesGiven += g_askedWaves; g_askedWaves = 0; }

  if (g_segIdx >= g_script.size()) { zoneOut = Z_FLOOR; return 0.6f * frand(); }
  const Segment &s = g_script[g_segIdx];
  const float tau = (t - g_segStart) / 1000.0f;
  if (tau >= s.durS) { g_segIdx++; g_segStart = t; return motionAt(t, zoneOut); }

  zoneOut = s.zone;
  const float carrier = sinf(2.0f * (float)M_PI * 8.0f * tau);
  // พัดลมเดินอยู่ตลอด ไม่ขึ้นกับสคริปต์ จึงบวกทับทุกกรณี
  const float fan = g_fanOn
      ? 7.0f * sinf(2.0f * (float)M_PI * 1.5f * (t / 1000.0f)) : 0.0f;

  switch (s.act) {
    case A_QUIET: return fan;
    case A_WALK:  return fan + 6.0f * carrier;
    // ล้ม: ซองแคบ FWHM ≈ 0.42 วิ ความแรงสูง
    case A_FALL:  return fan + 26.0f * expf(-powf((tau - s.durS * 0.5f) / 0.25f, 2.0f)) * carrier;
    // นอนลง: ซองกว้าง FWHM ≈ 2.3 วิ ความแรงต่ำกว่า
    case A_LIE:   return fan + 11.0f * expf(-powf((tau - s.durS * 0.5f) / 1.40f, 2.0f)) * carrier;
    case A_FAN:   return fan + 7.0f * sinf(2.0f * (float)M_PI * 1.5f * tau);
    case A_WAVE:  return fan + 9.0f * sinf(2.0f * (float)M_PI * 0.9f * tau);
  }
  return 0.0f;
}

// ═══════════════ แทนที่ csi_source ด้วยตัวสร้างสัญญาณ ═══════════════
static CsiStats g_csiStats = {};
static bool     g_csiAlive = true;      // ตั้ง false เพื่อจำลอง CSI หยุดไหล

bool csiBegin() { g_csiStats.rssi = -52; g_csiStats.last_pkt_ms = g_ms; return true; }
void csiResetWindow() { g_csiStats.max_gap_ms = 0; }

// ── การต่อ Wi-Fi กลับ ──
// ในซิม การเชื่อมต่อกลับมาเองเมื่อสถานการณ์ตั้ง g_wifiStatus กลับเป็น WL_CONNECTED
// ตัวนับ reconnect ต้องมีจริง เพราะ heartbeat ส่งค่านี้ออกไปด้วย
static uint32_t g_reconnects = 0;
static bool     g_linkWasDown = false;

bool     csiLinkOk()     { return g_wifiStatus == WL_CONNECTED; }
uint32_t csiReconnects() { return g_reconnects; }
void csiMaintain() {
  if (csiLinkOk()) {
    if (g_linkWasDown) { g_linkWasDown = false; g_reconnects++; }
    return;
  }
  g_linkWasDown = true;
}

const CsiStats& csiStats() {
  g_csiStats.rate_hz   = g_csiAlive ? 98.5f : 0.0f;
  g_csiStats.jitter_ms = 2.3f;
  return g_csiStats;
}

// คืนหนึ่งตัวอย่างต่อการเรียกหนึ่งครั้ง แล้วเดินเวลาจำลองไป 10 มิลลิวินาที
static bool g_gave = false;
bool csiPop(CsiSample &out) {
  if (g_gave) { g_gave = false; return false; }
  if (!g_csiAlive) return false;

  Zone z = Z_FLOOR;
  const float m = motionAt(g_ms, z);
  out.t_ms = g_ms;
  for (int k = 0; k < N_SUBC; ++k) {
    const float g = 0.7f + 0.3f * k;
    float a = ZONE_BASE[z][k] + g * m + 0.6f * frand();
    if (a < 1.0f) a = 1.0f;
    out.mag2[k] = (uint16_t)fminf(a * a, 65535.0f);
  }
  g_csiStats.total_pkts++;
  g_csiStats.last_pkt_ms = g_ms;
  g_ms += 10;                 // 100 Hz
  g_gave = true;
  return true;
}

// ═══════════════════ แทนที่ outputs ด้วยตัวบันทึก ═══════════════════
struct AlertRec { uint32_t t_ms; AlertLevel lvl; uint32_t immS; };
static std::vector<AlertRec> g_alerts;
static std::vector<std::string> g_spoken;

// ── ไฟสถานะ: ในซิมูเลเตอร์แค่จำค่าล่าสุดไว้ให้ตรวจสอบได้ ──
static uint8_t g_ledR = 0, g_ledG = 0, g_ledB = 0;
static int     g_ledFlash = 0;
void ledBegin() {}
void ledShow(uint8_t r, uint8_t g, uint8_t b) { g_ledR = r; g_ledG = g; g_ledB = b; }
void ledTick(SysState, Health) {}
void ledFlashCount(int n) { g_ledFlash = n; }
bool ledBusy() { return false; }
void voiceBegin() {}
void voiceBeep(int) {}
void voiceAskWave(int) {}

bool voiceAvailable() { return HAS_DFPLAYER || HAS_BUZZER; }

void voiceSpeak(uint8_t track) {
#if !HAS_DFPLAYER && !HAS_BUZZER
  (void)track;                 // บอร์ดเปล่าไม่มีทางส่งเสียง — เงียบสนิทเหมือนของจริง
  return;
#else
  static const char *N[7] = { "", "เป็นอะไรไหมคะ", "โบก 2 ครั้ง", "โบก 3 ครั้ง",
                              "โบก 4 ครั้ง", "รับทราบค่ะ", "กำลังแจ้งลูกหลาน" };
  if (track <= 6) g_spoken.push_back(N[track]);

  // ── วงจรปิด: คนจำลองได้ยินคำขอ แล้วตอบตามจำนวนที่ถูกขอ ──
  if (track >= 2 && track <= 4 && g_canRespond) {
    g_askedWaves  = track;
    g_waveStartMs = g_ms + 2400;                       // รอประโยคจบก่อนเริ่มโบก
    g_waveEndMs   = g_waveStartMs + (uint32_t)(track / 0.9f * 1000.0f);
  }
#endif
}

void notifyBegin() {}
const char* alertName(AlertLevel l) {
  switch (l) {
    case AL_HEARTBEAT:   return "heartbeat";
    case AL_SUSPECT:     return "suspect";
    case AL_NO_RESPONSE: return "no_response";
    case AL_FAMILY:      return "notify_family";
    case AL_CARER:       return "notify_carer";
    case AL_URGE_EMS:    return "urge_ems";
    case AL_LONGLIE:     return "long_lie";
    case AL_RESOLVED:    return "resolved";
    case AL_DEGRADED:    return "degraded";
  }
  return "?";
}
bool notifySend(AlertLevel level, uint32_t immMs, const char *extra) {
  (void)extra;
  if (g_wifiStatus != WL_CONNECTED) return false;
  if (level != AL_HEARTBEAT) g_alerts.push_back({ g_ms, level, immMs / 1000 });
  g_httpPosts++;
  return true;
}

// ══════════════ เฟิร์มแวร์จริง ไม่ได้แก้อะไรเลยแม้แต่บรรทัดเดียว ══════════════
#include "FallGuard.ino"

// ═══════════════════════ เครื่องมือรันสถานการณ์ ═══════════════════════
static void resetWorld() {
  g_ms = 1000; g_script.clear(); g_segIdx = 0; g_segStart = 1000;
  g_alerts.clear(); g_spoken.clear();
  g_askedWaves = 0; g_wavesGiven = 0; g_canRespond = false;
  g_wifiStatus = WL_CONNECTED; g_csiAlive = true; g_gave = false; g_fanOn = false;
  g_httpPosts = 0; g_restarts = 0;
  g_reconnects = 0; g_linkWasDown = false;
  g_csiStats = {};
}

static void runFor(float sec) {
  const uint32_t until = g_ms + (uint32_t)(sec * 1000);
  while (g_ms < until) loop();
}

// ให้ระบบสร้างเส้นฐาน แล้วเข้าสู่ NORMAL
static void warmup() {
  g_script.push_back({ 30.0f, A_QUIET, Z_FLOOR });
  runFor(25.0f);
}

// ปลูกโซนพักให้แผนที่พฤติกรรม (ย่นเวลา 14 วันให้เหลือไม่กี่วินาที)
static void seedRestZone(Zone z, uint8_t hour, uint32_t totalSec) {
  g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
  g_script.push_back({ 60.0f, A_QUIET, z });
  signalFingerprintReset();
  const uint32_t until = g_ms + 40000;
  while (g_ms < until) { loop(); signalFingerprintAccum(); }
  float fp[N_SUBC];
  if (signalFingerprintGet(fp))
    for (uint32_t s = 0; s < totalSec; s += 1800)
      habitObserveRest(fp, 1800000, hour);
}

static int g_pass = 0, g_fail = 0;
static void check(const char *name, bool ok, const char *detail) {
  printf("   %s  %-44s %s\n", ok ? "[PASS]" : "[FAIL]", name, detail);
  ok ? g_pass++ : g_fail++;
}
static int countAlerts(AlertLevel l) {
  int n = 0; for (auto &a : g_alerts) if (a.lvl == l) n++; return n;
}
static void dumpAlerts() {
  for (auto &a : g_alerts)
    printf("        %6.1f วิ  %-14s (นิ่งมา %lu วิ)\n",
           (a.t_ms - 1000) / 1000.0f, alertName(a.lvl), (unsigned long)a.immS);
  if (g_alerts.empty()) printf("        (ไม่มีการแจ้งเตือนเลย)\n");
}

