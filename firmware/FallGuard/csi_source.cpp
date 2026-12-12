#include "csi_source.h"
#include <WiFi.h>
#include "esp_wifi.h"
#include "ping/ping_sock.h"

// ───────────────────────── บัฟเฟอร์วงแหวน ─────────────────────────
static CsiSample     s_ring[CSI_RING_LEN];
static volatile int  s_head = 0;      // ตำแหน่งเขียน (callback)
static volatile int  s_tail = 0;      // ตำแหน่งอ่าน (loop)
static portMUX_TYPE  s_mux = portMUX_INITIALIZER_UNLOCKED;

static CsiStats      s_st = {};
static esp_ping_handle_t s_ping = nullptr;

// ตัวสะสมสำหรับคำนวณ jitter แบบเดินหน้า
static uint32_t s_win_start_ms = 0;
static uint32_t s_win_pkts     = 0;
static double   s_dt_sum       = 0;
static double   s_dt_sq_sum    = 0;
static uint32_t s_prev_ms      = 0;

// ─────────────────────────── CSI callback ───────────────────────────
// ทำงานใน WiFi task — ต้องสั้นและห้ามบล็อก
static void csi_cb(void *ctx, wifi_csi_info_t *info) {
  if (!info || !info->buf) return;

  const int8_t *b   = info->buf;
  const int     len = info->len;

  CsiSample s;
  s.t_ms = millis();

  for (int k = 0; k < N_SUBC; ++k) {
    const int idx = subcIdx(k) * 2;
    if (idx + 1 >= len) { s.mag2[k] = 0; continue; }
#if CSI_IMAG_FIRST
    const int im = b[idx], re = b[idx + 1];
#else
    const int re = b[idx], im = b[idx + 1];
#endif
    s.mag2[k] = (uint16_t)(re * re + im * im);   // ≤ 2·127² พอดีกับ uint16
  }

  const int8_t rssi = info->rx_ctrl.rssi;

  // คิวและสถิติต้องอยู่ในล็อกเดียวกัน
  // เดิมสถิติอยู่นอกล็อก ทำให้ loop() อ่านฟิลด์ที่ callback กำลังเขียนค้างอยู่ได้
  portENTER_CRITICAL(&s_mux);
  const int next = (s_head + 1) % CSI_RING_LEN;
  if (next != s_tail) {            // ถ้าเต็ม ให้ทิ้งตัวใหม่ ดีกว่าทับตัวเก่าที่ยังไม่อ่าน
    s_ring[s_head] = s;
    s_head = next;
  } else {
    s_st.dropped++;                // นับไว้ — ผู้บริโภคตามไม่ทันคือข้อมูลด้านสุขภาพ
  }

  const uint32_t now = s.t_ms;
  if (s_prev_ms) {
    const uint32_t dt = now - s_prev_ms;
    s_dt_sum    += dt;
    s_dt_sq_sum += (double)dt * dt;
    if (dt > s_st.max_gap_ms) s_st.max_gap_ms = dt;
  }
  s_prev_ms = now;
  s_win_pkts++;
  s_st.total_pkts++;
  s_st.last_pkt_ms = now;
  s_st.rssi = rssi;
  portEXIT_CRITICAL(&s_mux);
}

// ─────────────────────────── ping session ───────────────────────────
static void on_ping_end(esp_ping_handle_t h, void *args) { (void)h; (void)args; }

static bool startPing() {
  const IPAddress gw = WiFi.gatewayIP();
  ip_addr_t target;
  memset(&target, 0, sizeof(target));
  IP_ADDR4(&target, gw[0], gw[1], gw[2], gw[3]);

  esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
  cfg.target_addr    = target;
  cfg.count          = ESP_PING_COUNT_INFINITE;
  cfg.interval_ms    = PING_INTERVAL_MS;
  cfg.timeout_ms     = 200;
  cfg.data_size      = 32;
  cfg.task_stack_size = 4096;
  cfg.task_prio      = 2;

  esp_ping_callbacks_t cbs = {};
  cbs.on_ping_end = on_ping_end;
  cbs.cb_args     = nullptr;

  if (esp_ping_new_session(&cfg, &cbs, &s_ping) != ESP_OK) return false;
  return esp_ping_start(s_ping) == ESP_OK;
}

// ต้องรื้อ session เก่าทิ้งก่อนสร้างใหม่ — เกตเวย์อาจเปลี่ยน IP หลังต่อกลับ
static void stopPing() {
  if (!s_ping) return;
  esp_ping_stop(s_ping);
  esp_ping_delete_session(s_ping);
  s_ping = nullptr;
}

// ─────────────────────────────── API ───────────────────────────────
bool csiBegin() {
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);                 // สำคัญมาก — โหมดประหยัดพลังงานทำให้ CSI ขาดช่วง
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  Serial.print("[csi] connecting");
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 30000) {
    delay(300); Serial.print('.');
  }
  Serial.println();
  if (WiFi.status() != WL_CONNECTED) { Serial.println("[csi] wifi FAILED"); return false; }

  Serial.printf("[csi] ip=%s  gw=%s  rssi=%d\n",
                WiFi.localIP().toString().c_str(),
                WiFi.gatewayIP().toString().c_str(), WiFi.RSSI());

  // ตั้งค่า CSI — ใช้ memset แล้วกำหนดทีละฟิลด์ เพื่อให้ทนต่อ ESP-IDF หลายรุ่น
  wifi_csi_config_t c;
  memset(&c, 0, sizeof(c));
  c.lltf_en          = true;    // ใช้ Legacy LTF (64 subcarrier ที่ 20 MHz)
  c.htltf_en         = false;
  c.stbc_htltf2_en   = false;
  c.ltf_merge_en     = false;
  c.channel_filter_en = false;
  c.manu_scale       = false;   // ให้ฮาร์ดแวร์ปรับสเกลเอง

  if (esp_wifi_set_csi_config(&c) != ESP_OK)      { Serial.println("[csi] cfg FAILED"); return false; }
  if (esp_wifi_set_csi_rx_cb(&csi_cb, nullptr) != ESP_OK) { Serial.println("[csi] cb FAILED"); return false; }
  if (esp_wifi_set_csi(true) != ESP_OK)           { Serial.println("[csi] enable FAILED"); return false; }

  if (!startPing()) { Serial.println("[csi] ping FAILED"); return false; }

  csiResetWindow();
  Serial.printf("[csi] running — target %.0f Hz\n", 1000.0f / PING_INTERVAL_MS);
  return true;
}

bool csiPop(CsiSample &out) {
  bool got = false;
  portENTER_CRITICAL(&s_mux);
  if (s_tail != s_head) {
    out = s_ring[s_tail];
    s_tail = (s_tail + 1) % CSI_RING_LEN;
    got = true;
  }
  portEXIT_CRITICAL(&s_mux);
  return got;
}

// คืนสำเนาที่สอดคล้องกันในตัวเอง ไม่ใช่ตัวจริงที่ callback กำลังเขียนอยู่
static CsiStats s_snap = {};

const CsiStats& csiStats() {
  uint32_t winPkts;
  double   dtSum, dtSqSum;

  portENTER_CRITICAL(&s_mux);
  s_snap  = s_st;                 // คัดลอกทั้งก้อนในจังหวะเดียว
  winPkts = s_win_pkts;
  dtSum   = s_dt_sum;
  dtSqSum = s_dt_sq_sum;
  portEXIT_CRITICAL(&s_mux);

  // คำนวณนอกล็อกเพื่อให้ช่วงที่ปิดอินเทอร์รัปต์สั้นที่สุด
  const uint32_t el = millis() - s_win_start_ms;
  s_snap.rate_hz = el > 0 ? 1000.0f * winPkts / el : 0.0f;

  if (winPkts > 1) {
    const double n    = winPkts - 1;
    const double mean = dtSum / n;
    const double var  = dtSqSum / n - mean * mean;
    s_snap.jitter_ms = var > 0 ? sqrtf((float)var) : 0.0f;
  }
  return s_snap;
}

void csiResetWindow() {
  portENTER_CRITICAL(&s_mux);
  s_win_pkts      = 0;
  s_dt_sum        = 0;
  s_dt_sq_sum     = 0;
  s_st.max_gap_ms = 0;
  // ต้องล้างด้วย ไม่งั้น dt แรกของหน้าต่างใหม่จะคร่อมรอยต่อของสองหน้าต่าง
  // แล้วรายงาน jitter สูงเกินจริงโดยไม่มีอะไรผิดจริง
  s_prev_ms       = 0;
  portEXIT_CRITICAL(&s_mux);
  s_win_start_ms  = millis();
}

// ───────────── การต่อกลับ: การรับรู้ต้องไม่ตายเพราะการรายงานตาย ─────────────
static uint32_t s_lastLinkTry = 0;
static uint32_t s_reconnects  = 0;
static bool     s_wasDown     = false;

bool     csiLinkOk()     { return WiFi.status() == WL_CONNECTED; }
uint32_t csiReconnects() { return s_reconnects; }

void csiMaintain() {
  const uint32_t now = millis();

  if (csiLinkOk()) {
    if (s_wasDown) {
      // เกตเวย์อาจเปลี่ยนไปแล้ว จึงต้องสร้าง ping session ใหม่ ไม่ใช่แค่ปล่อยไว้
      s_wasDown = false;
      s_reconnects++;
      stopPing();
      const bool ok = startPing();
      Serial.printf("[csi] Wi-Fi กลับมาแล้ว (ครั้งที่ %lu) — ping %s\n",
                    (unsigned long)s_reconnects, ok ? "เริ่มใหม่แล้ว" : "เริ่มไม่สำเร็จ");
    }
    return;
  }

  if (!s_wasDown) {
    s_wasDown = true;
    s_lastLinkTry = now;
    Serial.println(F("[csi] Wi-Fi หลุด — กำลังพยายามต่อกลับ (ยังรับรู้ต่อไม่ได้จนกว่าจะต่อได้)"));
    stopPing();
    WiFi.reconnect();
    return;
  }

  // พยายามซ้ำเป็นระยะโดยไม่บล็อก loop
  // การรีบูตยังคงเกิดได้จาก healthCheck() แต่ต้องมาทีหลังการพยายามต่อกลับเสมอ
  if (now - s_lastLinkTry >= LINK_RETRY_MS) {
    s_lastLinkTry = now;
    Serial.println(F("[csi] ลองต่อ Wi-Fi ใหม่"));
    WiFi.reconnect();
  }
}
