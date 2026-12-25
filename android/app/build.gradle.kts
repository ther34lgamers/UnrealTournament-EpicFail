plugins { id("com.android.application") }

// Unreal Tournament on OldUnreal 469e for Android: the glibc engine inside the app, the game's data from the player's own install
// (docs/ANDROID.md).
// Release signing: a keystore outside the repository (default ~/.config/ut99-android/release.jks, its password in release.pass
// next to it; or UT_RELEASE_KEYSTORE / UT_RELEASE_PASSFILE). Without it, assembleRelease builds an unsigned APK.
val releaseKeystore = file(System.getenv("UT_RELEASE_KEYSTORE") ?: "${System.getProperty("user.home")}/.config/ut99-android/release.jks")
val releasePassFile = file(System.getenv("UT_RELEASE_PASSFILE") ?: "${releaseKeystore.parent}/release.pass")

android {
    namespace = "org.realgamers.ut99"
    compileSdk = 35
    buildToolsVersion = "35.0.0"
    ndkVersion = "27.2.12479018"
    defaultConfig {
        applicationId = "org.realgamers.ut99"
        minSdk = 29
        targetSdk = 34
        versionCode = (project.findProperty("utVersionCode") as String? ?: "1").toInt()
        versionName = project.findProperty("utVersionName") as String? ?: "0.0.0-dev"
    }
    signingConfigs {
        if (releaseKeystore.isFile && releasePassFile.isFile) create("release") {
            storeFile = releaseKeystore; storePassword = releasePassFile.readText().trim()
            keyAlias = "ut99"; keyPassword = releasePassFile.readText().trim()
        }
    }
    // the glibc loader, libraries and engine modules ship as lib*.so files, extracted to the (executable) native library folder, never stripped
    packaging { jniLibs { useLegacyPackaging = true; keepDebugSymbols += setOf("**/*.so") } }
    buildTypes {
        debug { isMinifyEnabled = false }
        release { isMinifyEnabled = false; signingConfig = signingConfigs.findByName("release") }
    }
    // src/ut-res: the launcher icon, made from the player's UnrealTournament.exe by tools/android_icon.py (game artwork: never committed)
    sourceSets["main"].res.srcDirs("src/main/res", "src/ut-res")
}
