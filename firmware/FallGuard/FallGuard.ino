// ═══════════════════════════════════════════════════════════════════════════
//  FallGuard — ระบบตรวจจับการล้มและติดตามภาวะนิ่งหลังเหตุการณ์ด้วย Wi-Fi CSI
//  โครงงานวิศวกรรมไฟฟ้า จุฬาลงกรณ์มหาวิทยาลัย
//
//  ┌─ ฟังก์ชันที่ 1 ── การยืนยันแบบถาม–ตอบด้วยท่าทาง  → challenge.cpp
//  ├─ ฟังก์ชันที่ 2 ── แผนที่พฤติกรรมส่วนบุคคล        → habitmap.cpp
//  └─ ฟังก์ชันที่ 3 ── นาฬิกาความเสี่ยง Long Lie       → ไฟล์นี้
//
//  ╔══════════════════════════════════════════════════════════════════════╗
//  ║  อุปกรณ์นี้เป็นต้นแบบเพื่อการวิจัย ไม่ใช่เครื่องมือทางการแพทย์        ║
//  ║  ไม่ทดแทนการดูแลของมนุษย์ และการตัดสินใจขั้นสุดท้ายเป็นของมนุษย์เสมอ ║
//  ╚══════════════════════════════════════════════════════════════════════╝
//
//  บอร์ดที่ใช้:  ESP32 / ESP32-S3 (Arduino IDE → Boards Manager → esp32 v3.x)
//  ไม่ต้องติดตั้งไลบรารีเพิ่ม — ใช้เฉพาะที่มากับ ESP32 core
// ═══════════════════════════════════════════════════════════════════════════
#include "config.h"
#include "csi_source.h"
#include "motion.h"
#include "habitmap.h"
#include "challenge.h"
#include "outputs.h"
#include "states.h"
#include "telemetry.h"
#include "recorder.h"
#include <WiFi.h>
#include <esp_system.h>
#include <time.h>

// ───────────────────────── เครื่องสถานะหลัก ─────────────────────────
static const char* stateName(SysState s) {
  switch (s) {
    case S_WARMUP:    return "WARMUP";
    case S_NORMAL:    return "NORMAL";
    case S_EVENT:     return "EVENT";
    case S_MONITOR:   return "POST-EVENT MONITORING";
    case S_CHALLENGE: return "VERIFICATION";
    case S_ESCALATED: return "ESCALATION";
  }
  return "?";
}

static const char* healthName(Health h) {
  return h == H_ONLINE ? "ONLINE" : (h == H_LOW_CONF ? "LOW-CONFIDENCE" : "DEGRADED");
}

static SysState s_state  = S_WARMUP;
static Health   s_health = H_ONLINE;

// ── ตัวแปรของเหตุการณ์ ──
static uint32_t s_trigMs      = 0;
static bool     s_fpArmed     = false;
static float    s_lastScore   = 0.0f;
static float    s_lastEta     = -1.0f;
static uint32_t s_quietSince  = 0;        // เวลาที่ envelope ตกลงต่ำกว่า TH_STILL
static bool     s_quietOpen   = false;    // กำลังนับความนิ่งอยู่หรือไม่
static uint32_t s_settleMs    = 0;        // จุดที่ถือว่าเหตุการณ์จบลง

// ── นาฬิกาความเสี่ยง ──
// ใช้ธงบอกว่า "ตั้งค่าแล้วหรือยัง" แทนการใช้ค่า 0 เป็นสัญลักษณ์
// millis() คืน 0 ได้จริงในวินาทีแรกหลังบูต และวนกลับมาที่ 0 ทุก ๆ 49.7 วัน
// การใช้ 0 แทน "ยังไม่ตั้ง" จึงเป็นบั๊กที่รอเวลาปรากฏตัว
static uint32_t s_immobileSince = 0;      // เวลาที่เริ่มนิ่งนอกโซนพัก
static bool     s_immobileOn    = false;
static uint32_t s_movingSince   = 0;
static bool     s_movingOn      = false;
static uint8_t  s_stageDone     = 0;      // บิตของขั้นที่แจ้งไปแล้ว
static bool     s_forceEscalate = false;  // ถามแล้วไม่ตอบ → ข้ามไปขั้นแจ้งลูกหลานทันที

// ── การติดตามการพักเพื่อสร้างแผนที่พฤติกรรม ──
static uint32_t s_restStart = 0;
static bool     s_restOpen  = false;
static uint32_t s_quarantineUntil = 0;    // ห้ามเรียนรู้โซนพักจนกว่าจะถึงเวลานี้
static bool     s_quarantineOn    = false;

// ── อื่น ๆ ──
static uint32_t s_lastHb   = 0;
static uint32_t s_lastLog  = 0;

// ── คิวแจ้งเตือนที่ค้างตอนออฟไลน์ ──
// ของเดิมเก็บได้แค่ระดับเดียว ถ้าเน็ตหลุดตอนยกระดับ ระดับใหม่จะทับระดับเก่าทิ้ง
// และตอนส่งซ้ำใส่เวลานิ่งเป็น 0 ซึ่งเป็นการรายงานข้อมูลที่ไม่จริงให้คนเอาไปตัดสินใจ
// ตอนนี้เก็บทั้งลำดับ พร้อมเวลาที่เกิดเหตุจริง แล้วคำนวณเวลานิ่ง ณ ตอนส่งสำเร็จ
struct PendingAlert {
  AlertLevel lvl;
  uint32_t   whenMs;        // เวลาที่เหตุการณ์เกิด ไม่ใช่เวลาที่ส่งได้
  uint32_t   immMs;         // เวลานิ่ง ณ ตอนที่เหตุเกิด
  char       note[48];
};
static PendingAlert s_queue[ALERT_QUEUE_DEPTH];
static int      s_qHead = 0, s_qCount = 0;

// เวลาที่ส่งระดับนั้นสำเร็จครั้งล่าสุด — ใช้ยุบการแจ้งซ้ำข้ามเหตุการณ์
static uint32_t s_lastSentMs[AL_DEGRADED + 1] = {0};
static bool     s_everSent[AL_DEGRADED + 1]   = {false};

// ───────────────────────────── ยูทิลิตี ─────────────────────────────
static uint8_t hourNow() {
  time_t t = time(nullptr);
  if (t < 1600000000) return 255;             // ยังไม่ได้ซิงก์นาฬิกา
  struct tm tmv;
  localtime_r(&t, &tmv);
  return (uint8_t)tmv.tm_hour;
}

// เวลานิ่งสะสม ณ ขณะนี้ — จุดเดียวที่คำนวณค่านี้ เพื่อให้ทุกที่รายงานตรงกัน
static uint32_t immobileMsNow(uint32_t now) {
  return s_immobileOn ? (uint32_t)(now - s_immobileSince) : 0;
}

static void queuePush(AlertLevel lvl, uint32_t whenMs, uint32_t immMs, const char *extra) {
  if (s_qCount >= ALERT_QUEUE_DEPTH) {
    // คิวเต็ม — ทิ้งตัวที่ "เก่าที่สุดและเบาที่สุด" ไม่ใช่ทิ้งตัวใหม่
    // เพราะระดับที่สูงกว่ามีความสำคัญกว่าเสมอ และเป็นสิ่งที่คนปลายทางต้องรู้
    int worst = 0;
    for (int i = 1; i < s_qCount; ++i) {
      const PendingAlert &a = s_queue[(s_qHead + i) % ALERT_QUEUE_DEPTH];
      const PendingAlert &w = s_queue[(s_qHead + worst) % ALERT_QUEUE_DEPTH];
      if (a.lvl < w.lvl) worst = i;
    }
    for (int i = worst; i < s_qCount - 1; ++i)
      s_queue[(s_qHead + i) % ALERT_QUEUE_DEPTH] =
          s_queue[(s_qHead + i + 1) % ALERT_QUEUE_DEPTH];
    s_qCount--;
  }
  PendingAlert &p = s_queue[(s_qHead + s_qCount) % ALERT_QUEUE_DEPTH];
  p.lvl = lvl; p.whenMs = whenMs; p.immMs = immMs;
  snprintf(p.note, sizeof(p.note), "%s", extra ? extra : "");
  s_qCount++;
}

static void sendOrQueue(AlertLevel lvl, uint32_t immMs, const char *extra) {
  const uint32_t now = millis();

  // ── ยุบการแจ้งระดับเดิมที่ถี่เกินไป ──
  // บิต STG_* กันการส่งซ้ำได้เฉพาะภายในเหตุการณ์เดียว
  // วงจร ล้ม → ลุก → ล้ม ซ้ำ ๆ จึงส่งได้ไม่จำกัด ซึ่งทำลายความหมายของการเตือน
  // ยกเว้น resolved และ degraded ที่เป็นข้อมูลสถานะ ไม่ใช่การเรียกร้องความสนใจ
  if (lvl != AL_RESOLVED && lvl != AL_DEGRADED && lvl != AL_HEARTBEAT &&
      s_everSent[lvl] && (uint32_t)(now - s_lastSentMs[lvl]) < ALERT_MIN_GAP_MS) {
    Serial.printf("[alert] ยุบ %s — เพิ่งส่งไปเมื่อ %lu วินาทีก่อน\n",
                  alertName(lvl), (unsigned long)((now - s_lastSentMs[lvl]) / 1000));
    return;
  }

  telemAlert((int)lvl, alertName(lvl));
  if (notifySend(lvl, immMs, extra)) {
    s_lastSentMs[lvl] = now;
    s_everSent[lvl]   = true;
  } else {
    queuePush(lvl, now, immMs, extra);
  }
}

// พยายามระบายคิวเมื่อการเชื่อมต่อกลับมา
static void queueFlush(uint32_t now) {
  while (s_qCount > 0) {
    PendingAlert &p = s_queue[s_qHead];
    // เวลานิ่งที่ส่งออกไปต้องเป็นเวลานิ่ง ณ ตอนที่ส่งจริง ไม่ใช่ตอนที่เข้าคิว
    // และไม่ใช่ 0 อย่างที่โค้ดเดิมทำ — ผู้รับแจ้งเตือนใช้ตัวเลขนี้ตัดสินใจ
    const uint32_t imm = s_immobileOn ? immobileMsNow(now)
                                      : p.immMs + (uint32_t)(now - p.whenMs);
    char note[96];
    snprintf(note, sizeof(note), "%s (ค้างในคิว %lu วินาที)",
             p.note, (unsigned long)((now - p.whenMs) / 1000));
    if (!notifySend(p.lvl, imm, note)) return;    // ยังส่งไม่ได้ เก็บไว้ก่อน
    s_lastSentMs[p.lvl] = now;
    s_everSent[p.lvl]   = true;
    s_qHead = (s_qHead + 1) % ALERT_QUEUE_DEPTH;
    s_qCount--;
  }
}

static void resetClock(const char *why) {
  if (s_state != S_NORMAL) Serial.printf("[clock] รีเซ็ต — %s\n", why);
  s_immobileSince = 0;
  s_immobileOn    = false;
  s_stageDone     = 0;
  s_forceEscalate = false;
  s_lastScore     = 0.0f;
}

// ───────────────── ประเมินคะแนนการล้ม (baseline ขั้น C) ─────────────────
// ยังไม่ใช้โครงข่ายประสาทโดยเจตนา — ตามแผนด่าน 3 ต้องพิสูจน์ด้วย ablation
// ก่อนว่าโมเดลที่ซับซ้อนกว่าช่วยจริง  คะแนนเชิงเส้นนี้อ่านออกและดีบักได้
static float fallScore(const EventFeatures &f, float eta) {
  // ── zP วัด "ความสูงเหนือฐานของตัวเอง" ไม่ใช่ความสูงสัมบูรณ์ ──
  //
  // P สัมบูรณ์ปนกันระหว่างสองเรื่อง: การเคลื่อนไหวแรงแค่ไหน กับ อยู่ใกล้เสาอากาศแค่ไหน
  // เพดาน 1.5 กันไม่ให้เทอมนี้ครอบงำคะแนน (การนอนลงแรง ๆ ใกล้เสาเคยได้ 3.36)
  // แต่เพดานอย่างเดียวไม่ได้แก้ที่ต้นเหตุ
  //
  // สิ่งที่นิยามการล้มคือ "พัลส์ที่โผล่ขึ้นมาเหนือระดับกิจกรรมที่มีอยู่ก่อน"
  // การเดินให้ยอดสูงได้เหมือนกัน แต่ยอดนั้นแทบไม่โผล่พ้นระดับการเดินของตัวมันเอง
  // การหักฐานออกจึงทำให้เทอมนี้วัดสิ่งที่ตั้งใจจะวัดจริง และทนต่อระยะห่างจากเสามากขึ้น
  //
  // ถ้าไม่หักฐาน การเปลี่ยนจาก "เดิน" เป็น "นั่งนิ่ง" จะได้คะแนนใกล้เคียงการล้ม
  // เพราะหลังเปลี่ยนมาตัดหน้าต่างที่จุดนิ่ง ทุกการหยุดเคลื่อนไหวจะถูกนำมาพิจารณาหมด
  const float prom   = f.P - f.floor_;
  const float zP     = fminf((prom - TH_TRIGGER) / TH_TRIGGER, 1.5f);
  const float zTau   = (REF_TAU_S - f.tau_s) / REF_TAU_S;      // สั้น = ล้ม
  const float zKurt  = (f.kurt - REF_KURT) / REF_KURT;         // แหลม = ล้ม
  // S ไม่อยู่ในคะแนนแล้ว — ชุดทดสอบยืนยันมาตลอดว่ามันแยกล้มจากนอนไม่ได้
  // มันย้ายไปทำหน้าที่ในชั้นเฝ้าระวังหลังเหตุการณ์แทน (ดู config.h)
  float etaHat = 0.0f;
  // หลังเปลี่ยนมาใช้ระยะโคไซนและมาตรวัดอ้างอิงที่เป็นระยะระหว่างโซนพักจริง
  // ค่า eta มีความหมายตรงตัว: eta ≈ 1 คือ "ต่างเท่าที่โซฟาต่างจากเตียง"
  // ตัวหารจึงเป็น 1 ไม่ใช่ 3 เหมือนโค้ดรุ่นแรกที่ตั้งค่าไว้ลอย ๆ
  if (eta >= 0.0f) etaHat = fminf(eta, 2.0f);                  // จบนอกโซนพัก

  const float sc = W_P * zP + W_TAU * zTau + W_KURT * zKurt + W_NOVEL * etaHat;

  Serial.printf("[score] P=%.1f ฐาน=%.1f สูงเหนือฐาน=%.1f τ=%.2fs κ=%.1f S=%.2f η=%s"
                "  →  z(%.2f, %.2f, %.2f, %.2f)  รวม %.2f\n",
                f.P, f.floor_, prom, f.tau_s, f.kurt, f.still,
                eta < 0 ? "n/a" : String(eta, 2).c_str(),
                zP, zTau, zKurt, etaHat, sc);
  telemEvent(f, eta, sc, sc >= TH_FALL_SCORE);
  return sc;
}

// ───────────── นาฬิกาความเสี่ยง — ฟังก์ชันที่ 3 ─────────────
// ผลลัพธ์ของระบบไม่ใช่ค่าไบนารี "ล้ม/ไม่ล้ม" แต่เป็นเวลาที่นิ่งอยู่นอกโซนพัก
// ชั้นล่างเงียบและแก้ตัวเองได้ ทำให้การเตือนผิดแทบไม่มีราคา
// ซึ่งเป็นเหตุผลว่าทำไมตัวจำแนกไม่จำเป็นต้องแม่นยำระดับ 97%
#define STG_CHALLENGE  0x01
#define STG_FAMILY     0x02
#define STG_CARER      0x04
#define STG_EMS        0x08
#define STG_LONGLIE    0x10

static void riskClock(uint32_t immMs) {
  if (!(s_stageDone & STG_CHALLENGE) && immMs >= CLK_CHALLENGE_MS) {
    s_stageDone |= STG_CHALLENGE;
    sendOrQueue(AL_SUSPECT, immMs, "เริ่มขั้นตอนยืนยันด้วยเสียง");
    challengeStart();
    s_state = S_CHALLENGE;
    return;
  }
  // ขั้นแจ้งลูกหลานมาได้สองทาง — ครบเวลา หรือถามแล้วไม่มีคำตอบ
  // ขั้นถัดไป (ผู้ดูแล และ 1669) ยังคงผูกกับเวลานิ่งจริงเสมอ
  if (!(s_stageDone & STG_FAMILY) && (immMs >= CLK_NOTIFY_FAMILY_MS || s_forceEscalate)) {
    s_stageDone |= STG_FAMILY;
    if (voiceAvailable()) voiceSpeak(TRK_NOTIFYING);
    sendOrQueue(AL_FAMILY, immMs, "ยกระดับถึงขั้นแจ้งลูกหลาน");
    s_state = S_ESCALATED;
  }
  if (!(s_stageDone & STG_CARER) && immMs >= CLK_NOTIFY_CARER_MS) {
    s_stageDone |= STG_CARER;
    sendOrQueue(AL_CARER, immMs, "ไม่ตอบสนอง 20 นาที");
  }
  if (!(s_stageDone & STG_EMS) && immMs >= CLK_URGE_EMS_MS) {
    s_stageDone |= STG_EMS;
    sendOrQueue(AL_URGE_EMS, immMs, "แนะนำให้มนุษย์ติดต่อ 1669");
  }
  // ขั้นนี้เคยใช้ระดับ AL_URGE_EMS ซ้ำกับขั้น 45 นาที ต่างกันแค่ข้อความ
  // ปลายทางที่อ่านเฉพาะฟิลด์ level จึงแยกสองขั้นนี้ไม่ออกเลย
  if (!(s_stageDone & STG_LONGLIE) && immMs >= CLK_LONGLIE_MS) {
    s_stageDone |= STG_LONGLIE;
    sendOrQueue(AL_LONGLIE, immMs,
                "ระยะเวลานิ่งถึงเกณฑ์ 60 นาทีของนิยาม Long Lie ที่ใช้อ้างอิง");
  }
}

// ───────────────── การติดตามการพัก (ป้อนแผนที่พฤติกรรม) ─────────────────
static void restTracker(float e) {
  // ทำงานเฉพาะตอน NORMAL — ระหว่าง S_EVENT ตัวสะสมลายนิ้วมือถูกใช้เก็บ
  // "สถานะปลายทางของเหตุการณ์" อยู่  ถ้าปล่อยให้ตัวนี้รีเซ็ตทับ ค่า η จะเพี้ยน
  if (s_state != S_NORMAL) { s_restOpen = false; return; }

  const uint32_t now = millis();

  if (e < TH_STILL) {
    if (!s_restOpen) { s_restOpen = true; s_restStart = now; signalFingerprintReset(); }
    signalFingerprintAccum();
  } else if (s_restOpen) {
    const uint32_t dwell = now - s_restStart;
    s_restOpen = false;

    // ── ช่วงกักกันหลังเหตุการณ์ ──
    // สถานการณ์ที่ต้องกันให้ได้: ล้มบนพื้นห้องน้ำ นอนนิ่งเป็นชั่วโมง
    // ถ้าปล่อยให้บันทึกตามปกติ ระบบจะสรุปว่าพื้นห้องน้ำคือโซนพัก
    // แล้วครั้งหน้าที่ล้มที่เดิม η จะต่ำ และระบบจะตรวจไม่พบอีกเลย
    // ความผิดพลาดชนิดนี้ยิ่งเกิดยิ่งฝังลึก จึงต้องกันที่ต้นทาง ไม่ใช่แก้ทีหลัง
    if (s_quarantineOn) {
      if ((int32_t)(now - s_quarantineUntil) < 0) {
        Serial.printf("[habit] ไม่บันทึกการพัก %lu วิ — อยู่ในช่วงกักกันหลังเหตุการณ์\n",
                      (unsigned long)(dwell / 1000));
        return;
      }
      s_quarantineOn = false;
    }

    float fp[N_SUBC];
    if (dwell >= REST_MIN_DWELL_MS && signalFingerprintGet(fp))
      habitObserveRest(fp, dwell, hourNow());
  }
}

// ─────────────────────── ตรวจสุขภาพของอุปกรณ์เอง ───────────────────────
static void healthCheck() {
  const CsiStats &st = csiStats();
  const uint32_t stale = millis() - st.last_pkt_ms;

  Health h = H_ONLINE;
  if (stale > CSI_STALL_WARN_MS)      h = H_DEGRADED;
  else if (st.rate_hz < MIN_RATE_HZ)  h = H_LOW_CONF;

  if (h != s_health) {
    s_health = h;
    Serial.printf("[health] → %s (rate %.1f Hz, stale %lu ms)\n",
                  healthName(h), st.rate_hz, (unsigned long)stale);
    if (h == H_DEGRADED) sendOrQueue(AL_DEGRADED, 0, "CSI หยุดไหล");
  }

  // ระบบเฝ้าระวังที่ตายเงียบอันตรายกว่าการไม่มีระบบเลย — ยอมรีบูตดีกว่าปล่อยค้าง
  //
  // แต่การรีบูตต้องเป็นทางเลือกสุดท้ายเสมอ ไม่ใช่ปฏิกิริยาแรกต่อการที่เน็ตหลุด
  // csiMaintain() จะพยายามต่อกลับทุก 15 วินาที เกณฑ์นี้จึงยืดเป็น 3 นาที
  // เพื่อให้ได้ลองราว 11 ครั้งก่อน — เน็ตหลุดชั่วคราวไม่ควรทำให้อุปกรณ์รีบูต
  if (stale > CSI_STALL_DIE_MS) {
    Serial.println(F("[health] CSI ตายนานเกินไปแม้พยายามต่อกลับแล้ว — รีบูต"));
    habitMaybeSave();
    delay(200);
    ESP.restart();
  }
}

// ═════════════════════════════ setup ═════════════════════════════
void setup() {
  Serial.begin(SERIAL_BAUD);
  delay(400);
  Serial.println(F("\n╔══════════════════════════════════════════════╗"));
  Serial.println(F("║  FallGuard — Wi-Fi CSI Fall Detection        ║"));
  Serial.println(F("║  ต้นแบบเพื่อการวิจัย ไม่ใช่เครื่องมือแพทย์    ║"));
  Serial.println(F("╚══════════════════════════════════════════════╝"));

  ledBegin();
  randomSeed(esp_random());

  voiceBegin();
  notifyBegin();

  if (!csiBegin()) {
    Serial.println(F("[boot] เริ่ม CSI ไม่สำเร็จ — รีบูตใน 5 วินาที"));
    delay(5000);
    ESP.restart();
  }

  configTime(7 * 3600, 0, "pool.ntp.org", "time.nist.gov");   // เขตเวลาไทย UTC+7
  signalBegin();
  habitBegin();
  challengeBegin();
  recBegin();

  // ล้างสถานะนาฬิกาให้หมด — ธง s_forceEscalate ที่ค้างจากรอบก่อน
  // ทำให้ยกระดับทันทีตั้งแต่วินาทีแรกโดยที่เวลานิ่งยังเป็นศูนย์
  s_immobileSince = 0;
  s_immobileOn    = false;
  s_movingSince   = 0;
  s_movingOn      = false;
  s_stageDone     = 0;
  s_forceEscalate = false;
  s_lastScore     = 0.0f;
  s_quietOpen     = false;
  s_settleMs      = 0;
  s_restOpen      = false;
  s_quarantineOn  = false;
  s_qHead = 0; s_qCount = 0;
  for (int i = 0; i <= AL_DEGRADED; ++i) { s_lastSentMs[i] = 0; s_everSent[i] = false; }

  s_state  = S_WARMUP;
  s_lastHb = millis();
  Serial.println(F("[boot] กำลังสร้างเส้นฐานของห้อง — อย่าเพิ่งเดินผ่าน 15 วินาที"));
}

// ═════════════════════════════ loop ═════════════════════════════
void loop() {
  // ── 1. ดูดตัวอย่าง CSI ทั้งหมดที่ค้างอยู่ ──
  CsiSample s;
  float e = signalEnvelopeNow();
  bool gotSample = false;
  while (csiPop(s)) { e = signalUpdate(s); recPush(s); gotSample = true; }
  if (gotSample) telemRaw(s);

  const uint32_t now = millis();

  // ── 2. ติดตามการพัก การเคลื่อนไหวต่อเนื่อง และความนิ่ง ──
  restTracker(e);
  if (e > TH_TRIGGER * 0.5f) { if (!s_movingOn) { s_movingOn = true; s_movingSince = now; } }
  else                       { s_movingOn = false; s_movingSince = 0; }

  // ตัวนับความนิ่ง — ใช้หาจุดจบของเหตุการณ์
  if (e < TH_STILL) { if (!s_quietOpen) { s_quietOpen = true; s_quietSince = now; } }
  else              { s_quietOpen = false; }

  // เส้นฐานปรับตัวได้เฉพาะตอนที่ระบบเชื่อว่าห้องอยู่ในภาวะปกติเท่านั้น
  // ถ้าล้มแล้วนอนนิ่งอยู่ ระบบยังอยู่ใน MONITOR/ESCALATED เส้นฐานจึงถูกแช่แข็งไว้
  // ไม่งั้นสภาพ "มีคนนอนกับพื้น" จะถูกกลืนเป็นสภาพปกติของห้องภายในไม่กี่นาที
  signalBaselineFreeze(s_state != S_NORMAL && s_state != S_WARMUP);

  // ── 3. เครื่องสถานะหลัก ──
  switch (s_state) {

    case S_WARMUP:
      if (signalBaselineReady()) {
        s_state = S_NORMAL;
        Serial.println(F("[state] เส้นฐานพร้อม → NORMAL"));
        voiceBeep(1);
      }
      break;

    case S_NORMAL:
      if (e > TH_TRIGGER) {
        s_trigMs  = now;
        s_fpArmed = false;
        s_settleMs = 0;
        s_state   = S_EVENT;
        Serial.printf("[state] เหตุการณ์ที่ e=%.1f σ → EVENT (รอจนกว่าจะนิ่ง)\n", e);
        recTrigger("event");        // สั่งกล่องดำเก็บช่วงนี้ไว้
      }
      break;

    case S_EVENT: {
      // ── รอจนกว่าเหตุการณ์จะ "จบลง" จริง แทนการนับถอยหลังตายตัวจากจุดกระตุ้น ──
      // การล้มคือแรงกระแทกครั้งสุดท้ายก่อนที่การเคลื่อนไหวจะหยุด จุดจบจึงคือจุดที่นิ่ง
      // ของเดิมปิดหน้าต่างที่ 5.5 วินาทีหลังจุดกระตุ้นไม่ว่าจะเกิดอะไรขึ้น
      // ถ้ามีการเดินนำหน้า หน้าต่างจะไปคร่อมช่วงเดิน แล้วพลาดการล้มที่ตามมา
      if (!s_settleMs && s_quietOpen && (uint32_t)(now - s_quietSince) >= EVT_QUIET_MS)
        s_settleMs = s_quietSince;

      // เริ่มเก็บลายนิ้วมือเมื่อนิ่งลงแล้ว เพื่อดูว่า "จบลงตรงไหน"
      if (!s_fpArmed && s_settleMs) { signalFingerprintReset(); s_fpArmed = true; }
      if (s_fpArmed && e < TH_STILL) signalFingerprintAccum();

      // ── ยังเคลื่อนไหวต่อเนื่องไม่หยุด: เลื่อนจุดอ้างอิงไปข้างหน้า ไม่ใช่ล้มเลิก ──
      // ถ้าล้มเลิกแล้วกลับไป NORMAL ระบบจะกระตุ้นใหม่ทันทีเพราะยังเคลื่อนไหวอยู่
      // ผลคือ "การเดินจะถูกวิเคราะห์หรือไม่" ขึ้นกับว่าเส้นแบ่งเวลาไปตกตรงไหนพอดี
      // ซึ่งเป็นพฤติกรรมที่ขึ้นกับจังหวะโดยบังเอิญล้วน ๆ (พบจากการทดสอบข้อ ⑬)
      //
      // การเลื่อนจุดอ้างอิงทำให้หน้าต่างสุดท้ายคร่อม "ช่วงที่การเคลื่อนไหวหยุดลง" เสมอ
      // ไม่ว่าจะเดินมานานแค่ไหนก่อนหน้านั้น ซึ่งตรงกับนิยามของเหตุการณ์ที่เราสนใจ
      //
      // และตัวคัดแยกว่าอันไหนคือการล้ม เป็นหน้าที่ของฟังก์ชันคะแนน ไม่ใช่ของตัวตัดหน้าต่าง
      // ตัวตัดหน้าต่างมีหน้าที่เดียวคือส่งทุกการเปลี่ยนผ่าน "เคลื่อนไหว → นิ่ง" ให้พิจารณา
      if (!s_settleMs && (uint32_t)(now - s_trigMs) >= EVT_MAX_MS) {
        s_trigMs = now - EVT_PRE_MS;
        recTrigger("still-moving");
      }

      // นิ่งแล้ว และเก็บช่วงวัดความนิ่งหลังเหตุการณ์ครบแล้ว จึงค่อยวิเคราะห์
      if (s_settleMs && (uint32_t)(now - s_settleMs) >= (uint32_t)(EVT_POST_MS + EVT_SETTLE_MS)) {
        const EventFeatures f = signalEventFeatures(s_trigMs, s_settleMs);
        float fp[N_SUBC];
        s_lastEta = signalFingerprintGet(fp) ? habitNovelty(fp) : -1.0f;

        if (!f.valid) { s_state = S_NORMAL; break; }
        s_lastScore = fallScore(f, s_lastEta);

        if (s_lastScore >= TH_FALL_SCORE) {
          // นาฬิกาเริ่มนับจากจุดที่ "เริ่มนิ่ง" ไม่ใช่จากตอนที่วิเคราะห์เสร็จ
          // ไม่งั้นเวลานิ่งที่รายงานจะต่ำกว่าความจริงราว 6 วินาทีเสมอ
          s_immobileSince = s_settleMs;
          s_immobileOn    = true;
          s_stageDone = 0;
          s_state = S_MONITOR;
          Serial.printf("[state] คะแนน %.2f ≥ %.2f → POST-EVENT MONITORING "
                        "(นาฬิกาเริ่มเดิน)\n", s_lastScore, (float)TH_FALL_SCORE);
        } else {
          s_state = S_NORMAL;
          Serial.printf("[state] คะแนน %.2f < %.2f → กลับสู่ NORMAL "
                        "(น่าจะเป็นการนอนหรือกิจกรรมปกติ)\n",
                        s_lastScore, (float)TH_FALL_SCORE);
        }
      }
      break;
    }

    case S_MONITOR:
    case S_ESCALATED: {
      // ทางกลับ — ถ้าผู้ใช้ลุกขึ้นเองและเคลื่อนไหวต่อเนื่อง 3 วินาที ถือว่าจบ
      if (s_movingOn && (uint32_t)(now - s_movingSince) > 3000) {
        const uint32_t imm = immobileMsNow(now);
        if (s_stageDone) sendOrQueue(AL_RESOLVED, imm, "ผู้ใช้ลุกขึ้นเองแล้ว");
        resetClock("ผู้ใช้เคลื่อนไหวต่อเนื่อง");
        s_quarantineUntil = now + REST_QUARANTINE_MS;
        s_quarantineOn    = true;
        s_state = S_NORMAL;
        break;
      }
      riskClock(immobileMsNow(now));
      break;
    }

    case S_CHALLENGE: {
      // ทางออกที่ขาดหายไป — ถ้าผู้ใช้ลุกขึ้นเดินระหว่างที่ระบบกำลังถาม
      // หลักฐานนี้หนักแน่นกว่าผลของการวิเคราะห์คำตอบมาก ไม่ควรบังคับให้รอจนจบ
      // ทุกสถานะที่ไม่ใช่สถานะสุดท้ายต้องมีทางกลับสู่ปกติเสมอ
      if (s_movingOn && (uint32_t)(now - s_movingSince) > 3000) {
        const uint32_t imm = immobileMsNow(now);
        sendOrQueue(AL_RESOLVED, imm, "ผู้ใช้ลุกขึ้นเดินระหว่างการยืนยัน");
        resetClock("ผู้ใช้เคลื่อนไหวต่อเนื่องระหว่างการยืนยัน");
        s_quarantineUntil = now + REST_QUARANTINE_MS;
        s_quarantineOn    = true;
        challengeBegin();                 // ยกเลิกลำดับถาม–ตอบที่ค้างอยู่
        s_state = S_NORMAL;
        break;
      }
      if (challengeTick()) {
        const ChallengeResult &r = challengeResult();
        telemChallenge(r.roundsRun, r.lastAsked, r.lastCount,
                       r.lastSnr, r.lastFreq, r.responded);
        const uint32_t imm = immobileMsNow(now);
        if (r.responded) {
          // โหมดเงียบยืนยันได้แค่ว่า "มีการเคลื่อนไหวเป็นจังหวะที่เพิ่งเริ่ม"
          // ไม่ได้ยืนยันว่าคนได้ยินคำขอแล้วทำตาม ข้อความที่ส่งออกต้องตรงตามนั้น
          const char *why = r.prompted
              ? "ตอบสนองต่อการยืนยันด้วยท่าทาง"
              : "พบการเคลื่อนไหวเป็นจังหวะที่เพิ่งเริ่ม (โหมดเงียบ ไม่ได้ถาม)";
          sendOrQueue(AL_RESOLVED, imm, why);
          resetClock(why);
          s_quarantineUntil = now + REST_QUARANTINE_MS;
          s_quarantineOn    = true;
          s_state = S_NORMAL;
        } else {
          // ไม่ตอบ = หลักฐานหนักขึ้นมาก → ข้ามไปขั้นแจ้งลูกหลานทันที
          //
          // ตั้งเป็น "ธง" ไม่ใช่การเลื่อนนาฬิกา ด้วยเหตุผลสองข้อ
          //   1. เวลานิ่งที่รายงานออกไปยังเป็นเวลาจริง ซึ่งผู้รับแจ้งเตือน
          //      เอาไปใช้ตัดสินใจ ถ้าปลอมให้ดูนานกว่าจริงจะเป็นการให้ข้อมูลผิด
          //   2. การเลื่อน timestamp ต้องมี guard กันค่าติดลบเสมอ และ guard นั้นเอง
          //      ทำให้พฤติกรรมขึ้นกับ uptime — ซิมูเลเตอร์กับบอร์ดจริงจะไม่ตรงกัน
          sendOrQueue(AL_NO_RESPONSE, imm, "ไม่ตอบสนองการยืนยัน");
          Serial.println(F("[state] ไม่ตอบสนอง → ข้ามไปขั้นแจ้งลูกหลาน"));
          s_forceEscalate = true;
          s_state = S_MONITOR;
        }
      }
      break;
    }
  }

  // ── 4. สุขภาพอุปกรณ์ สัญญาณชีพ และการบันทึก ──
  csiMaintain();                   // ต่อ Wi-Fi กลับ ก่อนที่ healthCheck จะคิดจะรีบูต
  healthCheck();

  if ((uint32_t)(now - s_lastHb) >= HEARTBEAT_MS) {
    s_lastHb = now;
    notifySend(AL_HEARTBEAT, immobileMsNow(now), healthName(s_health));
    csiResetWindow();
  }
  if (s_qCount && csiLinkOk()) queueFlush(now);

  habitMaybeSave();

  // ไฟสถานะ — สีบอกสถานะ จังหวะกะพริบบอกความเร่งด่วน
  ledTick(s_state, s_health);
  recTick();                       // ทยอยเขียนกล่องดำลงแฟลชทีละก้อน

  telemFrame(now, e, s_state, s_health,
             immobileMsNow(now) / 1000, s_stageDone);
  telemStats(csiStats(), habitQualifiedCount(), habitLearning());

  if (now - s_lastLog >= LOG_EVERY_MS) {
    s_lastLog = now;
    const CsiStats &st = csiStats();
    Serial.printf("[%-22s|%-14s] e=%5.1fσ  %5.1fHz  jit %4.1fms  gap %4lums  "
                  "rssi %d  โซนพัก %d%s",
                  stateName(s_state), healthName(s_health), e,
                  st.rate_hz, st.jitter_ms, (unsigned long)st.max_gap_ms, st.rssi,
                  habitQualifiedCount(), habitLearning() ? " [เรียนรู้]" : "");
    if (s_immobileOn) Serial.printf("  ⏱ นิ่งมาแล้ว %lu วินาที",
                                    (unsigned long)(immobileMsNow(now) / 1000));
    Serial.println();
  }

  // ── 5. คำสั่งผ่าน Serial สำหรับทดสอบ (ด่าน 5: ตั้งใจทำให้พัง) ──
  if (Serial.available()) {
    const char c = Serial.read();
    if (c == 'm') { habitDump(); telemMap(); }
    if (c == 'v') telemToggle();
    if (c == 'l') { ledShow(60, 60, 60); delay(400); ledShow(0, 0, 0);
                    Serial.println(F("[test] ไฟควรสว่างขาวสั้น ๆ — ไม่ติดให้แก้ PIN_RGB_LED ใน board.h")); }
    if (c == 'R') { recStatus(); recList(); }
    if (c == 'X') recErase();
    if (c == 'D') { delay(60); int ix = 0;
                    while (Serial.available()) { const char d = Serial.read();
                      if (d >= '0' && d <= '9') ix = ix * 10 + (d - '0'); }
                    recDump(ix); }
    if (c == 'c') { challengeStart(); s_state = S_CHALLENGE; }
    if (c == 'f') { s_immobileSince = now; s_immobileOn = true;
                    s_stageDone = 0; s_state = S_MONITOR;
                    Serial.println(F("[test] จำลองการล้ม")); }
    if (c == 'r') { resetClock("คำสั่งทดสอบ"); s_state = S_NORMAL; }
    // ── สองคำสั่งสำหรับสอบเทียบบนบอร์ดจริง ──
    // ค่า e ที่เห็นเป็นอัตราส่วน มันดูปกติได้ทั้งที่ตัวหารผิด
    // จึงต้องมีทางมองตัวหารตรง ๆ และมีทางวัดมันใหม่
    if (c == 'n') {
      float sig[N_SUBC];
      const float mean = signalNoiseFloor(sig, N_SUBC);
      Serial.printf("[floor] เฉลี่ย %.2f  |  e ตอนนี้ %.2f σ\n", mean, signalEnvelopeNow());
      Serial.print(F("[floor] ต่อ subcarrier:"));
      for (int i = 0; i < N_SUBC; ++i) Serial.printf(" %.2f", sig[i]);
      Serial.println();
      Serial.println(F("[floor] ถ้าเดินไปมาแล้ว e ยังราว 1.0 แปลว่าพื้นถูกวัดตอนห้องไม่นิ่ง"));
      Serial.println(F("[floor] ออกจากห้องแล้วกด 'b' เพื่อวัดพื้นใหม่"));
    }
    if (c == 'b') {
      // 3000 ตัวอย่าง ≈ 30 วินาทีที่ 100 Hz
      signalCalibrateNoiseFloor(3000);
      resetClock("สอบเทียบพื้นสัญญาณรบกวนใหม่");
      s_state = S_WARMUP;
      Serial.println(F("[floor] เริ่มสอบเทียบพื้นใหม่ 30 วินาที — ออกจากห้องหรืออยู่นิ่งสนิท"));
      Serial.println(F("[floor] ครบแล้วกด 'n' ดูผล จากนั้นเดินไปมาแล้วกด 'n' ซ้ำเทียบกัน"));
    }
    if (c == 'h') { const CsiStats &st = csiStats();
                    Serial.printf("[test] pkts %lu  rate %.1f  jitter %.1f  maxgap %lu\n",
                                  (unsigned long)st.total_pkts, st.rate_hz,
                                  st.jitter_ms, (unsigned long)st.max_gap_ms); }
  }

  delay(2);
}
