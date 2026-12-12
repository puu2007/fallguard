// ═══════════════════════════════════════════════════════════════════════════
//  sim_main.cpp — ซิมูเลเตอร์ระดับระบบของ FallGuard
//
//  รันโค้ดเฟิร์มแวร์ "ชุดเดียวกับที่จะลงบอร์ด" (motion / habitmap / challenge
//  และ FallGuard.ino ทั้งไฟล์) โดยแทนเฉพาะส่วนที่เป็นฮาร์ดแวร์ —
//  ตัวรับ CSI, ลำโพง, และการส่ง HTTP
//
//  สิ่งที่ซิมูเลเตอร์นี้ทดสอบได้
//    ✔ เครื่องสถานะทั้งหมด รวมนาฬิกาความเสี่ยงและบันไดการยกระดับ
//    ✔ วงจรถาม–ตอบแบบปิด (คนจำลองตอบตามจำนวนครั้งที่อุปกรณ์ขอจริง ๆ)
//    ✔ การเรียนรู้แผนที่พฤติกรรมและการแยกล้ม/นอนด้วยค่า η
//    ✔ พฤติกรรมเมื่อเน็ตหลุดและเมื่อ CSI หยุดไหล
//
//  สิ่งที่ทดสอบไม่ได้ (ไม่มีซิมูเลเตอร์ใดทำได้)
//    ✘ การอ่าน CSI จากฮาร์ดแวร์จริง — Wokwi และ QEMU ไม่จำลองภาค PHY ของ Wi-Fi
//    ✘ อัตราสุ่มจริง jitter และ packet loss ที่เราเตอร์แต่ละรุ่นให้
//    ✘ ว่าสัญญาณ CSI จริงจากคนล้มจริงหน้าตาเหมือนที่จำลองไว้หรือไม่
//
//  คอมไพล์:
//    g++ -std=c++17 -O2 -I firmware/sim -I firmware/FallGuard \
//        firmware/sim/sim_main.cpp -o sim
// ═══════════════════════════════════════════════════════════════════════════
#include "world.h"

// ═══════════════════════════════ main ═══════════════════════════════
int main() {
  srand(4242);
  buildZones();
  char b[200];
  printf("\n╔═══════════════════════════════════════════════════════════╗\n");
  printf("║   ซิมูเลเตอร์ระดับระบบ FallGuard                          ║\n");
  printf("╚═══════════════════════════════════════════════════════════╝\n");

  // ───────────────── สถานการณ์ 1: กิจกรรมปกติ ─────────────────
  printf("\n① กิจกรรมปกติ — เดิน แล้วนั่งพัก 3 นาที\n");
  { resetWorld(); g_quiet = true; setup(); warmup();
    g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
    g_script.push_back({ 20.0f, A_WALK,  Z_KITCHEN });
    g_script.push_back({ 180.0f, A_QUIET, Z_SOFA });
    runFor(200.0f); g_quiet = false;
    snprintf(b, sizeof(b), "แจ้งเตือน %d ครั้ง", (int)g_alerts.size());
    check("ไม่มีการแจ้งเตือนผิดจากกิจกรรมปกติ", g_alerts.empty(), b);
  }

  // ───────────────── สถานการณ์ 2: ล้มแล้วลุกเองได้เร็ว ─────────────────
  printf("\n② ล้ม แล้วลุกเองได้ใน 90 วินาที (ก่อนถึงเกณฑ์ 2 นาที)\n");
  { resetWorld(); g_quiet = true; setup(); warmup();
    g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
    g_script.push_back({ 3.0f,  A_FALL,  Z_FLOOR });
    g_script.push_back({ 88.0f, A_QUIET, Z_FLOOR });
    g_script.push_back({ 30.0f, A_WALK,  Z_KITCHEN });
    runFor(125.0f); g_quiet = false;
    dumpAlerts();
    snprintf(b, sizeof(b), "แจ้งเตือน %d ครั้ง (ควรเป็น 0)", (int)g_alerts.size());
    check("ลุกเองได้ก่อนเกณฑ์ = เงียบสนิท", g_alerts.empty(), b);
  }

  // ───────────────── สถานการณ์ 3: ล้มแล้วตอบคำถามได้ ─────────────────
  printf("\n③ ล้ม นิ่ง แล้วตอบคำถามได้ (รู้สึกตัว ลุกไม่ไหว)\n");
  { resetWorld(); g_quiet = true; setup(); warmup();
    g_canRespond = true;
    g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
    g_script.push_back({ 3.0f,   A_FALL,  Z_FLOOR });
    g_script.push_back({ 400.0f, A_QUIET, Z_FLOOR });
    runFor(330.0f); g_quiet = false;
    dumpAlerts();
    printf("        อุปกรณ์พูด: ");
    for (auto &s : g_spoken) printf("[%s] ", s.c_str());
    printf("\n");
    check("มีการถามยืนยัน", countAlerts(AL_SUSPECT) >= 1, "AL_SUSPECT");
    snprintf(b, sizeof(b), "โบกไปทั้งหมด %d ครั้ง", g_wavesGiven);
    check("ระบบยกเลิกการแจ้งเตือนหลังได้คำตอบ", countAlerts(AL_RESOLVED) >= 1, b);
    check("ไม่รบกวนลูกหลานโดยไม่จำเป็น", countAlerts(AL_FAMILY) == 0, "ไม่มี notify_family");
  }

  // ───────────────── สถานการณ์ 4: ล้มแล้วไม่ตอบ (หมดสติ) ─────────────────
  printf("\n④ ล้ม แล้วไม่ตอบสนองเลย — เร่งเวลาถึง 50 นาที\n");
  { resetWorld(); g_quiet = true; setup(); warmup();
    g_canRespond = false;
    g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
    g_script.push_back({ 3.0f,    A_FALL,  Z_FLOOR });
    g_script.push_back({ 3200.0f, A_QUIET, Z_FLOOR });
    runFor(3000.0f); g_quiet = false;
    dumpAlerts();
    check("ถามยืนยันก่อน ไม่แจ้งทันที",      countAlerts(AL_SUSPECT) >= 1,     "AL_SUSPECT");
    check("บันทึกว่าไม่ตอบสนอง",             countAlerts(AL_NO_RESPONSE) >= 1, "AL_NO_RESPONSE");
    check("แจ้งลูกหลาน",                     countAlerts(AL_FAMILY) >= 1,      "AL_FAMILY");
    check("ยกระดับถึงผู้ดูแล",               countAlerts(AL_CARER) >= 1,       "AL_CARER");
    check("แนะนำให้มนุษย์โทร 1669",          countAlerts(AL_URGE_EMS) >= 1,    "AL_URGE_EMS");
    check("ไม่ยกเลิกเองโดยไม่มีคนขยับ",      countAlerts(AL_RESOLVED) == 0,    "ไม่มี resolved");
  }

  // ───────────────── สถานการณ์ 5: นอนบนเตียง หลังเรียนรู้แล้ว ─────────────────
  printf("\n⑤ นอนลงบนเตียงตอนกลางคืน (แผนที่พฤติกรรมเรียนรู้แล้ว)\n");
  { resetWorld(); g_quiet = true; setup(); warmup();
    seedRestZone(Z_BED,  23, 7200);           // เตียง
    seedRestZone(Z_SOFA, 20, 7200);           // โซฟา — ต้องมีสองแห่งจึงจะมีมาตรวัดอ้างอิง
    const int zones = habitQualifiedCount();
    g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
    g_script.push_back({ 10.0f,  A_WALK,  Z_BED });
    g_script.push_back({ 6.0f,   A_LIE,   Z_BED });   // นอนลงช้า ๆ
    g_script.push_back({ 400.0f, A_QUIET, Z_BED });
    runFor(320.0f); g_quiet = false;
    dumpAlerts();
    snprintf(b, sizeof(b), "โซนพักที่รู้จัก %d แห่ง  มาตรวัดอ้างอิง %.4f", zones, habitRefScale());
    check("เรียนรู้โซนพักได้สองแห่ง", zones >= 2, b);
    snprintf(b, sizeof(b), "แจ้งเตือน %d ครั้ง (ควรเป็น 0)", (int)g_alerts.size());
    check("นอนบนเตียงไม่ถูกตีความว่าล้ม", g_alerts.empty(), b);
  }

  // ───────────────── สถานการณ์ 6: ล้มบนพื้นข้างเตียง ─────────────────
  printf("\n⑥ ล้มบนพื้น ทั้งที่เตียงเป็นโซนพักที่รู้จักแล้ว\n");
  { resetWorld(); g_quiet = true; setup(); warmup();
    seedRestZone(Z_BED,  23, 7200);
    seedRestZone(Z_SOFA, 20, 7200);
    g_canRespond = false;
    g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
    g_script.push_back({ 3.0f,   A_FALL,  Z_FLOOR });
    g_script.push_back({ 500.0f, A_QUIET, Z_FLOOR });
    runFor(400.0f); g_quiet = false;
    dumpAlerts();
    check("ล้มนอกโซนพักถูกตรวจจับ", countAlerts(AL_SUSPECT) >= 1, "AL_SUSPECT");
    check("ยกระดับถึงลูกหลาน",      countAlerts(AL_FAMILY) >= 1,  "AL_FAMILY");
  }

  // ───────────────── สถานการณ์ 7: พัดลมเปิดตลอด ─────────────────
  printf("\n⑦ พัดลมหมุนตลอด 5 นาที ไม่มีคนอยู่\n");
  { resetWorld(); g_quiet = true; setup(); warmup();
    g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
    g_script.push_back({ 300.0f, A_FAN, Z_KITCHEN });
    runFor(290.0f); g_quiet = false;
    dumpAlerts();
    snprintf(b, sizeof(b), "แจ้งเตือน %d ครั้ง", (int)g_alerts.size());
    check("พัดลมไม่ทำให้เกิดการเตือนผิด", countAlerts(AL_FAMILY) == 0, b);
  }

  // ───────────────── สถานการณ์ 8: อุปกรณ์เอง ─────────────────
  printf("\n⑧ ความน่าเชื่อถือของอุปกรณ์ — เน็ตหลุด และ CSI หยุดไหล\n");
  { resetWorld(); g_quiet = true; setup(); warmup();
    g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
    g_script.push_back({ 600.0f, A_QUIET, Z_SOFA });

    g_wifiStatus = 0;                      // เน็ตหลุด
    runFor(30.0f);
    const int postsOffline = g_httpPosts;
    g_wifiStatus = WL_CONNECTED;           // เน็ตกลับมา
    runFor(90.0f);
    const bool resent = g_httpPosts > postsOffline;

    g_csiAlive = false;                    // CSI หยุดไหล
    const int r0 = g_restarts;
    for (int i = 0; i < 20000 && g_restarts == r0; ++i) { loop(); g_ms += 10; }
    g_quiet = false;

    snprintf(b, sizeof(b), "ส่งซ้ำหลังเน็ตกลับมา: %s", resent ? "ใช่" : "ไม่");
    check("ไม่ทิ้งเหตุการณ์ตอนออฟไลน์", resent, b);
    snprintf(b, sizeof(b), "รีบูต %d ครั้ง", g_restarts - r0);
    check("CSI ตาย → อุปกรณ์รีบูตตัวเอง ไม่ตายเงียบ", g_restarts > r0, b);
  }

  // ───────── สถานการณ์ 10: เดินอยู่แล้วล้มทันที ไม่มีช่วงเงียบคั่น ─────────
  // เคยเป็นข้อจำกัดที่ทำให้พลาดการล้มชนิดที่พบบ่อยที่สุดในบ้านจริง
  // หน้าต่างเหตุการณ์เคยไปคร่อมช่วงเดิน ได้ tau ยาวและคะแนนติดลบ
  printf("\n⑩ เดินอยู่ 20 วินาที แล้วล้มทันทีโดยไม่มีช่วงเงียบคั่น\n");
  { resetWorld(); g_quiet = true; setup(); warmup();
    seedRestZone(Z_BED,  23, 7200);
    seedRestZone(Z_SOFA, 20, 7200);
    g_canRespond = false;
    g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
    g_script.push_back({ 20.0f,  A_WALK,  Z_KITCHEN });   // เดินต่อเนื่อง
    g_script.push_back({ 3.0f,   A_FALL,  Z_FLOOR });     // ล้มทันที ไม่มีช่วงเงียบ
    g_script.push_back({ 500.0f, A_QUIET, Z_FLOOR });
    runFor(420.0f); g_quiet = false;
    dumpAlerts();
    check("เดินแล้วล้มทันทีถูกตรวจจับ", countAlerts(AL_SUSPECT) >= 1, "AL_SUSPECT");
    check("ยกระดับถึงลูกหลาน",          countAlerts(AL_FAMILY)  >= 1, "AL_FAMILY");
  }

  // ───────── สถานการณ์ 11: แผนที่พฤติกรรมต้องไม่เรียนรู้ที่เกิดเหตุ ─────────
  // ถ้าปล่อยให้เรียนรู้ ระบบจะสรุปว่าพื้นที่คนล้มคือ "โซนพัก"
  // แล้วครั้งต่อไปที่ล้มที่เดิม η จะต่ำ และจะตรวจไม่พบอีกเลย
  printf("\n⑪ ล้มแล้วนอนนิ่งนาน — พื้นที่เกิดเหตุต้องไม่กลายเป็นโซนพัก\n");
  { resetWorld(); g_quiet = true; setup(); warmup();
    seedRestZone(Z_BED,  23, 7200);
    seedRestZone(Z_SOFA, 20, 7200);
    const int zonesBefore = habitQualifiedCount();
    g_canRespond = false;
    g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
    g_script.push_back({ 3.0f,    A_FALL,  Z_FLOOR });
    g_script.push_back({ 1500.0f, A_QUIET, Z_FLOOR });    // นอนนิ่งบนพื้น 25 นาที
    g_script.push_back({ 20.0f,   A_WALK,  Z_KITCHEN });  // มีคนมาช่วยพยุงลุก
    g_script.push_back({ 200.0f,  A_QUIET, Z_SOFA });
    runFor(1600.0f); g_quiet = false;

    const int zonesAfter = habitQualifiedCount();
    snprintf(b, sizeof(b), "โซนพักก่อน %d → หลัง %d", zonesBefore, zonesAfter);
    check("พื้นที่เกิดเหตุไม่ถูกเรียนรู้เป็นโซนพัก", zonesAfter == zonesBefore, b);

    // ค่า η ของพื้นที่เกิดเหตุต้องยังสูงกว่าของโซนพักจริงอย่างชัดเจน
    //
    // เทียบกับโซนพักจริงในรอบเดียวกัน ไม่เทียบกับตัวเลขที่ตั้งขึ้นเอง
    // เพราะ η เป็นอัตราส่วนที่ขึ้นกับผังของบ้านหลังนั้น การตั้งเกณฑ์ตายตัว
    // จึงเป็นการผูกการทดสอบไว้กับโลกจำลอง ไม่ใช่กับคุณสมบัติที่ต้องการ
    auto etaAt = [&](Zone z) {
      signalFingerprintReset();
      g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
      g_script.push_back({ 60.0f, A_QUIET, z });
      const uint32_t until = g_ms + 30000;
      while (g_ms < until) { loop(); signalFingerprintAccum(); }
      float fp[N_SUBC];
      return signalFingerprintGet(fp) ? habitNovelty(fp) : -1.0f;
    };
    const float etaFloor = etaAt(Z_FLOOR);
    const float etaSofa  = etaAt(Z_SOFA);
    snprintf(b, sizeof(b), "พื้นที่เกิดเหตุ %.2f  vs  โซฟา %.2f", etaFloor, etaSofa);
    check("พื้นที่เกิดเหตุยังแปลกใหม่กว่าโซนพักจริงมาก", etaFloor > etaSofa * 4.0f, b);
  }

  // ───────── สถานการณ์ 12: คิวแจ้งเตือนตอนออฟไลน์ ต้องไม่ทับกัน ─────────
  // ของเดิมเก็บได้ระดับเดียว ระดับใหม่ทับระดับเก่า และส่งซ้ำด้วยเวลานิ่ง = 0
  printf("\n⑫ เน็ตหลุดคร่อมการยกระดับหลายขั้น\n");
  { resetWorld(); g_quiet = true; setup(); warmup();
    seedRestZone(Z_BED,  23, 7200);
    seedRestZone(Z_SOFA, 20, 7200);
    g_canRespond = false;
    g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
    g_script.push_back({ 3.0f,    A_FALL,  Z_FLOOR });
    g_script.push_back({ 3000.0f, A_QUIET, Z_FLOOR });

    g_wifiStatus = 0;                 // เน็ตหลุดตั้งแต่ก่อนถึงเกณฑ์แรก
    runFor(400.0f);                   // ผ่านทั้งขั้น suspect และขั้น family
    const int lostWhileOffline = (int)g_alerts.size();
    g_wifiStatus = WL_CONNECTED;      // เน็ตกลับมา
    runFor(60.0f);
    g_quiet = false;
    dumpAlerts();

    snprintf(b, sizeof(b), "ตอนออฟไลน์ส่งได้ %d ครั้ง หลังเน็ตกลับได้ครบ %d ครั้ง",
             lostWhileOffline, (int)g_alerts.size());
    check("เก็บได้มากกว่าหนึ่งระดับตอนออฟไลน์", (int)g_alerts.size() >= 2, b);
    check("ระดับที่หนักกว่าไม่หายไป", countAlerts(AL_FAMILY) >= 1, "AL_FAMILY มาถึง");

    // เวลานิ่งที่รายงานต้องเป็นความจริง ไม่ใช่ 0 อย่างที่โค้ดเดิมส่ง
    uint32_t maxImm = 0;
    for (auto &a : g_alerts) if (a.lvl == AL_FAMILY && a.immS > maxImm) maxImm = a.immS;
    snprintf(b, sizeof(b), "เวลานิ่งที่รายงาน %lu วินาที", (unsigned long)maxImm);
    check("เวลานิ่งที่รายงานหลังส่งซ้ำยังเป็นความจริง", maxImm >= 200, b);
  }

  // ───────── สถานการณ์ 13: ลุกขึ้นเดินระหว่างที่ระบบกำลังถาม ─────────
  // เดิมไม่มีทางออกจาก S_CHALLENGE ด้วยการเคลื่อนไหว ต้องรอวิเคราะห์จนจบ
  printf("\n⑬ ผู้ใช้ลุกขึ้นเดินระหว่างที่ระบบกำลังยืนยัน\n");
  { resetWorld(); g_quiet = true; setup(); warmup();
    seedRestZone(Z_BED,  23, 7200);
    seedRestZone(Z_SOFA, 20, 7200);
    g_canRespond = false;             // ไม่ตอบคำถาม แต่ลุกเดินเอง
    g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
    g_script.push_back({ 3.0f,   A_FALL,  Z_FLOOR });
    g_script.push_back({ 125.0f, A_QUIET, Z_FLOOR });     // นิ่งจนเลยเกณฑ์ 2 นาที
    g_script.push_back({ 60.0f,  A_WALK,  Z_KITCHEN });   // แล้วลุกขึ้นเดิน
    g_script.push_back({ 200.0f, A_QUIET, Z_SOFA });
    runFor(360.0f); g_quiet = false;
    dumpAlerts();
    check("ระบบยกเลิกเมื่อผู้ใช้ลุกเดินเอง", countAlerts(AL_RESOLVED) >= 1, "AL_RESOLVED");
    check("ไม่รบกวนลูกหลาน",                countAlerts(AL_FAMILY) == 0, "ไม่มี notify_family");
  }

  // ───────────────── งบประมาณทรัพยากร ─────────────────
  printf("\n⑨ งบประมาณหน่วยความจำแบบสถิต\n");
  {
    const size_t csiRing = sizeof(CsiSample) * CSI_RING_LEN;
    const size_t envRing = ENV_RING_LEN * 8;
    // บัฟเฟอร์ดิบ 800 ตัวถูกถอดออกแล้ว — decimate อ่านจากวงแหวนโดยตรง
    const size_t chalBuf = 200 * sizeof(float);
    // หน้าต่างวิเคราะห์เหตุการณ์: win[] + wt[] เป็น static อยู่ใน motion.cpp
    const size_t evtWin  = ENV_RING_LEN * (sizeof(float) + sizeof(uint32_t));
    const size_t habit   = sizeof(RestCluster) * MAX_CLUSTERS;
    const size_t total   = csiRing + envRing + chalBuf + evtWin + habit;
    printf("        วงแหวน CSI      %6zu ไบต์\n", csiRing);
    printf("        วงแหวน envelope %6zu ไบต์\n", envRing);
    printf("        หน้าต่างเหตุการณ์%6zu ไบต์\n", evtWin);
    printf("        บัฟเฟอร์ถาม-ตอบ %6zu ไบต์\n", chalBuf);
    printf("        แผนที่พฤติกรรม  %6zu ไบต์\n", habit);
    printf("        ─────────────────────────\n");
    printf("        รวม             %6zu ไบต์  (ESP32 มี DRAM ~320,000)\n", total);
    snprintf(b, sizeof(b), "%zu ไบต์ = %.1f%% ของ DRAM", total, total * 100.0 / 320000.0);
    check("หน่วยความจำอยู่ในงบ", total < 64000, b);
  }

  printf("\n═══════════════════════════════════════════════════════════\n");
  printf("   ผ่าน %d  ไม่ผ่าน %d\n\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
