package com.fallguard.watch

import android.app.Service
import android.content.Context
import android.content.Intent
import android.os.IBinder
import android.os.PowerManager
import android.util.Log
import java.util.Locale
import org.json.JSONObject
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.math.min

/**
 * ═══════════════════════════════════════════════════════════════════════
 *  WatchService — สายที่ค้างไว้กับบ้าน
 * ═══════════════════════════════════════════════════════════════════════
 *
 * นี่คือส่วนที่ทำให้ "การแจ้งเตือนไปถึงเครื่องจริง" เกิดขึ้นได้
 *
 * หน้าเว็บใน WebView แจ้งเตือนได้เฉพาะตอนที่มีคนเปิดแอปค้างไว้
 * บริการเบื้องหน้าตัวนี้ถือสาย SSE เอง จึงยังทำงานเมื่อ
 *   · ปิดหน้าจอแล้ว          · ปัดแอปออกจากรายการล่าสุดแล้ว
 *   · โทรศัพท์ล็อกอยู่        · เพิ่งรีบูตเครื่องเสร็จ (BootReceiver ปลุกให้)
 *
 * ─── ทำไมไม่ใช้ Firebase Cloud Messaging เหมือนแอป PonPhai ───
 * FCM ต้องให้ "ผู้ส่ง" อยู่บนอินเทอร์เน็ตและมีบัญชีบริการของ Google
 * แต่ตัวรับแจ้งเตือนของ FallGuard คือ server.py ที่รันอยู่ในบ้าน ไม่มีที่อยู่สาธารณะ
 * เส้นทางที่ตรงกว่าคือให้โทรศัพท์เป็นฝ่ายเปิดสายค้างไว้เอง ซึ่ง
 *   · ไม่ต้องมีบัญชี Google และข้อมูลสุขภาพไม่ผ่านมือใคร (ตรงกับข้อกำหนดความเป็นส่วนตัว)
 *   · ทำงานได้แม้บ้านไม่มีอินเทอร์เน็ตขาออก ขอแค่อยู่วง Wi-Fi เดียวกัน
 * ราคาที่จ่ายคือ **โทรศัพท์ต้องต่อถึงเครื่องที่รัน server.py ได้**
 * ถ้าออกนอกบ้านแล้วใช้เน็ตมือถือ ต้องทำให้เซิร์ฟเวอร์เข้าถึงได้จากภายนอกก่อน
 * (VPN ของบ้าน, Tailscale, Cloudflare Tunnel หรือย้ายไปวางบน VPS)
 * อ่านหัวข้อ "ออกนอกบ้านแล้วยังได้รับแจ้งเตือนไหม" ใน mobile/README.md
 */
class WatchService : Service() {

    companion object {
        private const val TAG = "FallGuard"

        /** ยิงใบแจ้งเตือนซ้ำทุกกี่มิลลิวินาทีระหว่างที่ยังไม่มีใครกดรับทราบ
         *  การแจ้งเตือนหนึ่งใบส่งเสียงครั้งเดียว ถ้าไม่ยิงซ้ำ คนที่หลับอยู่จะไม่ตื่น */
        private const val RENOTIFY_MS = 25_000L

        /** ถ้าต่อสายไม่ติดนานเกินนี้ ให้ถือว่าโทรศัพท์เครื่องนี้ "เฝ้าไม่ได้แล้ว" */
        private const val PHONE_SILENT_ALARM_MS = 900_000L   // 15 นาที

        fun start(ctx: Context) {
            val i = Intent(ctx, WatchService::class.java)
            ctx.startForegroundService(i)
        }

        fun stop(ctx: Context) {
            ctx.stopService(Intent(ctx, WatchService::class.java))
        }
    }

    private val running = AtomicBoolean(false)
    private var worker: Thread? = null
    private var ticker: Thread? = null
    private var wake: PowerManager.WakeLock? = null

    // ── สิ่งที่รู้ล่าสุดจากเซิร์ฟเวอร์ ──
    @Volatile private var lastByteMs = 0L          // ได้ยินอะไรจากเซิร์ฟเวอร์ครั้งล่าสุด
    @Volatile private var connected = false
    @Volatile private var alarmSince = 0L          // เริ่มยกระดับเมื่อไร (0 = ไม่ได้ยกระดับ)
    @Volatile private var lastRenotify = 0L
    @Volatile private var offlineAlarmMs = PHONE_SILENT_ALARM_MS
    @Volatile private var serviceText = "กำลังเชื่อมต่อ…"

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        Alerts.ensureChannels(this)
        startForeground(Alerts.ID_SERVICE, Alerts.service(this, serviceText))
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (!Prefs.configured(this)) {
            stopSelf()
            return START_NOT_STICKY
        }
        if (running.compareAndSet(false, true)) {
            lastByteMs = System.currentTimeMillis()
            worker = Thread(::streamLoop, "fg-sse").apply { isDaemon = true; start() }
            ticker = Thread(::tickLoop, "fg-tick").apply { isDaemon = true; start() }
        }
        // START_STICKY: ถ้าระบบฆ่าบริการเพราะหน่วยความจำไม่พอ ให้สร้างใหม่
        return START_STICKY
    }

    override fun onDestroy() {
        running.set(false)
        worker?.interrupt()
        ticker?.interrupt()
        releaseWake()
        super.onDestroy()
    }

    /**
     * ถือ wake lock **เฉพาะตอนที่ยกระดับแล้ว** ไม่ใช่ตลอดเวลาที่บริการทำงาน
     *
     * การถือค้างไว้ตลอดกินแบตหนักโดยไม่ได้อะไรกลับมา — สิ่งที่กัน Doze
     * ไม่ให้ตัดเน็ตของแอปนี้คือการยกเว้นการประหยัดแบตเตอรี่ (ขอในหน้าตั้งค่า)
     * ไม่ใช่ wake lock  ตัวนี้มีไว้เพื่อให้ช่วงที่กำลังเตือนอยู่จริง ๆ
     * ยิงใบซ้ำได้ตรงเวลาและไม่ถูกพักกลางคัน
     */
    private fun acquireWake() {
        if (wake?.isHeld == true) return
        try {
            val pm = getSystemService(Context.POWER_SERVICE) as PowerManager
            wake = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "FallGuard:alarm").apply {
                setReferenceCounted(false)
                // มีกำหนดหมดอายุเสมอ กันกรณีที่ปล่อยไม่สำเร็จแล้วค้างกินแบตข้ามคืน
                acquire(30 * 60 * 1000L)
            }
        } catch (e: Exception) {
            Log.w(TAG, "ขอ wake lock ไม่สำเร็จ: ${e.message}")
        }
    }

    private fun releaseWake() {
        try { if (wake?.isHeld == true) wake?.release() } catch (e: Exception) { }
        wake = null
    }

    // ───────────────────────── สายหลัก ─────────────────────────
    private fun streamLoop() {
        var backoff = 2_000L
        while (running.get()) {
            val base = Prefs.server(this)
            if (base.isEmpty()) break

            Net.sse(
                url = "$base/api/stream",
                alive = { running.get() },
                onOpen = {
                    connected = true
                    backoff = 2_000L
                    lastByteMs = System.currentTimeMillis()
                    Alerts.cancel(this, Alerts.ID_LINK)
                },
                onData = { payload ->
                    lastByteMs = System.currentTimeMillis()
                    if (payload.isNotEmpty()) {
                        try { onState(JSONObject(payload)) }
                        catch (e: Exception) { Log.w(TAG, "อ่านสถานะไม่ได้: ${e.message}") }
                    }
                },
            )

            connected = false
            if (!running.get()) break
            // ต่อใหม่แบบถอยห่างขึ้นเรื่อย ๆ แต่ไม่เกินครึ่งนาที
            // ถ้าลองถี่เกินไปจะกินแบตฟรีตอนที่เราเตอร์ดับทั้งคืน
            updateServiceText("ขาดสาย — จะลองต่อใหม่ใน ${backoff / 1000} วินาที")
            try { Thread.sleep(backoff) } catch (e: InterruptedException) { break }
            backoff = min(backoff * 2, 30_000L)
        }
    }

    /**
     * แปลงสแนปช็อตหนึ่งชิ้นเป็นการแจ้งเตือน
     *
     * ⚠ เกณฑ์ตัดสินมาจากเซิร์ฟเวอร์ ไม่ได้ฝังไว้ที่นี่
     *   alarm_sev และ offline_alarm_s เดินทางมากับสแนปช็อตทุกครั้ง
     *   เพื่อไม่ให้ค่าเดียวกันถูกเขียนไว้สามที่แล้วเพี้ยนกันเงียบ ๆ
     *   (server.py · app/web/app.js · ไฟล์นี้)
     */
    private fun onState(s: JSONObject) {
        if (s.optString("t") != "state") return

        val alarmSev = s.optInt("alarm_sev", 3)
        offlineAlarmMs = s.optLong("offline_alarm_s", 900L) * 1000L
        val elder = s.optString("elder", "ผู้สูงอายุ")
        val home = s.optString("home", "บ้าน")

        val dev = s.optJSONArray("devices")?.optJSONObject(0)
        val link = dev?.optString("link") ?: "offline"
        val ageMs = ((dev?.optDouble("age_s") ?: 0.0) * 1000).toLong()
        val inc = s.optJSONObject("incident")

        // ── ขั้นที่ 1: มีเหตุการณ์ที่ยกระดับแล้วและยังไม่มีใครรับเรื่องหรือไม่ ──
        val sev = inc?.optInt("sev") ?: 0
        val acked = inc != null && !inc.isNull("acked_by")
        val drill = inc?.optBoolean("drill") ?: false

        if (inc != null && sev >= alarmSev && !acked) {
            val zone = inc.optString("zone", "").ifEmpty { home }
            val immobileS = inc.optLong("immobile_s", 0)
            val live = link != "offline"
            // ฐานของนาฬิกาที่เดินบนใบแจ้งเตือน — เดินได้ก็ต่อเมื่อยังได้ยินเสียงจากบ้าน
            // ถ้าลิงก์ขาด ต้องหยุดนับและบอกว่าค่านั้นเป็นค่า ณ ตอนไหน
            val chronoBase = if (live) System.currentTimeMillis() - immobileS * 1000 else null

            val title = if (sev >= 5) "ควรติดต่อหน่วยฉุกเฉิน" else "$elder อาจต้องการความช่วยเหลือ"
            val body = buildString {
                append("ไม่มีการเคลื่อนไหวนอกโซนพักที่")
                append(zone)
                if (!live) {
                    append(" — ค่าล่าสุดคือ ")
                    append(fmt(immobileS))
                    append(" และตอนนี้อุปกรณ์เงียบไปแล้ว")
                }
                if (inc.optBoolean("prompted", false).not()) {
                    // ห้ามเขียนว่าผู้สูงอายุ "ไม่ตอบ" — บอร์ดเปล่าไม่มีลำโพง
                    // คำถามไม่เคยถูกส่งออกไป จะไม่ตอบได้อย่างไร
                    append("\nอุปกรณ์ตัวนี้ไม่มีลำโพง จึงถามผู้สูงอายุไม่ได้")
                }
            }
            if (alarmSince == 0L) {
                alarmSince = System.currentTimeMillis()
                lastRenotify = 0L
                acquireWake()
            }
            Alerts.cancel(this, Alerts.ID_WATCH)
            Alerts.show(this, Alerts.ID_ALARM,
                Alerts.alarm(this, title, body, drill, chronoBase, remember = true))
            lastRenotify = System.currentTimeMillis()
            updateServiceText("ยกระดับแล้ว — รอให้มีคนกดรับทราบ")
            return
        }

        // เรื่องจบแล้ว หรือมีคนรับไปแล้ว — เก็บใบยกระดับ
        if (alarmSince != 0L) {
            alarmSince = 0L
            releaseWake()
            Alerts.cancel(this, Alerts.ID_ALARM)
        }

        // ── ขั้นที่ 2: ยังไม่ยกระดับ แต่ระบบเริ่มสงสัย ──
        if (inc != null && sev >= 1) {
            Alerts.show(this, Alerts.ID_WATCH, Alerts.watch(this,
                "ระบบกำลังเฝ้าดู $elder",
                "ตรวจพบว่านิ่งผิดปกติที่" + inc.optString("zone", home) +
                    " ยังไม่ถึงขั้นยกระดับ แตะเพื่อดูรายละเอียด"))
            updateServiceText("กำลังเฝ้าดูเหตุการณ์")
        } else {
            Alerts.cancel(this, Alerts.ID_WATCH)
        }

        // ── ขั้นที่ 3: ตัวรับแจ้งเตือนได้ยินเสียงจากบ้านอยู่หรือไม่ ──
        // ความเงียบสองแบบนี้คนละเรื่องกัน และแก้คนละที่
        //   ก. เซิร์ฟเวอร์ไม่ได้ยินบอร์ด  → ไฟดับที่บ้าน เราเตอร์ล่ม บอร์ดค้าง
        //   ข. โทรศัพท์ต่อเซิร์ฟเวอร์ไม่ติด → จัดการใน tickLoop()
        if (link == "offline") {
            val tooLong = ageMs > offlineAlarmMs
            val body = "ตัวรับแจ้งเตือนไม่ได้ยินสัญญาณจากบ้านมา " + fmt(ageMs / 1000) +
                " — อาจเป็นไฟดับ เน็ตหลุด หรืออุปกรณ์ค้าง ระหว่างนี้ไม่มีใครเฝ้าบ้านอยู่"
            if (tooLong) {
                Alerts.show(this, Alerts.ID_LINK,
                    Alerts.alarm(this, "บ้านไม่ถูกเฝ้ามานานแล้ว", body, false, null))
            } else {
                Alerts.show(this, Alerts.ID_LINK, Alerts.link(this, "ขาดการติดต่อกับบ้าน", body))
            }
            updateServiceText("ตัวรับแจ้งเตือนไม่ได้ยินสัญญาณจากบ้าน")
        } else {
            Alerts.cancel(this, Alerts.ID_LINK)
            if (inc == null) {
                updateServiceText(
                    if (link == "degraded") "เฝ้าอยู่ แต่คุณภาพสัญญาณต่ำกว่าเป้า"
                    else "ปกติ · ได้ยินสัญญาณจากบ้านเมื่อ " + fmt(ageMs / 1000) + "ที่แล้ว")
            }
        }
    }

    // ───────────────────────── นาฬิกาเดินเอง ─────────────────────────
    /**
     * สองเรื่องที่ต้องเกิดขึ้นแม้เซิร์ฟเวอร์จะไม่ส่งอะไรมาเลย
     *   1. ยิงใบยกระดับซ้ำ — เพื่อให้คนที่หลับอยู่ตื่น
     *   2. ร้องเมื่อโทรศัพท์เครื่องนี้ต่อเซิร์ฟเวอร์ไม่ติดนานเกินไป
     *      ข้อนี้สำคัญที่สุดของทั้งไฟล์: ถ้าไม่มี แอปที่ต่อไม่ติดจะดูเหมือน
     *      แอปที่ทุกอย่างปกติ ซึ่งเป็นความล้มเหลวที่ไม่มีอะไรบอกให้รู้
     */
    private fun tickLoop() {
        var phoneSilentNotified = false
        while (running.get()) {
            try { Thread.sleep(5_000) } catch (e: InterruptedException) { break }
            val now = System.currentTimeMillis()

            if (alarmSince != 0L && now - lastRenotify >= RENOTIFY_MS) {
                // ยิงใบเดิมซ้ำ ระบบจะส่งเสียงและสั่นอีกครั้ง
                lastRenotify = now
                val n = Alerts.repeatLast(this)
                if (n != null) Alerts.show(this, Alerts.ID_ALARM, n)
            }

            val silent = now - lastByteMs
            if (!connected && silent > offlineAlarmMs) {
                if (!phoneSilentNotified) {
                    phoneSilentNotified = true
                    Alerts.show(this, Alerts.ID_LINK, Alerts.alarm(this,
                        "โทรศัพท์เครื่องนี้ติดต่อตัวรับแจ้งเตือนไม่ได้",
                        "เงียบมา " + fmt(silent / 1000) + " แล้ว ระหว่างนี้เครื่องนี้" +
                            "จะไม่ได้รับการแจ้งเตือนใด ๆ เลย — ตรวจ Wi-Fi ของโทรศัพท์ " +
                            "และตรวจว่า server.py ที่บ้านยังเปิดอยู่",
                        false, null))
                }
                updateServiceText("ต่อตัวรับแจ้งเตือนไม่ได้")
            } else if (connected) {
                phoneSilentNotified = false
            }
        }
    }

    private fun updateServiceText(t: String) {
        if (t == serviceText) return
        serviceText = t
        Alerts.show(this, Alerts.ID_SERVICE, Alerts.service(this, t))
    }

    private fun fmt(sec: Long): String = when {
        sec < 60 -> "$sec วินาที"
        sec < 3600 -> "${sec / 60} นาที"
        else -> String.format(Locale.getDefault(), "%.1f ชั่วโมง", sec / 3600.0)
    }
}
