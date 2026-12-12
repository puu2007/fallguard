plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.fallguard.watch"
    compileSdk = 36

    defaultConfig {
        applicationId = "com.fallguard.watch"
        // 26 = Android 8.0 — รุ่นแรกที่มี Notification Channel
        // ต่ำกว่านี้จะตั้งความสำคัญของการแจ้งเตือนต่อช่องไม่ได้ ซึ่งเป็นหัวใจของแอปนี้
        minSdk = 26
        // ตั้งใจหยุดไว้ที่ 34 (Android 14) ยังไม่ขึ้น 35/36
        // targetSdk 35 ขึ้นไปบังคับโหมด edge-to-edge ซึ่งจะทำให้ WebView
        // ไหลไปอยู่ใต้แถบสถานะ  เป็นการเปลี่ยนหน้าตาที่ต้องทดสอบบนเครื่องจริงก่อน
        // ไม่ใช่สิ่งที่ควรเปลี่ยนโดยไม่มีใครดูผลลัพธ์
        targetSdk = 34
        versionCode = 1
        versionName = "1.0"
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "proguard-rules.pro")
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions {
        jvmTarget = "17"
    }
    buildFeatures {
        viewBinding = false
    }
}

dependencies {
    // ตั้งใจไม่ใช้ไลบรารีเครือข่ายภายนอก (OkHttp/Retrofit)
    // SSE เป็นข้อความบรรทัดต่อบรรทัด อ่านด้วย HttpURLConnection ได้ตรง ๆ
    // และ org.json ติดมากับ Android อยู่แล้ว — ยิ่งพึ่งพาน้อย ยิ่งคอมไพล์ผ่านง่าย
    implementation("androidx.core:core-ktx:1.13.1")
    implementation("androidx.appcompat:appcompat:1.7.0")
}
