# Building for Android

The Android build produces an APK for 64-bit ARM devices (`arm64-v8a`) running
Android 10 or later. It uses Gradle for the app and CMake with vcpkg for the
emulator itself, which is built as a shared library (`libmain.so`) and started
by SDL's `SDLActivity`.

## Requirements

- JDK 17 or later
- Android SDK with platform 35, build tools 35.0.0 and CMake 3.31.6
- Android NDK 28.2.13676358
- A vcpkg checkout

Install the SDK packages with `sdkmanager`:

``` shell
sdkmanager "platforms;android-35" "build-tools;35.0.0" \
           "ndk;28.2.13676358" "cmake;3.31.6"
```

## Building

Point the build at the NDK and vcpkg, then run Gradle from the `android`
directory:

``` shell
export ANDROID_HOME=$HOME/Android/Sdk
export ANDROID_NDK_HOME=$ANDROID_HOME/ndk/28.2.13676358
export VCPKG_ROOT=$HOME/vcpkg

cd android
./gradlew assembleDebug
```

The first build compiles all the dependencies with vcpkg and takes a while.
The APK is written to `android/app/build/outputs/apk/debug/`.

Install it on a device with USB debugging enabled:

``` shell
adb install -r app/build/outputs/apk/debug/app-debug.apk
adb logcat -s DOSBox SDL
```

## How the app works

- The launcher screen lets you choose a games folder, which is mounted as drive
  C:. DOSBox reads games as normal files, so the app asks for "All files
  access" on Android 11 and later.
- The config file and mapper file are kept in the app's private storage.
- The bundled resources are copied to the app's private storage when the app is
  first started or updated.
- The back button, or Select and Start pressed together on a controller, opens
  a menu with the on-screen keyboard, the mapper, pause and quit.
- Touch input acts as a mouse; `mouse_capture` defaults to `seamless`.
- Only the `texture` output is available, as the OpenGL renderer needs desktop
  OpenGL.
