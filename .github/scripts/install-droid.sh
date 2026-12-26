#!/bin/sh -xe

sudo apt-get update -qq
sudo apt-get install -q -y default-jdk-headless unzip

curl -fsSL -o ndk.zip https://dl.google.com/android/repository/android-ndk-r27d-linux.zip
curl -fsSL -o build-tools.zip https://dl.google.com/android/repository/build-tools_r30-linux.zip
curl -fsSL -o android.jar https://raw.githubusercontent.com/Sable/android-platforms/master/android-34/android.jar
unzip -q ndk.zip
unzip -q build-tools.zip

# CMake signs app.apk with ~/.android/debug.keystore (password: android)
mkdir -p ~/.android
rm -f ~/.android/debug.keystore
keytool -genkeypair -v \
    -keystore ~/.android/debug.keystore \
    -storepass android -keypass android \
    -alias androiddebugkey \
    -keyalg RSA -keysize 2048 -validity 10000 \
    -dname "CN=Android Debug,O=Android,C=US" \
    -noprompt

git submodule update --init extlib/libdxfrw extlib/mimalloc extlib/eigen \
  extlib/libpng extlib/freetype
