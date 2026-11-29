import java.util.Properties

plugins {
    alias(libs.plugins.android.application)
    alias(libs.plugins.kotlin.compose)
}

// Optional release signing: put keystore.properties (git-ignored) next to this project's settings.gradle.kts with
// storeFile, storePassword, keyAlias, keyPassword. Without it the release APK is built unsigned.
val keystoreProps = Properties().apply {
    val f = rootProject.file("keystore.properties")
    if (f.exists()) f.inputStream().use { load(it) }
}

android {
    namespace = "com.unode.monitor"
    // androidx.compose 1.13 needs API 37.1 or newer to compile; targetSdk stays 37 (the local-network permission rules).
    compileSdk {
        version = release(37) { minorApiLevel = 2 }
    }

    defaultConfig {
        applicationId = "com.unode.monitor"
        minSdk = 29
        targetSdk = 37
        versionCode = 1
        versionName = "1.0"
    }

    signingConfigs {
        if (keystoreProps.containsKey("storeFile")) {
            create("release") {
                storeFile = rootProject.file(keystoreProps.getProperty("storeFile"))
                storePassword = keystoreProps.getProperty("storePassword")
                keyAlias = keystoreProps.getProperty("keyAlias")
                keyPassword = keystoreProps.getProperty("keyPassword")
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "proguard-rules.pro")
            signingConfigs.findByName("release")?.let { signingConfig = it }
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    buildFeatures {
        compose = true
    }
}

dependencies {
    val bom = platform(libs.androidx.compose.bom)
    implementation(bom)
    implementation(libs.androidx.compose.ui)
    implementation(libs.androidx.compose.material3)
    implementation(libs.androidx.compose.ui.tooling.preview)
    debugImplementation(libs.androidx.compose.ui.tooling)

    implementation(libs.androidx.activity.compose)
    implementation(libs.androidx.lifecycle.runtime.compose)
    implementation(libs.androidx.lifecycle.viewmodel.compose)
    implementation(libs.androidx.datastore.preferences)
    implementation(libs.kotlinx.coroutines.android)
    implementation(libs.okhttp)

    testImplementation(libs.junit)
    testImplementation(libs.org.json)
    testImplementation(libs.okhttp.mockwebserver)
}

// Every assembleRelease also copies the APK to the shared folder as UNODEMonitor-release.apk (the debug APK is not shared).
// Default folder C:/shared; set the UNODE_APK_DIR environment variable to use another one.
val apkShareDir = providers.environmentVariable("UNODE_APK_DIR").orElse("C:/shared")
listOf("Release").forEach { variant ->
    val lower = variant.lowercase()
    val copyTask = tasks.register<Copy>("share${variant}Apk") {
        from(layout.buildDirectory.dir("outputs/apk/$lower")) {
            include("*.apk")
            rename { "UNODEMonitor-$lower.apk" }
        }
        into(apkShareDir)
    }
    tasks.matching { it.name == "assemble$variant" }.configureEach { finalizedBy(copyTask) }
}
