// Versions pinned to the ones Thunder Plus's native Android build uses (its native/android), so the toolchain is
// one known-good set across the two repos.
plugins {
    id("com.android.application") version "8.7.3" apply false
    id("org.jetbrains.kotlin.android") version "2.0.21" apply false
}
