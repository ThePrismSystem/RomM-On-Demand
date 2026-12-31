// Builds and tests the Android kit the way a host app with AGP 9 and its built-in Kotlin does.
pluginManagement {
    repositories {
        google()
        mavenCentral()
        gradlePluginPortal()
    }
}

dependencyResolutionManagement {
    repositories {
        google()
        mavenCentral()
    }
}

rootProject.name = "romm-kit-host"
include(":romm-kit")
project(":romm-kit").projectDir = file("../../android/kit")
