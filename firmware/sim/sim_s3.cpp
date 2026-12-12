// ═══════════════════════════════════════════════════════════════════════════
//  sim_s3.cpp — ทดสอบเส้นทางของบอร์ด ESP32-S3 เปล่า ๆ (ไม่มีลำโพง ไม่มีออด)
//
//  บอร์ดนี้ "ขอ" ไม่ได้ รหัสสุ่มจึงใช้ไม่ได้ ฟังก์ชันที่ 1 ถอยไปเป็นโหมดเงียบ
//  ซึ่งใช้หลักฐานคนละชนิด — "จังหวะนี้เพิ่งเกิดขึ้นใหม่ หรือมีอยู่ก่อนแล้ว"
//
//  คำถามหลักของชุดนี้
//     หลักฐานทดแทนกันสิ่งรบกวนที่เป็นคาบได้จริงไหม  และต้องขยับแค่ไหนจึงจะเห็น
//
//  คอมไพล์ (บังคับโปรไฟล์ S3 แต่ปิด PSRAM/แฟลช เพราะเครื่องพัฒนาไม่มี)
//    g++ -std=c++17 -O2 -DBOARD_PROFILE=2 -DHAS_PSRAM=0 -DHAS_FLASH_FS=0 \
//        -I firmware/sim -I firmware/FallGuard firmware/sim/sim_s3.cpp -o sim_s3
// ═══════════════════════════════════════════════════════════════════════════
#include "world.h"

static int s_pass = 0, s_fail = 0;
static void ck(const char *name, bool ok, const char *detail) {
  printf("   %s  %-44s %s\n", ok ? "[PASS]" : "[FAIL]", name, detail);
  ok ? s_pass++ : s_fail++;
}

// สลับ "ขยับเป็นจังหวะ durS วินาที / นิ่ง 5 วินาที" ไปเรื่อย ๆ
// 3.33 วินาที = การโบก 3 ครั้งที่ 0.9 Hz ซึ่งเป็นแบบจำลองการตอบคำถามที่
// โปรเจกต์นี้ใช้อยู่แล้วใน world.h — ไม่ใช่ค่าที่ตั้งใหม่เพื่อให้การทดสอบผ่าน
static void pushBursts(int n, float durS) {
  for (int i = 0; i < n; ++i) {
    g_script.push_back({ durS, A_WAVE,  Z_KITCHEN });
    g_script.push_back({ 5.0f, A_QUIET, Z_KITCHEN });
  }
}

// สถานการณ์ "ล้ม แล้วเริ่มขยับเป็นจังหวะทีหลัง" คืนผลของตัวถาม–ตอบ
static ChallengeResult runLateMotion(float burstS) {
  resetWorld(); g_quiet = true; setup(); warmup();
  seedRestZone(Z_BED, 23, 7200);
  seedRestZone(Z_SOFA, 20, 7200);
  g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
  g_script.push_back({ 3.0f,   A_FALL,  Z_KITCHEN });
  g_script.push_back({ 122.0f, A_QUIET, Z_KITCHEN });   // เงียบจนเลยนาทีที่ 2
  pushBursts(12, burstS);
  runFor(220.0f); g_quiet = false;
  return challengeResult();
}

int main() {
  srand(4242);
  buildZones();
  char b[220];

  printf("\n╔═══════════════════════════════════════════════════════════╗\n");
  printf("║  FallGuard — บอร์ด ESP32-S3 เปล่า (ถาม-ตอบโหมดเงียบ)       ║\n");
  printf("╚═══════════════════════════════════════════════════════════╝\n");

  ck("บอร์ดนี้ถูกตั้งเป็นโหมดเงียบ", CHAL_PROMPT == CHAL_SILENT, "CHAL_PROMPT = 3");

  // ───────── ① ล้มแล้วนิ่งสนิท — ต้องยกระดับจนถึงแจ้งลูกหลาน ─────────
  printf("\n① ล้มนอกโซนพักแล้วนิ่งสนิท ไม่ขยับเลย\n");
  { resetWorld(); g_quiet = true; setup(); warmup();
    seedRestZone(Z_BED, 23, 7200);
    seedRestZone(Z_SOFA, 20, 7200);
    g_canRespond = false;
    g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
    g_script.push_back({ 3.0f,   A_FALL,  Z_KITCHEN });
    g_script.push_back({ 600.0f, A_QUIET, Z_KITCHEN });
    runFor(500.0f); g_quiet = false;
    dumpAlerts();

    const ChallengeResult &r = challengeResult();
    snprintf(b, sizeof(b), "prompted = %s", r.prompted ? "true" : "false");
    ck("รายงานตรงว่าไม่ได้ถาม", !r.prompted, b);
    ck("ล้มแล้วนิ่งสนิทถูกยกระดับ", countAlerts(AL_FAMILY) >= 1, "AL_FAMILY");
    ck("ไม่มีการสั่งเล่นเสียงเลย", g_spoken.empty(), "g_spoken ว่าง");
  }

  // ───────── ② ล้มแล้วเริ่มขยับเป็นจังหวะทีหลัง ─────────
  // วัดสองความยาว เพื่อดูว่าโหมดเงียบต้องการการขยับต่อเนื่องแค่ไหนจึงจะเห็น
  printf("\n② ล้มแล้วนิ่ง 2 นาที จากนั้นเริ่มขยับเป็นจังหวะ\n");
  {
    const ChallengeResult sh = runLateMotion(2.5f);
    const float shSnr = sh.lastSnr, shBand = sh.lastBand;
    const bool  shOk  = sh.responded;

    const ChallengeResult lo = runLateMotion(3.33f);

    printf("      ขยับครั้งละ 2.50 วิ  SNR %6.0f  กำลัง/ตัวอย่าง %6.4f  %s\n",
           shSnr, shBand, shOk ? "ตรวจพบ" : "ไม่พบ");
    printf("      ขยับครั้งละ 3.33 วิ  SNR %6.0f  กำลัง/ตัวอย่าง %6.4f  %s\n",
           lo.lastSnr, lo.lastBand, lo.responded ? "ตรวจพบ" : "ไม่พบ");
    printf("      เกณฑ์ TH_CHAL_SNR = %.0f (ไม่ได้ปรับเพื่อให้ผ่าน)\n",
           (float)TH_CHAL_SNR);

    snprintf(b, sizeof(b), "SNR %.0f / เกณฑ์ %.0f  ระดับอ้างอิง %.4f",
             lo.lastSnr, (float)TH_CHAL_SNR, lo.refBand);
    ck("การขยับเท่าแบบจำลองโบก 3 ครั้ง ถูกตรวจพบ", lo.responded, b);
    ck("ยกเลิกการแจ้งเตือนแล้ว", countAlerts(AL_RESOLVED) >= 1, "AL_RESOLVED");

    if (!shOk)
      printf("      หมายเหตุ: การขยับที่สั้นกว่านั้นตกเกณฑ์ — โหมดเงียบต้องการ\n"
             "      การเคลื่อนไหวต่อเนื่องนานกว่าโหมดที่ถามได้ ถือเป็นข้อจำกัด\n");
  }

  // ───────── ③ พัดลมหมุนอยู่ก่อนแล้ว — หลอกไม่ได้ ─────────
  printf("\n③ พัดลมหมุนตั้งแต่ก่อนล้มและหมุนต่อไป (คนไม่ขยับเลย)\n");
  printf("   นี่คือกรณีที่รหัสสุ่มเคยกันไว้ — หลักฐานทดแทนกันได้ไหม\n");
  { resetWorld(); g_quiet = true; setup();
    g_fanOn = true;                                   // เปิดพัดลมตั้งแต่ต้น
    warmup();
    seedRestZone(Z_BED, 23, 7200);
    seedRestZone(Z_SOFA, 20, 7200);
    g_canRespond = false;
    g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
    g_script.push_back({ 3.0f,   A_FALL,  Z_KITCHEN });
    g_script.push_back({ 600.0f, A_QUIET, Z_KITCHEN });  // คนนิ่ง เหลือแต่พัดลม
    runFor(500.0f); g_quiet = false;
    dumpAlerts();

    const ChallengeResult &r = challengeResult();
    snprintf(b, sizeof(b), "SNR %.0f แต่กำลัง/ตัวอย่าง %.4f เทียบระดับอ้างอิง %.4f",
             r.lastSnr, r.lastBand, r.refBand);
    ck("พัดลมที่หมุนอยู่ก่อนแล้วหลอกไม่ได้", !r.responded, b);
    ck("ยังยกระดับถึงลูกหลานตามปกติ", countAlerts(AL_FAMILY) >= 1, "AL_FAMILY");
  }

  // ───────── ④ ไม่มีคนอยู่บ้าน พัดลมหมุนอย่างเดียว — ต้องไม่เตือน ─────────
  printf("\n④ ไม่มีคนอยู่บ้าน เปิดพัดลมทิ้งไว้ 5 นาที\n");
  { resetWorld(); g_quiet = true; setup();
    g_fanOn = true;
    warmup();
    g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
    g_script.push_back({ 300.0f, A_QUIET, Z_KITCHEN });
    runFor(280.0f); g_quiet = false;
    snprintf(b, sizeof(b), "แจ้งเตือน %d ครั้ง (ควรเป็น 0)", (int)g_alerts.size());
    ck("พัดลมอย่างเดียวไม่ทำให้เตือน", g_alerts.empty(), b);
  }

  printf("\n═══════════════════════════════════════════════════════════\n");
  printf("   ผ่าน %d  ไม่ผ่าน %d\n\n", s_pass, s_fail);
  return s_fail ? 1 : 0;
}
