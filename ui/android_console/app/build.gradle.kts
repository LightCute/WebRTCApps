plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

val appRole = (project.findProperty("appRole") ?: "controller").toString()

android {
    namespace = "com.webrtc.console"
    compileSdk = 35

    buildFeatures {
        buildConfig = true
    }

    defaultConfig {
        applicationId = "com.webrtc.console"
        minSdk = 24
        targetSdk = 33
        versionCode = 1
        versionName = "0.1.0"
        buildConfigField("String", "APP_ROLE", "\"$appRole\"")
        ndk {
            abiFilters += listOf("arm64-v8a", "x86_64")
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    kotlinOptions {
        jvmTarget = "17"
    }
}

dependencies {
    implementation(files("libs/libwebrtc.jar"))
    implementation("androidx.annotation:annotation:1.8.0")
    implementation("com.squareup.okhttp3:okhttp:4.12.0")

    testImplementation("junit:junit:4.13.2")
    // 让 JVM 单测使用真实的 org.json（android.jar 里的是桩）。
    testImplementation("org.json:json:20240303")
}
