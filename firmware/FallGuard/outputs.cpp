#include "outputs.h"
#include "csi_source.h"
#include "habitmap.h"
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

// ═══════════════════════ ไฟแสดงสถานะ ═══════════════════════
// บอร์ด S3 เปล่า ๆ ไม่มี LED ธรรมดา มีแต่ WS2812 ดวงเดียว
// คอร์ ESP32 v3 มี neopixelWrite() มาให้แล้ว ไม่ต้องลงไลบรารีเพิ่ม
static uint8_t s_lr = 255, s_lg = 255, s_lb = 255;   // ค่าล่าสุดที่เขียนไป

void ledShow(uint8_t r, uint8_t g, uint8_t b) {
  // เขียนเฉพาะตอนค่าเปลี่ยน — neopixelWrite ปิดอินเทอร์รัปต์ชั่วขณะ
  // ถ้าเรียกทุกรอบ loop จะไปรบกวนการรับ CSI โดยไม่จำเป็น
  if (r == s_lr && g == s_lg && b == s_lb) return;
  s_lr = r; s_lg = g; s_lb = b;
#if HAS_RGB_LED
  neopixelWrite(PIN_RGB_LED, r, g, b);
#elif HAS_PLAIN_LED
  digitalWrite(PIN_LED_STATUS, (r | g | b) ? HIGH : LOW);
#else
  (void)r; (void)g; (void)b;
#endif
}

void ledBegin() {
#if HAS_RGB_LED
  pinMode(PIN_RGB_LED, OUTPUT);
#elif HAS_PLAIN_LED
  pinMode(PIN_LED_STATUS, OUTPUT);
#endif
  s_lr = s_lg = s_lb = 255;
  ledShow(0, 0, 0);
}

// สีต่อสถานะ — ความสว่างต่ำไว้ เพราะ WS2812 บนบอร์ดสว่างจ้าเกินไปในห้องนอน
struct Rgb { uint8_t r, g, b; };
static const Rgb STATE_RGB[6] = {
  {  0,  6, 24 },   // WARMUP     น้ำเงิน
  {  0, 16, 14 },   // NORMAL     เขียวอมฟ้า
  { 30, 18,  0 },   // EVENT      อำพัน
  { 34, 12,  0 },   // MONITOR    ส้ม
  { 20,  6, 34 },   // CHALLENGE  ม่วง
  { 40,  0,  4 },   // ESCALATED  แดง
};

// จังหวะกะพริบสื่อความเร่งด่วน — ช้า = ปกติ, เร็ว = กำลังเฝ้าระวัง, ค้าง = ยกระดับ
static uint32_t s_flashUntil = 0;      // โหมดกะพริบบอกจำนวน (CHAL_LED)
static int      s_flashLeft  = 0;
static uint32_t s_flashMark  = 0;
static bool     s_flashOn    = false;

bool ledBusy() { return s_flashLeft > 0 || millis() < s_flashUntil; }

void ledFlashCount(int n) {
  s_flashLeft = n * 2;                 // ติด-ดับ นับเป็นหนึ่งครั้ง
  s_flashMark = millis();
  s_flashOn   = false;
  s_flashUntil = millis() + (uint32_t)n * 700 + 400;
}

void ledTick(SysState st, Health h) {
  const uint32_t now = millis();

  // ── กะพริบบอกจำนวนครั้ง มาก่อนทุกอย่าง ──
  if (s_flashLeft > 0) {
    if (now - s_flashMark >= 350) {
      s_flashMark = now;
      s_flashOn = !s_flashOn;
      s_flashLeft--;
    }
    ledShow(s_flashOn ? 60 : 0, s_flashOn ? 60 : 0, s_flashOn ? 60 : 0);
    return;
  }

  const int idx = ((int)st >= 0 && (int)st < 6) ? (int)st : 1;
  Rgb c = STATE_RGB[idx];

  // สุขภาพผิดปกติเขียนทับสี — ผู้ใช้ต้องเห็นว่าอุปกรณ์เองมีปัญหา
  if (h == H_DEGRADED)      c = Rgb{ 34, 0, 34 };
  else if (h == H_LOW_CONF) c = Rgb{ 26, 20, 0 };

  uint32_t period;
  switch (st) {
    case S_ESCALATED: period = 0;    break;    // ค้างสว่าง
    case S_MONITOR:
    case S_CHALLENGE: period = 300;  break;    // เร็ว
    case S_EVENT:     period = 600;  break;
    default:          period = 2400; break;    // ช้ามาก ไม่รบกวนตอนกลางคืน
  }

  if (!period) { ledShow(c.r, c.g, c.b); return; }
  // ให้ติดสั้น ๆ แล้วดับยาว — กินไฟน้อยและไม่กวนสายตา
  const bool on = (now % period) < (period > 1000 ? 90 : period / 2);
  ledShow(on ? c.r : 0, on ? c.g : 0, on ? c.b : 0);
}

// ═════════════════════════════ เสียงพูด ═════════════════════════════
#if HAS_DFPLAYER
static HardwareSerial s_df(2);            // UART2

// เฟรมคำสั่ง DFPlayer: 7E FF 06 CMD 00 PH PL CKH CKL EF
static void dfCmd(uint8_t cmd, uint8_t ph, uint8_t pl) {
  uint8_t f[10] = { 0x7E, 0xFF, 0x06, cmd, 0x00, ph, pl, 0, 0, 0xEF };
  const uint16_t sum = 0xFFFF - (0xFF + 0x06 + cmd + 0x00 + ph + pl) + 1;
  f[7] = sum >> 8;
  f[8] = sum & 0xFF;
  s_df.write(f, 10);
}
#endif

bool voiceAvailable() {
#if HAS_DFPLAYER || HAS_BUZZER
  return true;
#else
  return false;
#endif
}

void voiceBegin() {
#if HAS_BUZZER
  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);
#endif
#if HAS_DFPLAYER
  s_df.begin(9600, SERIAL_8N1, PIN_DFPLAYER_RX, PIN_DFPLAYER_TX);
  delay(600);                 // โมดูลต้องใช้เวลาบูตและอ่าน SD
  dfCmd(0x06, 0x00, 24);      // ตั้งระดับเสียง 24/30 — ผู้สูงอายุมักหูตึง
  delay(120);
  Serial.println(F("[voice] DFPlayer พร้อม"));
#elif HAS_BUZZER
  Serial.println(F("[voice] มีแต่ออด"));
#else
  Serial.println(F("[voice] ไม่มีอุปกรณ์ส่งเสียง — ฟังก์ชันถาม-ตอบจะทำงานในโหมดเงียบ"));
#endif
}

void voiceBeep(int times) {
#if HAS_BUZZER
  for (int i = 0; i < times; ++i) {
    tone(PIN_BUZZER, 2200, 140);
    delay(220);
  }
  noTone(PIN_BUZZER);
#else
  // ไม่มีออด — ห้าม delay() ทิ้งเปล่า ๆ เพราะจะทำให้ CSI ที่ค้างในคิวล้น
  (void)times;
#endif
}

void voiceSpeak(uint8_t track) {
#if HAS_DFPLAYER
  dfCmd(0x03, 0x00, track);   // 0x03 = เล่นไฟล์ลำดับที่ N
  Serial.printf("[voice] track %u\n", track);
#elif HAS_BUZZER
  voiceBeep(track);
  Serial.printf("[voice] beep %u\n", track);
#else
  (void)track;                // เงียบสนิท — ไม่มีทางสื่อสารกับคนในห้อง
#endif
}

void voiceAskWave(int n) {
#if HAS_DFPLAYER
  voiceSpeak(TRK_ARE_YOU_OK);
  delay(1800);                                  // รอให้ประโยคแรกจบ
  voiceSpeak(n == 2 ? TRK_WAVE_2 : (n == 3 ? TRK_WAVE_3 : TRK_WAVE_4));
#elif HAS_BUZZER
  voiceBeep(1); delay(300); voiceBeep(n);       // บอกจำนวนด้วยเสียงบี๊บ
#elif HAS_RGB_LED && (CHAL_PROMPT == CHAL_LED)
  ledFlashCount(n);                             // บอกจำนวนด้วยการกะพริบ
#else
  (void)n;
#endif
}

// ═════════════════════════════ แจ้งเตือน ═════════════════════════════
static uint32_t s_seq = 0;

void notifyBegin() { s_seq = 0; }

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
  return "unknown";
}

bool notifySend(AlertLevel level, uint32_t immobileMs, const char *extra) {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.printf("[alert] OFFLINE — ค้างไว้: %s\n", alertName(level));
    return false;                       // ผู้เรียกมีหน้าที่เก็บไว้ส่งใหม่
  }
  const CsiStats &st = csiStats();

  // คุณภาพของหลักฐานต้องเดินทางไปกับข้อสรุปเสมอ
  // ผู้รับต้องแยกออกว่า "ระบบมั่นใจ" กับ "ระบบเดาเพราะสัญญาณแย่" ต่างกัน
  // sense_q = 1.0 เมื่ออัตราสุ่มถึงเป้า และลดลงตามจริงเมื่อรับได้ช้ากว่านั้น
  float senseQ = st.rate_hz / (1000.0f / PING_INTERVAL_MS);
  if (senseQ > 1.0f) senseQ = 1.0f;
  if (senseQ < 0.0f) senseQ = 0.0f;

  // แอปปลายทางต้องแยกออกว่า "ไม่ตอบสนอง" มาจากการถามแล้วเงียบ
  // หรือมาจากบอร์ดที่ถามไม่ได้เลย — หลักฐานสองแบบนี้หนักไม่เท่ากัน
  // ดูเหตุผลเต็มใน challenge.h  ห้ามให้ปลายทางเดาเอาจาก level อย่างเดียว
#if CHAL_PROMPT == CHAL_SILENT
  const char *promptable = "false";
#else
  const char *promptable = "true";
#endif

  char body[768];
  snprintf(body, sizeof(body),
    "{\"device\":\"%s\",\"zone\":\"%s\",\"seq\":%lu,"
    "\"level\":\"%s\",\"immobile_s\":%lu,\"prompted\":%s,"
    "\"rate_hz\":%.1f,\"jitter_ms\":%.1f,\"max_gap_ms\":%lu,\"rssi\":%d,"
    "\"dropped\":%lu,\"reconnects\":%lu,\"sense_q\":%.2f,"
    "\"rest_zones\":%d,\"learning\":%s,\"uptime_h\":%lu,\"note\":\"%s\"}",
    DEVICE_ID, ZONE_NAME, (unsigned long)(++s_seq),
    alertName(level), (unsigned long)(immobileMs / 1000), promptable,
    st.rate_hz, st.jitter_ms, (unsigned long)st.max_gap_ms, st.rssi,
    (unsigned long)st.dropped, (unsigned long)csiReconnects(), senseQ,
    habitQualifiedCount(), habitLearning() ? "true" : "false",
    (unsigned long)(habitUptimeSec() / 3600), extra ? extra : "");

  // ปลายทางที่เป็น https ต้องมีไคลเอนต์ TLS ให้ HTTPClient ไม่งั้นจะล้มเหลวเงียบ ๆ
  const bool isTls = strncmp(ALERT_URL, "https:", 6) == 0;
  WiFiClientSecure tls;
  WiFiClient       plain;
  if (isTls) {
    // setInsecure() = ไม่ตรวจใบรับรองของเซิร์ฟเวอร์
    // ยอมรับได้ในระดับต้นแบบ แต่ก่อนใช้งานจริงต้องฝัง root CA
    // และตรวจใบรับรอง มิฉะนั้นถูกดักกลางทางได้ (ดูแบบจำลองภัยคุกคาม ด่าน 5)
    tls.setInsecure();
    tls.setTimeout(5);
  }

  HTTPClient http;
  http.setTimeout(5000);
  const bool ok = isTls ? http.begin(tls, ALERT_URL) : http.begin(plain, ALERT_URL);
  if (!ok) { Serial.println(F("[alert] begin failed")); return false; }
  http.addHeader("Content-Type", "application/json");
  http.addHeader("Authorization", "Bearer " ALERT_TOKEN);

  const int code = http.POST((uint8_t*)body, strlen(body));
  http.end();

  Serial.printf("[alert] %s → HTTP %d\n", alertName(level), code);
  return code >= 200 && code < 300;
}
