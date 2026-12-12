#include "telemetry.h"
#include "habitmap.h"

static bool     s_on       = false;
static uint32_t s_lastF    = 0;
static uint32_t s_lastR    = 0;
static uint32_t s_lastS    = 0;

bool telemOn() { return s_on; }

void telemToggle() {
  s_on = !s_on;
  if (!s_on) { Serial.println(F("[telem] ปิดการส่งข้อมูล RoomView")); return; }
  Serial.println(F("[telem] เปิดการส่งข้อมูล RoomView — บรรทัดที่ขึ้นต้นด้วย # คือข้อมูล"));
  Serial.printf("#V %d %d %.2f %.2f %.2f %.2f\n",
                TELEM_VER, N_SUBC, (float)TH_TRIGGER, (float)TH_STILL,
                (float)TH_FALL_SCORE, (float)REF_TAU_S);
  telemMap();
}

void telemFrame(uint32_t t, float e, SysState st, Health h,
                uint32_t immSec, uint8_t stage) {
  if (!s_on || t - s_lastF < TELEM_FRAME_MS) return;
  s_lastF = t;
  Serial.printf("#F %lu %.3f %d %d %lu %u\n",
                (unsigned long)t, e, (int)st, (int)h,
                (unsigned long)immSec, (unsigned)stage);
}

void telemRaw(const CsiSample &s) {
  if (!s_on || s.t_ms - s_lastR < TELEM_FRAME_MS) return;
  s_lastR = s.t_ms;
  Serial.printf("#R %lu", (unsigned long)s.t_ms);
  for (int k = 0; k < N_SUBC; ++k) Serial.printf(" %u", (unsigned)s.mag2[k]);
  Serial.println();
}

void telemStats(const CsiStats &st, int zones, bool learning) {
  const uint32_t t = millis();
  if (!s_on || t - s_lastS < 1000) return;
  s_lastS = t;
  Serial.printf("#S %lu %.1f %.2f %lu %d %d %d %lu %lu\n",
                (unsigned long)t, st.rate_hz, st.jitter_ms,
                (unsigned long)st.max_gap_ms, (int)st.rssi,
                zones, learning ? 1 : 0, (unsigned long)st.total_pkts,
                (unsigned long)st.dropped);
}

void telemEvent(const EventFeatures &f, float eta, float score, bool suspect) {
  if (!s_on) return;
  // ส่งฐานของหน้าต่างออกไปด้วย เพราะ P เพียงลำพังตีความไม่ได้อีกแล้ว
  // สิ่งที่ฟังก์ชันคะแนนใช้จริงคือ P − ฐาน ผู้วิเคราะห์ปลายทางต้องเห็นทั้งสองค่า
  Serial.printf("#E %lu %.2f %.3f %.2f %.3f %.3f %.3f %d %.2f\n",
                (unsigned long)millis(), f.P, f.tau_s, f.kurt, f.still,
                eta, score, suspect ? 1 : 0, f.floor_);
}

void telemMap() {
  if (!s_on) return;
  int n = 0;
  for (int i = 0; i < MAX_CLUSTERS; ++i) if (habitCluster(i).used) n++;
  Serial.printf("#M %d\n", n);

  for (int i = 0; i < MAX_CLUSTERS; ++i) {
    const RestCluster &c = habitCluster(i);
    if (!c.used) continue;

    // ชั่วโมงที่ถูกครอบครองบ่อยที่สุด — ฝั่งรับใช้เดาว่าเป็นโซนกลางวันหรือกลางคืน
    int hPeak = -1, hMax = 0;
    for (int h = 0; h < 24; ++h)
      if (c.hourHist[h] > hMax) { hMax = c.hourHist[h]; hPeak = h; }

    Serial.printf("#C %d %lu %lu %d", i, (unsigned long)c.dwellSec,
                  (unsigned long)c.visits, hPeak);
    for (int k = 0; k < N_SUBC; ++k) Serial.printf(" %.4f", c.c[k]);
    Serial.println();
  }
}

void telemAlert(int level, const char *name) {
  if (!s_on) return;
  Serial.printf("#A %lu %d %s\n", (unsigned long)millis(), level, name);
}

void telemChallenge(int round, int asked, int count, float snr, float freq, bool pass) {
  if (!s_on) return;
  Serial.printf("#Q %lu %d %d %d %.1f %.2f %d\n",
                (unsigned long)millis(), round, asked, count, snr, freq,
                pass ? 1 : 0);
}
