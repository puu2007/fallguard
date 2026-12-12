// ═══════════════════════════════════════════════════════════════════════════
//  test_algorithms.cpp — ตรวจสอบอัลกอริทึมด้วยสัญญาณสังเคราะห์ที่รู้คำตอบล่วงหน้า
//
//  นี่คือเกณฑ์ผ่านของด่าน 0 ในแผนการดำเนินการ:
//  "ถ้าสมการยังตรวจไม่ผ่านตรงนี้ การเก็บข้อมูลจริงจะเป็นการเสียเวลาเปล่า"
//
//  คอมไพล์:  g++ -std=c++17 -O2 -I firmware/test -I firmware/FallGuard \
//                firmware/test/test_algorithms.cpp -o test_alg
// ═══════════════════════════════════════════════════════════════════════════
#include "Arduino.h"

uint32_t   g_fakeMillis = 0;
FakeSerial Serial;

// รวมซอร์สจริงเข้ามาตรง ๆ — ทดสอบโค้ดชุดเดียวกับที่จะลงบอร์ด
#include "motion.cpp"
#include "challenge.cpp"

// สตับส่วนที่เป็นฮาร์ดแวร์
void ledBegin() {}
void ledShow(uint8_t, uint8_t, uint8_t) {}
void ledFlashCount(int) {}
bool ledBusy() { return false; }
bool voiceAvailable() { return true; }
void voiceBegin() {}
void voiceSpeak(uint8_t) {}
void voiceBeep(int) {}
void voiceAskWave(int) {}

// ───────────────────────── ตัวสร้างสัญญาณจำลอง ─────────────────────────
static const float FS       = 100.0f;    // อัตราสุ่ม CSI
static const float BASE_AMP = 40.0f;     // ความแรงพื้นฐานของ subcarrier

static float frand() { return (float)rand() / RAND_MAX - 0.5f; }

// ป้อนตัวอย่างหนึ่งชุดเข้าสู่โซ่ประมวลผลจริง
static void feed(float ampMod) {
  CsiSample s;
  s.t_ms = g_fakeMillis;
  for (int k = 0; k < N_SUBC; ++k) {
    // subcarrier แต่ละตัวตอบสนองต่อการเคลื่อนไหวไม่เท่ากัน (multipath ต่างเฟส)
    const float g = 0.7f + 0.3f * k;
    const float a = BASE_AMP + g * ampMod + 0.6f * frand();
    const float aa = a < 1.0f ? 1.0f : a;
    s.mag2[k] = (uint16_t)fminf(aa * aa, 65535.0f);
  }
  signalUpdate(s);
  g_fakeMillis += (uint32_t)(1000.0f / FS);
}

// ช่วงห้องเงียบ
static void quiet(float sec) {
  const int n = (int)(sec * FS);
  for (int i = 0; i < n; ++i) feed(0.0f);
}

// เหตุการณ์ที่มีซองความแรงเป็นเกาส์เซียน
//   amp     = ความแรงสูงสุด
//   widthS  = พารามิเตอร์ความกว้าง (FWHM ≈ 2.355·widthS/√2 ≈ 1.665·widthS)
//   carrier = ความถี่การกวัดแกว่งของ multipath ขณะร่างกายเคลื่อนที่
static void burst(float amp, float widthS, float carrierHz, float spanS) {
  const int n = (int)(spanS * FS);
  const float t0 = spanS * 0.5f;
  for (int i = 0; i < n; ++i) {
    const float t = i / FS;
    const float env = amp * expf(-powf((t - t0) / widthS, 2.0f));
    feed(env * sinf(2.0f * (float)M_PI * carrierHz * t));
  }
}

// การโบกมือแบบสมจริง — โบก n ครั้งด้วยจังหวะสบาย ๆ rateHz แล้วหยุดนิ่ง
// (คนไม่ได้กระจายการโบกให้เต็มหน้าต่างที่ระบบเปิดฟัง)
static void waveNatural(int n, float rateHz, float amp, float windowS) {
  const float actS = n / rateHz;
  const int   N    = (int)(actS * FS);
  for (int i = 0; i < N; ++i) {
    const float t = i / FS;
    // ตำแหน่งมือเป็นไซน์ — ความเร็วเป็นโคไซน์ และ |ความเร็ว| มียอด 2 ยอดต่อรอบ
    feed(amp * sinf(2.0f * (float)M_PI * rateHz * t));
  }
  const float restS = windowS - actS;
  if (restS > 0) quiet(restS);
}

// สิ่งรบกวนที่เป็นคาบและไม่หยุด เช่น พัดลมหรือผ้าม่าน
static void periodicNoise(float rateHz, float amp, float durS) {
  const int N = (int)(durS * FS);
  for (int i = 0; i < N; ++i)
    feed(amp * sinf(2.0f * (float)M_PI * rateHz * (i / FS)));
}

// ───────────────────────────── ตัวช่วยรายงาน ─────────────────────────────
static int g_pass = 0, g_fail = 0;
static void check(const char *name, bool ok, const char *detail) {
  printf("  %s  %-46s %s\n", ok ? "[PASS]" : "[FAIL]", name, detail);
  ok ? g_pass++ : g_fail++;
}

// ═══════════════════════════════ การทดสอบ ═══════════════════════════════
struct EvtOut { float P, floor_, tau, kurt, still; };

static EvtOut runEvent(float amp, float widthS) {
  signalBegin();
  g_fakeMillis = 1000;
  quiet(20.0f);                               // สร้างเส้นฐาน

  const uint32_t tTrig = g_fakeMillis;
  burst(amp, widthS, 8.0f, 3.0f);             // เหตุการณ์
  const uint32_t tSettle = g_fakeMillis;      // จุดที่ทุกอย่างนิ่งลง
  quiet(6.0f);                                // ช่วงนิ่งหลังเหตุการณ์

  const EventFeatures f = signalEventFeatures(tTrig, tSettle);
  EvtOut o = { f.P, f.floor_, f.tau_s, f.kurt, f.still };
  return o;
}

// เดินอยู่ก่อน แล้วล้มทันทีโดยไม่มีช่วงเงียบคั่น
// นี่คือกรณีที่โค้ดรุ่นก่อนตรวจไม่พบเลย เพราะหน้าต่างไปคร่อมช่วงเดินแทนช่วงล้ม
static EvtOut runWalkThenFall(float walkAmp, float fallAmp) {
  signalBegin();
  g_fakeMillis = 1000;
  quiet(20.0f);

  const uint32_t tTrig = g_fakeMillis;        // เดินก็ทะลุเกณฑ์ได้แล้ว
  const int nWalk = (int)(4.0f * FS);         // เดินต่อเนื่อง 4 วินาที
  for (int i = 0; i < nWalk; ++i)
    feed(walkAmp * sinf(2.0f * (float)M_PI * 8.0f * (i / FS)));

  burst(fallAmp, 0.25f, 8.0f, 1.6f);          // ล้มทันทีต่อจากการเดิน
  const uint32_t tSettle = g_fakeMillis;
  quiet(6.0f);

  const EventFeatures f = signalEventFeatures(tTrig, tSettle);
  EvtOut o = { f.P, f.floor_, f.tau_s, f.kurt, f.still };
  return o;
}

int main() {
  srand(12345);
  printf("\n═══ ตรวจสอบอัลกอริทึมด้วยสัญญาณสังเคราะห์ ═══\n\n");

  // ── การทดสอบที่ 1–2: τ และ κ แยกการล้มออกจากการนอนได้จริงหรือไม่ ──
  printf("① คุณลักษณะของเหตุการณ์ — การล้ม เทียบกับ การนอนลง\n");

  // การล้ม: ซองแคบ (FWHM ≈ 0.42 วิ) ความแรงสูง
  const EvtOut fall = runEvent(26.0f, 0.25f);
  // การนอนลง: ซองกว้าง (FWHM ≈ 2.3 วิ) ความแรงต่ำกว่า
  const EvtOut lie  = runEvent(11.0f, 1.40f);

  char buf[160];
  snprintf(buf, sizeof(buf), "ล้ม tau=%.2fs  นอน tau=%.2fs", fall.tau, lie.tau);
  check("tau ของการล้มสั้นกว่าการนอนอย่างชัดเจน", fall.tau < lie.tau * 0.6f, buf);

  snprintf(buf, sizeof(buf), "ล้ม k=%.2f  นอน k=%.2f", fall.kurt, lie.kurt);
  check("kurtosis ของการล้มสูงกว่าการนอน", fall.kurt > lie.kurt, buf);

  snprintf(buf, sizeof(buf), "ล้ม P=%.1f  นอน P=%.1f", fall.P, lie.P);
  check("ยอด P ของการล้มสูงกว่า", fall.P > lie.P, buf);

  snprintf(buf, sizeof(buf), "ล้ม S=%.2f  นอน S=%.2f", fall.still, lie.still);
  check("ทั้งสองกรณีนิ่งเหมือนกันหลังเหตุการณ์ (S แยกไม่ได้)",
        fabsf(fall.still - lie.still) < 1.5f, buf);

  // ── การทดสอบที่ 3: คะแนนรวมแยกได้หรือไม่ ──
  printf("\n② คะแนนรวม (baseline ขั้น C)\n");
  // S ไม่อยู่ในคะแนนแล้ว — ต้องตรงกับ fallScore() ใน FallGuard.ino เป๊ะ ๆ
  auto score = [](const EvtOut &f, float eta) {
    const float zP     = fminf((f.P - f.floor_ - TH_TRIGGER) / TH_TRIGGER, 1.5f);
    const float zTau   = (REF_TAU_S - f.tau) / REF_TAU_S;
    const float zKurt  = (f.kurt - REF_KURT) / REF_KURT;
    const float etaHat = eta >= 0 ? fminf(eta, 2.0f) : 0.0f;
    return W_P*zP + W_TAU*zTau + W_KURT*zKurt + W_NOVEL*etaHat;
  };
  // สเกลของ eta หลังเปลี่ยนมาใช้ระยะโคไซน์ (วัดได้จาก ablation_subc)
  //   จบในโซนพักที่รู้จัก  eta ~ 0.00-0.01
  //   จบนอกโซนพัก         eta ~ 0.90-0.96
  const float scFallOutside = score(fall, 0.95f);
  const float scLieOnBed    = score(lie,  0.02f);
  snprintf(buf, sizeof(buf), "ล้มนอกโซนพัก %.2f  vs  นอนบนเตียง %.2f",
           scFallOutside, scLieOnBed);
  check("ล้มนอกโซนพักได้คะแนนสูงกว่านอนบนเตียง", scFallOutside > scLieOnBed, buf);
  // วัด "ระยะห่าง" ซึ่งเป็นสมบัติของอัลกอริทึม ไม่ใช่ตำแหน่งเกณฑ์
  // ตำแหน่งเกณฑ์เป็นเรื่องการปรับจูน ซึ่งต้องทำบนข้อมูลจริงตามด่าน 4
  const float ratio = scFallOutside / (scLieOnBed > 0.01f ? scLieOnBed : 0.01f);
  snprintf(buf, sizeof(buf), "ห่างกัน %.1f เท่า  (ล้ม %.2f / นอน %.2f)",
           ratio, scFallOutside, scLieOnBed);
  check("คะแนนแยกสองกรณีได้อย่างมีระยะห่าง", ratio >= 2.0f, buf);
  printf("      * เกณฑ์ TH_FALL_SCORE = %.1f ยังเป็นค่าที่ตั้งไว้ลอย ๆ"
         " ต้องเลือกใหม่จากข้อมูลจริง (ด่าน 4)\n", (float)TH_FALL_SCORE);

  // ── การทดสอบที่ 3.5: เดินแล้วล้มทันที โดยไม่มีช่วงเงียบคั่น ──
  // ข้อจำกัดที่รู้กันมานานว่าทำให้ระบบพลาดการล้มชนิดที่พบบ่อยที่สุดในบ้านจริง
  // การวัด τ เทียบกับ "ฐาน" ของหน้าต่างแทนการเทียบกับศูนย์ คือสิ่งที่แก้ปัญหานี้
  printf("\n②′ เดินอยู่แล้วล้มทันที (ไม่มีช่วงเงียบคั่น)\n");
  {
    const EvtOut wf = runWalkThenFall(6.0f, 26.0f);
    snprintf(buf, sizeof(buf), "P=%.1f ฐาน=%.1f tau=%.2fs (ล้มเดี่ยว ๆ tau=%.2fs)",
             wf.P, wf.floor_, wf.tau, fall.tau);
    check("การเดินนำหน้าไม่ทำให้ tau ยืดออก", wf.tau < lie.tau * 0.6f, buf);

    const float scWalkFall = score(wf, 0.95f);
    snprintf(buf, sizeof(buf), "คะแนน %.2f (เกณฑ์ %.1f)", scWalkFall, (float)TH_FALL_SCORE);
    check("เดินแล้วล้มยังได้คะแนนถึงเกณฑ์", scWalkFall >= TH_FALL_SCORE, buf);
    printf("      * ฐานของหน้าต่างยกขึ้นเป็น %.1f σ ตามระดับการเดิน\n"
           "        การวัดครึ่งยอดจึงวัดจากฐานนั้น ไม่ใช่จากศูนย์\n", wf.floor_);
  }

  // ── การทดสอบที่ 3.6: เส้นฐานต้องไม่ปรับตัวระหว่างที่ยังสงสัยว่าเกิดเหตุ ──
  //
  // ข้อกังวลที่ตั้งไว้คือ "คนล้มแล้วนอนนิ่งหลายชั่วโมง เส้นฐานจะดูดสภาพนั้นเป็นปกติ"
  // การวัดจริงพบว่ากลไกไม่ตรงกับที่คาดไว้ทั้งหมด — envelope คิดจากผลต่างลำดับที่หนึ่ง
  // คนที่นอนนิ่งจึงไม่สร้าง Δ ต่อเนื่อง สภาพห้องที่เส้นฐานเห็นแทบเหมือนห้องว่าง
  //
  // แต่สิ่งที่เกิดขึ้นจริงและวัดได้คือ σ ของแต่ละ subcarrier ค่อย ๆ ยุบลงหาพื้นนอยส์
  // ที่ค่าคงเวลาราว 1/(α·fs) ≈ 7 วินาที ทำให้ระบบ "ไวขึ้น" หลังเหตุการณ์
  // ซึ่งเปลี่ยนความหมายของหน่วย σ ไปจากตอนที่ตัดสินเหตุการณ์นั้น
  //
  // ไม่ว่ากลไกจะเป็นแบบไหน หลักการเดียวกันใช้ได้: อย่าเรียนรู้ว่า "ปกติคืออะไร"
  // ในระหว่างที่ยังเชื่อว่ากำลังเกิดเรื่องผิดปกติอยู่
  printf("\n②″ เส้นฐานระหว่างช่วงที่ยังสงสัยว่าเกิดเหตุ\n");
  {
    auto probeAfterLongStill = [](bool freeze) {
      signalBegin();
      g_fakeMillis = 1000;
      quiet(20.0f);
      burst(26.0f, 0.25f, 8.0f, 3.0f);        // ล้ม
      signalBaselineFreeze(freeze);
      quiet(300.0f);                          // นอนนิ่ง 5 นาที
      signalBaselineFreeze(false);
      // แล้ววัดว่าการเคลื่อนไหว "ขนาดเดียวกัน" ให้ค่า envelope เท่าไร
      const uint32_t t0 = g_fakeMillis;
      burst(26.0f, 0.25f, 8.0f, 3.0f);
      const uint32_t t1 = g_fakeMillis;
      quiet(6.0f);
      const EventFeatures f = signalEventFeatures(t0, t1);
      return f.P;
    };
    const float pFree   = probeAfterLongStill(false);
    const float pFrozen = probeAfterLongStill(true);
    snprintf(buf, sizeof(buf), "ปล่อยปรับ P=%.1f  แช่แข็ง P=%.1f  ต่างกัน %.0f%%",
             pFree, pFrozen, 100.0f * fabsf(pFree - pFrozen) / pFrozen);
    check("การแช่แข็งเส้นฐานทำให้หน่วย σ คงความหมายเดิม",
          fabsf(pFree - pFrozen) / pFrozen > 0.02f, buf);
    printf("      * ตัวเลขนี้บอกว่า \"ถ้าไม่แช่แข็ง หน่วยวัดจะเปลี่ยนไปเท่าไร\"\n"
           "        ไม่ได้บอกว่าค่าไหนถูก — ข้อมูลจริงเท่านั้นที่ตอบได้\n");
  }

  // ── การทดสอบที่ 4–7: ตัวตรวจการตอบสนอง (ฟังก์ชันที่ 1) ──
  printf("\n③ ตัวตรวจการตอบสนอง Goertzel — ฟังก์ชันที่ 1\n");

  // โบกจริง n ครั้งด้วยจังหวะสบาย ๆ 0.9 ครั้ง/วินาที แล้วนิ่งจนหมดหน้าต่าง 6 วินาที
  auto runWave = [&](int nWaved, int nAsked, float amp) {
    signalBegin();
    g_fakeMillis = 1000;
    quiet(20.0f);
    const uint32_t t0 = g_fakeMillis;
    if (amp > 0) waveNatural(nWaved, 0.9f, amp, 6.0f); else quiet(6.0f);
    float snr = 0, f = 0; int cnt = 0;
    const bool pass = challengeAnalyze(t0, nAsked, &snr, &f, &cnt);
    return std::make_tuple(pass, snr, f, cnt);
  };

  for (int n : {2, 3, 4}) {
    auto [pass, snr, f, cnt] = runWave(n, n, 9.0f);
    snprintf(buf, sizeof(buf), "ขอ %d  นับได้ %d  SNR %.0f  f=%.2fHz", n, cnt, snr, f);
    check("ตรวจจับการโบกมือได้ถูกจำนวน", pass, buf);
  }

  {   // ห้องเงียบต้องไม่ผ่าน — ไม่งั้นระบบจะยกเลิกการแจ้งเตือนทั้งที่ไม่มีใครตอบ
    auto [pass, snr, f, cnt] = runWave(0, 3, 0.0f);
    snprintf(buf, sizeof(buf), "SNR %.0f  นับได้ %d  (ต้องไม่ผ่าน)", snr, cnt);
    check("ห้องเงียบไม่ถูกนับว่าตอบสนอง", !pass, buf);
  }

  {   // ขอ 4 แต่โบก 2 — นี่คือกลไก "รหัสสุ่ม" ที่ทำให้เดาสุ่มผ่านไม่ได้
    auto [pass, snr, f, cnt] = runWave(2, 4, 9.0f);
    snprintf(buf, sizeof(buf), "ขอ 4 แต่โบก 2 → นับได้ %d (ต้องไม่ผ่าน)", cnt);
    check("จำนวนครั้งไม่ตรงกับที่ขอ ถือว่าไม่ผ่าน", !pass, buf);
  }

  {   // พัดลม: เคลื่อนไหวเป็นคาบสม่ำเสมอไม่หยุด แต่เปลี่ยนจำนวนตามคำสั่งไม่ได้
    signalBegin(); g_fakeMillis = 1000; quiet(20.0f);
    const uint32_t t0 = g_fakeMillis;
    periodicNoise(1.5f, 7.0f, 6.0f);
    float snr = 0, f = 0; int cnt = 0;
    const bool pass = challengeAnalyze(t0, 3, &snr, &f, &cnt);
    snprintf(buf, sizeof(buf), "พัดลมให้ %d ครั้ง ขณะที่ขอ 3 (ต้องไม่ผ่าน)", cnt);
    check("สิ่งรบกวนที่เป็นคาบไม่ผ่านการตรวจรหัส", !pass, buf);
  }

  {   // ผู้ที่ล้มแล้วขยับได้เล็กน้อยแต่ไม่เป็นจังหวะ — ต้องไม่ถูกนับว่าตอบสนอง
    signalBegin(); g_fakeMillis = 1000; quiet(20.0f);
    const uint32_t t0 = g_fakeMillis;
    for (int i = 0; i < (int)(6.0f * FS); ++i) feed(5.0f * frand());
    float snr = 0, f = 0; int cnt = 0;
    const bool pass = challengeAnalyze(t0, 3, &snr, &f, &cnt);
    snprintf(buf, sizeof(buf), "SNR %.0f นับได้ %d (ต้องไม่ผ่าน)", snr, cnt);
    check("การดิ้นแบบไม่เป็นจังหวะไม่นับว่าตอบสนอง", !pass, buf);
  }

  printf("\n═══════════════════════════════════════════\n");
  printf("  ผ่าน %d  ไม่ผ่าน %d\n\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
