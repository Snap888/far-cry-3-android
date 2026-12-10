plugins { id("com.android.application") }

android {
    namespace = "ch.plum.fc3recomp"
    compileSdk = 35
    ndkVersion = "27.3.13750724"   // the NDK tools/build_android_so.sh uses; AGP strips libfc3recomp.so with it
    buildToolsVersion = "35.0.0"
    defaultConfig {
        applicationId = "ch.plum.fc3recomp"
        minSdk = 29
        targetSdk = 35
        versionCode = 9
        versionName = "0.1.7-mod"
        ndk { abiFilters += "arm64-v8a" }
    }
    // libfc3recomp.so (runtime + Lazy JIT or lifted game code) is prebuilt locally with the
    // NDK; see port/RECOMP_STATUS.md.
    packaging {
        jniLibs {
            useLegacyPackaging = true
            keepDebugSymbols += "**/libvulkan_turnip.so"
        }
    }
    buildTypes {
        getByName("debug") { isDebuggable = true }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}
