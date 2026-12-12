#include "motion.h"
#include <math.h>

// ─────────────────────── สถานะภายในของโมดูล ───────────────────────
static float    s_prevAmp[N_SUBC];
// เดิมมี s_muAmp[] เป็น "เส้นฐานความแรง" ที่ถูกเขียนทุกรอบแต่ไม่เคยถูกอ่าน
// ไม่ใช่การเผื่ออนาคต แต่เป็นเศษเหลือจากรุ่นก่อนที่ envelope ยังคิดจาก a − μ
// ตอนนี้ envelope คิดจากผลต่างลำดับที่หนึ่ง (a[t] − a[t−1]) จึงไม่ต้องใช้ μ เลย
// ลบทิ้งแล้ว — โค้ดที่ไม่มีใครอ่านผลของมันคือคำโกหกที่รอให้คนเชื่อ
static float    s_sigD[N_SUBC];       // เส้นฐานของ |Δa| ใช้ปรับสเกล envelope
static bool     s_init = false;
static bool     s_frozen = false;     // แช่แข็งการปรับเส้นฐาน
static uint32_t s_nUpdates = 0;

static float    s_eSmooth = 0.0f;

// ช่วงสอบเทียบพื้นสัญญาณรบกวน — นับถอยหลังเป็นจำนวนตัวอย่าง
static uint32_t s_calib      = 0;
static bool     s_calibFirst = false;
#define CALIB_ALPHA 0.02f     // ≈ 50 ตัวอย่าง (~0.5 วินาทีที่ 100 Hz)

// วงแหวน envelope
struct EnvPt { uint32_t t_ms; float e; };
static EnvPt s_env[ENV_RING_LEN];
static int   s_envHead = 0;
static int   s_envCount = 0;

// ตัวสะสมลายนิ้วมือ
static double s_fpSum[N_SUBC];
static uint32_t s_fpN = 0;

static inline void envPush(uint32_t t, float e) {
  s_env[s_envHead] = { t, e };
  s_envHead = (s_envHead + 1) % ENV_RING_LEN;
  if (s_envCount < ENV_RING_LEN) s_envCount++;
}

// ดัชนีย้อนหลัง k ก้าวจากตัวล่าสุด (k = 0 คือตัวล่าสุด)
static inline const EnvPt& envAt(int k) {
  int i = s_envHead - 1 - k;
  while (i < 0) i += ENV_RING_LEN;
  return s_env[i];
}

// ───────────────────────────── API ─────────────────────────────
void signalBegin() {
  memset(s_prevAmp, 0, sizeof(s_prevAmp));
  memset(s_fpSum,   0, sizeof(s_fpSum));
  for (int k = 0; k < N_SUBC; ++k) s_sigD[k] = 1.0f;
  s_init = false; s_nUpdates = 0; s_eSmooth = 0.0f;
  s_envHead = 0; s_envCount = 0; s_fpN = 0;
  s_frozen = false;
}

void signalBaselineFreeze(bool frozen) { s_frozen = frozen; }
bool signalBaselineFrozen()            { return s_frozen; }

float signalUpdate(const CsiSample &s) {
  float amp[N_SUBC];
  for (int k = 0; k < N_SUBC; ++k) amp[k] = sqrtf((float)s.mag2[k]);

  if (!s_init) {
    for (int k = 0; k < N_SUBC; ++k) s_prevAmp[k] = amp[k];
    s_init = true;
    envPush(s.t_ms, 0.0f);
    return 0.0f;
  }

  // ── envelope การเคลื่อนไหว: ผลต่างลำดับที่หนึ่ง ปรับสเกลด้วยพื้นสัญญาณรบกวน ──
  float dAbs[N_SUBC];
  float acc = 0.0f;
  for (int k = 0; k < N_SUBC; ++k) {
    dAbs[k] = fabsf(amp[k] - s_prevAmp[k]);
    acc += dAbs[k] / (s_sigD[k] + 1e-3f);
    s_prevAmp[k] = amp[k];
  }
  const float eRaw = acc / N_SUBC;

  s_eSmooth += ENV_SMOOTH_ALPHA * (eRaw - s_eSmooth);
  envPush(s.t_ms, s_eSmooth);
  s_nUpdates++;

  // ── ปรับเส้นฐานเฉพาะตอนที่ห้องนิ่ง และไม่ได้ถูกแช่แข็งไว้ ──
  // เงื่อนไข "ห้องนิ่ง" กันเส้นฐานไล่ตามการเคลื่อนไหวได้ แต่ไม่พอ
  // เพราะคนที่ล้มแล้วนอนนิ่งอยู่กับพื้นก็ทำให้ห้องนิ่งเหมือนกัน
  // ผู้เรียกจึงต้องแช่แข็งไว้ตลอดช่วงที่ยังไม่กลับสู่ภาวะปกติ (ดู signalBaselineFreeze)
  // ── ช่วงสอบเทียบ: วัดพื้นจากของจริงโดยไม่สนใจเงื่อนไขใด ๆ ──
  if (s_calib > 0) {
    for (int k = 0; k < N_SUBC; ++k) {
      const float target = fmaxf(dAbs[k], 0.2f);
      s_sigD[k] = s_calibFirst ? target
                               : s_sigD[k] + CALIB_ALPHA * (target - s_sigD[k]);
    }
    s_calibFirst = false;
    s_calib--;
    return s_eSmooth;
  }

  //
  // ⚠ ตัวประมาณนี้อ้างอิงตัวเอง — e = |Δa| / σ  และ σ ก็ไล่ตาม |Δa| อีกที
  //   ในทางทฤษฎีมันเข้าจุดสมดุลที่ e ≈ 1 ได้ ไม่ว่าห้องจะนิ่งหรือมีคนเดินอยู่
  //   ถ้าเกิดขึ้นจริงจะไม่มีอะไรทะลุเกณฑ์อีกเลย และไม่มีอะไรฟ้องด้วย
  //   มีคำสั่ง 'n' กับ 'b' ไว้ตรวจและวัดพื้นใหม่บนบอร์ดจริง (ดู FallGuard.ino)
  //
  //   เคยลองแก้ด้วยการทำให้ขาขึ้นช้ากว่าขาลง 20 เท่า — ชุดทดสอบตกไป 4 ข้อ
  //   (sim 27/28, s3 6/9) เพราะระบบไวขึ้นจนแจ้งลูกหลานผิด  จึงถอยกลับมาก่อน
  //   **การแก้จุดนี้ต้องรอ log จากบอร์ดจริง** ไม่ใช่รอให้ชุดทดสอบสังเคราะห์ผ่าน
  if (!s_frozen && s_eSmooth < TH_STILL) {
    for (int k = 0; k < N_SUBC; ++k)
      s_sigD[k] += BASELINE_ALPHA * (fmaxf(dAbs[k], 0.2f) - s_sigD[k]);
  }
  return s_eSmooth;
}

float signalEnvelopeNow()   { return s_eSmooth; }

// ── หน้าต่างสำหรับมองเข้าไปดูพื้นสัญญาณรบกวน ──
// ไม่มีสองฟังก์ชันนี้ ก็ไม่มีทางรู้เลยว่า σ ล็อกตัวเองอยู่หรือไม่
// ตัวเลข e ที่เห็นบนหน้าจอเป็น "อัตราส่วน" มันดูปกติได้ทั้งที่ตัวหารผิด
float signalNoiseFloor(float *out, int n) {
  float sum = 0.0f;
  for (int k = 0; k < N_SUBC; ++k) {
    if (out && k < n) out[k] = s_sigD[k];
    sum += s_sigD[k];
  }
  return sum / N_SUBC;
}

// วัดพื้นใหม่ตั้งแต่ต้น ใช้ตอนที่สงสัยว่า σ ถูกวัดไว้ตอนห้องไม่นิ่ง
//
// ⚠ ห้ามตั้ง σ = 1.0 แล้วปล่อยให้เงื่อนไขปกติทำงานต่อ
//   ถ้า |Δa| จริงของบอร์ดสูงกว่า TH_STILL ประตู (s_eSmooth < TH_STILL)
//   จะไม่มีวันเปิด แล้ว σ จะค้างที่ 1.0 ตลอดกาล — ล็อกตัวเองอีกด้านหนึ่ง
//   ช่วงสอบเทียบจึงต้อง **ข้ามเงื่อนไข** และวัดจากของจริงล้วน ๆ
void signalCalibrateNoiseFloor(uint32_t samples) {
  s_calib = samples ? samples : 1;
  s_calibFirst = true;
}
bool signalCalibrating() { return s_calib > 0; }
bool  signalBaselineReady() { return s_nUpdates > 1500; }   // ≈ 15 วินาทีที่ 100 Hz

// ───────────────── คุณลักษณะของเหตุการณ์ (P, τ, κ, S) ─────────────────
//
// การตัดหน้าต่างทำเป็นสองขั้น
//   ขั้น A  หา "ยอดสุดท้ายก่อนที่ทุกอย่างจะนิ่ง" ในช่วง [t_trig − PRE, t_settle]
//   ขั้น B  วางหน้าต่างวิเคราะห์ให้ยึดกับยอดนั้น ไม่ใช่ยึดกับจุดที่ทะลุเกณฑ์
//
// ทำไมถึงต้องเป็นยอด "สุดท้ายก่อนนิ่ง" ไม่ใช่ยอดที่สูงที่สุด
// การเดินอาจให้ยอดสูงกว่าการล้มได้ถ้าคนเดินใกล้เสาอากาศมากกว่า
// แต่สิ่งที่นิยามการล้มคือ "แรงกระแทกครั้งสุดท้ายก่อนที่การเคลื่อนไหวจะหยุดลง"
// เราจึงค้นยอดถอยหลังจากจุดที่เริ่มนิ่ง ไม่ใช่ค้นทั้งหน้าต่างแล้วเอาค่ามากสุด
EventFeatures signalEventFeatures(uint32_t t_trig_ms, uint32_t t_settle_ms) {
  EventFeatures f = {};
  f.valid = false;

  static float    win[ENV_RING_LEN];
  static uint32_t wt[ENV_RING_LEN];

  // ── ขั้น A: หายอดของพัลส์สุดท้ายก่อนจุดที่เริ่มนิ่ง ──
  const uint32_t searchFrom = t_trig_ms - EVT_PRE_MS;
  uint32_t t_peak = t_settle_ms;
  float    pkVal  = -1.0f;
  for (int k = s_envCount - 1; k >= 0; --k) {
    const EnvPt &p = envAt(k);
    if (p.t_ms < searchFrom || p.t_ms > t_settle_ms) continue;
    if (p.e > pkVal) { pkVal = p.e; t_peak = p.t_ms; }
  }
  if (pkVal < 0.0f) return f;                   // ไม่มีข้อมูลในช่วงที่ขอ

  // ── ขั้น B: หน้าต่างวิเคราะห์ยึดกับยอด ──
  const uint32_t t0 = t_peak - EVT_PRE_MS;
  const uint32_t t1 = t_peak + EVT_POST_MS;
  const uint32_t t2 = t1 + EVT_SETTLE_MS;

  int n = 0;
  double settleSum = 0; int settleN = 0;

  for (int k = s_envCount - 1; k >= 0; --k) {   // ไล่จากเก่าไปใหม่
    const EnvPt &p = envAt(k);
    if (p.t_ms >= t0 && p.t_ms <= t1) {
      if (n < ENV_RING_LEN) { win[n] = p.e; wt[n] = p.t_ms; n++; }
    } else if (p.t_ms > t1 && p.t_ms <= t2) {
      settleSum += p.e; settleN++;
    }
  }
  if (n < 20) return f;                         // ตัวอย่างไม่พอ

  // ── P : ยอด ──
  int   iPk = 0;
  float P   = win[0];
  for (int i = 1; i < n; ++i) if (win[i] > P) { P = win[i]; iPk = i; }
  f.P = P;
  f.t_peak_ms = wt[iPk];

  // ── ฐานของหน้าต่าง: ระดับกิจกรรมที่มีอยู่ "ใต้" พัลส์ ──
  // ห้องเงียบให้ฐานใกล้ศูนย์  แต่ถ้ามีการเดินนำหน้า ฐานจะยกสูงตามระดับการเดิน
  // ใช้เปอร์เซ็นไทล์ล่างเพื่อให้ทนต่อค่าผิดปกติ คำนวณด้วยฮิสโทแกรมหยาบ
  // เพื่อไม่ต้องเรียงลำดับข้อมูลทั้งหน้าต่างบนไมโครคอนโทรลเลอร์
  float lo = win[0], hi = win[0];
  for (int i = 1; i < n; ++i) { if (win[i] < lo) lo = win[i]; if (win[i] > hi) hi = win[i]; }
  float floorLvl = lo;
  if (hi > lo) {
    const int NB = 64;
    int hist[NB] = {0};
    const float inv = NB / (hi - lo);
    for (int i = 0; i < n; ++i) {
      int b = (int)((win[i] - lo) * inv);
      if (b < 0) b = 0; if (b >= NB) b = NB - 1;
      hist[b]++;
    }
    const int want = (int)(EVT_FLOOR_PCTL * n);
    int acc = 0, b = 0;
    for (; b < NB; ++b) { acc += hist[b]; if (acc >= want) break; }
    floorLvl = lo + (b + 0.5f) * (hi - lo) / NB;
  }
  f.floor_ = floorLvl;

  // ── τ : ความกว้างที่ครึ่งยอด วัดเทียบกับฐาน (FWHM on a pedestal) ──
  // นี่คือตัวแยกหลักระหว่างการล้ม (สั้น) กับการนอนลง (ยาว)
  //
  // ของเดิมใช้ครึ่งหนึ่งของยอดโดยเทียบกับศูนย์  ซึ่งถูกเฉพาะเมื่อห้องเงียบมาก่อน
  // ถ้ามีการเดินนำหน้าและระดับการเดินสูงกว่าครึ่งยอด ขอบซ้ายจะไหลออกไปจนสุด
  // หน้าต่าง ได้ τ ยาวผิดความจริงและคะแนนติดลบ — คนที่เดินแล้วล้มจะไม่ถูกตรวจพบ
  //
  // การวัดความกว้างพัลส์ที่ตั้งอยู่บนฐาน ต้องวัดที่ครึ่งทางระหว่างฐานกับยอดเสมอ
  const float half = floorLvl + 0.5f * (P - floorLvl);
  int L = iPk, R = iPk;
  while (L > 0     && win[L] > half) L--;
  while (R < n - 1 && win[R] > half) R++;
  f.tau_s = (wt[R] > wt[L]) ? (wt[R] - wt[L]) / 1000.0f : 0.0f;

  // ── κ : ความโด่ง ──
  double m = 0;  for (int i = 0; i < n; ++i) m += win[i];  m /= n;
  double v = 0, q = 0;
  for (int i = 0; i < n; ++i) { const double d = win[i] - m; v += d * d; q += d * d * d * d; }
  v /= n; q /= n;
  f.kurt = (v > 1e-9) ? (float)(q / (v * v)) : 0.0f;

  // ── S : ความนิ่งหลังเหตุการณ์ (สมการข้อ 7) ──
  f.still = settleN ? (float)(settleSum / settleN) : s_eSmooth;

  f.valid = true;
  return f;
}

// ────────────────── สำเนา envelope สำหรับตัวตรวจการตอบสนอง ──────────────────
int signalEnvelopeSince(uint32_t t0_ms, float *dst, int cap, float *dt_ms) {
  int n = 0;
  uint32_t tFirst = 0, tLast = 0;
  for (int k = s_envCount - 1; k >= 0 && n < cap; --k) {
    const EnvPt &p = envAt(k);
    if (p.t_ms >= t0_ms) {
      if (!n) tFirst = p.t_ms;
      tLast = p.t_ms;
      dst[n++] = p.e;
    }
  }
  if (dt_ms) *dt_ms = (n > 1) ? (float)(tLast - tFirst) / (n - 1) : 10.0f;
  return n;
}

// ───────── ลดอัตราสุ่มโดยอ่านจากวงแหวนโดยตรง ไม่ผ่านบัฟเฟอร์ตัวกลาง ─────────
int signalEnvelopeDecimate(uint32_t t0_ms, float *dst, int cap,
                           float targetHz, float *fsOut) {
  if (cap < 1 || targetHz <= 0.0f) return 0;

  // นับจำนวนตัวอย่างในช่วง และหาอัตราสุ่มจริงของ envelope ก่อน
  int nRaw = 0;
  uint32_t tFirst = 0, tLast = 0;
  for (int k = s_envCount - 1; k >= 0; --k) {
    const EnvPt &p = envAt(k);
    if (p.t_ms < t0_ms) continue;
    if (!nRaw) tFirst = p.t_ms;
    tLast = p.t_ms;
    nRaw++;
  }
  if (nRaw < 8) return 0;

  const float dtMs  = (nRaw > 1) ? (float)(tLast - tFirst) / (nRaw - 1) : 10.0f;
  if (dtMs <= 0.0f) return 0;
  const float fsRaw = 1000.0f / dtMs;

  int dec = (int)roundf(fsRaw / targetHz);
  if (dec < 1) dec = 1;

  // ถ้าหน้าต่างยาวเกินกว่า cap จะรับไหว ให้ลดทอนหยาบขึ้นแทนการตัดข้อมูลทิ้ง
  // การตัดทิ้งคือสิ่งที่โค้ดรุ่นก่อนทำ และทำให้หน้าต่างอ้างอิงสั้นกว่าที่ตั้งไว้
  // โดยไม่มีใครรู้  การลดทอนหยาบขึ้นยังคงครอบคลุมทั้งช่วง และ fs ที่รายงานก็ตรงจริง
  if (nRaw / dec > cap) dec = (nRaw + cap - 1) / cap;
  if (dec < 1) dec = 1;

  if (fsOut) *fsOut = fsRaw / dec;

  // เฉลี่ยเป็นบล็อก กันการทับซ้อนของสเปกตรัม
  int nDs = 0, inBlk = 0;
  float acc = 0.0f;
  for (int k = s_envCount - 1; k >= 0 && nDs < cap; --k) {
    const EnvPt &p = envAt(k);
    if (p.t_ms < t0_ms) continue;
    acc += p.e;
    if (++inBlk == dec) { dst[nDs++] = acc / dec; acc = 0.0f; inBlk = 0; }
  }
  return nDs;
}

// ───────────────────────── ลายนิ้วมือเชิงพื้นที่ ─────────────────────────
void signalFingerprintReset() { memset(s_fpSum, 0, sizeof(s_fpSum)); s_fpN = 0; }

void signalFingerprintAccum() {
  // ใช้รูปแบบความแรง "ข้าม subcarrier" ที่ปรับให้ผลรวมเป็น 1
  // การปรับสเกลแบบนี้ตัดผลของ AGC และการเปลี่ยนกำลังส่งออกไป
  // เหลือไว้เฉพาะรูปร่างของ multipath ซึ่งเป็นตัวบอกตำแหน่งร่างกาย
  float sum = 0.0f;
  for (int k = 0; k < N_SUBC; ++k) sum += s_prevAmp[k];
  if (sum < 1e-3f) return;
  for (int k = 0; k < N_SUBC; ++k) s_fpSum[k] += s_prevAmp[k] / sum;
  s_fpN++;
}

bool signalFingerprintGet(float out[N_SUBC]) {
  if (s_fpN < 200) return false;                // ต้องมีอย่างน้อย ~2 วินาที
  for (int k = 0; k < N_SUBC; ++k) out[k] = (float)(s_fpSum[k] / s_fpN);
  return true;
}
