plugins {
    id("com.android.application") version "9.3.1"
}

val kit2dAndroidJava = rootProject.file("../.deps/kit2d-android/java")
val kit2dProguard = rootProject.file("../.deps/kit2d-android/kit2d-events.pro")
val libvlcStagedDir = rootProject.file("../.deps/libvlc-android")
val libvlcIncludeDir = File(libvlcStagedDir, "include")

val libvlcAarConfig = configurations.create("libvlcAar")

dependencies {
    implementation("org.videolan.android:libvlc-all:3.6.0")
    libvlcAarConfig("org.videolan.android:libvlc-all:3.6.0@aar")
}

val extractAndroidLibVlc = tasks.register<Copy>("extractAndroidLibVlc") {
    outputs.files(
        File(libvlcStagedDir, "arm64-v8a/libvlc.so"),
        File(libvlcStagedDir, "armeabi-v7a/libvlc.so")
    )
    val aarFile = provider { libvlcAarConfig.singleFile }
    from(aarFile.map { zipTree(it) }) {
        include("jni/arm64-v8a/libvlc.so", "jni/armeabi-v7a/libvlc.so")
        eachFile {
            relativePath = RelativePath(true, relativePath.segments[1], name)
        }
        includeEmptyDirs = false
    }
    into(libvlcStagedDir)
}

android {
    namespace = "com.movieblast.app"
    compileSdk = 36
    ndkVersion = "28.2.13676358"

    defaultConfig {
        applicationId = "com.movieblast.app"
        minSdk = 24
        targetSdk = 35
        versionCode = 1
        versionName = "0.1.0"

        ndk {
            abiFilters += setOf("arm64-v8a", "armeabi-v7a")
        }

        externalNativeBuild {
            cmake {
                targets += "movieblast"
                arguments += listOf(
                    "-DANDROID_STL=c++_static",
                    "-DMOVIEBLAST_BUILD_TESTS=OFF",
                    "-DKITFS_ENABLE_CURL=ON",
                    "-DKITFS_FETCH_CURL=ON",
                    "-DMOVIEBLAST_ANDROID_LIBVLC_DIR=${libvlcStagedDir.absolutePath}",
                    "-DMOVIEBLAST_ANDROID_VLC_INCLUDE_DIR=${libvlcIncludeDir.absolutePath}"
                )
            }
        }
    }

    externalNativeBuild {
        cmake {
            path = rootProject.file("../CMakeLists.txt")
            version = "4.1.2+"
        }
    }

    sourceSets.named("main") {
        java.directories.add(kit2dAndroidJava.path)
        assets.directories.add(rootProject.file("../assets").path)
        assets.directories.add(rootProject.file("../../kitfs/assets").path)
    }

    buildTypes {
        debug {
            externalNativeBuild {
                cmake {
                    cFlags += "-O2"
                    cppFlags += "-O2"
                }
            }
        }
        release {
            isMinifyEnabled = false
            if (kit2dProguard.exists()) {
                proguardFiles(
                    getDefaultProguardFile("proguard-android-optimize.txt"),
                    kit2dProguard
                )
            }
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}

tasks.configureEach {
    if (name.startsWith("configureCMake") || name.startsWith("buildCMake")) {
        dependsOn(extractAndroidLibVlc)
    }
}
