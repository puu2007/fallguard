package com.fallguard.watch

import android.Manifest
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.provider.Settings
import android.widget.Button
import android.widget.EditText
import android.widget.TextView
import android.widget.Toast
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AlertDialog
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.ContextCompat

/**
 * หน้าแรกของแอป — ถามที่อยู่ของตัวรับแจ้งเตือน แล้วขออนุญาตที่จำเป็น
 *
 * ลำดับของการขออนุญาตในหน้านี้ถูกจัดไว้ตั้งใจ
 *   1. ทดสอบว่าที่อยู่ต่อได้จริงก่อน — ไม่มีประโยชน์ที่จะขออะไรจากผู้ใช้
 *      ถ้าเลขที่พิมพ์มายังผิดอยู่
 *   2. ขออนุญาตแจ้งเตือน พร้อมบอกเหตุผล — แอปนี้ไม่มีประโยชน์อะไรเลยถ้าไม่ได้
 *   3. ขอยกเว้นการประหยัดแบตเตอรี่ — ข้ามได้ แต่การแจ้งเตือนจะมาช้าหรือไม่มาเลย
 *   4. ขอสิทธิ์เจาะโหมดห้ามรบกวน — ไม่งั้น setBypassDnd ที่ตั้งไว้เป็นแค่ของประดับ
 *   5. ขอสิทธิ์แจ้งเตือนแบบเต็มหน้าจอ (Android 14+) — ไม่งั้นการยกระดับจะเด้งแล้วหาย
 *
 * ทุกข้อบอกผลของการปฏิเสธไว้ตรง ๆ ไม่ใช่แค่ขอเฉย ๆ เพราะผู้ใช้ควรตัดสินใจได้ว่า
 * กำลังแลกอะไรกับอะไร  และสามข้อหลังแอปขอเองไม่ได้ ต้องพาไปกดในหน้าตั้งค่าของระบบ
 */
class SetupActivity : AppCompatActivity() {

    private val askNotify = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { granted ->
        if (!granted) {
            Toast.makeText(this, "ไม่ได้รับอนุญาตแจ้งเตือน — แอปจะเงียบสนิท",
                Toast.LENGTH_LONG).show()
        }
        askBattery()
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        // ตั้งค่าไว้แล้วก็ข้ามหน้านี้ไปเลย
        if (Prefs.configured(this) && intent.getBooleanExtra("edit", false).not()) {
            WatchService.start(this)
            startActivity(Intent(this, MainActivity::class.java))
            finish()
            return
        }

        setContentView(R.layout.activity_setup)
        val inUrl = findViewById<EditText>(R.id.inUrl)
        val inWho = findViewById<EditText>(R.id.inWho)
        val status = findViewById<TextView>(R.id.tvStatus)
        val connect = findViewById<Button>(R.id.btnConnect)

        inUrl.setText(Prefs.server(this).ifEmpty { "http://192.168.1.50:8080" })
        inWho.setText(Prefs.who(this))

        connect.setOnClickListener {
            val url = Prefs.normalize(inUrl.text.toString())
            if (url.isEmpty()) return@setOnClickListener
            status.visibility = TextView.VISIBLE
            status.setText(R.string.setup_testing)
            connect.isEnabled = false

            Thread {
                // /api/health เป็นทางเดียวที่ตอบสั้นและไม่ต้องใช้โทเคน
                val ok = Net.getText("$url/api/health") != null
                runOnUiThread {
                    connect.isEnabled = true
                    if (ok) {
                        Prefs.setServer(this, url)
                        Prefs.setWho(this, inWho.text.toString())
                        status.setTextColor(ContextCompat.getColor(this, R.color.signal))
                        status.setText(R.string.setup_ok)
                        askPermissions()
                    } else {
                        status.setTextColor(ContextCompat.getColor(this, R.color.warn))
                        status.setText(R.string.setup_fail)
                    }
                }
            }.start()
        }

        findViewById<Button>(R.id.btnDemo).setOnClickListener {
            startActivity(Intent(this, MainActivity::class.java).putExtra("demo", true))
        }
    }

    private fun askPermissions() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU &&
            ContextCompat.checkSelfPermission(this, Manifest.permission.POST_NOTIFICATIONS)
            != android.content.pm.PackageManager.PERMISSION_GRANTED
        ) {
            AlertDialog.Builder(this)
                .setTitle("ขออนุญาตแจ้งเตือน")
                .setMessage(R.string.perm_why)
                .setCancelable(false)
                .setPositiveButton("อนุญาต") { _, _ ->
                    askNotify.launch(Manifest.permission.POST_NOTIFICATIONS)
                }
                .show()
        } else {
            askBattery()
        }
    }

    private fun askBattery() {
        val pm = getSystemService(android.os.PowerManager::class.java)
        val exempt = pm?.isIgnoringBatteryOptimizations(packageName) ?: true
        if (!exempt) {
            AlertDialog.Builder(this)
                .setTitle("ขอให้ระบบไม่ประหยัดแบตกับแอปนี้")
                .setMessage(R.string.batt_why)
                .setPositiveButton("ไปที่หน้าตั้งค่า") { _, _ ->
                    try {
                        startActivity(Intent(
                            Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS,
                            Uri.parse("package:$packageName")))
                    } catch (e: Exception) {
                        startActivity(Intent(Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS))
                    }
                    askDnd()
                }
                .setNegativeButton("ข้ามไปก่อน") { _, _ -> askDnd() }
                .show()
        } else {
            askDnd()
        }
    }

    /**
     * ขอสิทธิ์เจาะโหมดห้ามรบกวน
     *
     * ช่องแจ้งเตือนของแอปตั้ง setBypassDnd(true) ไว้แล้ว แต่ค่านั้นเป็นแค่คำขอ
     * ระบบจะทำตามก็ต่อเมื่อแอปมีสิทธิ์เข้าถึงนโยบายการแจ้งเตือนด้วย
     * ถ้าไม่ขอข้อนี้ ธงที่ตั้งไว้จะเป็นแค่ของประดับ — และคนส่วนใหญ่เปิดห้ามรบกวน
     * ตอนนอน ซึ่งเป็นเวลาที่ผู้สูงอายุลุกเข้าห้องน้ำแล้วล้ม
     */
    private fun askDnd() {
        val nm = getSystemService(android.app.NotificationManager::class.java)
        if (nm != null && !nm.isNotificationPolicyAccessGranted) {
            AlertDialog.Builder(this)
                .setTitle("ขอให้เตือนได้แม้เปิดห้ามรบกวน")
                .setMessage(
                    "ช่วงที่ผู้สูงอายุล้มบ่อยที่สุดคือกลางดึก ซึ่งเป็นเวลาที่โทรศัพท์" +
                        "ส่วนใหญ่อยู่ในโหมดห้ามรบกวนพอดี\n\n" +
                        "ถ้าไม่ให้สิทธิ์นี้ เสียงเตือนตอนกลางคืนจะถูกกลืนไปกับโหมดนั้น")
                .setPositiveButton("ไปที่หน้าตั้งค่า") { _, _ ->
                    try {
                        startActivity(Intent(
                            Settings.ACTION_NOTIFICATION_POLICY_ACCESS_SETTINGS))
                    } catch (e: Exception) { }
                    askFullScreen()
                }
                .setNegativeButton("ข้ามไปก่อน") { _, _ -> askFullScreen() }
                .show()
        } else {
            askFullScreen()
        }
    }

    /**
     * Android 14 ขึ้นไปให้สิทธิ์ "แจ้งเตือนแบบเต็มหน้าจอ" เต็มรูปเฉพาะแอปโทรศัพท์
     * กับนาฬิกาปลุก แอปอื่นถูกลดเหลือการเด้งธรรมดา ซึ่งพลาดได้ง่ายตอนหลับ
     */
    private fun askFullScreen() {
        if (Build.VERSION.SDK_INT < 34) { done(); return }
        val nm = getSystemService(android.app.NotificationManager::class.java)
        if (nm != null && !nm.canUseFullScreenIntent()) {
            AlertDialog.Builder(this)
                .setTitle("ขอให้ปลุกหน้าจอได้ตอนยกระดับ")
                .setMessage(
                    "ถ้าไม่ให้สิทธิ์นี้ การแจ้งเตือนตอนยกระดับจะเด้งขึ้นมาแถบเดียว" +
                        "แล้วหายไป แทนที่จะปลุกหน้าจอขึ้นมาทั้งจอ")
                .setPositiveButton("ไปที่หน้าตั้งค่า") { _, _ ->
                    try {
                        startActivity(Intent(
                            Settings.ACTION_MANAGE_APP_USE_FULL_SCREEN_INTENT,
                            Uri.parse("package:$packageName")))
                    } catch (e: Exception) { }
                    done()
                }
                .setNegativeButton("ข้ามไปก่อน") { _, _ -> done() }
                .show()
        } else {
            done()
        }
    }

    private fun done() {
        WatchService.start(this)
        startActivity(Intent(this, MainActivity::class.java))
        finish()
    }
}
