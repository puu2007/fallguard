// ═══════════════════════════════════════════════════════════════════════════
//  outputs.h — เสียงพูดในบ้าน และการแจ้งเตือนออกนอกบ้าน
//
//  เสียง: ใช้โมดูล DFPlayer Mini (~50 บาท) เล่นไฟล์เสียงภาษาไทยจาก microSD
//         สื่อสารผ่าน UART ด้วยเฟรม 10 ไบต์ จึงไม่ต้องพึ่งไลบรารีภายนอก
//         ถ้าไม่มี DFPlayer จะถอยไปใช้ออด (บอกจำนวนครั้งด้วยจำนวนเสียงบี๊บ)
//
//  ไฟล์เสียงที่ต้องเตรียมใส่ microSD (ตั้งชื่อ 0001.mp3 … 0006.mp3)
//    1  "คุณยายคะ เป็นอะไรไหมคะ"
//    2  "ถ้าไม่เป็นอะไร ยกมือขึ้นลง สองครั้งนะคะ"
//    3  "ถ้าไม่เป็นอะไร ยกมือขึ้นลง สามครั้งนะคะ"
//    4  "ถ้าไม่เป็นอะไร ยกมือขึ้นลง สี่ครั้งนะคะ"
//    5  "รับทราบค่ะ ขอบคุณค่ะ"
//    6  "กำลังแจ้งลูกหลานให้นะคะ"
// ═══════════════════════════════════════════════════════════════════════════
#pragma once
#include "config.h"
#include "states.h"

// ── ไฟแสดงสถานะ ──
// บอร์ด S3 เปล่า ๆ มีแต่ WS2812 ดวงเดียว จึงใช้ "สี" บอกสถานะ
// และใช้ "จังหวะกะพริบ" บอกความเร่งด่วน
void ledBegin();
void ledShow(uint8_t r, uint8_t g, uint8_t b);
void ledTick(SysState st, Health h);   // เรียกทุกรอบ loop
void ledFlashCount(int n);             // กะพริบ n ครั้ง (ใช้ตอน CHAL_PROMPT == CHAL_LED)
bool ledBusy();

#define TRK_ARE_YOU_OK   1
#define TRK_WAVE_2       2
#define TRK_WAVE_3       3
#define TRK_WAVE_4       4
#define TRK_ACK          5
#define TRK_NOTIFYING    6

bool voiceAvailable();                 // บอร์ดนี้ส่งเสียงได้หรือไม่
void voiceBegin();
void voiceSpeak(uint8_t track);        // ไม่บล็อก — สั่งแล้วคืนทันที
void voiceBeep(int times);
void voiceAskWave(int n);              // ถามให้โบกมือ n ครั้ง (2–4)

// ── การแจ้งเตือน ──
// ลำดับของค่าในนี้มีความหมาย — ใช้เรียงความสำคัญตอนคิวแจ้งเตือนเต็ม
// ตัวที่มีค่ามากกว่า (ยกเว้นสองตัวท้ายที่เป็นข้อมูลสถานะ) คือเรื่องที่ด่วนกว่า
enum AlertLevel {
  AL_HEARTBEAT = 0,   // สัญญาณชีพปกติ
  AL_SUSPECT,         // สงสัย กำลังจะถาม
  AL_NO_RESPONSE,     // ถามแล้วไม่ตอบ
  AL_FAMILY,          // แจ้งลูกหลาน
  AL_CARER,           // แจ้งผู้ดูแล
  AL_URGE_EMS,        // 45 นาที — แนะนำให้มนุษย์โทร 1669
  AL_LONGLIE,         // 60 นาที — ระยะเวลานิ่งถึงเกณฑ์ของนิยาม Long Lie
  AL_RESOLVED,        // ผู้ใช้ลุกขึ้นเองแล้ว
  AL_DEGRADED         // อุปกรณ์ทำงานไม่เต็มที่
};

void notifyBegin();
const char* alertName(AlertLevel l);

// ส่ง JSON ไปยังเว็บฮุก  immobileMs = เวลานิ่งสะสม, extra = ข้อความเสริม
bool notifySend(AlertLevel level, uint32_t immobileMs, const char *extra);
