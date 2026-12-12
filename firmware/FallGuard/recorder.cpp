#include "recorder.h"

#if !HAS_PSRAM || !HAS_FLASH_FS
// ───────── บอร์ดที่ไม่มี PSRAM หรือระบบไฟล์ — ทุกอย่างเป็นค่าว่าง ─────────
void recBegin() {}
void recPush(const CsiSample &) {}
void recTrigger(const char *) {}
void recNote(const char *) {}
void recTick() {}
bool recBusy() { return false; }
void recStatus() { Serial.println(F("[rec] บอร์ดนี้ไม่มี PSRAM/แฟลชสำรอง")); }
void recList() {}
void recDump(int) {}
void recErase() {}

#else
// ═══════════════════════════════════════════════════════════════════════════
#include <FFat.h>
#include "telemetry.h"   // ใช้ TELEM_VER ให้ไฟล์ที่ได้ตรงรูปแบบเดียวกับ RoomView

#define REC_HZ_ASSUMED  100
// เผื่อพื้นที่เกิน "ก่อน+หลัง" ไว้ 15 วินาที เพื่อให้ยังเก็บตัวอย่างใหม่ต่อได้
// ระหว่างที่กำลังทยอยเขียนไฟล์ โดยหัวเขียนไม่ไล่ทันช่วงที่กำลังอ่านอยู่
#define REC_MARGIN_S    15
#define REC_CAP         ((REC_PRE_S + REC_POST_S + REC_MARGIN_S) * REC_HZ_ASSUMED)

struct RecSample {
  uint32_t t_ms;
  uint16_t mag[N_SUBC];
};

static RecSample *s_ring   = nullptr;
static uint32_t   s_seq    = 0;        // จำนวนตัวอย่างที่เคยใส่มาทั้งหมด
static bool       s_ready  = false;

// สถานะการเขียน
static bool     s_armed    = false;    // กำลังรอครบช่วง POST
static uint32_t s_trigSeq  = 0;
static uint32_t s_trigMs   = 0;
static uint32_t s_dueMs    = 0;
static char     s_tag[32]  = {0};
static char     s_note[192] = {0};

static bool     s_writing  = false;
static uint32_t s_wrSeq    = 0;        // ตำแหน่งที่เขียนไปแล้ว
static uint32_t s_wrEnd    = 0;
static File     s_file;
static uint32_t s_fileNo   = 0;

// ───────────────────────────── เริ่มระบบ ─────────────────────────────
void recBegin() {
  if (!psramFound()) {
    Serial.println(F("[rec] ไม่พบ PSRAM — ตั้ง Arduino IDE เป็น PSRAM: OPI PSRAM"));
    return;
  }
  s_ring = (RecSample *)ps_malloc(sizeof(RecSample) * REC_CAP);
  if (!s_ring) {
    Serial.println(F("[rec] จอง PSRAM ไม่สำเร็จ"));
    return;
  }

  if (!FFat.begin(true)) {                 // true = ฟอร์แมตให้ถ้ายังไม่เคยใช้
    Serial.println(F("[rec] เมานต์ FFat ไม่สำเร็จ — เลือก Partition เป็น"
                     " 16M Flash (3MB APP/9.9MB FATFS) หรือยัง"));
    free(s_ring);
    s_ring = nullptr;
    return;
  }

  // หาเลขไฟล์ถัดไป
  File dir = FFat.open("/");
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    const char *n = f.name();
    if (strncmp(n, "ev_", 3) == 0) {
      const uint32_t k = strtoul(n + 3, nullptr, 10);
      if (k >= s_fileNo) s_fileNo = k + 1;
    }
    f.close();
  }
  dir.close();

  s_ready = true;
  Serial.printf("[rec] กล่องดำพร้อม — PSRAM %u KB, ว่างในแฟลช %llu KB, ไฟล์ถัดไป ev_%06lu\n",
                (unsigned)(sizeof(RecSample) * REC_CAP / 1024),
                (unsigned long long)(FFat.freeBytes() / 1024),
                (unsigned long)s_fileNo);
}

bool recBusy() { return s_writing; }

// ───────────────────────── ใส่ตัวอย่างลงวงแหวน ─────────────────────────
void recPush(const CsiSample &s) {
  if (!s_ready) return;
  RecSample &d = s_ring[s_seq % REC_CAP];
  d.t_ms = s.t_ms;
  memcpy(d.mag, s.mag2, sizeof(d.mag));
  s_seq++;
}

// ─────────────────────────── สั่งจับเหตุการณ์ ───────────────────────────
void recTrigger(const char *tag) {
  if (!s_ready || s_armed || s_writing) return;
  s_armed   = true;
  s_trigSeq = s_seq;
  s_trigMs  = millis();
  s_dueMs   = s_trigMs + (uint32_t)REC_POST_S * 1000;
  s_note[0] = 0;
  snprintf(s_tag, sizeof(s_tag), "%s", tag ? tag : "event");
  Serial.printf("[rec] จับเหตุการณ์ไว้แล้ว จะเขียนลงแฟลชอีก %d วินาที\n", REC_POST_S);
}

void recNote(const char *line) {
  if (!s_ready || !line) return;
  snprintf(s_note, sizeof(s_note), "%s", line);
}

// ─────────────────────── ทยอยเขียนลงแฟลชทีละก้อน ───────────────────────
// เขียนรวดเดียวจะค้างนานเป็นวินาที ทำให้คิว CSI ล้นและเครื่องสถานะสะดุด
// จึงเขียนครั้งละไม่กี่ร้อยบรรทัดต่อหนึ่งรอบ loop
#define REC_LINES_PER_TICK 250

void recTick() {
  if (!s_ready) return;

  // ── ครบช่วง POST แล้ว เปิดไฟล์เริ่มเขียน ──
  if (s_armed && (int32_t)(millis() - s_dueMs) >= 0) {
    s_armed = false;

    char path[32];
    snprintf(path, sizeof(path), "/ev_%06lu.txt", (unsigned long)s_fileNo);
    s_file = FFat.open(path, FILE_WRITE);
    if (!s_file) { Serial.println(F("[rec] เปิดไฟล์ไม่ได้")); return; }

    // เริ่มจากช่วงก่อนเกิดเหตุ แต่ไม่ย้อนเกินกว่าที่วงแหวนยังเก็บไว้
    const uint32_t want = (uint32_t)REC_PRE_S * REC_HZ_ASSUMED;
    s_wrSeq = s_trigSeq > want ? s_trigSeq - want : 0;
    if (s_seq > REC_CAP && s_wrSeq < s_seq - REC_CAP) s_wrSeq = s_seq - REC_CAP;
    s_wrEnd = s_seq;

    s_file.printf("#V %d %d %.2f %.2f %.2f %.2f\n", TELEM_VER, N_SUBC,
                  (float)TH_TRIGGER, (float)TH_STILL,
                  (float)TH_FALL_SCORE, (float)REF_TAU_S);
    s_file.printf("# tag=%s trig_ms=%lu pre=%ds post=%ds\n",
                  s_tag, (unsigned long)s_trigMs, REC_PRE_S, REC_POST_S);
    if (s_note[0]) s_file.printf("%s\n", s_note);

    s_writing = true;
    Serial.printf("[rec] กำลังเขียน %s (%lu ตัวอย่าง)\n",
                  path, (unsigned long)(s_wrEnd - s_wrSeq));
  }

  if (!s_writing) return;

  // ── เขียนก้อนถัดไป ──
  int n = 0;
  char line[192];
  while (s_wrSeq < s_wrEnd && n < REC_LINES_PER_TICK) {
    const RecSample &d = s_ring[s_wrSeq % REC_CAP];
    int len = snprintf(line, sizeof(line), "#R %lu", (unsigned long)d.t_ms);
    for (int k = 0; k < N_SUBC && len < (int)sizeof(line) - 8; ++k)
      len += snprintf(line + len, sizeof(line) - len, " %u", (unsigned)d.mag[k]);
    if (len < (int)sizeof(line) - 1) { line[len++] = '\n'; line[len] = 0; }
    s_file.write((const uint8_t *)line, len);
    s_wrSeq++;
    n++;
  }

  if (s_wrSeq >= s_wrEnd) {
    const size_t sz = s_file.size();
    s_file.close();
    s_writing = false;
    s_fileNo++;
    Serial.printf("[rec] เขียนเสร็จ %u KB — ว่างอีก %llu KB\n",
                  (unsigned)(sz / 1024), (unsigned long long)(FFat.freeBytes() / 1024));

    // เต็มแล้วลบไฟล์เก่าสุดทิ้ง — ระบบที่หยุดบันทึกเงียบ ๆ อันตรายกว่า
    while (true) {
      int count = 0;
      uint32_t oldest = 0xFFFFFFFF;
      File dir = FFat.open("/");
      for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
        if (strncmp(f.name(), "ev_", 3) == 0) {
          count++;
          const uint32_t k = strtoul(f.name() + 3, nullptr, 10);
          if (k < oldest) oldest = k;
        }
        f.close();
      }
      dir.close();
      if (count <= REC_MAX_FILES || oldest == 0xFFFFFFFF) break;
      char old[32];
      snprintf(old, sizeof(old), "/ev_%06lu.txt", (unsigned long)oldest);
      FFat.remove(old);
      Serial.printf("[rec] ลบไฟล์เก่า %s\n", old);
    }
  }
}

// ───────────────────────────── คำสั่งผ่าน Serial ─────────────────────────────
void recStatus() {
  if (!s_ready) { Serial.println(F("[rec] ไม่พร้อม")); return; }
  Serial.printf("[rec] วงแหวน %lu/%d ตัวอย่าง · แฟลชว่าง %llu KB จาก %llu KB\n",
                (unsigned long)(s_seq < REC_CAP ? s_seq : REC_CAP), REC_CAP,
                (unsigned long long)(FFat.freeBytes() / 1024),
                (unsigned long long)(FFat.totalBytes() / 1024));
}

void recList() {
  if (!s_ready) return;
  File dir = FFat.open("/");
  int i = 0;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    if (strncmp(f.name(), "ev_", 3) == 0)
      Serial.printf("  [%d] %s  %u KB\n", i++, f.name(), (unsigned)(f.size() / 1024));
    f.close();
  }
  dir.close();
  if (!i) Serial.println(F("  (ยังไม่มีไฟล์)"));
}

void recDump(int idx) {
  if (!s_ready) return;
  File dir = FFat.open("/");
  int i = 0;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    if (strncmp(f.name(), "ev_", 3) == 0) {
      if (i++ == idx) {
        Serial.printf("### เริ่มไฟล์ %s\n", f.name());
        while (f.available()) Serial.write(f.read());
        Serial.println(F("### จบไฟล์"));
        f.close();
        dir.close();
        return;
      }
    }
    f.close();
  }
  dir.close();
  Serial.println(F("[rec] ไม่พบไฟล์ลำดับนั้น"));
}

void recErase() {
  if (!s_ready) return;
  File dir = FFat.open("/");
  char names[REC_MAX_FILES + 8][32];
  int n = 0;
  for (File f = dir.openNextFile(); f && n < (int)(sizeof(names) / sizeof(names[0]));
       f = dir.openNextFile()) {
    if (strncmp(f.name(), "ev_", 3) == 0) snprintf(names[n++], 32, "/%s", f.name());
    f.close();
  }
  dir.close();
  for (int i = 0; i < n; ++i) FFat.remove(names[i]);
  s_fileNo = 0;
  Serial.printf("[rec] ลบแล้ว %d ไฟล์\n", n);
}

#endif  // HAS_PSRAM && HAS_FLASH_FS
