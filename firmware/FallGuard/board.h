// ═══════════════════════════════════════════════════════════════════════════
//  board.h — โปรไฟล์ฮาร์ดแวร์
//
//  แยกออกมาจาก config.h เพราะ "มีอุปกรณ์อะไรต่ออยู่บ้าง" กับ "ตั้งเกณฑ์เท่าไร"
//  เป็นคนละเรื่องกัน  ไฟล์นี้ตอบข้อแรกเท่านั้น
//
//  เลือกโปรไฟล์อัตโนมัติจากชิปที่คอมไพล์ให้ หรือกำหนดเองด้วย -DBOARD_PROFILE=n
// ═══════════════════════════════════════════════════════════════════════════
#pragma once

#define BOARD_ESP32_FULL   1   // ESP32 คลาสสิก + DFPlayer + ออด + LED ธรรมดา
#define BOARD_S3_BARE      2   // ESP32-S3 N16R8 ล้วน ๆ ไม่มีอะไรต่อเพิ่ม

#ifndef BOARD_PROFILE
  #if defined(CONFIG_IDF_TARGET_ESP32S3) || defined(ARDUINO_ESP32S3_DEV)
    #define BOARD_PROFILE BOARD_S3_BARE
  #else
    #define BOARD_PROFILE BOARD_ESP32_FULL
  #endif
#endif

// ───────────────── โหมดการถาม–ตอบ (ฟังก์ชันที่ 1) ─────────────────
// ค่านี้สำคัญที่สุดในไฟล์ เพราะมันกำหนดว่า "จุดขาย" ของโปรเจกต์
// ทำงานได้เต็มรูปหรือไม่ — อ่านหมายเหตุใน challenge.h ก่อนเปลี่ยน
#define CHAL_AUDIO         1   // พูดถามได้ → รหัสสุ่มใช้ได้เต็มรูป
#define CHAL_LED           2   // กะพริบไฟบอกจำนวน → ใช้ได้ถ้าผู้ใช้มองเห็นบอร์ด
#define CHAL_SILENT        3   // ถามไม่ได้เลย → เหลือแค่ตรวจการเคลื่อนไหวเป็นคาบ

// ═══════════════════════════════════════════════════════════════════════════
#if BOARD_PROFILE == BOARD_S3_BARE
// ───────────────────────── ESP32-S3 N16R8 ล้วน ─────────────────────────
//   Flash 16 MB · PSRAM 8 MB (OPI) · ไม่มีลำโพง ไม่มีออด ไม่มี LED ธรรมดา
//
//   ตั้งค่าใน Arduino IDE ให้ตรงสามข้อนี้ ไม่งั้นจะไม่ได้ของที่จ่ายเงินไปแล้ว
//     Board          : ESP32S3 Dev Module
//     Flash Size     : 16MB (128Mb)
//     Partition      : 16M Flash (3MB APP/9.9MB FATFS)
//     PSRAM          : OPI PSRAM
// ═══════════════════════════════════════════════════════════════════════════
  #define HAS_DFPLAYER     0
  #define HAS_BUZZER       0
  #define HAS_RGB_LED      1      // WS2812 บนบอร์ด ขับด้วย neopixelWrite() ในคอร์
  #define HAS_PLAIN_LED    0
  // ตั้ง -DHAS_PSRAM=0 ได้ตอนทดสอบบนเครื่อง ซึ่งไม่มีทั้ง PSRAM และแฟลช
  #ifndef HAS_PSRAM
  #define HAS_PSRAM        1
  #endif
  #ifndef HAS_FLASH_FS
  #define HAS_FLASH_FS     1      // FFat สำหรับกล่องดำบันทึกเหตุการณ์
  #endif

  // บอร์ด S3 แต่ละรุ่นวาง WS2812 ไม่ตรงกัน — 48 พบบ่อยที่สุด
  // ถ้าไฟไม่ติด ลอง 38 แล้วกด 'l' ใน Serial Monitor เพื่อทดสอบ
  #define PIN_RGB_LED      48

  #define CHAL_PROMPT      CHAL_SILENT

#else
// ───────────────── ESP32 คลาสสิก พร้อมอุปกรณ์ครบ (ของเดิม) ─────────────────
  #define HAS_DFPLAYER     1
  #define HAS_BUZZER       1
  #define HAS_RGB_LED      0
  #define HAS_PLAIN_LED    1
  #define HAS_PSRAM        0
  #define HAS_FLASH_FS     0

  #define PIN_DFPLAYER_TX  17
  #define PIN_DFPLAYER_RX  16
  #define PIN_BUZZER       18
  #define PIN_LED_STATUS   2

  #define CHAL_PROMPT      CHAL_AUDIO
#endif

// ───────────── ให้โค้ดเดิมที่อ้างชื่อเก่ายังคอมไพล์ผ่าน ─────────────
#ifndef USE_DFPLAYER
  #define USE_DFPLAYER     HAS_DFPLAYER
#endif
#ifndef PIN_LED_STATUS
  #define PIN_LED_STATUS   -1
#endif
#ifndef PIN_BUZZER
  #define PIN_BUZZER       -1
#endif

// ───────────────────── ความสามารถที่ได้จาก PSRAM ─────────────────────
// กล่องดำ: เก็บ CSI ดิบย้อนหลังไว้ใน PSRAM ตลอดเวลา พอเกิดเหตุการณ์
// ค่อยเทลงแฟลช  ทำให้ได้ข้อมูลของ "เหตุการณ์จริง" ซึ่งเป็นสิ่งที่โปรเจกต์
// ขาดที่สุดตอนนี้ (ดู HANDOFF.md ข้อ 8.2)
#if HAS_PSRAM
  #define REC_PRE_S        60     // เก็บย้อนหลังก่อนจุดกระตุ้น (วินาที)
  #define REC_POST_S       30     // เก็บต่อหลังจุดกระตุ้น (วินาที)
  #define REC_MAX_FILES    24     // เกินกว่านี้ลบไฟล์เก่าสุดทิ้ง
#endif
