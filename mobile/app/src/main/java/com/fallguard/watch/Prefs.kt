package com.fallguard.watch

import android.content.Context

/**
 * ค่าที่ต้องจำข้ามการเปิดแอป — ที่อยู่ตัวรับแจ้งเตือน กับชื่อคนที่ถือเครื่องนี้
 *
 * ชื่อไม่ใช่ของประดับ  มันคือสิ่งที่ถูกส่งไปกับ /api/ack เพื่อให้คนอื่นในครอบครัว
 * เห็นว่า "ใคร" รับเรื่องไปแล้ว  การกดรับทราบโดยไม่รู้ว่าใครกด แก้ปัญหา
 * ต่างคนต่างคิดว่าอีกคนไปแล้วไม่ได้
 */
object Prefs {
    private const val FILE = "fallguard"
    private const val K_URL = "server"
    private const val K_WHO = "who"

    private fun sp(ctx: Context) = ctx.getSharedPreferences(FILE, Context.MODE_PRIVATE)

    /** คืนค่าแบบไม่มี "/" ปิดท้ายเสมอ เพื่อให้ต่อพาธได้ตรง ๆ ทุกที่ */
    fun server(ctx: Context): String =
        sp(ctx).getString(K_URL, "")!!.trim().trimEnd('/')

    fun setServer(ctx: Context, v: String) {
        sp(ctx).edit().putString(K_URL, normalize(v)).apply()
    }

    fun who(ctx: Context): String = sp(ctx).getString(K_WHO, "")!!.trim()

    fun setWho(ctx: Context, v: String) {
        sp(ctx).edit().putString(K_WHO, v.trim()).apply()
    }

    fun configured(ctx: Context) = server(ctx).isNotEmpty()

    /**
     * คนพิมพ์แค่ "192.168.1.50:8080" เป็นเรื่องปกติ  เติม http:// ให้เอง
     * ดีกว่าปล่อยให้ต่อไม่ติดแล้วโทษว่าเซิร์ฟเวอร์ไม่ทำงาน
     */
    fun normalize(raw: String): String {
        var s = raw.trim().trimEnd('/')
        if (s.isEmpty()) return s
        if (!s.startsWith("http://") && !s.startsWith("https://")) s = "http://$s"
        return s
    }
}
