plugins {
    id("com.android.application")
}

android {
    namespace = "app.thunderperform"
    compileSdk = 35

    defaultConfig {
        applicationId = "app.thunderperform"
        minSdk = 29                 // AAudio's low-latency path and the Fold
        targetSdk = 35
        versionCode = ((project.findProperty("buildNumber") as String?) ?: "1").toIntOrNull() ?: 1
        versionName = "0.1.$versionCode"
        resValue("string", "app_name", "Thunder Perform")
        ndk { abiFilters += "arm64-v8a" }   // the phone (Galaxy Z Fold); other ABIs come with the release work
        externalNativeBuild {
            cmake { arguments += listOf("-DANDROID_STL=c++_static") }
        }
    }

    // No Java, no Kotlin, no assets: the app is one native library (android:hasCode="false").
    externalNativeBuild {
        cmake { path = file("src/main/cpp/CMakeLists.txt") }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    packaging { jniLibs { useLegacyPackaging = false } }
}
