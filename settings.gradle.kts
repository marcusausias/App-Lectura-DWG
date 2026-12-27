pluginManagement {
    repositories {
        google()
        mavenCentral()
        gradlePluginPortal()
    }
}

dependencyResolutionManagement {
    repositoriesMode.set(RepositoriesMode.FAIL_ON_PROJECT_REPOS)
    repositories {
        // Pesa 158 MB y Maven Central rechaza a menudo su descarga (error 429)
        // desde servidores compartidos como los de GitHub. Se pide a la copia
        // oficial de Maven Central que mantiene Google.
        exclusiveContent {
            forRepository {
                maven("https://maven-central.storage-download.googleapis.com/maven2")
            }
            filter { includeModule("org.robolectric", "nativeruntime-dist-compat") }
        }
        google()
        mavenCentral()
    }
}

rootProject.name = "AppLecturaDWG"
include(":app")
