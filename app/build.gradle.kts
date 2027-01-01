plugins { id("com.android.application"); kotlin("plugin.compose") }
val out = rootDir.resolve("build")
val gitCode = providers.exec { commandLine("git", "rev-list", "--count", "HEAD"); workingDir = rootDir; isIgnoreExitValue = true }.standardOutput.asText.map { it.trim().toIntOrNull() ?: 1 }.get()
android {
    namespace = "moe.n4tsu.ash"
    compileSdk { version = release(37) { minorApiLevel = 1 } }
    defaultConfig { applicationId = System.getenv("DROIDMONY_APP_ID") ?: "moe.n4tsu.ash"; manifestPlaceholders["label"] = System.getenv("DROIDMONY_LABEL") ?: "Droidmony"; minSdk = 31; targetSdk = 36; versionCode = gitCode; versionName = "0.3.0"; ndk { abiFilters += "arm64-v8a" } }
    // the key the app on the phone was signed with: with another one Android would want it removed first, and HarmonyOS' data with it. build.sh sets these
    signingConfigs { create("own") { val pass = System.getenv("DROIDMONY_KEY_PASS") ?: "android"; storeFile = file(System.getenv("DROIDMONY_KEY") ?: out.resolve("debug.jks").path); storePassword = pass; keyPassword = pass; keyAlias = System.getenv("DROIDMONY_KEY_ALIAS") ?: "msh"
        enableV1Signing = true; enableV2Signing = true; enableV3Signing = true } } // v1 as well, for installers that look into META-INF
    buildTypes { configureEach { signingConfig = signingConfigs["own"]; isMinifyEnabled = true; isShrinkResources = true; proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "keep.pro") } }
    sourceSets["main"].apply { jniLibs.directories.add(out.resolve("jni").path); assets.directories.add(out.resolve("assets").path) }
    packaging {
        dex { useLegacyPackaging = true }
        jniLibs { useLegacyPackaging = true; keepDebugSymbols += "**/*.so" } // libmsh.so is a program: it has to lie in the file system
        resources { excludes += listOf("META-INF/androidx/**", "META-INF/*.version", "META-INF/LICENSE*", "META-INF/AL2.0", "META-INF/LGPL2.1", "META-INF/versions/**") }
    }
    compileOptions { sourceCompatibility = JavaVersion.VERSION_17; targetCompatibility = JavaVersion.VERSION_17 }
    buildFeatures { compose = true; aidl = true }
    // Keep only the app's own locales (res/values-*/strings.xml + en) and store msh.bin uncompressed (already XZ-compressed).
    androidResources {
        generateLocaleConfig = true
        localeFilters += listOf("en") + (layout.projectDirectory.dir("src/main/res").asFile.listFiles()?.mapNotNull { if (it.isDirectory && it.name.startsWith("values-") && it.resolve("strings.xml").isFile) it.name.removePrefix("values-") else null }?.sorted() ?: emptyList())
        noCompress += "bin"
    }
    lint { checkReleaseBuilds = false }
}
dependencies {
    implementation(project(":shared"))
    implementation("androidx.activity:activity-compose:1.13.1")
    implementation("androidx.compose.foundation:foundation:1.13.1")
    implementation("androidx.compose.material3:material3:1.5.0")
    implementation("dev.rikka.shizuku:api:13.1.5")
    implementation("dev.rikka.shizuku:provider:13.1.5")
}
kotlin { compilerOptions { optIn.addAll("androidx.compose.material3.ExperimentalMaterial3Api", "androidx.compose.material3.ExperimentalMaterial3ExpressiveApi", "androidx.compose.foundation.ExperimentalFoundationApi", "androidx.compose.foundation.layout.ExperimentalLayoutApi") } }
