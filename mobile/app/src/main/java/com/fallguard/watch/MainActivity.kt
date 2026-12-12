package com.fallguard.watch

import android.annotation.SuppressLint
import android.content.Intent
import android.os.Build
import android.os.Bundle
import android.view.WindowManager
import android.webkit.JsPromptResult
import android.webkit.JsResult
import android.webkit.WebChromeClient
import android.webkit.WebResourceError
import android.webkit.WebResourceRequest
import android.webkit.WebSettings
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.EditText
import androidx.appcompat.app.AlertDialog
import androidx.appcompat.app.AppCompatActivity

/**
 * หน้าจอหลัก — หน้าเว็บชุดเดียวกับที่เปิดในเบราว์เซอร์
 *
 * ทำไมถึงใช้ WebView แทนการเขียนหน้าจอใหม่ด้วย Compose
 * เพราะตรรกะการแสดงผลของแอปนี้มีข้อห้ามเชิงความหมายอยู่หลายข้อ
 * (นาฬิกาต้องหยุดเมื่อลิงก์ขาด · ห้ามใช้คำว่าล้มเป็นข้อสรุป ·
 *  ห้ามเขียนว่าผู้สูงอายุไม่ตอบเมื่อ prompted เป็น false)
 * การมีหน้าจอสองชุดแปลว่าต้องรักษาข้อห้ามเหล่านี้ให้ตรงกันสองที่ตลอดไป
 * ซึ่งเป็นหนี้ที่จะพลาดเข้าสักวัน  เสียงและการแจ้งเตือนซึ่งเป็นสิ่งที่เว็บทำไม่ได้
 * ถูกยกไปให้ WatchService รับผิดชอบแทน
 */
class MainActivity : AppCompatActivity() {

    private lateinit var web: WebView
    private var demoMode = false

    @SuppressLint("SetJavaScriptEnabled")
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        // ให้แสดงทับหน้าจอล็อกและปลุกจอ เมื่อถูกเปิดจาก full-screen intent
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O_MR1) {
            setShowWhenLocked(true)
            setTurnScreenOn(true)
        } else {
            @Suppress("DEPRECATION")
            window.addFlags(
                WindowManager.LayoutParams.FLAG_SHOW_WHEN_LOCKED or
                    WindowManager.LayoutParams.FLAG_TURN_SCREEN_ON)
        }

        demoMode = intent.getBooleanExtra("demo", false)

        web = WebView(this)
        setContentView(web)
        web.setBackgroundColor(0xFF080E16.toInt())

        web.settings.apply {
            javaScriptEnabled = true
            domStorageEnabled = true
            cacheMode = WebSettings.LOAD_NO_CACHE
            mediaPlaybackRequiresUserGesture = false
            useWideViewPort = false
            builtInZoomControls = false
            textZoom = 100          // ไม่ให้ขนาดตัวอักษรของระบบทำเลย์เอาต์พัง
        }

        web.webViewClient = object : WebViewClient() {
            override fun onPageFinished(v: WebView?, url: String?) {
                // บอกหน้าเว็บว่ากำลังรันอยู่ในแอป Android
                //
                // ผลที่สำคัญที่สุด: หน้าเว็บจะ **ไม่เล่นเสียงเอง**
                // เพราะบนโทรศัพท์ WatchService เป็นเจ้าของเสียงและการสั่นทั้งหมด
                // ถ้าปล่อยให้ทั้งสองฝ่ายส่งเสียง จะได้ยินซ้อนกันสองชุดไม่ตรงจังหวะ
                // และเสียงจากหน้าเว็บจะหายไปทันทีที่ผู้ใช้ปิดหน้าจอ ซึ่งทำให้
                // ผู้ใช้เข้าใจผิดว่าแอปเงียบทั้งที่บริการยังทำงานอยู่
                //
                // ยกเว้นโหมดสาธิต — ที่นั่นไม่มีเซิร์ฟเวอร์ให้บริการเฝ้า
                // จึงต้องปล่อยให้หน้าเว็บส่งเสียงเอง ไม่งั้นการสาธิตจะเงียบสนิท
                if (demoMode) return
                v?.evaluateJavascript(
                    "window.FG_NATIVE = true; " +
                        "if (window.fgNativeReady) window.fgNativeReady();", null)
            }

            override fun onReceivedError(
                v: WebView?, req: WebResourceRequest?, err: WebResourceError?,
            ) {
                if (req?.isForMainFrame != true) return
                showLoadError()
            }
        }

        // WebView ไม่มีกล่องโต้ตอบของตัวเอง ถ้าไม่ตั้ง WebChromeClient ไว้
        // alert() จะไม่ขึ้นอะไรเลย ส่วน confirm() กับ prompt() จะคืน false / null
        // ทันทีอย่างเงียบ ๆ โดยไม่มีอะไรฟ้อง
        //
        // ผลที่เกิดขึ้นจริงคือปุ่ม "รับทราบ" กดไม่ได้บนมือถือ เพราะหน้าเว็บ
        // ถาม prompt() ก่อนว่าใครเป็นคนกด แล้วได้ null กลับมาทุกครั้ง
        // ซึ่งเป็นความล้มเหลวที่เงียบที่สุดแบบหนึ่ง — ปุ่มดูปกติทุกอย่าง แต่ไม่ทำงาน
        web.webChromeClient = object : WebChromeClient() {
            override fun onJsAlert(
                v: WebView?, url: String?, msg: String?, r: JsResult,
            ): Boolean {
                if (isFinishing) { r.cancel(); return true }
                AlertDialog.Builder(this@MainActivity)
                    .setMessage(msg ?: "")
                    .setPositiveButton("ตกลง") { _, _ -> r.confirm() }
                    .setOnCancelListener { r.cancel() }
                    .show()
                return true
            }

            override fun onJsConfirm(
                v: WebView?, url: String?, msg: String?, r: JsResult,
            ): Boolean {
                if (isFinishing) { r.cancel(); return true }
                AlertDialog.Builder(this@MainActivity)
                    .setMessage(msg ?: "")
                    .setPositiveButton("ตกลง") { _, _ -> r.confirm() }
                    .setNegativeButton("ยกเลิก") { _, _ -> r.cancel() }
                    .setOnCancelListener { r.cancel() }
                    .show()
                return true
            }

            override fun onJsPrompt(
                v: WebView?, url: String?, msg: String?, def: String?, r: JsPromptResult,
            ): Boolean {
                if (isFinishing) { r.cancel(); return true }
                val input = EditText(this@MainActivity).apply {
                    setText(def ?: "")
                    setSingleLine()
                    setSelection(text.length)
                    val pad = (16 * resources.displayMetrics.density).toInt()
                    setPadding(pad + pad, pad, pad + pad, pad)
                }
                AlertDialog.Builder(this@MainActivity)
                    .setMessage(msg ?: "")
                    .setView(input)
                    .setPositiveButton("ตกลง") { _, _ -> r.confirm(input.text.toString()) }
                    .setNegativeButton("ยกเลิก") { _, _ -> r.cancel() }
                    .setOnCancelListener { r.cancel() }
                    .show()
                return true
            }
        }

        load()
    }

    private fun load() {
        if (demoMode) {
            // ไฟล์สาธิตถูกแปะรวมเป็นไฟล์เดียวไว้แล้วโดย app/make-demo.py
            web.loadUrl("file:///android_asset/demo.html")
        } else {
            web.loadUrl(Prefs.server(this) + "/")
        }
    }

    private fun showLoadError() {
        AlertDialog.Builder(this)
            .setTitle("เปิดหน้าจอไม่ได้")
            .setMessage(
                "ต่อไปที่ " + Prefs.server(this) + " ไม่ได้\n\n" +
                    "การแจ้งเตือนยังทำงานต่อในเบื้องหลังถ้าเชื่อมต่อได้ภายหลัง " +
                    "แต่หน้าจอนี้ต้องต่อถึงตัวรับแจ้งเตือนจึงจะแสดงผลได้")
            .setPositiveButton("ลองใหม่") { _, _ -> load() }
            .setNegativeButton("แก้ที่อยู่") { _, _ ->
                startActivity(Intent(this, SetupActivity::class.java).putExtra("edit", true))
                finish()
            }
            .setNeutralButton("ดูโหมดสาธิต") { _, _ ->
                demoMode = true
                load()
            }
            .show()
    }

    override fun onResume() {
        super.onResume()
        // เข้ามาหน้านี้ทีไร ตรวจว่าบริการยังเดินอยู่จริง
        // (ผู้ผลิตบางรายฆ่าบริการเบื้องหลังโดยไม่บอกใคร)
        if (!demoMode && Prefs.configured(this)) WatchService.start(this)
    }

    @Suppress("DEPRECATION")
    override fun onBackPressed() {
        if (web.canGoBack()) web.goBack() else super.onBackPressed()
    }
}
