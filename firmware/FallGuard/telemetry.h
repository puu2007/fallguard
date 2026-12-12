// ═══════════════════════════════════════════════════════════════════════════
//  telemetry.h — ช่องส่งข้อมูลดิบออกทาง Serial สำหรับเครื่องมือ RoomView
//
//  ปิดอยู่โดยปริยาย  กด 'v' ใน Serial Monitor เพื่อเปิด/ปิด
//  เมื่อเปิด จะพิมพ์บรรทัดที่ขึ้นต้นด้วย '#' แทรกไปกับข้อความปกติ
//  ฝั่งรับกรองเอาเฉพาะบรรทัดที่ขึ้นต้นด้วย '#' จึงอ่าน Serial Monitor
//  ไปพร้อมกันได้โดยไม่ต้องแยกพอร์ต
//
//  ⚠ สิ่งที่ข้อมูลชุดนี้ "ไม่ใช่"
//  ลิงก์เดียวระหว่างเราเตอร์กับบอร์ดไม่มีข้อมูลเชิงมุม จึงหาพิกัดของคนไม่ได้
//  ทุกค่าที่ส่งออกไปคือค่าที่ระบบวัดได้จริงเท่านั้น — ความแรงต่อ subcarrier,
//  envelope, คุณลักษณะของเหตุการณ์ และกลุ่มที่เรียนรู้ไว้
//  เครื่องมือฝั่งรับห้ามวาดสิ่งใดที่มากกว่านี้ว่าเป็นของที่ระบบ "เห็น"
//
//  รูปแบบบรรทัด (คั่นด้วยช่องว่าง)
//    #V ver nsub thTrig thStill thScore refTau     ครั้งเดียวตอนเปิด
//    #F t e state health immSec stage              ~20 Hz
//    #R t m0 m1 … m(N-1)                           ~20 Hz  |H|² ดิบ
//    #S t rate jitter gap rssi zones learning pkts  1 Hz
//    #E t P tau kurt still eta score verdict        เมื่อจบเหตุการณ์
//    #M n                                           ก่อนชุด #C
//    #C i dwellSec visits hourPeak c0 c1 … c(N-1)   หนึ่งบรรทัดต่อโซนพัก
//    #A t level name                                เมื่อมีการแจ้งเตือน
//    #Q t round asked count snr freq pass           เมื่อจบการถาม–ตอบ
// ═══════════════════════════════════════════════════════════════════════════
#pragma once
#include "config.h"
#include "csi_source.h"
#include "motion.h"
#include "states.h"

#define TELEM_VER      1
#define TELEM_FRAME_MS 50      // ~20 Hz — พอให้เห็นการล้ม (τ สั้นสุด ~0.3 วิ)

void telemToggle();                     // สลับเปิด/ปิด แล้วพิมพ์ #V ถ้าเปิด
bool telemOn();

void telemFrame(uint32_t t, float e, SysState st, Health h,
                uint32_t immSec, uint8_t stage);
void telemRaw(const CsiSample &s);
void telemStats(const CsiStats &st, int zones, bool learning);
void telemEvent(const EventFeatures &f, float eta, float score, bool suspect);
void telemMap();                        // ส่งแผนที่พฤติกรรมทั้งชุด
void telemAlert(int level, const char *name);
void telemChallenge(int round, int asked, int count, float snr, float freq, bool pass);
