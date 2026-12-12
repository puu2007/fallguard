// ═══════════════════════════════════════════════════════════════════════════
//  sim_stream.cpp — ป้อนข้อมูลให้ RoomView โดยไม่ต้องมีบอร์ด
//
//  ใช้ "เฟิร์มแวร์ตัวเดียวกับที่จะแฟลชลงบอร์ด" (world.h ดึง FallGuard.ino
//  เข้ามาทั้งไฟล์) แล้วเดินสถานการณ์หนึ่งวันในบ้านแบบวนซ้ำ พร้อมหน่วงเวลา
//  ให้ตรงกับเวลาจริง เพื่อให้ภาพเคลื่อนไหวใน RoomView ดูเป็นธรรมชาติ
//
//  ⚠ สัญญาณที่ป้อนเข้าไปเป็นสัญญาณสังเคราะห์ ไม่ใช่ CSI จริง
//     สิ่งที่ดูได้จากตัวนี้คือ "ตรรกะของระบบทำงานถูกไหม" และ "หน้าจอใช้ได้ไหม"
//     ไม่ใช่ "ระบบจับการล้มจริงได้ไหม" — คำถามนั้นต้องใช้บอร์ดจริงเท่านั้น
//
//  คอมไพล์:
//    g++ -std=c++17 -O2 -I firmware/sim -I firmware/FallGuard \
//        firmware/sim/sim_stream.cpp -o sim_stream
//
//  ใช้งาน:
//    ./sim_stream [--speed N]        N = ตัวคูณความเร็ว (ปริยาย 3)
//    ./sim_stream --fall-at 10       โหมดสาธิต: ล้มหลังเริ่มไป 10 วินาทีจริง
//                                    แล้ว **นอนนิ่งไม่ลุกขึ้นอีกเลย**
//                                    นาฬิกาความเสี่ยงไต่บันไดจนสุด
//    ./sim_stream --fall-at 10 --repeat   ลุกขึ้นได้เอง แล้ววนรอบใหม่
// ═══════════════════════════════════════════════════════════════════════════
#include "world.h"
#include <chrono>
#include <thread>
#include <cstring>

// ───────── หน่วงเวลาให้เวลาจำลองเดินตามเวลาจริง (หารด้วยตัวคูณ) ─────────
static double                                       g_speed = 3.0;
static std::chrono::steady_clock::time_point        g_wall0;
static uint32_t                                     g_sim0 = 0;

static void pace() {
  const double simElapsed = (g_ms - g_sim0) / 1000.0 / g_speed;
  const double wallElapsed =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - g_wall0).count();
  const double ahead = simElapsed - wallElapsed;
  if (ahead > 0.002)
    std::this_thread::sleep_for(std::chrono::duration<double>(ahead));
}

// runFor ของ world.h ไม่หน่วงเวลา — ตัวนี้หน่วงให้
static void streamFor(float sec) {
  const uint32_t until = g_ms + (uint32_t)(sec * 1000);
  while (g_ms < until) { loop(); pace(); }
}

static void say(const char *s) { printf("\n### %s\n", s); fflush(stdout); }

// ───────────── ตั้งสคริปต์กิจกรรมช่วงต่อไป แล้วเดินจนจบ ─────────────
static void act(float durS, Act a, Zone z) {
  g_script.clear();
  g_segIdx = 0;
  g_segStart = g_ms;
  g_script.push_back({ durS, a, z });
  streamFor(durS);
}

// ───────────── โหมดสาธิต: ล้มหลังจากเริ่มไปแล้ว N วินาทีจริง ─────────────
//
// มีไว้ให้ RoomView แสดงเหตุการณ์ตรงเวลาที่นัดไว้ ตอนสาธิตหรือถ่ายภาพประกอบ
// สคริปต์ปกติของไฟล์นี้เดินสถานการณ์หนึ่งวันแบบวนซ้ำ กว่าจะถึงการล้มครั้งแรก
// ใช้เวลาเป็นนาที ซึ่งใช้สาธิตต่อหน้าคนไม่ได้
//
// ⚠ สิ่งที่เปลี่ยนคือ **ข้อมูลขาเข้า** เท่านั้น  ค่า P τ κ η และคะแนนรวม
//    ยังถูกคำนวณโดยอัลกอริทึมตัวจริงใน FallGuard.ino ทุกตัว
//    ไม่มีตัวเลขใดถูกแต่งขึ้นเพื่อให้กราฟสวย — ถ้าอัลกอริทึมตัดสินว่าไม่ใช่การล้ม
//    หน้าจอก็จะแสดงว่าไม่ใช่ ซึ่งเป็นสิ่งที่ควรเห็น
static void demoFall(double waitRealSec, double holdRealSec, bool repeat) {
  for (;;) {
    say("เฝ้าห้องตามปกติ");
    g_canRespond = false;
    // คูณด้วย g_speed เพื่อให้ช่วงรอเป็น "วินาทีจริง" เสมอ ไม่ว่าตั้งความเร็วเท่าไร
    act((float)(waitRealSec * g_speed), A_QUIET, Z_FLOOR);

    say("ล้มกลางห้องครัว — นอกโซนพัก");
    act(3.0f, A_FALL, Z_KITCHEN);

    g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
    g_script.push_back({ 9999.0f, A_QUIET, Z_KITCHEN });

    if (!repeat) {
      // ── ล้มแล้วไม่ลุกขึ้นอีกเลย (ค่าปริยาย) ──
      // ไม่มีการเคลื่อนไหวใด ๆ ป้อนเข้าไปอีก นาฬิกาความเสี่ยงจึงเดินขึ้นเรื่อย ๆ
      // แล้วไต่บันได 2 / 5 / 20 / 45 / 60 นาที ไปจนสุด
      //
      // กราฟจะแบนตลอดหลังยอดของการล้ม — **นั่นคือสิ่งที่ถูกต้อง**
      // ตัวเลขที่ควรจับตาคือนาฬิกาบนแผงขวา ไม่ใช่ตัวกราฟ
      say("นอนนิ่งอยู่กับพื้น ไม่ลุกขึ้นอีกเลย — นาฬิกาความเสี่ยงเริ่มเดิน");
      for (;;) { loop(); pace(); }
    }

    // ── โหมดวนซ้ำ: ลุกขึ้นได้เอง แล้วเริ่มรอบใหม่ (ต้องสั่ง --repeat) ──
    say("นอนนิ่งไม่ตอบสนอง — นาฬิกาความเสี่ยงเริ่มเดิน");
    const auto hold0 = std::chrono::steady_clock::now();
    while (s_state != S_NORMAL) {
      loop(); pace();
      const double el =
          std::chrono::duration<double>(std::chrono::steady_clock::now() - hold0).count();
      if (el >= holdRealSec) break;
    }

    say("ลุกขึ้นเดินได้ — รีเซ็ตกลับสู่ปกติ แล้วเริ่มรอบใหม่");
    act(6.0f, A_WALK, Z_FLOOR);
  }
}

int main(int argc, char **argv) {
  double fallAt = -1.0;               // < 0 = ใช้สคริปต์เต็มตามปกติ
  double hold   = 15.0;               // ใช้เฉพาะกับ --repeat
  bool   repeat = false;              // ปริยาย: ล้มแล้วไม่ลุกขึ้นอีกเลย
  for (int i = 1; i < argc; ++i) {
    if (!strcmp(argv[i], "--speed") && i + 1 < argc) g_speed = atof(argv[++i]);
    else if (!strcmp(argv[i], "--fall-at") && i + 1 < argc) fallAt = atof(argv[++i]);
    else if (!strcmp(argv[i], "--hold") && i + 1 < argc) hold = atof(argv[++i]);
    else if (!strcmp(argv[i], "--repeat")) repeat = true;
  }
  if (g_speed <= 0) g_speed = 1.0;

  srand(4242);
  buildZones();
  resetWorld();
  setup();

  g_wall0 = std::chrono::steady_clock::now();
  g_sim0  = g_ms;

  telemToggle();                       // เปิดช่องส่งข้อมูล
  say("สร้างเส้นฐานของห้อง");
  warmup();

  // ปลูกโซนพักสองแห่งให้แผนที่พฤติกรรมมีของให้ดู
  // (ในบ้านจริงใช้เวลาราวหนึ่งวัน — ที่นี่ย่นให้เหลือไม่กี่วินาที)
  say("ปลูกโซนพัก: เตียง (กลางคืน) และโซฟา (ค่ำ)");
  seedRestZone(Z_BED,  2, 30000);
  seedRestZone(Z_SOFA, 20, 12000);
  g_sim0  = g_ms;                      // ตั้งฐานเวลาใหม่หลังการย่นเวลา
  g_wall0 = std::chrono::steady_clock::now();
  telemMap();

  // นับ N วินาทีจากจุดนี้ ไม่ใช่จากตอนสั่งรัน — เพราะการสร้างเส้นฐานกับ
  // การปลูกโซนพักด้านบนไม่ถูกหน่วงเวลา มันจึงจบไปก่อนหน้านี้แล้วในพริบตา
  if (fallAt >= 0) demoFall(fallAt, hold, repeat);

  for (int cycle = 1;; ++cycle) {
    const bool responds = (cycle % 2 == 1);   // สลับ ตอบได้ / ตอบไม่ได้

    printf("\n### ── รอบที่ %d — คนที่ล้ม%s ──\n",
           cycle, responds ? "ตอบสนองได้" : "ไม่ตอบสนอง");
    fflush(stdout);

    // หมายเหตุ: ต้องมีช่วงนิ่งคั่นก่อนทุกเหตุการณ์ที่ต้องการให้ระบบวัด
    // ถ้าเดินติดกับการล้มเลย envelope จะไม่เคยกลับลงต่ำกว่าเกณฑ์
    // ระบบจะเข้า S_EVENT ตั้งแต่ตอนเดิน แล้วหน้าต่างเหตุการณ์จะไปคร่อม
    // ช่วงเดินแทนช่วงล้ม ทำให้ τ ยาวและคะแนนติดลบ
    // (นี่เป็นข้อจำกัดจริงของการตัดหน้าต่างแบบปัจจุบัน ดู HANDOFF.md ข้อ 8)
    say("นั่งพักบนโซฟา");
    g_canRespond = false;
    act(25.0f, A_QUIET, Z_SOFA);

    say("เดินไปห้องนอน");
    act(8.0f, A_WALK, Z_FLOOR);
    act(7.0f, A_QUIET, Z_FLOOR);         // ยืนนิ่งข้างเตียง

    say("นอนลงบนเตียงตามปกติ — ระบบควรได้คะแนนต่ำและไม่เตือน");
    act(6.0f, A_LIE, Z_BED);
    act(30.0f, A_QUIET, Z_BED);

    say("ลุกขึ้นเดิน");
    act(8.0f, A_WALK, Z_FLOOR);
    act(7.0f, A_QUIET, Z_FLOOR);         // หยุดยืนในครัว

    say("ล้มกลางห้องครัว — นอกโซนพัก η ควรสูง");
    g_canRespond = responds;
    act(3.0f, A_FALL, Z_KITCHEN);

    say(responds ? "นอนนิ่ง — รอให้ระบบถาม แล้วจะโบกมือตอบ"
                 : "นอนนิ่ง ไม่ตอบสนอง — ระบบควรไต่บันไดจนถึงขั้นแจ้งลูกหลาน");

    // เดินนาฬิกาความเสี่ยงจนกว่าจะกลับสู่ NORMAL หรือครบ 8 นาทีจำลอง
    const uint32_t deadline = g_ms + 8 * 60 * 1000;
    g_script.clear(); g_segIdx = 0; g_segStart = g_ms;
    g_script.push_back({ 9999.0f, A_QUIET, Z_KITCHEN });
    while (g_ms < deadline && s_state != S_NORMAL) { loop(); pace(); }

    say("ลุกขึ้นเดินได้ — รีเซ็ตกลับสู่ปกติ");
    g_canRespond = false;
    act(10.0f, A_WALK, Z_FLOOR);
  }
  return 0;
}
