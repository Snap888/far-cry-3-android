#!/bin/sh
# Gradle debug APK (jniLibs/arm64-v8a/libacrecomp.so must be built first). Run in ac-hostdev with the SDK at /sdk.
set -e
cd /w
echo "sdk.dir=/sdk" > android/local.properties
export GRADLE_USER_HOME=/w/work/gradle ANDROID_USER_HOME=/w/work/android-user HOME=/w/work/home
mkdir -p $HOME
# a fresh package: the incremental packager leaves the replaced 600 MB .so as a hole in the APK
rm -rf android/app/build/outputs/apk android/app/build/intermediates/apk android/app/build/intermediates/incremental/packageDebug
(cd android && sh ./gradlew --no-daemon -q assembleDebug)
VER=$(sed -n 's/.*versionName = "\(.*\)".*/\1/p' android/app/build.gradle.kts)
cp android/app/build/outputs/apk/debug/app-debug.apk "out/AssassinsCreed-Android-$VER.apk"
ls -la "out/AssassinsCreed-Android-$VER.apk"
