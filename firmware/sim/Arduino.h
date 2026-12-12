// สตับ Arduino สำหรับซิมูเลเตอร์ระดับระบบ (ไม่ได้ใช้ตอนคอมไพล์ลงบอร์ด)
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <string>
#include <vector>
#include <ctime>

// MinGW ไม่มี localtime_r
inline struct tm *localtime_r(const time_t *t, struct tm *r) {
  localtime_s(r, t); return r;
}

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

extern uint32_t g_ms;                 // เวลาจำลอง
inline uint32_t millis() { return g_ms; }
inline void     delay(uint32_t) {}   // ไม่เดินเวลา — ให้ csiPop เป็นแหล่งเวลาเดียว

inline long  random(long n)   { return rand() % (n > 0 ? n : 1); }
inline void  randomSeed(unsigned) {}
inline void  pinMode(int, int) {}
inline void  digitalWrite(int, int) {}
inline void  tone(int, int, int) {}
inline void  noTone(int) {}
#define OUTPUT 1
#define HIGH   1
#define LOW    0
#define SERIAL_8N1 0

#define F(x) x
#define PROGMEM

extern bool g_quiet;                  // ปิดเสียง log ของเฟิร์มแวร์เมื่อไม่ต้องการ

struct FakeSerial {
  template <typename... A> void printf(const char *f, A... a) {
    if (!g_quiet) std::printf(f, a...);
  }
  void println(const char *s = "") { if (!g_quiet) std::printf("%s\n", s); }
  void print(const char *s) { if (!g_quiet) std::printf("%s", s); }
  void print(char c)        { if (!g_quiet) std::printf("%c", c); }
  void begin(int) {}
  int  available() { return 0; }
  int  read() { return -1; }
};
extern FakeSerial Serial;

class String {
public:
  String(float v, int d) { char b[32]; snprintf(b, sizeof(b), "%.*f", d, v); s = b; }
  String(const char *p) : s(p) {}
  const char *c_str() const { return s.c_str(); }
private:
  std::string s;
};

class HardwareSerial {
public:
  HardwareSerial(int) {}
  void begin(int, int, int, int) {}
  void write(const uint8_t *, int) {}
};

extern int  g_restarts;
struct EspClass { void restart(); };
extern EspClass ESP;
inline uint32_t esp_random() { return (uint32_t)rand(); }
