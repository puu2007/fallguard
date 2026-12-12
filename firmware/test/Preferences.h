// สตับ Preferences (NVS) สำหรับตรวจไวยากรณ์บนคอมพิวเตอร์
#pragma once
#include "Arduino.h"
#include <map>
#include <vector>
#include <string>

class Preferences {
public:
  bool begin(const char *, bool = false) { return true; }
  uint32_t getUInt(const char *k, uint32_t d = 0) { auto i = u.find(k); return i == u.end() ? d : i->second; }
  float getFloat(const char *k, float d = 0) { auto i = f.find(k); return i == f.end() ? d : i->second; }
  size_t getBytesLength(const char *k) { auto i = b.find(k); return i == b.end() ? 0 : i->second.size(); }
  size_t getBytes(const char *k, void *dst, size_t n) {
    auto i = b.find(k); if (i == b.end()) return 0;
    memcpy(dst, i->second.data(), n); return n;
  }
  void putUInt(const char *k, uint32_t v) { u[k] = v; }
  void putFloat(const char *k, float v) { f[k] = v; }
  void putBytes(const char *k, const void *src, size_t n) {
    b[k].assign((const uint8_t *)src, (const uint8_t *)src + n);
  }
private:
  std::map<std::string, uint32_t> u;
  std::map<std::string, float> f;
  std::map<std::string, std::vector<uint8_t>> b;
};
