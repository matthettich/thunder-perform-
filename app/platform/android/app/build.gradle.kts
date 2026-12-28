plugins {
    id("com.android.application")
}

// The app's version, typed once: app/VERSION, the same file the desktop builds read (app/CMakeLists.txt). The build
// number is appended so each rolling APK is a distinct version on the device.
val appVersion = file("../../../VERSION").readText().trim()

// The General MIDI SoundFont and its MIT notice, copied from the engine submodule into the APK's assets/sounds/.
val gmAssets = layout.buildDirectory.dir("generated/gm-assets").get().asFile
val copyGmFont = tasks.register<Copy>("copyGmFont") {
    from(file("../../../../thunder-plus/sounds")) { include("FluidR3Mono_GM.sf3", "FluidR3Mono_License.md") }
    into(gmAssets.resolve("sounds"))
}
tasks.named("preBuild") { dependsOn(copyGmFont) }

android {
    namespace = "app.thunderperform"
    compileSdk = 35

    defaultConfig {
        applicationId = "app.thunderperform"
        minSdk = 29                 // AAudio's low-latency path and the Fold
        targetSdk = 35
        versionCode = ((project.findProperty("buildNumber") as String?) ?: "1").toIntOrNull() ?: 1
        versionName = "$appVersion.$versionCode"
        resValue("string", "app_name", "Thunder Perform")
        ndk { abiFilters += "arm64-v8a" }   // the phone (Galaxy Z Fold); other ABIs come with the release work
        externalNativeBuild {
            cmake {
                arguments += listOf("-DANDROID_STL=c++_static",
                        "-DTP_BUILD_NUMBER=" + ((project.findProperty("buildNumber") as String?) ?: "1"))
            }
        }
    }

    // One key for every build. Without this each CI runner made its own debug key, and Android refuses to update an app
    // with one signed by a different key. A public throwaway for test builds, never for a release (docs/DECISIONS.md 49).
    signingConfigs {
        getByName("debug") {
            storeFile = rootProject.file("ci-debug.keystore")
            storePassword = "android"
            keyAlias = "androiddebugkey"
            keyPassword = "android"
        }
    }

    // One native library, two Java classes (ThunderActivity forwards the document picker's result, decision 29; MidiPorts
    // opens MIDI devices), no Kotlin. The classes live at src/main/java, which is where Gradle looks without a source set.
    externalNativeBuild {
        cmake { path = file("src/main/cpp/CMakeLists.txt") }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    packaging { jniLibs { useLegacyPackaging = false } }

    sourceSets.getByName("main").assets.srcDir(gmAssets)
    androidResources { noCompress += "sf3" }   // stored as it is: it is Vorbis already, and it is read whole
}
