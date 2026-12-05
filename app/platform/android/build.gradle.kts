// Versions pinned to the ones Thunder Plus's native Android build uses (its native/android), so the toolchain is
// one known-good set across the two repos. No Kotlin: this app is native only (see app/src/main/AndroidManifest.xml).
plugins {
    id("com.android.application") version "8.7.3" apply false
}
