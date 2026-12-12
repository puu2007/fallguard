// สตับ HTTP สำหรับซิมูเลเตอร์ — บันทึกการเรียกแทนการส่งจริง
#pragma once
#include "Arduino.h"
#include "WiFi.h"

class WiFiClient {};
class WiFiClientSecure : public WiFiClient {
public:
  void setInsecure() {}
  void setTimeout(int) {}
};

extern int  g_httpPosts;
extern char g_lastBody[1024];

class HTTPClient {
public:
  void setTimeout(int) {}
  bool begin(WiFiClient &, const char *) { return true; }
  void addHeader(const char *, const char *) {}
  int  POST(uint8_t *b, size_t n) {
    size_t m = n < sizeof(g_lastBody) - 1 ? n : sizeof(g_lastBody) - 1;
    memcpy(g_lastBody, b, m);
    g_lastBody[m] = 0;
    g_httpPosts++;
    return g_wifiStatus == WL_CONNECTED ? 200 : -1;
  }
  void end() {}
};
