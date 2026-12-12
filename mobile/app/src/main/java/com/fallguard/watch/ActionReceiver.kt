package com.fallguard.watch

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import org.json.JSONObject

/**
 * ปุ่ม "รับทราบ" บนใบแจ้งเตือน
 *
 * ทำไมต้องกดจากใบแจ้งเตือนได้เลย โดยไม่ต้องเปิดแอป
 * เพราะช่วงเวลาที่มีค่าที่สุดคือสิบวินาทีแรกหลังเสียงดัง คนที่เพิ่งตื่น
 * ควรบอกคนอื่นในครอบครัวได้ทันทีว่า "ฉันรับเรื่องแล้ว" ก่อนจะไปหาแว่น
 *
 * ⚠ นี่คือการ "รับทราบ" ไม่ใช่การ "ปิดเสียง" มันบันทึกชื่อคนที่รับผิดชอบ
 *   ลงเซิร์ฟเวอร์ แล้วทุกเครื่องในครอบครัวเห็นพร้อมกัน
 *   ในระบบนี้ไม่มีการเงียบที่ไม่มีใครรับผิดชอบ
 */
class ActionReceiver : BroadcastReceiver() {

    companion object {
        const val ACTION_ACK = "com.fallguard.watch.ACK"
    }

    override fun onReceive(ctx: Context, intent: Intent) {
        if (intent.action != ACTION_ACK) return

        // เก็บใบแจ้งเตือนทันทีเพื่อให้ผู้ใช้รู้ว่าการกดมีผล
        // ไม่ต้องรอเซิร์ฟเวอร์ตอบ — ถ้าส่งไม่สำเร็จ สแนปช็อตรอบถัดไป
        // จะพาใบเดิมกลับมาเอง ซึ่งเป็นพฤติกรรมที่ถูกต้อง
        Alerts.cancel(ctx, Alerts.ID_ALARM)

        val who = Prefs.who(ctx).ifEmpty { "ไม่ระบุชื่อ" }
        val base = Prefs.server(ctx)
        if (base.isEmpty()) return

        val pending = goAsync()
        Thread {
            try {
                val body = JSONObject().put("who", who).toString()
                Net.postJson("$base/api/ack", body)
            } finally {
                pending.finish()
            }
        }.start()
    }
}
