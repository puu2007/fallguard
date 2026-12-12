// ═══════════════════════════════════════════════════════════════════════════
//  ablation_subc.cpp — จำนวน subcarrier กี่ตัวจึงจะพอ?
//
//  นี่คือรายการแรกในตาราง ablation ของด่าน 3 ในแผนการดำเนินการ:
//  "ทำไมต้องเป็น 4 — ปัจจุบันเป็นเพียงการสมมติเพื่อประหยัดการคำนวณ"
//
//  วัดอะไร: ความสามารถของลายนิ้วมือเชิงพื้นที่ในการแยก "เตียง" ออกจาก "พื้น"
//           ซึ่งเป็นหัวใจของฟังก์ชันที่ 2 และเป็นตัวแยกล้ม/นอนที่แรงที่สุด
//
//  ตัวชี้วัด: อัตราส่วนแยกแยะ  D = η(พื้น) / η(เตียง)
//            ยิ่งสูงยิ่งดี  ถ้าใกล้ 1 แปลว่าแยกไม่ออกเลย
//
//  รัน: for M in 2 4 8 16 32; do
//         g++ -std=c++17 -O2 -DN_SUBC=$M -I firmware/test -I firmware/FallGuard \
//             firmware/test/ablation_subc.cpp -o abl && ./abl
//       done
// ═══════════════════════════════════════════════════════════════════════════
#include "Arduino.h"
uint32_t   g_fakeMillis = 0;
FakeSerial Serial;

#include "motion.cpp"
#include "habitmap.cpp"

static const float FS = 100.0f;

// ─────────── แบบจำลองตำแหน่งร่างกายที่ "สมจริงกว่า" ───────────
// ในซิมูเลเตอร์ระดับระบบผมกำหนดให้แต่ละโซนต่างกัน 10–25% ซึ่งใจดีเกินไป
// ของจริงการเปลี่ยนตำแหน่งร่างกายทำให้ multipath เปลี่ยนแบบสุ่มทีละไม่กี่เปอร์เซ็นต์
// ที่นี่จึงใช้ค่าความต่างที่ตั้งได้ เพื่อดูว่าต้องใช้กี่ subcarrier
static float g_zoneA[N_SUBC], g_zoneB[N_SUBC], g_zoneC[N_SUBC];
static const float BASE  = 40.0f;
static const float NOISE = 0.6f;          // สัญญาณรบกวนต่อหนึ่งตัวอย่าง

// ── ความกว้างสหสัมพันธ์ของช่องสัญญาณ (coherence bandwidth) ──
// ในบ้านทั่วไปอยู่ราว 1–5 MHz  ช่อง 20 MHz มี 52 subcarrier ที่ใช้ได้
// ระยะห่างต่อช่องจึงราว 0.385 MHz  →  subcarrier ที่ห่างกันไม่เกิน ~6 ช่อง
// จะตอบสนองต่อการเปลี่ยนตำแหน่งร่างกาย "คล้ายกัน" ไม่ใช่อิสระต่อกัน
//
// จุดนี้สำคัญมาก — ถ้าจำลองให้ทุก subcarrier อิสระต่อกัน ผลลัพธ์จะบอกว่า
// จำนวน subcarrier ไม่มีผลเลย ซึ่งเป็นข้อสรุปที่ผิดเพราะแบบจำลองผิด
static const int COHERENCE_SUBC = 6;

static float frand() { return (float)rand() / RAND_MAX - 0.5f; }
static float gauss() { return (frand() + frand() + frand()) * 1.15f; }

// สร้างการตอบสนองของทั้ง 64 ช่อง แล้วปรับให้เรียบตามความกว้างสหสัมพันธ์
static void makeChannel(float *full64, float sd) {
  float w[64];
  for (int i = 0; i < 64; ++i) w[i] = gauss();
  for (int i = 0; i < 64; ++i) {
    float acc = 0.0f; int n = 0;
    for (int j = i - COHERENCE_SUBC; j <= i + COHERENCE_SUBC; ++j)
      if (j >= 0 && j < 64) { acc += w[j]; n++; }
    // คูณ sqrt(n) กลับ เพื่อคงความแรงเดิมหลังการเฉลี่ย
    full64[i] = sd * (acc / n) * sqrtf((float)n);
  }
}

static void makeZones(float pctDiff) {
  const float sd = BASE * pctDiff / 100.0f;
  float chA[64], chB[64], chC[64];
  makeChannel(chA, sd);
  makeChannel(chB, sd);
  makeChannel(chC, sd);
  for (int k = 0; k < N_SUBC; ++k) {
    const int idx = subcIdx(k);
    g_zoneA[k] = BASE + chA[idx];   // เตียง
    g_zoneB[k] = BASE + chB[idx];   // พื้น (ไม่เคยเป็นที่พัก)
    g_zoneC[k] = BASE + chC[idx];   // โซฟา
  }
}

static void feedZone(const float *zone, int nSamples) {
  for (int i = 0; i < nSamples; ++i) {
    CsiSample s;
    s.t_ms = g_fakeMillis;
    for (int k = 0; k < N_SUBC; ++k) {
      float a = zone[k] + NOISE * gauss();
      if (a < 1.0f) a = 1.0f;
      s.mag2[k] = (uint16_t)fminf(a * a, 65535.0f);
    }
    signalUpdate(s);
    g_fakeMillis += 10;
  }
}

// เก็บลายนิ้วมือของโซนหนึ่งจากการอยู่นิ่ง durS วินาที
static bool captureFp(const float *zone, float durS, float out[N_SUBC]) {
  signalFingerprintReset();
  const int n = (int)(durS * FS);
  for (int i = 0; i < n; ++i) { feedZone(zone, 1); signalFingerprintAccum(); }
  return signalFingerprintGet(out);
}

int main() {
  printf("\n╔════════════════════════════════════════════════════════════╗\n");
  printf("║  Ablation: จำนวน subcarrier  —  N_SUBC = %-2d                 ║\n", N_SUBC);
  printf("╚════════════════════════════════════════════════════════════╝\n");
  printf("ดัชนีที่เลือก:");
  for (int k = 0; k < N_SUBC && k < 16; ++k) printf(" %d", subcIdx(k));
  if (N_SUBC > 16) printf(" ...");
  printf("\n\n");

  printf("  ความต่าง   η(เตียง)   η(พื้น)    D      สรุป\n");
  printf("  ระหว่างโซน   ควรต่ำ    ควรสูง   =B/A\n");
  printf("  ────────────────────────────────────────────────────\n");

  for (float pct : { 1.0f, 2.0f, 3.0f, 5.0f, 10.0f }) {
    double sumD = 0, sumA = 0, sumB = 0; int nOk = 0;

    for (int trial = 0; trial < 20; ++trial) {
      srand(1000 + trial * 37);
      signalBegin();
      g_fakeMillis = 1000;
      makeZones(pct);

      // สร้างเส้นฐาน
      feedZone(g_zoneA, (int)(20 * FS));

      // เรียนรู้สองโซน (เตียงและโซฟา) — ต้องมีสองแห่งจึงจะมีมาตรวัดอ้างอิง
      for (int r = 0; r < 3; ++r) {
        float fp[N_SUBC];
        if (captureFp(g_zoneA, 4.0f, fp)) habitObserveRest(fp, 1800000, 23);
        if (captureFp(g_zoneC, 4.0f, fp)) habitObserveRest(fp, 1800000, 20);
      }
      if (habitQualifiedCount() < 2) continue;

      // วัด η เมื่ออยู่ในโซนเดิม และเมื่ออยู่ในโซนใหม่
      float fpA[N_SUBC], fpB[N_SUBC];
      if (!captureFp(g_zoneA, 4.0f, fpA)) continue;
      const float etaA = habitNovelty(fpA);
      if (!captureFp(g_zoneB, 4.0f, fpB)) continue;
      const float etaB = habitNovelty(fpB);

      if (etaA > 0 && etaB > 0) { sumD += etaB / etaA; sumA += etaA; sumB += etaB; nOk++; }

      // ล้างแผนที่สำหรับรอบถัดไป
      habitBegin();
    }

    const double D  = nOk ? sumD / nOk : 0.0;
    const double mA = nOk ? sumA / nOk : 0.0;
    const double mB = nOk ? sumB / nOk : 0.0;
    // เกณฑ์ที่โค้ดใช้จริง: etaHat = min(eta/3, 2) จึงต้องได้ eta(เตียง) < 3 < eta(พื้น)
    // สเกลใหม่: eta ~ 1 คือ "ต่างเท่าที่โซฟาต่างจากเตียง"  eta ~ 0 คือที่เดิม
    const char *verdict = (mA < 0.3 && mB > 0.85) ? "แยกได้ดีมาก"
                        : (mA < 0.3 && mB > 0.65) ? "แยกได้ดี"
                        : (mA < 0.4 && mB > 0.40) ? "พอแยกได้"
                                                  : "แยกไม่ออก";
    printf("  %5.0f%%   %8.2f  %8.2f  %6.1f   %s\n", pct, mA, mB, D, verdict);
  }

  printf("\n  หมายเหตุ: D >= 3 คือระดับที่ใช้งานได้จริง เพราะค่า η ต้องคั่น\n");
  printf("  ระหว่าง \"พักปกติ\" กับ \"จบนอกโซนพัก\" ได้อย่างมีระยะห่างพอ\n\n");
  return 0;
}
