package com.fallguard.watch

import java.io.BufferedReader
import java.io.InputStreamReader
import java.net.HttpURLConnection
import java.net.URL

/**
 * เครือข่ายทั้งหมดของแอปนี้อยู่ในไฟล์เดียว และใช้แต่ของที่ติดมากับ Android
 *
 * ทำไมไม่ใช้ OkHttp/Retrofit: สิ่งที่ต้องทำมีสองอย่างคือ อ่านสตรีมข้อความ
 * บรรทัดต่อบรรทัด กับ ยิง POST สั้น ๆ  ทั้งสองอย่าง HttpURLConnection ทำได้
 * และการไม่มีไลบรารีภายนอกแปลว่าโปรเจกต์นี้คอมไพล์ผ่านได้แม้ไม่มีเน็ต
 */
object Net {

    /** ยิง POST พร้อมเนื้อ JSON  คืน true เมื่อได้รหัส 2xx */
    fun postJson(url: String, body: String, timeoutMs: Int = 8000): Boolean {
        var c: HttpURLConnection? = null
        return try {
            c = (URL(url).openConnection() as HttpURLConnection).apply {
                requestMethod = "POST"
                connectTimeout = timeoutMs
                readTimeout = timeoutMs
                doOutput = true
                setRequestProperty("Content-Type", "application/json; charset=utf-8")
            }
            c.outputStream.use { it.write(body.toByteArray(Charsets.UTF_8)) }
            c.responseCode in 200..299
        } catch (e: Exception) {
            false
        } finally {
            c?.disconnect()
        }
    }

    /** ดึงข้อความสั้น ๆ  ใช้ตอนทดสอบว่าที่อยู่ที่ผู้ใช้พิมพ์มาถูกหรือไม่ */
    fun getText(url: String, timeoutMs: Int = 6000): String? {
        var c: HttpURLConnection? = null
        return try {
            c = (URL(url).openConnection() as HttpURLConnection).apply {
                requestMethod = "GET"
                connectTimeout = timeoutMs
                readTimeout = timeoutMs
            }
            if (c.responseCode !in 200..299) return null
            c.inputStream.bufferedReader().use { it.readText() }
        } catch (e: Exception) {
            null
        } finally {
            c?.disconnect()
        }
    }

    /**
     * เปิดสตรีม Server-Sent Events แล้วเรียก [onData] ทุกครั้งที่ได้ข้อความหนึ่งชิ้น
     *
     * ฟังก์ชันนี้ **บล็อกจนกว่าสายจะขาด** จึงต้องเรียกจากเธรดพื้นหลังเสมอ
     * readTimeout ตั้งไว้ยาวกว่าคาบ keepalive ของเซิร์ฟเวอร์ (15 วินาที)
     * เพื่อให้ความเงียบที่ยาวผิดปกติกลายเป็นข้อผิดพลาด ไม่ใช่การรอค้างตลอดไป
     *
     * @param alive คืน false เมื่อผู้เรียกต้องการให้หยุด — ตรวจทุกบรรทัดที่อ่านได้
     */
    fun sse(
        url: String,
        alive: () -> Boolean,
        onOpen: () -> Unit,
        onData: (String) -> Unit,
    ) {
        var c: HttpURLConnection? = null
        var r: BufferedReader? = null
        try {
            c = (URL(url).openConnection() as HttpURLConnection).apply {
                requestMethod = "GET"
                connectTimeout = 8000
                readTimeout = 45000
                setRequestProperty("Accept", "text/event-stream")
                setRequestProperty("Cache-Control", "no-cache")
            }
            if (c.responseCode !in 200..299) return
            onOpen()
            r = BufferedReader(InputStreamReader(c.inputStream, Charsets.UTF_8))
            val buf = StringBuilder()
            while (alive()) {
                val line = r.readLine() ?: break
                when {
                    // บรรทัดว่างคือจุดจบของข้อความหนึ่งชิ้น
                    line.isEmpty() -> {
                        if (buf.isNotEmpty()) {
                            onData(buf.toString())
                            buf.setLength(0)
                        }
                    }
                    line.startsWith("data:") -> buf.append(line.removePrefix("data:").trim())
                    // บรรทัดที่ขึ้นต้นด้วย ':' คือ keepalive ของเซิร์ฟเวอร์
                    // ไม่มีเนื้อหา แต่พิสูจน์ว่าสายยังมีชีวิต จึงต้องไม่ถือว่าเป็นความเงียบ
                    line.startsWith(":") -> onData("")
                }
            }
        } catch (e: Exception) {
            // สายขาดเป็นเรื่องปกติ ผู้เรียกมีหน้าที่ต่อใหม่
        } finally {
            try { r?.close() } catch (e: Exception) { }
            c?.disconnect()
        }
    }
}
