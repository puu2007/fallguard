package com.fallguard.watch

import android.app.Application

class App : Application() {
    override fun onCreate() {
        super.onCreate()
        // สร้างช่องการแจ้งเตือนตั้งแต่แอปเริ่มทำงาน ไม่ใช่ตอนจะใช้
        // เพื่อให้ผู้ใช้เห็นและตั้งค่าแต่ละช่องได้ก่อนที่จะเกิดเหตุจริง
        Alerts.ensureChannels(this)
    }
}
