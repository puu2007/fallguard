package com.fallguard.watch

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent

/**
 * เปิดการเฝ้าอีกครั้งหลังโทรศัพท์รีบูตหรือหลังอัปเดตแอป
 *
 * ถ้าไม่มีตัวนี้ ไฟดับทีเดียว หรือแค่ผู้ใช้รีสตาร์ตเครื่องก่อนนอน
 * ก็เท่ากับเลิกเฝ้าบ้านไปเงียบ ๆ โดยไม่มีอะไรบอกให้รู้
 * ซึ่งเป็นความล้มเหลวแบบเดียวกับที่ระบบนี้ตั้งใจจะกำจัด
 */
class BootReceiver : BroadcastReceiver() {
    override fun onReceive(ctx: Context, intent: Intent) {
        when (intent.action) {
            Intent.ACTION_BOOT_COMPLETED,
            Intent.ACTION_MY_PACKAGE_REPLACED -> {
                if (Prefs.configured(ctx)) WatchService.start(ctx)
            }
        }
    }
}
