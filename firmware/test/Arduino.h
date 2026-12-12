// สตับ Arduino สำหรับรันอัลกอริทึมบนคอมพิวเตอร์ (ไม่ได้ใช้ตอนคอมไพล์ลงบอร์ด)
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <string>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

extern uint32_t g_fakeMillis;
inline uint32_t millis() { return g_fakeMillis; }
inline long     random(long n) { return rand() % n; }
inline void     delay(uint32_t) {}

#define F(x) x
#define PROGMEM

struct FakeSerial {
  template <typename... A> void printf(const char *f, A... a) { std::printf(f, a...); }
  void println(const char *s = "") { std::printf("%s\n", s); }
  void print(const char *s) { std::printf("%s", s); }
};
extern FakeSerial Serial;

class String {
public:
  String(float v, int d) { char b[32]; snprintf(b, sizeof(b), "%.*f", d, v); s = b; }
  const char *c_str() const { return s.c_str(); }
private:
  std::string s;
};
