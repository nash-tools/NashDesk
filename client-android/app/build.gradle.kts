plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.nashdesk.client"
    compileSdk = 35
    buildToolsVersion = "35.0.1"
    ndkVersion = "28.2.13676358"

    defaultConfig {
        applicationId = "com.nashdesk.client"
        minSdk = 33
        targetSdk = 35
        versionCode = 1
        versionName = "1.0.0"

        ndk {
            // CRITICAL: Redmi Note 14 Pro+ 5G is arm64-v8a ONLY
            abiFilters += listOf("arm64-v8a")
        }

        externalNativeBuild {
            cmake {
                abiFilters("arm64-v8a")
                arguments("-DANDROID_STL=c++_shared")
                cppFlags("-std=c++20 -O3 -Wall -Wextra")
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            signingConfig = signingConfigs.getByName("debug")
        }
        debug {
            isDebuggable = true
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions {
        jvmTarget = "17"
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.31.6"
        }
    }

    packaging {
        jniLibs {
            useLegacyPackaging = false
        }
    }

    lint {
        // Pre-installed SDK build-tools 37.0 triggers AGP 8.x parser "For input string: 37.0" in lintVitalAnalyzeRelease
        checkReleaseBuilds = false
        abortOnError = false
    }
}

dependencies {
    implementation("androidx.core:core-ktx:1.15.0")
    implementation("androidx.appcompat:appcompat:1.7.0")
    implementation("com.google.android.material:material:1.12.0")
}
