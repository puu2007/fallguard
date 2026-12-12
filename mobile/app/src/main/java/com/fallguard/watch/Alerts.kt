package com.fallguard.watch

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.media.AudioAttributes
import android.media.RingtoneManager
import androidx.core.app.NotificationCompat
import androidx.core.app.NotificationManagerCompat

/**
 * ทุกอย่างที่เกี่ยวกับการแจ้งเตือนของระบบปฏิบัติการอยู่ในไฟล์นี้
 *
 * ═══ ทำไมต้องแยกเป็นสี่ช่อง ═══
 * ช่องคือหน่วยที่ผู้ใช้ปิดได้ทีละอัน  ถ้ายัดทุกอย่างลงช่องเดียว
 * คนที่รำคาญแถบ "กำลังเฝ้าบ้าน" จะปิดทิ้ง แล้ว**เสียงเตือนตอนล้มจะหายไปด้วย**
 * การแยกช่องคือการทำให้ผู้ใช้ปิดเสียงรบกวนได้โดยไม่เผลอปิดเรื่องคอขาดบาดตาย
 *
 * ═══ ทำไมช่องยกระดับต้องตั้ง bypassDnd ═══
 * คนส่วนใหญ่เปิดห้ามรบกวนตอนนอน ซึ่งเป็นเวลาที่ผู้สูงอายุลุกเข้าห้องน้ำแล้วล้ม
 * ค่านี้จะมีผลก็ต่อเมื่อผู้ใช้ให้สิทธิ์ "การเข้าถึงโหมดห้ามรบกวน" กับแอปด้วย
 * แอปขอสิทธิ์นั้นเองไม่ได้ ต้องพาไปหน้าตั้งค่า (ดู README)
 */
object Alerts {

    const val CH_ALARM = "fg_alarm"
    const val CH_WATCH = "fg_watch"
    const val CH_LINK = "fg_link"
    const val CH_SERVICE = "fg_service"

    const val ID_SERVICE = 1
    const val ID_ALARM = 2
    const val ID_LINK = 3
    const val ID_WATCH = 4

    /** จังหวะการสั่น — ชุดเดียวกับที่ใช้ในแอป PonPhai */
    private val VIBE = longArrayOf(0, 250, 250, 250)

    fun ensureChannels(ctx: Context) {
        val nm = ctx.getSystemService(NotificationManager::class.java) ?: return

        val alarmSound = RingtoneManager.getDefaultUri(RingtoneManager.TYPE_ALARM)
            ?: RingtoneManager.getDefaultUri(RingtoneManager.TYPE_NOTIFICATION)
        val alarmAttrs = AudioAttributes.Builder()
            .setUsage(AudioAttributes.USAGE_ALARM)
            .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
            .build()

        nm.createNotificationChannel(
            NotificationChannel(CH_ALARM, "ยกระดับ — ต้องไปดูเดี๋ยวนี้",
                NotificationManager.IMPORTANCE_HIGH).apply {
                description = "ผู้สูงอายุนิ่งนานจนระบบยกระดับถึงขั้นแจ้งลูกหลาน"
                enableVibration(true)
                vibrationPattern = VIBE
                enableLights(true)
                setSound(alarmSound, alarmAttrs)
                setBypassDnd(true)
                lockscreenVisibility = Notification.VISIBILITY_PUBLIC
            })

        nm.createNotificationChannel(
            NotificationChannel(CH_WATCH, "กำลังเฝ้าดู",
                NotificationManager.IMPORTANCE_DEFAULT).apply {
                description = "ระบบเริ่มสงสัย แต่ยังไม่ถึงขั้นยกระดับ"
                enableVibration(true)
            })

        nm.createNotificationChannel(
            NotificationChannel(CH_LINK, "ขาดการติดต่อ",
                NotificationManager.IMPORTANCE_DEFAULT).apply {
                description = "ไม่ได้ยินสัญญาณจากบ้าน — ระหว่างนี้ไม่มีใครเฝ้าอยู่"
                enableVibration(true)
            })

        // ต่ำสุดที่ยังแสดงได้ — แถบนี้เป็นข้อบังคับของระบบสำหรับบริการเบื้องหน้า
        // ไม่ใช่ข้อมูลที่ผู้ใช้ต้องอ่าน จึงไม่ควรมีเสียงหรือดันขึ้นมาบังหน้าจอ
        nm.createNotificationChannel(
            NotificationChannel(CH_SERVICE, "สถานะการเฝ้า",
                NotificationManager.IMPORTANCE_MIN).apply {
                description = "แถบเล็ก ๆ ที่บอกว่าแอปยังเฝ้าบ้านอยู่"
                setShowBadge(false)
            })
    }

    // ───────────────────────── intent ที่ใช้ซ้ำ ─────────────────────────
    private fun flags(mutable: Boolean = false) =
        PendingIntent.FLAG_UPDATE_CURRENT or
            (if (mutable) PendingIntent.FLAG_MUTABLE else PendingIntent.FLAG_IMMUTABLE)

    private fun openApp(ctx: Context): PendingIntent {
        val i = Intent(ctx, MainActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TOP)
        return PendingIntent.getActivity(ctx, 10, i, flags())
    }

    private fun ackIntent(ctx: Context): PendingIntent {
        val i = Intent(ctx, ActionReceiver::class.java).setAction(ActionReceiver.ACTION_ACK)
        return PendingIntent.getBroadcast(ctx, 11, i, flags())
    }

    // ───────────────────────── ตัวแจ้งเตือนแต่ละแบบ ─────────────────────────

    /** แถบประจำของบริการเบื้องหน้า — ต้องมีตลอดเวลาที่บริการทำงาน */
    fun service(ctx: Context, text: String): Notification =
        NotificationCompat.Builder(ctx, CH_SERVICE)
            .setSmallIcon(R.drawable.ic_stat_fallguard)
            .setContentTitle("FallGuard กำลังเฝ้าบ้าน")
            .setContentText(text)
            .setContentIntent(openApp(ctx))
            .setOngoing(true)
            .setSilent(true)
            .setPriority(NotificationCompat.PRIORITY_MIN)
            .setForegroundServiceBehavior(NotificationCompat.FOREGROUND_SERVICE_IMMEDIATE)
            .build()

    /**
     * ใบสำคัญที่สุดของแอปทั้งตัว
     *
     * setOngoing(true) โดยตั้งใจ — ปัดทิ้งไม่ได้  เรื่องนี้จบเมื่อมีคนกดรับทราบ
     * เท่านั้น ไม่ใช่เมื่อมีคนปัดการแจ้งเตือนให้พ้นตา
     */
    fun alarm(
        ctx: Context,
        title: String,
        body: String,
        drill: Boolean,
        chronoBaseMs: Long?,
        /** จำใบนี้ไว้ยิงซ้ำหรือไม่ — จริงเฉพาะใบที่มาจากเหตุการณ์ของผู้สูงอายุ
         *  ใบเตือนเรื่องสายขาดใช้ช่องเดียวกันแต่ไม่ควรถูกยิงซ้ำแทนที่กัน */
        remember: Boolean = false,
    ): Notification {
        val b = NotificationCompat.Builder(ctx, CH_ALARM)
            .setSmallIcon(R.drawable.ic_stat_fallguard)
            .setContentTitle(if (drill) "[ซ้อม] $title" else title)
            .setContentText(body)
            .setStyle(NotificationCompat.BigTextStyle().bigText(body))
            .setContentIntent(openApp(ctx))
            .setPriority(NotificationCompat.PRIORITY_MAX)
            .setCategory(NotificationCompat.CATEGORY_ALARM)
            .setVisibility(NotificationCompat.VISIBILITY_PUBLIC)
            .setVibrate(VIBE)
            .setOngoing(true)
            .setOnlyAlertOnce(false)
            .setColor(0xFFFF6B60.toInt())
            .setColorized(true)
            .addAction(0, "รับทราบ กำลังจัดการ", ackIntent(ctx))
            .addAction(0, "เปิดแอป", openApp(ctx))

        // นาฬิกาที่เดินอยู่บนใบแจ้งเตือน — เดินได้ก็ต่อเมื่อยังได้ยินเสียงจากบ้าน
        // ผู้เรียกส่ง null มาเมื่อลิงก์ขาด เพราะหลังจากนั้นเราไม่รู้อะไรอีกแล้ว
        // ตัวเลขที่ยังเดินต่อทั้งที่ไม่มีข้อมูลคือการรายงานเท็จ
        if (chronoBaseMs != null) {
            b.setWhen(chronoBaseMs).setShowWhen(true).setUsesChronometer(true)
        } else {
            b.setShowWhen(false).setUsesChronometer(false)
        }

        // เต็มหน้าจอตอนโทรศัพท์ล็อกอยู่  Android 14 ขึ้นไปอาจลดเหลือการเด้งธรรมดา
        // ถ้าผู้ใช้ยังไม่ได้อนุญาต "การแจ้งเตือนแบบเต็มหน้าจอ" ในหน้าตั้งค่าแอป
        b.setFullScreenIntent(openApp(ctx), true)

        val n = b.build()
        if (remember) last = n
        return n
    }

    /**
     * ใบยกระดับใบล่าสุดที่สร้างไว้ ใช้ยิงซ้ำเพื่อให้ส่งเสียงอีกครั้ง
     * การแจ้งเตือนหนึ่งใบส่งเสียงครั้งเดียว ถ้าไม่ยิงซ้ำ คนที่หลับอยู่จะไม่มีวันตื่น
     */
    @Volatile private var last: Notification? = null

    fun repeatLast(ctx: Context): Notification? = last

    fun watch(ctx: Context, title: String, body: String): Notification =
        NotificationCompat.Builder(ctx, CH_WATCH)
            .setSmallIcon(R.drawable.ic_stat_fallguard)
            .setContentTitle(title)
            .setContentText(body)
            .setStyle(NotificationCompat.BigTextStyle().bigText(body))
            .setContentIntent(openApp(ctx))
            .setPriority(NotificationCompat.PRIORITY_DEFAULT)
            .setColor(0xFFE8A93D.toInt())
            .setAutoCancel(false)
            .build()

    fun link(ctx: Context, title: String, body: String): Notification =
        NotificationCompat.Builder(ctx, CH_LINK)
            .setSmallIcon(R.drawable.ic_stat_fallguard)
            .setContentTitle(title)
            .setContentText(body)
            .setStyle(NotificationCompat.BigTextStyle().bigText(body))
            .setContentIntent(openApp(ctx))
            .setPriority(NotificationCompat.PRIORITY_DEFAULT)
            .setColor(0xFF93A8B4.toInt())
            .setAutoCancel(false)
            .build()

    // ───────────────────────── ตัวช่วยเรียกใช้ ─────────────────────────
    fun show(ctx: Context, id: Int, n: Notification) {
        try {
            NotificationManagerCompat.from(ctx).notify(id, n)
        } catch (e: SecurityException) {
            // ผู้ใช้ยังไม่อนุญาต POST_NOTIFICATIONS — หน้าตั้งค่าจะเป็นคนพาไปขอ
        }
    }

    fun cancel(ctx: Context, id: Int) =
        NotificationManagerCompat.from(ctx).cancel(id)
}
