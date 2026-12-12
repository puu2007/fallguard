#include "habitmap.h"
#include <Preferences.h>
#include <math.h>

static RestCluster s_cl[MAX_CLUSTERS];
static float       s_scale     = FP_SCALE_INIT;   // สเกลของลายนิ้วมือ ปรับตัวเอง
static uint32_t    s_uptimeSec = 0;               // สะสมข้ามการรีบูต
static uint32_t    s_bootMs    = 0;
static uint32_t    s_lastSave  = 0;
static Preferences s_nvs;

// ───────────────── ระยะระหว่างลายนิ้วมือสองอัน ─────────────────
// ใช้ระยะโคไซน์บนรูปแบบที่ตัดค่าเฉลี่ยออกแล้ว  d = 1 − cos(u, v)
//
// ทำไมไม่ใช้ระยะยุคลิดตรง ๆ (ซึ่งเป็นสิ่งที่โค้ดรุ่นแรกทำ)
// ─────────────────────────────────────────────────────────────
// ลายนิ้วมือถูกปรับให้ผลรวมเป็น 1 องค์ประกอบแต่ละตัวจึงมีขนาดราว 1/M
// ระยะยุคลิดระหว่างสองรูปแบบจึงแปรผันตาม 1/√M
// ผลคือ "ยิ่งใช้ subcarrier มาก ระยะยิ่งเล็กลง" และเมื่อรัศมีรวมกลุ่มคงที่
// ทุกที่พักในบ้านจะถูกยุบเป็นกลุ่มเดียว — ฟังก์ชันแผนที่พฤติกรรมจึงไม่ทำงานเลย
// (ยืนยันด้วย ablation: ที่ความต่าง 10% N=4 ได้ 0.033 แต่ N=16 ได้ 0.017)
//
// ระยะโคไซน์ไม่มีปัญหานี้ เพราะมีขอบเขต [0, 2] เสมอ ไม่ขึ้นกับจำนวนมิติ
// และเมื่อเพิ่ม subcarrier สัญญาณรบกวนจะเฉลี่ยกันลดลง → แยกได้ดีขึ้นจริง
static inline float dist(const float a[N_SUBC], const float b[N_SUBC]) {
  float ma = 0.0f, mb = 0.0f;
  for (int k = 0; k < N_SUBC; ++k) { ma += a[k]; mb += b[k]; }
  ma /= N_SUBC; mb /= N_SUBC;

  float dot = 0.0f, na = 0.0f, nb = 0.0f;
  for (int k = 0; k < N_SUBC; ++k) {
    const float u = a[k] - ma, v = b[k] - mb;
    dot += u * v; na += u * u; nb += v * v;
  }
  if (na < 1e-12f || nb < 1e-12f) return 1.0f;
  float c = dot / sqrtf(na * nb);
  if (c > 1.0f) c = 1.0f;
  if (c < -1.0f) c = -1.0f;
  return 1.0f - c;
}

// ───────────────────────── หน่วยความจำถาวร ─────────────────────────
static void loadNvs() {
  s_nvs.begin("fallguard", false);
  s_uptimeSec = s_nvs.getUInt("uptime", 0);
  s_scale     = s_nvs.getFloat("scale", FP_SCALE_INIT);
  const size_t want = sizeof(s_cl);
  if (s_nvs.getBytesLength("clusters") == want) {
    s_nvs.getBytes("clusters", s_cl, want);
  } else {
    memset(s_cl, 0, sizeof(s_cl));
  }
}

static void saveNvs() {
  s_nvs.putUInt("uptime", habitUptimeSec());
  s_nvs.putFloat("scale", s_scale);
  s_nvs.putBytes("clusters", s_cl, sizeof(s_cl));
}

void habitBegin() {
  s_bootMs = millis();
  loadNvs();
  s_lastSave = millis();
  int used = 0;
  for (int i = 0; i < MAX_CLUSTERS; ++i) if (s_cl[i].used) used++;
  Serial.printf("[habit] loaded — uptime %lus, %d/%d clusters, %d qualified\n",
                (unsigned long)s_uptimeSec, used, MAX_CLUSTERS, habitQualifiedCount());
}

uint32_t habitUptimeSec() { return s_uptimeSec + (millis() - s_bootMs) / 1000; }
bool     habitLearning()  { return habitUptimeSec() < (uint32_t)LEARN_DAYS * 86400UL; }

int habitQualifiedCount() {
  int n = 0;
  for (int i = 0; i < MAX_CLUSTERS; ++i)
    if (s_cl[i].used && s_cl[i].dwellSec >= QUALIFY_DWELL_S) n++;
  return n;
}

// ───────────────── บันทึกการพักหนึ่งครั้ง (leader-follower) ─────────────────
void habitObserveRest(const float fp[N_SUBC], uint32_t dwellMs, uint8_t hour) {
  if (dwellMs < REST_MIN_DWELL_MS) return;
  const uint32_t dwellSec = dwellMs / 1000;

  int   best = -1;
  float bestD = 1e9f;
  for (int i = 0; i < MAX_CLUSTERS; ++i) {
    if (!s_cl[i].used) continue;
    const float d = dist(fp, s_cl[i].c);
    if (d < bestD) { bestD = d; best = i; }
  }

  const float radius = CLUSTER_RADIUS_SIG * s_scale;

  if (best >= 0 && bestD < radius) {
    // ── เข้ากลุ่มเดิม: ขยับ centroid และปรับสเกลจากระยะที่วัดได้ ──
    RestCluster &c = s_cl[best];
    for (int k = 0; k < N_SUBC; ++k) c.c[k] += CLUSTER_ALPHA * (fp[k] - c.c[k]);
    c.dwellSec += dwellSec;
    c.visits++;
    c.lastSeenSec = habitUptimeSec();
    if (hour < 24) c.hourHist[hour]++;
    // สเกลคือความผันผวนปกติของลายนิ้วมือภายในกลุ่มเดียวกัน
    s_scale += 0.05f * (bestD - s_scale);
    // ต้องมีพื้นและเพดาน — ถ้าปล่อยให้ยุบเข้าหาศูนย์ ค่า η จะระเบิด
    // แล้วทุกการพักปกติจะถูกหาว่าแปลกใหม่ กลายเป็นเตือนผิดทั้งวัน
    // (พบจากการทดสอบ: ลายนิ้วมือซ้ำ → scale ยุบเหลือ 0.0005 → η = 645)
    const float lo = FP_SCALE_INIT * 0.25f, hi = FP_SCALE_INIT * 8.0f;
    if (s_scale < lo) s_scale = lo;
    if (s_scale > hi) s_scale = hi;
    return;
  }

  // ── สร้างกลุ่มใหม่ ──
  int slot = -1;
  for (int i = 0; i < MAX_CLUSTERS; ++i) if (!s_cl[i].used) { slot = i; break; }
  if (slot < 0) {
    // เต็มแล้ว — แทนที่กลุ่มที่มีหลักฐานน้อยที่สุด
    // "หลักฐานน้อย" ไม่ได้แปลว่าเวลาสะสมน้อยอย่างเดียว แต่รวมถึง "ไม่ได้ใช้มานานแล้ว" ด้วย
    // บ้านจริงเปลี่ยนไปเรื่อย ๆ ย้ายเก้าอี้ เปลี่ยนกิจวัตร ระบบต้อง "เลิกเชื่อ"
    // โซนเก่าที่ไม่มีใครใช้แล้วได้ ไม่ใช่ยึดถือไว้ตลอดกาลเพราะเคยสะสมเวลาไว้เยอะ
    const uint32_t nowSec = habitUptimeSec();
    float worst = 1e30f;
    for (int i = 0; i < MAX_CLUSTERS; ++i) {
      const uint32_t idleSec = nowSec > s_cl[i].lastSeenSec ? nowSec - s_cl[i].lastSeenSec : 0;
      // ลดค่าหลักฐานลงครึ่งหนึ่งทุก ๆ 7 วันที่ไม่ถูกใช้
      const float w = (float)s_cl[i].dwellSec / (1.0f + (float)idleSec / (7.0f * 86400.0f));
      if (w < worst) { worst = w; slot = i; }
    }
    if (worst >= (float)QUALIFY_DWELL_S) return;   // ทุกกลุ่มยังมีหลักฐานดีอยู่ ไม่ทับ
  }

  RestCluster &c = s_cl[slot];
  memset(&c, 0, sizeof(c));
  for (int k = 0; k < N_SUBC; ++k) c.c[k] = fp[k];
  c.dwellSec    = dwellSec;
  c.visits      = 1;
  c.lastSeenSec = habitUptimeSec();
  if (hour < 24) c.hourHist[hour]++;
  c.used = true;
  Serial.printf("[habit] new rest zone #%d (dwell %lus)\n", slot, (unsigned long)dwellSec);
}

// ───────────── มาตรวัดอ้างอิงของ "ระยะห่างระหว่างที่พักคนละแห่ง" ─────────────
// เดิมใช้ s_scale (ความผันผวนภายในกลุ่มเดียวกัน) เป็นตัวหาร ซึ่งเป็นค่าที่เล็กมาก
// และถูกจำกัดด้วยพื้นที่ตั้งเอาเอง ทำให้ η ที่ได้ไม่มีความหมายเชิงกายภาพ
// และไม่สอดคล้องกับเกณฑ์ η/3 ที่ฟังก์ชันคะแนนใช้
//
// มาตรวัดที่ถูกต้องกว่าคือ "ระยะระหว่างโซนพักสองแห่งที่ต่างกันจริง"
// เช่น เตียง กับ โซฟา  เพราะได้มาจากข้อมูลจริงของบ้านหลังนั้นเอง
// ไม่ต้องตั้งค่าคงที่ใด ๆ และตีความได้ว่า η = 1 คือ "ไกลเท่ากับที่โซฟาไกลจากเตียง"
float habitRefScale() {
  float sum = 0.0f; int n = 0;
  for (int i = 0; i < MAX_CLUSTERS; ++i) {
    if (!s_cl[i].used || s_cl[i].dwellSec < QUALIFY_DWELL_S) continue;
    for (int j = i + 1; j < MAX_CLUSTERS; ++j) {
      if (!s_cl[j].used || s_cl[j].dwellSec < QUALIFY_DWELL_S) continue;
      sum += dist(s_cl[i].c, s_cl[j].c);
      n++;
    }
  }
  return n ? sum / n : -1.0f;             // ต้องมีโซนพักอย่างน้อยสองแห่ง
}

// ───────────────────────── ความแปลกใหม่ η̂ ─────────────────────────
float habitNovelty(const float fp[N_SUBC]) {
  float bestD = 1e9f;
  bool  any   = false;
  for (int i = 0; i < MAX_CLUSTERS; ++i) {
    if (!s_cl[i].used || s_cl[i].dwellSec < QUALIFY_DWELL_S) continue;
    any = true;
    const float d = dist(fp, s_cl[i].c);
    if (d < bestD) bestD = d;
  }
  if (!any) return -1.0f;                 // ยังไม่รู้จักบ้านหลังนี้ดีพอ

  const float ref = habitRefScale();
  if (ref <= 0.0f) return -1.0f;          // รู้จักที่พักแห่งเดียว ยังไม่มีมาตรวัด
                                          // จึงต้องบอกว่า "ไม่รู้" ไม่ใช่เดา
  return bestD / ref;
}

// ─────────────────────────── ยูทิลิตี ───────────────────────────
void habitMaybeSave() {
  if (millis() - s_lastSave < NVS_SAVE_EVERY_MS) return;
  s_lastSave = millis();
  saveNvs();
}

const RestCluster& habitCluster(int i) { return s_cl[i]; }

// ═══════════ ทำไมถึงไม่เรียกกลุ่มพวกนี้ว่า "เตียง" หรือ "โซฟา" อีกต่อไป ═══════════
//
// โค้ดเดิมเดาจากฮิสโทแกรมชั่วโมงว่า กลางคืน = เตียงนอน, เย็น = โซฟา
// การเดานี้ผิดได้ง่ายมากในบ้านจริง — คนดูทีวีจนดึก คนนอนโซฟาประจำ
// คนทำงานกลางคืน ผู้สูงอายุที่เวลานอนไม่คงที่ ล้วนทำให้ป้ายผิดทั้งหมด
//
// และที่สำคัญกว่านั้น: ระบบไม่จำเป็นต้องรู้ว่าเป็นเตียงหรือโซฟาเลย
// สิ่งที่อัลกอริทึมใช้จริงมีแค่ "จุดนี้เป็นที่ที่คนนี้พักประจำหรือไม่"
// การติดป้ายที่ระบบพิสูจน์ไม่ได้ ทำให้คนอ่านเชื่อมากกว่าที่หลักฐานรองรับ
// ซึ่งเป็นหลักการเดียวกับที่ทำให้ RoomView ไม่วาดจุดตำแหน่งคน
//
// สิ่งที่ยังรายงานได้อย่างซื่อสัตย์คือ "รูปแบบเวลาที่สังเกตได้" ซึ่งเป็นข้อมูลดิบ
// ไม่ใช่ข้อสรุป — ผู้ใช้ที่รู้จักบ้านตัวเองจะตีความได้เองว่าโซนไหนคืออะไร
const char* habitGuessLabel(int i) {
  const RestCluster &c = s_cl[i];
  if (!c.used || c.dwellSec < QUALIFY_DWELL_S) return "ยังไม่ผ่านเกณฑ์";

  uint32_t night = 0, evening = 0, day = 0;
  for (int h = 0; h < 24; ++h) {
    if (h >= 22 || h < 6)       night   += c.hourHist[h];
    else if (h >= 18 && h < 22) evening += c.hourHist[h];
    else                        day     += c.hourHist[h];
  }
  const uint32_t tot = night + evening + day;
  if (!tot) return "โซนพัก (ยังไม่มีข้อมูลเวลา)";
  if (night   * 2 > tot) return "โซนพัก (ใช้ช่วงกลางคืนเป็นหลัก)";
  if (evening * 2 > tot) return "โซนพัก (ใช้ช่วงเย็นเป็นหลัก)";
  if (day     * 2 > tot) return "โซนพัก (ใช้ช่วงกลางวันเป็นหลัก)";
  return "โซนพัก (ใช้กระจายทั้งวัน)";
}

void habitDump() {
  Serial.println(F("── แผนที่พฤติกรรม ─────────────────────────────"));
  Serial.printf("uptime %lu ชม.  scale %.4f  %s\n",
                (unsigned long)(habitUptimeSec() / 3600), s_scale,
                habitLearning() ? "[กำลังเรียนรู้]" : "[เรียนรู้ครบแล้ว]");
  for (int i = 0; i < MAX_CLUSTERS; ++i) {
    if (!s_cl[i].used) continue;
    Serial.printf("  #%d  dwell %5lu s  visits %3lu  [",
                  i, (unsigned long)s_cl[i].dwellSec, (unsigned long)s_cl[i].visits);
    for (int k = 0; k < N_SUBC; ++k) Serial.printf("%.3f%s", s_cl[i].c[k], k < N_SUBC - 1 ? " " : "");
    Serial.printf("]  %s\n", habitGuessLabel(i));
  }
  Serial.println(F("───────────────────────────────────────────────"));
}
