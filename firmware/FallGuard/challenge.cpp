#include "challenge.h"
#include "motion.h"
#include "outputs.h"
#include <math.h>

// ───────────────────────── บัฟเฟอร์วิเคราะห์ ─────────────────────────
#define DS_CAP   200     // หลังลดทอนเหลือ 20 Hz → รองรับหน้าต่างยาว 10 วินาที
static float s_ds[DS_CAP];

// บัฟเฟอร์ดิบขนาด 800 ถูกถอดออกแล้ว — มันจำกัดหน้าต่างไว้ที่ 8 วินาที
// โดยไม่มีใครรู้ และยังหยิบช่วงที่ "เก่าที่สุด" มาแทนช่วงล่าสุดด้วย
// ตอนนี้ signalEnvelopeDecimate() อ่านจากวงแหวนโดยตรง

// ── ด่านคอมไพล์: หน้าต่างอ้างอิงต้องอยู่ในวิสัยที่บัฟเฟอร์รองรับได้จริงทั้งสองข้าง ──
// กับดักเดิมคือค่าเหล่านี้ขัดกันเองได้โดยไม่มีอาการใด ๆ ให้เห็นตอนรัน
// ระบบยังทำงานต่อ แต่หน้าต่างอ้างอิงสั้นกว่าที่เอกสารบอกไว้หลายเท่า
static_assert(CHAL_REF_MS <= ENV_RING_LEN * 10,
              "CHAL_REF_MS ยาวกว่าที่วงแหวน envelope เก็บได้ — ขยาย ENV_RING_LEN หรือลด CHAL_REF_MS");
static_assert((CHAL_REF_MS / 1000) * CHAL_DS_HZ <= DS_CAP,
              "CHAL_REF_MS ยาวกว่าที่ DS_CAP รองรับที่ CHAL_DS_HZ — ขยาย DS_CAP หรือลด CHAL_REF_MS");

// ───────────────────────── อัลกอริทึม Goertzel ─────────────────────────
// คำนวณกำลังของสัญญาณที่ความถี่ f เดียว โดยไม่ต้องทำ FFT ทั้งชุด
// ต้นทุน O(N) ต่อหนึ่งความถี่ — เหมาะกับไมโครคอนโทรลเลอร์มาก
static float goertzelPower(const float *x, int n, float f, float fs) {
  if (n < 8 || f <= 0 || f >= fs * 0.5f) return 0.0f;
  const float w     = 2.0f * (float)M_PI * f / fs;
  const float coeff = 2.0f * cosf(w);
  float s1 = 0.0f, s2 = 0.0f;
  for (int i = 0; i < n; ++i) {
    const float s0 = x[i] + coeff * s1 - s2;
    s2 = s1;
    s1 = s0;
  }
  const float p = s1 * s1 + s2 * s2 - coeff * s1 * s2;
  return (p > 0.0f ? p : 0.0f) / (float)n;
}

// นับจำนวน "ครั้ง" ของการโบก = จำนวนยอดคลื่นในสัญญาณที่ตัดค่าเฉลี่ยแล้ว
static int countPeaks(const float *x, int n, float fs) {
  float mx = 0.0f;
  for (int i = 0; i < n; ++i) if (x[i] > mx) mx = x[i];
  if (mx <= 0.0f) return 0;

  const float th      = 0.40f * mx;              // ยอดต้องสูงเกิน 40% ของยอดสูงสุด
  const int   minGap  = (int)(0.25f * fs);       // ยอดสองยอดต้องห่างกัน ≥ 0.25 วินาที
  int count = 0, lastIdx = -1000;

  for (int i = 1; i < n - 1; ++i) {
    if (x[i] > th && x[i] >= x[i - 1] && x[i] > x[i + 1] && (i - lastIdx) >= minGap) {
      count++;
      lastIdx = i;
    }
  }
  return count;
}

// ───── ดึง envelope ตั้งแต่ t0 มาลดทอนอัตราสุ่มลงเหลือ ~CHAL_DS_HZ ─────
// ใช้ร่วมกันทั้งการตัดสินแบบมีรหัสและการวัดพื้นหลังของโหมดเงียบ
static int decimateSince(uint32_t t0Ms, float *fsOut) {
  return signalEnvelopeDecimate(t0Ms, s_ds, DS_CAP, (float)CHAL_DS_HZ, fsOut);
}

// ───── ระดับอ้างอิงของช่วงก่อนเริ่มถาม (สำหรับโหมดเงียบ) ─────
//
// คืน "กำลังต่อหนึ่งตัวอย่าง" ไม่ใช่กำลังดิบ
// กำลังจาก Goertzel แปรผันตามความยาวหน้าต่าง หน้าต่างอ้างอิงยาวกว่าหน้าต่างที่ฟัง
// การเทียบกำลังดิบสองก้อนนี้จึงเป็นการเทียบคนละหน่วยกัน
//
// และคืนค่าที่สูงกว่าระหว่าง "ย่านโบกมือ" กับ "ย่านสัญญาณรบกวน"
// เพราะถ้าใช้ย่านโบกมืออย่างเดียว ห้องที่เงียบสนิทจะได้ค่าใกล้ศูนย์
// แล้วเงื่อนไข band ≥ 4 × ref จะกลายเป็น band ≥ 0 ซึ่งเป็นจริงเสมอ
// พื้นสัญญาณรบกวนไม่มีทางเป็นศูนย์ในห้องจริง จึงเป็นพื้นที่เชื่อถือได้
float challengeBandPower(uint32_t t0Ms) {
  float fs = 20.0f;
  const int n = decimateSince(t0Ms, &fs);
  if (n < 24) return 0.0f;

  float mean = 0.0f;
  for (int i = 0; i < n; ++i) mean += s_ds[i];
  mean /= n;
  for (int i = 0; i < n; ++i) s_ds[i] -= mean;

  float pPeak = 0.0f;
  for (float f = CHAL_F_LO; f <= CHAL_F_HI + 1e-6f; f += CHAL_F_STEP) {
    const float pw = goertzelPower(s_ds, n, f, fs);
    if (pw > pPeak) pPeak = pw;
  }

  float pNoise = 0.0f; int nNoise = 0;
  for (float f = CHAL_NOISE_LO; f <= CHAL_NOISE_HI + 1e-6f; f += 0.5f) {
    if (f >= fs * 0.5f) break;
    pNoise += goertzelPower(s_ds, n, f, fs);
    nNoise++;
  }
  if (nNoise) pNoise /= nNoise;

  const float lvl = pPeak > pNoise ? pPeak : pNoise;
  return lvl / (float)n;                 // กำลังต่อหนึ่งตัวอย่าง
}

// ───────────────────── วิเคราะห์หน้าต่างคำตอบหนึ่งช่วง ─────────────────────
struct ChalMetrics { float snr, fPeak, band, bandDen, activeS, peakLvl; int peaks, cnt; };

static bool analyzeWindow(uint32_t listenStartMs, ChalMetrics &M) {
  float fs = 20.0f;
  const int nDs = decimateSince(listenStartMs, &fs);
  if (nDs < 24) return false;

  // ── ปรับเรียบด้วยค่าเฉลี่ยเคลื่อนที่ 3 จุด ──
  // ถ้าไม่ทำขั้นนี้ สัญญาณรบกวนจะสร้างยอดปลอมจนนับจำนวนครั้งผิด
  // (บทเรียนจากชุดทดสอบ: ห้องเงียบเคยถูกนับได้ 4 ยอดจากนอยส์ล้วน)
  for (int i = 1; i < nDs - 1; ++i)
    s_ds[i] = (s_ds[i - 1] + s_ds[i] + s_ds[i + 1]) / 3.0f;

  // ── หาช่วงที่มีการเคลื่อนไหวจริง ──
  // คนไม่ได้โบกมือกระจายเต็มหน้าต่าง แต่โบกด้วยจังหวะสบาย ๆ แล้วหยุด
  // ถ้าวิเคราะห์ทั้งหน้าต่าง ส่วนที่เงียบจะเจือจางสัญญาณจนตรวจไม่พบ
  float mx = 0.0f, mn = 1e9f;
  for (int i = 0; i < nDs; ++i) { if (s_ds[i] > mx) mx = s_ds[i]; if (s_ds[i] < mn) mn = s_ds[i]; }
  const float actTh = mn + 0.30f * (mx - mn);
  M.peakLvl = mx;                  // ระดับสัมบูรณ์ของ envelope ก่อนหักค่าเฉลี่ย

  int a0 = -1, a1 = -1;
  for (int i = 0; i < nDs; ++i) if (s_ds[i] > actTh) { if (a0 < 0) a0 = i; a1 = i; }
  if (a0 < 0) return false;
  const float activeS = (a1 - a0 + 1) / fs;      // ความยาวจริงก่อนขยายขอบ
  // ขยายขอบออกข้างละ 0.2 วินาที เพื่อไม่ให้ตัดยอดแรกและยอดสุดท้ายทิ้ง
  const int pad = (int)(0.2f * fs);
  a0 = a0 - pad < 0 ? 0 : a0 - pad;
  a1 = a1 + pad >= nDs ? nDs - 1 : a1 + pad;

  float *seg   = s_ds + a0;
  const int nSeg = a1 - a0 + 1;
  if (nSeg < (int)(0.8f * fs)) {          // สั้นกว่า 0.8 วินาที = ไม่มีอะไรเกิดขึ้น
    return false;                         // ผู้เรียกเป็นคนเคลียร์ค่าที่ส่งกลับ
  }

  // ── ตัดค่าเฉลี่ยของช่วงที่เลือกออก เหลือเฉพาะส่วนที่แกว่ง ──
  float mean = 0.0f;
  for (int i = 0; i < nSeg; ++i) mean += seg[i];
  mean /= nSeg;
  for (int i = 0; i < nSeg; ++i) seg[i] -= mean;

  // ── กวาดหาความถี่ในย่านการโบกมือ ──
  float pPeak = 0.0f, fPeak = 0.0f;
  for (float f = CHAL_F_LO; f <= CHAL_F_HI + 1e-6f; f += CHAL_F_STEP) {
    const float p = goertzelPower(seg, nSeg, f, fs);
    if (p > pPeak) { pPeak = p; fPeak = f; }
  }

  // ── กำลังพื้นฐานในย่านที่ร่างกายมนุษย์ทำไม่ได้ ใช้เป็นตัวหาร ──
  float pNoise = 0.0f; int nNoise = 0;
  for (float f = CHAL_NOISE_LO; f <= CHAL_NOISE_HI + 1e-6f; f += 0.5f) {
    if (f >= fs * 0.5f) break;
    pNoise += goertzelPower(seg, nSeg, f, fs);
    nNoise++;
  }
  pNoise = nNoise ? pNoise / nNoise : 1e-6f;

  const float snr = pPeak / (pNoise + 1e-9f);

  // ── นับจำนวนครั้งที่โบก ──
  // envelope วัดความเร็วของการเคลื่อนไหว ไม่ใช่ตำแหน่ง การโบกขึ้น-ลงหนึ่งครั้ง
  // จึงให้ยอดใน envelope สองยอด (จังหวะขึ้นและจังหวะลง) ความถี่ของ envelope
  // จึงเป็นสองเท่าของอัตราการโบก
  //
  //     จำนวนครั้ง = (f_envelope / 2) × ระยะเวลาที่เคลื่อนไหว
  //
  // การประมาณจากความถี่แม่นกว่าการนับยอดโดยตรงมาก เพราะ Goertzel เฉลี่ยข้อมูล
  // ทั้งช่วง จึงทนต่อสัญญาณรบกวน ขณะที่การนับยอดพลาดที่ขอบหน้าต่างเสมอ
  // (ชุดทดสอบพบว่าการนับยอดให้ 2N±1 ไม่ใช่ 2N ตามที่คาด)
  const int peaks = countPeaks(seg, nSeg, fs);
  const int cnt   = (int)roundf(fPeak * 0.5f * activeS);

  M.snr = snr; M.fPeak = fPeak; M.band = pPeak;
  M.bandDen = pPeak / (float)nSeg;      // เทียบกับระดับอ้างอิงได้ตรงหน่วยกัน
  M.activeS = activeS; M.peaks = peaks; M.cnt = cnt;
  return true;
}

// ───────────────── ด่านเชิงสัมบูรณ์: "มีการเคลื่อนไหวจริงไหม" ─────────────────
//
// เกณฑ์เดิมทุกข้อเป็นอัตราส่วนล้วน — SNR คือกำลังย่านหนึ่งหารด้วยอีกย่านหนึ่ง
// อัตราส่วนไม่สนใจว่าตัวตั้งใหญ่แค่ไหน ห้องที่เงียบสนิทจึงทำ SNR สูงได้
// ถ้าสัญญาณรบกวนบังเอิญเกาะกลุ่มอยู่ในย่านโบกมือมากกว่าย่านอ้างอิงในรอบนั้น
//
// พบจากชุดทดสอบ: ห้องเงียบทำ SNR ได้ 155 เทียบเกณฑ์ 150 และนับได้ 4 ครั้งเทียบกับที่ขอ 3
// ซึ่งผ่านทุกเงื่อนไข ทั้งที่ในห้องไม่มีใครอยู่เลย
//
// การแก้ด้วยการยก TH_CHAL_SNR ให้สูงขึ้นคือการปรับเกณฑ์ให้เข้ากับสัญญาณสังเคราะห์
// ของตัวเอง และไม่ได้แก้ปัญหาเชิงหลักการ เพราะอัตราส่วนก็ยังไม่มีขอบเขตล่างอยู่ดี
//
// ด่านที่ถูกต้องคือด่านเชิงสัมบูรณ์ และระบบมีนิยามของ "ไม่นิ่ง" อยู่แล้วคือ TH_STILL
// การตอบสนองด้วยท่าทางต้องทำให้ห้อง "ไม่นิ่ง" ตามนิยามเดียวกับที่ระบบใช้ทุกที่
// ไม่ใช่ค่าคงที่ตัวใหม่ที่เดาขึ้นมา แต่เป็นการบังคับใช้นิยามที่มีอยู่แล้วให้สอดคล้องกัน
static inline bool chalHasMotion(const ChalMetrics &M) {
  return M.peakLvl >= TH_STILL;
}

// ───── ตัดสินแบบมีรหัส: ต้องโบกตรงจำนวนที่ขอ (ต้องมีอุปกรณ์ส่งคำขอได้) ─────
bool challengeAnalyze(uint32_t listenStartMs, int asked,
                      float *snrOut, float *freqOut, int *countOut) {
  ChalMetrics M = {};
  if (!analyzeWindow(listenStartMs, M)) {
    if (snrOut) *snrOut = 0.0f;
    if (countOut) *countOut = 0;
    Serial.println(F("[chal] ไม่พบช่วงที่มีการเคลื่อนไหว"));
    return false;
  }
  if (snrOut)   *snrOut   = M.snr;
  if (freqOut)  *freqOut  = M.fPeak;
  if (countOut) *countOut = M.cnt;

  Serial.printf("[chal] ช่วงเคลื่อนไหว %.1fs  ระดับ %.1fσ  peak %.2fHz  SNR %.0f  "
                "ยอด %d  โบก %d / ขอ %d\n",
                M.activeS, M.peakLvl, M.fPeak, M.snr, M.peaks, M.cnt, asked);

  // ผ่านเมื่อครบสี่ข้อ
  //   (ก) มีการเคลื่อนไหวจริง      ด่านเชิงสัมบูรณ์ ดูคำอธิบายที่ chalHasMotion()
  //   (ข) มีสัญญาณคาบที่แรงพอ     ไม่ใช่การดิ้นแบบสุ่ม
  //   (ค) มียอดจริงอย่างน้อยสองยอด  มีการเคลื่อนไหวเป็นจังหวะจริง
  //   (ง) จำนวนครั้งตรงกับที่ขอ     กลไกรหัสสุ่ม กันสิ่งรบกวนที่เป็นคาบ
  return chalHasMotion(M) && (M.snr >= TH_CHAL_SNR) && (M.peaks >= 2) &&
         (abs(M.cnt - asked) <= CHAL_COUNT_TOL);
}

// ───── ตัดสินแบบเงียบ: ไม่มีรหัสให้เทียบ ใช้ "จังหวะที่เพิ่งเกิดใหม่" แทน ─────
bool challengeSilentVerdict(uint32_t listenStartMs, float refBand,
                            float *snrOut, float *freqOut, int *countOut,
                            float *bandOut) {
  ChalMetrics M = {};
  if (!analyzeWindow(listenStartMs, M)) {
    if (snrOut) *snrOut = 0.0f;
    if (countOut) *countOut = 0;
    if (bandOut) *bandOut = 0.0f;
    return false;
  }
  if (snrOut)   *snrOut   = M.snr;
  if (freqOut)  *freqOut  = M.fPeak;
  if (countOut) *countOut = M.cnt;
  if (bandOut)  *bandOut  = M.bandDen;

  // refBand คือ max(ย่านโบกมือ, ย่านสัญญาณรบกวน) ต่อหนึ่งตัวอย่าง ของช่วงก่อนหน้า
  // จึงไม่มีทางเป็นศูนย์ในห้องจริง และเงื่อนไขนี้ไม่เสื่อมสภาพเป็น "จริงเสมอ" อีก
  const bool novel = M.bandDen >= CHAL_NOVELTY_RATIO * refBand;

  Serial.printf("[chal] (เงียบ) ช่วงเคลื่อนไหว %.1fs  ระดับ %.1fσ  peak %.2fHz  SNR %.0f  "
                "ยอด %d  กำลัง/ตัวอย่าง %.3f / อ้างอิง %.3f%s\n",
                M.activeS, M.peakLvl, M.fPeak, M.snr, M.peaks, M.bandDen, refBand,
                novel ? "" : "  <- ไม่แรงพอเมื่อเทียบกับช่วงก่อนหน้า");

  return chalHasMotion(M) && (M.snr >= TH_CHAL_SNR) && (M.peaks >= 2) && novel;
}

// ─────────────────────── เครื่องสถานะของลำดับถาม–ตอบ ───────────────────────
enum ChalState { CH_IDLE, CH_ASK1, CH_ASK2, CH_LISTEN, CH_EVAL, CH_GAP, CH_DONE };

static ChalState       s_st    = CH_IDLE;
static uint32_t        s_tMark = 0;
static uint32_t        s_listenStart = 0;
static int             s_round = 0;
static int             s_asked = 3;
static ChallengeResult s_res   = {};

void challengeBegin() { s_st = CH_IDLE; memset(&s_res, 0, sizeof(s_res)); }
bool challengeActive() { return s_st != CH_IDLE && s_st != CH_DONE; }
const ChallengeResult& challengeResult() { return s_res; }

void challengeStart() {
  memset(&s_res, 0, sizeof(s_res));
  s_round = 0;
  s_listenStart = 0;
  s_st    = CH_ASK1;
  s_tMark = millis();

  s_res.prompted = (CHAL_PROMPT != CHAL_SILENT);
#if CHAL_PROMPT == CHAL_SILENT
  // วัดกำลังในย่านโบกมือของช่วงก่อนหน้าไว้เป็นพื้นหลัง
  // ถ้ามีพัดลมหมุนอยู่แล้ว มันจะโผล่ในค่านี้ และทำให้รอบต่อ ๆ ไปไม่ผ่าน
  const uint32_t back = s_tMark > CHAL_REF_MS ? s_tMark - CHAL_REF_MS : 0;
  s_res.refBand = challengeBandPower(back);
  Serial.printf("[chal] พื้นหลังในย่านโบกมือ %.1f\n", s_res.refBand);
#endif
  Serial.println(F("[chal] ── เริ่มลำดับถาม–ตอบ ──"));
}

bool challengeTick() {
  const uint32_t now = millis();

  switch (s_st) {
    case CH_IDLE:
    case CH_DONE:
      return false;

    case CH_ASK1:
#if CHAL_PROMPT == CHAL_SILENT
      // บอร์ดนี้ขอไม่ได้ จึงไม่มีรหัสสุ่ม — เหลือแค่เฝ้าฟังว่ามีจังหวะใหม่ไหม
      s_asked = 0;
      Serial.printf("[chal] รอบที่ %d/%d — โหมดเงียบ ฟังหาการเคลื่อนไหวเป็นจังหวะ\n",
                    s_round + 1, CHAL_ROUNDS);
      s_tMark = now;
      s_st = CH_LISTEN;
      return false;
#else
      s_asked = 2 + (int)random(3);          // สุ่ม 2, 3 หรือ 4 — นี่คือ "รหัส"
      Serial.printf("[chal] รอบที่ %d/%d — ขอให้โบก %d ครั้ง\n",
                    s_round + 1, CHAL_ROUNDS, s_asked);
  #if CHAL_PROMPT == CHAL_LED
      ledFlashCount(s_asked);                // กะพริบบอกจำนวน
  #else
      voiceSpeak(TRK_ARE_YOU_OK);
  #endif
      s_tMark = now;
      s_st = CH_ASK2;
      return false;
#endif

    case CH_ASK2:
#if CHAL_PROMPT == CHAL_LED
      if (ledBusy()) return false;                 // รอให้กะพริบครบก่อน
#else
      if (now - s_tMark < 1800) return false;      // รอประโยคแรกจบ
      voiceSpeak(s_asked == 2 ? TRK_WAVE_2 : (s_asked == 3 ? TRK_WAVE_3 : TRK_WAVE_4));
#endif
      s_tMark = now;
      s_st = CH_LISTEN;
      return false;

    case CH_LISTEN:
      // โหมดที่มีเสียงต้องรอให้ประโยคจบก่อน ไม่งั้นเสียงลำโพงเองจะถูกนับเป็นการตอบ
      if (now - s_tMark < (CHAL_PROMPT == CHAL_AUDIO ? 2200u : 200u)) return false;
      if (!s_listenStart) s_listenStart = now;
      if (now - s_listenStart < CHAL_LISTEN_MS) return false;
      s_st = CH_EVAL;
      return false;

    case CH_EVAL: {
      float snr = 0, f = 0; int cnt = 0;
      float band = 0.0f;
#if CHAL_PROMPT == CHAL_SILENT
      const bool pass = challengeSilentVerdict(s_listenStart, s_res.refBand,
                                               &snr, &f, &cnt, &band);
#else
      const bool pass = challengeAnalyze(s_listenStart, s_asked, &snr, &f, &cnt);
#endif
      s_res.lastBand = band;
      s_res.roundsRun++;
      if (pass) s_res.roundsPassed++;
      s_res.lastSnr   = snr;
      s_res.lastFreq  = f;
      s_res.lastCount = cnt;
      s_res.lastAsked = s_asked;
      Serial.printf("[chal] รอบที่ %d → %s\n", s_round + 1, pass ? "ผ่าน" : "ไม่ผ่าน");

      s_listenStart = 0;
      s_round++;

      // ตัดจบเร็วได้ทั้งสองทาง — ไม่ต้องถามครบถ้าตัดสินได้แล้ว
      if (s_res.roundsPassed >= CHAL_PASS_NEEDED) {
        s_res.responded = true;
        voiceSpeak(TRK_ACK);
        s_st = CH_DONE;
        Serial.println(F("[chal] ── ตอบสนอง — ยกเลิกการแจ้งเตือน ──"));
        return true;
      }
      if (s_round >= CHAL_ROUNDS ||
          (CHAL_ROUNDS - s_round) < (CHAL_PASS_NEEDED - s_res.roundsPassed)) {
        s_res.responded = false;
        s_st = CH_DONE;
        Serial.println(F("[chal] ── ไม่ตอบสนอง ──"));
        return true;
      }
      s_tMark = now;
      s_st = CH_GAP;
      return false;
    }

    case CH_GAP:
      if (now - s_tMark < CHAL_GAP_MS) return false;
      s_st = CH_ASK1;
      return false;
  }
  return false;
}
