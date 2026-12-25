plugins {
    id("com.android.application")
}

android {
    namespace = "com.b3port.burnout3"
    compileSdk = 34
    ndkVersion = "26.1.10909125"

    defaultConfig {
        applicationId = "com.b3port.burnout3"
        minSdk = 31
        targetSdk = 31
        versionCode = 1
        versionName = "1.0.0"
        ndk {
            abiFilters += listOf("arm64-v8a")
            debugSymbolLevel = "NONE"
        }
        externalNativeBuild {
            cmake {
                arguments += listOf(
                    "-DANDROID_STL=c++_shared",
                    "-DANDROID_PLATFORM=android-31",
                    "-DCMAKE_BUILD_TYPE=Release"
                )
                cppFlags += listOf(
                    "-std=c++20",
                    "-ffp-contract=off",
                    "-fno-strict-aliasing",
                    "-fno-fast-math"
                )
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            isDebuggable = true
            signingConfig = signingConfigs.getByName("debug")
        }
        debug {
            signingConfig = signingConfigs.getByName("debug")
        }
    }

    packaging {
        jniLibs {
            useLegacyPackaging = true
        }
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_11
        targetCompatibility = JavaVersion.VERSION_11
    }

    lint {
        disable += "ExpiredTargetSdkVersion"
    }
}

dependencies {
    implementation("androidx.core:core:1.13.1")
}

val sdlRoot: String = System.getenv("B3_SDL3_ROOT") ?: file("../../ext/SDL3-3.4.2").canonicalPath
android.sourceSets.getByName("main").java.srcDirs("$sdlRoot/android-project/app/src/main/java")