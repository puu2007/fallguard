// สตับเครือข่ายสำหรับซิมูเลเตอร์
#pragma once
#include "Arduino.h"

#define WL_CONNECTED 3
#define WIFI_STA     1

extern int g_wifiStatus;      // ซิมสลับค่านี้เพื่อจำลองเน็ตหลุด

class IPAddressStub {
public:
  const char *toString() const { return "192.168.1.50"; }
  uint8_t operator[](int) const { return 1; }
};

class WiFiClass {
public:
  void mode(int) {}
  void setSleep(bool) {}
  void begin(const char *, const char *) {}
  int  status() { return g_wifiStatus; }
  IPAddressStub localIP()   { return IPAddressStub(); }
  IPAddressStub gatewayIP() { return IPAddressStub(); }
  int RSSI() { return -52; }
};
extern WiFiClass WiFi;

inline void configTime(long, int, const char *, const char * = nullptr) {}
