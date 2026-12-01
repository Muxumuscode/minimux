import java.io.File
import java.util.Properties

plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
    id("org.jetbrains.kotlin.plugin.compose")
}

// Optional: a release key at ~/.muxpuck/minimux-app.jks (else the debug key signs the app).
val appKey = File(System.getProperty("user.home"), ".muxpuck/minimux-app.jks")

// Your own addresses and app id: minimux.properties (see minimux.example.properties).
val mx = Properties().apply {
    val f = rootProject.file("minimux.properties").takeIf { it.exists() } ?: rootProject.file("minimux.example.properties")
    f.inputStream().use { load(it) }
}
fun mxProp(key: String) = (mx.getProperty(key) ?: "").trim()

android {
    namespace = "com.maxmetrics.pocketlink"
    compileSdk = 35

    defaultConfig {
        applicationId = mxProp("applicationId").ifEmpty { "com.example.minimux" }
        minSdk = 31          // Android 12+: the new Bluetooth permissions
        targetSdk = 35
        versionCode = 2
        versionName = "1.0"
        buildConfigField("String", "BRAIN_URL", "\"${mxProp("brainUrl")}\"")
        buildConfigField("String", "FEED_URL", "\"${mxProp("feedUrl")}\"")
    }

    signingConfigs {
        create("shared") {
            storeFile = appKey
            storePassword = "minimux-link"
            keyAlias = "minimux"
            keyPassword = "minimux-link"
        }
    }

    buildTypes {
        debug {
            if (appKey.exists()) signingConfig = signingConfigs.getByName("shared")
            else logger.warn("MiniMux Link: no shared signing key (copy secrets.key to this PC); signing with this PC's own debug key")
        }
        release {
            isMinifyEnabled = false
            if (appKey.exists()) signingConfig = signingConfigs.getByName("shared")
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
        compose = true
        buildConfig = true
    }
}

dependencies {
    val bom = platform("androidx.compose:compose-bom:2024.10.01")
    implementation(bom)
    implementation("androidx.activity:activity-compose:1.9.3")
    implementation("androidx.compose.material3:material3")
    implementation("androidx.compose.ui:ui")
    implementation("androidx.compose.material:material-icons-core")
}