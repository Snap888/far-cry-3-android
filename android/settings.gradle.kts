pluginManagement {
    repositories {
        google()
        // Google-hosted mirror prevents transient Maven Central throttling (HTTP 429)
        // from blocking clean-room CI builds.
        maven { url = uri("https://maven-central.storage-download.googleapis.com/maven2") }
        mavenCentral()
        gradlePluginPortal()
    }
}
dependencyResolutionManagement {
    repositoriesMode.set(RepositoriesMode.FAIL_ON_PROJECT_REPOS)
    repositories {
        google()
        // Keep the mirror ahead of repo.maven.apache.org; Gradle falls back to Central.
        maven { url = uri("https://maven-central.storage-download.googleapis.com/maven2") }
        mavenCentral()
    }
}
rootProject.name = "AssassinsCreedRecomp"
include(":app")
