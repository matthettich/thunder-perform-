plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

// The repo root is three folders above this project (app/platform/android).
val repoRoot = rootDir.resolve("../../..").canonicalFile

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

    externalNativeBuild {
        cmake { path = file("src/main/cpp/CMakeLists.txt") }
    }

    buildFeatures { buildConfig = true }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions { jvmTarget = "17" }

    // The page (app/web) is copied into the APK's assets/web, so the web view loads file:///android_asset/web/index.html.
    sourceSets["main"].assets.srcDir(layout.buildDirectory.dir("webassets"))
    androidResources { noCompress += listOf("json") }
    packaging { jniLibs { useLegacyPackaging = false } }
}

val copyWebAssets = tasks.register<Copy>("copyWebAssets") {
    from(repoRoot.resolve("app/web")) { exclude("**/*.md") }
    into(layout.buildDirectory.dir("webassets/web"))
}
tasks.configureEach {
    if (name.startsWith("merge") && name.endsWith("Assets")) dependsOn(copyWebAssets)
    if (name.startsWith("lint") || name.contains("Lint")) dependsOn(copyWebAssets)
}
