plugins {
    id("com.android.application") version "9.5.3" apply false
    kotlin("multiplatform") version "2.5.0" apply false
    kotlin("plugin.compose") version "2.5.0" apply false
}
// nothing built lies among the sources
allprojects { layout.buildDirectory.set(rootDir.resolve("build/gradle/$name")) }
