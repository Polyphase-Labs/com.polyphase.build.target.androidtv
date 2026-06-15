# Polyphase Build Target - Android TV

This addon adds an **Android TV** target in the Polyphase Packaging window.

It reuses the engine's existing Android runtime, then applies TV-specific
changes during packaging. In short: you configure a profile, press **Build**,
and get an Android TV APK (or AAB) in your project output folder.

## What this addon does

On each build, it:

- Stages the engine Android template into:
  `<project>/Intermediate/BuildTargets/AndroidTV/Android/`
- Applies an Android TV manifest (LEANBACK launcher category, no touch
  requirement, leanback feature, TV banner reference)
- Updates `app/build.gradle` with your profile values
- Updates `res/values/strings.xml` with your app label
- Uses your banner PNG if provided, otherwise falls back to a placeholder
- Runs Gradle and copies the output to:
  `<project>/Build/AndroidTV/<projectName>-android-tv.apk`

## Requirements

| Component      | Required          | Notes                                                                                     |
| -------------- | ----------------- | ----------------------------------------------------------------------------------------- |
| Android SDK    | Yes               | Set `ANDROID_SDK_ROOT` (preferred) or `ANDROID_HOME`. Include `platform-tools/adb`. |
| JDK 17+        | Yes               | Required by Android Gradle Plugin 8. Must be on `PATH`.                                 |
| Android NDK    | Yes               | Usually resolved automatically from SDK Manager. Can be overridden in profile options.    |
| `adb`        | For Run on Device | Usually comes with Android platform-tools.                                                |
| Gradle wrapper | Included          | Uses `<engineDir>/Standalone/Android/gradlew[.bat]`.                                    |
| Bash (Windows) | Yes               | Git Bash or WSL. The `.bat` wrapper tries to find it automatically.                     |

Tip: installing Android Studio is usually the easiest way to get SDK + NDK + tools.

## One-time setup

1. Install Android Studio.
2. (Optional) Install an Android TV AVD if you want emulator testing.
3. Set `ANDROID_SDK_ROOT` to your SDK folder.
4. Make sure JDK 17+ is on `PATH`.


## Profile options (Packaging window)

Choose the **Android TV** target and configure:

| Field            | Default                       | What it controls                                                      |
| ---------------- | ----------------------------- | --------------------------------------------------------------------- |
| Application ID   | `com.example.polyphasegame` | Used in `build.gradle` and manifest. Must be unique for Play Store. |
| App Label        | `Polyphase Game`            | Launcher name (`res/values/strings.xml` -> `app_name`).           |
| Version Name     | `1.0.0`                     | `versionName` in Gradle.                                            |
| Version Code     | `1`                         | `versionCode` in Gradle. Must increase each release.                |
| Gradle Task      | `assembleRelease`           | `assembleRelease`, `assembleDebug`, or `bundleRelease`.         |
| Signing Mode     | `debug`                     | Current flow uses debug signing config for release builds.           |
| Min SDK          | `24`                        | Minimum Android API level.                                            |
| Target SDK       | `33`                        | Compatibility target API level.                                       |
| Compile SDK      | `33`                        | Compile API level.                                                    |
| TV Banner Path   | empty (placeholder used)      | Absolute or project-relative PNG, 16:9.                               |
| Android SDK Root | empty (env var used)          | Overrides `ANDROID_SDK_ROOT` / `ANDROID_HOME`.                    |
| Android NDK Root | empty (auto-resolved)         | Overrides Gradle NDK path.                                            |
| Device Serial    | empty (first device)          | Selects device for `adb -s <serial> ...`.                           |

## Build output

Press **Build** on the Android TV profile.

The build script (`Scripts/build-android-tv.sh`, or `.bat` on Windows) stages,
patches, overlays, and runs Gradle. Output is copied to:

- APK: `<project>/Build/AndroidTV/<projectName>-android-tv.apk`
- AAB: `<project>/Build/AndroidTV/<projectName>-android-tv.aab`

If you enable **Force Rebuild**, the staging directory is wiped first so Gradle
runs from a clean template copy.

## Run on a TV device

```bash
adb install -r Build/AndroidTV/MyGame-android-tv.apk
adb shell monkey -p com.example.mygame 1
adb logcat | grep -i Polyphase
```

The Packaging window's **Run on Device** button issues equivalent commands.
Set **Device Serial** if more than one device/emulator is attached.

## TV gameplay checklist

This addon makes the app TV-launchable, but your game still needs TV UX:

- Full D-pad / remote / gamepad navigation (no touch-only flow)
- Clear focus behavior and visible selection state
- Text readable at 10-foot viewing distance
- Landscape-friendly UI
- Standard confirm/back/pause mappings

## Quick verification after build

```bash
unzip -l Build/AndroidTV/MyGame-android-tv.apk \
  | grep -E 'AndroidManifest|lib/arm64-v8a|assets|tv_banner'

aapt dump badging Build/AndroidTV/MyGame-android-tv.apk \
  | grep -E 'leanback|touchscreen|application-label|package'

apkanalyzer manifest print Build/AndroidTV/MyGame-android-tv.apk \
  | grep -E 'LEANBACK_LAUNCHER|touchscreen|banner|leanback'
```

You should see:

- `lib/arm64-v8a/libstandalone.so`
- Cooked files under `assets/`
- `android.hardware.touchscreen` marked `required="false"`
- `android.intent.category.LEANBACK_LAUNCHER`
- Banner reference to `@drawable/tv_banner`

## Known limitations

- `bundleRelease` creates an `.aab`, but direct install flow needs bundletool.
- Release keystore signing is not yet wired into this flow.
- This addon targets Android TV only (phone/tablet Android uses built-in target).

## References

- Android TV start guide: https://developer.android.com/training/tv/start/start
- Android TV hardware requirements: https://developer.android.com/training/tv/start/hardware
- TV icon/banner guidelines: https://developer.android.com/design/ui/tv/guides/system/tv-app-icon-guidelines
- Vulkan native engines on Android: https://developer.android.com/games/develop/vulkan/native-engine-support

## Files in this addon

| Path                                                           | Purpose                                                       |
| -------------------------------------------------------------- | ------------------------------------------------------------- |
| `package.json`                                               | Native addon manifest and build target metadata.              |
| `Source/ComPolyphaseBuildTargetAndroidtv.cpp`                | Editor plugin entry, profile UI, validation, build/run hooks. |
| `Scripts/build-android-tv.sh`                                | Main build script (staging + overlays + Gradle).              |
| `Scripts/build-android-tv.bat`                               | Windows wrapper that forwards to the shell script.            |
| `Overlay/AndroidManifest.tv.xml`                             | TV manifest template with token substitution.                 |
| `Overlay/res/values/strings.xml`                             | App label template override (`app_name`).                   |
| `Overlay/res/drawable/tv_banner.xml`                         | Placeholder banner when no PNG is provided.                   |
| `CMakeLists.txt`, `build.sh`, `build.bat`, `*.vcxproj` | Builds the addon's editor-side DLL.                           |
| `README.md`                                                  | This documentation.                                           |
