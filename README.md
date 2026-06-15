# Polyphase Build Target — Android TV

Adds an **Android TV** entry to the Polyphase editor's Packaging window.
Builds on the engine's existing Android NativeActivity / Vulkan runtime — no
new core platform enum, no second renderer. The Android TV deltas live
entirely in this addon:

- Stages the engine's `Standalone/Android/` template into
  `<project>/Intermediate/BuildTargets/AndroidTV/Android/` per build.
  The engine template is never mutated.
- Overlays an Android TV manifest (LEANBACK_LAUNCHER intent category,
  touchscreen marked `required="false"`, leanback feature declared,
  `android:banner` reference on both `<application>` and `<activity>`).
- Patches `app/build.gradle` (`applicationId`, `namespace`, `versionCode`,
  `versionName`, `minSdk`, `targetSdk`, `compileSdk`) from per-profile
  options.
- Substitutes `<string name="app_name">` in `res/values/strings.xml`.
- Drops a user-supplied TV banner PNG into `res/drawable-nodpi/tv_banner.png`,
  or falls back to a placeholder vector banner shipped with the addon.
- Runs Gradle natively (no WSL), produces the APK, and copies it to
  `<project>/Build/AndroidTV/<projectName>-android-tv.apk`.

## Toolchain

| Component             | Required           | Notes                                                                          |
| --------------------- | ------------------ | ------------------------------------------------------------------------------ |
| Android SDK           | yes                | Set `ANDROID_SDK_ROOT` (preferred) or `ANDROID_HOME`. Must include `platform-tools/adb`. |
| JDK 17+               | yes                | Android Gradle Plugin 8 baseline. Must be on `PATH`.                          |
| Android NDK           | yes                | Resolved by Gradle from SDK Manager automatically; override via profile if needed. |
| `adb`                 | for Run on Device  | Usually comes with platform-tools. Add `platform-tools/` to `PATH`.            |
| Gradle wrapper        | shipped            | `<engineDir>/Standalone/Android/gradlew[.bat]` — used as-is from staging.      |
| Bash (Windows only)   | yes                | Git for Windows or WSL. The Windows wrapper (`build-android-tv.bat`) finds it automatically. |

Install Android Studio (https://developer.android.com/studio) for the
SDK + NDK; that's the lowest-friction setup. Gradle itself runs natively on
all hosts — only the staging / overlay / sed portion of the build script
needs bash.

## Per-profile options

Open the Polyphase editor's **Packaging** window, pick the **Android TV**
target, and set:

| Field                | Default                         | Effect                                                                  |
| -------------------- | ------------------------------- | ----------------------------------------------------------------------- |
| Application ID       | `com.example.polyphasegame`     | Substituted into `build.gradle` (`applicationId` + `namespace`) and `AndroidManifest.xml`. Reverse-DNS string, must be unique on Google Play. |
| App Label            | `Polyphase Game`                | Substituted into `res/values/strings.xml`'s `app_name` (shown under the launcher tile). |
| Version Name         | `1.0.0`                         | Substituted into `build.gradle`'s `versionName`.                       |
| Version Code         | `1`                             | Substituted into `build.gradle`'s `versionCode`. Integer, monotonically increasing per release. |
| Gradle Task          | `assembleRelease`               | `assembleRelease` (APK) / `assembleDebug` (APK, debug-signed) / `bundleRelease` (AAB). |
| Signing Mode         | `debug`                         | First pass uses the template's debug signingConfig for `assembleRelease`. Release keystore is a follow-up. |
| Min SDK              | `24`                            | Android API level baseline. 21+ recommended for TV; engine ships 24.   |
| Target SDK           | `33`                            | Compatibility target.                                                  |
| Compile SDK          | `33`                            | API level the app is compiled against.                                 |
| TV Banner Path       | (empty → placeholder)           | Absolute or project-relative PNG. 16:9, Google recommends 320x180 xhdpi. |
| Android SDK Root     | (empty → env var)               | Override for `ANDROID_SDK_ROOT` / `ANDROID_HOME`.                      |
| Android NDK Root     | (empty → Gradle resolves)       | Override the NDK Gradle picks up.                                      |
| Device Serial        | (empty → first adb device)      | `adb -s <serial>` for Run on Device / Emulator (e.g. `emulator-5554`). |

## One-time setup

1. Install Android Studio, including the **Android TV system image** AVD if
   you want to test in an emulator.
2. Set `ANDROID_SDK_ROOT` to your SDK install (e.g.
   `C:\Users\<you>\AppData\Local\Android\Sdk` on Windows,
   `~/Library/Android/sdk` on macOS, `~/Android/Sdk` on Linux).
3. Put a JDK 17+ on `PATH` (Android Studio bundles one — point `PATH` at its
   `jre/bin` or install a separate JDK).
4. In the Polyphase editor, run **Tools → Addons → Regenerate Native Addon
   Dependencies** at least once. This populates
   `<engineDir>/Standalone/Generated/AddonInject.cmake` and `AddonPlugins.cpp`,
   which the staged Android `cpp/CMakeLists.txt` includes. Without these
   files, the APK builds but project-specific engine addons are not linked
   into `libstandalone.so`. Re-run only when you add or remove engine addons.

## Build flow

When you press **Build** on the Android TV profile, the editor invokes
`Scripts/build-android-tv.sh` (or `.bat` on Windows). The script:

1. Resolves `ANDROID_SDK_ROOT` (profile override → env var).
2. Stages `<engineDir>/Standalone/Android/` into
   `<projectDir>/Intermediate/BuildTargets/AndroidTV/Android/` (or reuses
   the prior staging if `--force-rebuild 0`).
3. Sed-patches `app/src/main/cpp/CMakeLists.txt`'s 6-level relative paths
   (`../../../../../../External/...`) to absolute paths under
   `<engineDir>`. The engine's template was authored to run from
   `<engineDir>/Standalone/Android/`, so relatives only work when the
   staging sits at that depth — which ours intentionally does not.
4. Copies cooked assets from `<packageOutputDir>` into
   `app/src/main/assets/`, and duplicates `Config.ini` + `<projectName>.octp`
   under `app/src/main/assets/<projectName>/` (the runtime resolves
   `<projectName>/Config.ini` against AAssetManager).
5. Overlays:
   - `Overlay/AndroidManifest.tv.xml` → `app/src/main/AndroidManifest.xml`
     with `@@APPLICATION_ID@@` / `@@APP_LABEL@@` substituted.
   - `Overlay/res/values/strings.xml` → `app/src/main/res/values/strings.xml`
     with `@@APP_LABEL@@` substituted.
   - User PNG → `app/src/main/res/drawable-nodpi/tv_banner.png` OR
     placeholder vector → `app/src/main/res/drawable/tv_banner.xml`.
6. Sed-patches `app/build.gradle` (`applicationId`, `namespace`,
   `versionCode`, `versionName`, `minSdk`, `targetSdk`, `compileSdk`).
7. Runs `./gradlew <gradleTask>` from the staged dir.
8. Copies the produced APK / AAB to
   `<projectDir>/Build/AndroidTV/<projectName>-android-tv.{apk,aab}`.

`Force Rebuild` (checkbox in the Packaging window) wipes the staging dir
before step 2, which forces a fresh template copy and a clean Gradle build.

## Running on Android TV hardware

```bash
adb install -r Build/AndroidTV/MyGame-android-tv.apk
adb shell monkey -p com.example.mygame 1
adb logcat | grep -i Polyphase
```

The Packaging window's **Run on Device** button emits these commands for
you. Set the `Device Serial` profile option if multiple devices/emulators
are attached.

## D-pad / gamepad guidance

The addon makes the APK TV-launchable, but it can't make a game
TV-friendly. Projects targeting Android TV must:

- Be fully playable with a D-pad / remote / gamepad (no touch dependency).
- Provide a sane default focus order and a visible cursor / highlight.
- Avoid tiny text — 10-foot reading distance.
- Lock to landscape orientation.
- Map confirm/back/pause to standard gamepad buttons.

Polyphase's existing Android input path (`Engine/Source/System/Android/System_Android.cpp`)
already routes `AKEYCODE_DPAD_*` / `AKEYCODE_BUTTON_A/B/X/Y` /
`AKEYCODE_BUTTON_START/SELECT` / joystick + hat axes through the engine
input layer. No engine changes are required.

## Verification

After building, inspect the APK:

```bash
unzip -l Build/AndroidTV/MyGame-android-tv.apk \
    | grep -E 'AndroidManifest|lib/arm64-v8a|assets|tv_banner'

aapt dump badging Build/AndroidTV/MyGame-android-tv.apk \
    | grep -E 'leanback|touchscreen|application-label|package'

apkanalyzer manifest print Build/AndroidTV/MyGame-android-tv.apk \
    | grep -E 'LEANBACK_LAUNCHER|touchscreen|banner|leanback'
```

Expected:

- `lib/arm64-v8a/libstandalone.so` present.
- Cooked assets under `assets/`.
- Manifest has `android:required="false"` on `android.hardware.touchscreen`.
- Manifest has `android.intent.category.LEANBACK_LAUNCHER`.
- Banner referenced as `@drawable/tv_banner` (vector for placeholder,
  PNG for user-supplied).

## Out of scope (follow-ups)

- `.aab` output works (set Gradle Task → `bundleRelease`) but the install
  path (`Run on Device`) returns an error message — bundles need bundletool.
- Release keystore signing via env-var passwords. First-pass builds use
  the template's debug `signingConfig` for `assembleRelease`.
- Emulator auto-launch. The user must start an Android TV AVD manually
  (`emulator -avd <name>`) and set `Device Serial` to its
  `emulator-5554`-style serial.
- Banner generation from a project icon.
- Generic phone/tablet Android target (the built-in `Android` target
  handles that).

## References

- Android TV docs: https://developer.android.com/training/tv/start/start
- TV hardware policies: https://developer.android.com/training/tv/start/hardware
- TV banner / icon guidelines: https://developer.android.com/design/ui/tv/guides/system/tv-app-icon-guidelines
- Vulkan on Android engines: https://developer.android.com/games/develop/vulkan/native-engine-support

## Files in this addon

| Path                                              | Purpose                                                                |
| ------------------------------------------------- | ---------------------------------------------------------------------- |
| `package.json`                                    | Native addon manifest; declares the build target metadata.             |
| `Source/ComPolyphaseBuildTargetAndroidtv.cpp`     | Editor-side plugin entry: descriptor + Validate / GetCompileCommand / DrawProfileOptions / PostPackage / Run callbacks. |
| `Scripts/build-android-tv.sh`                     | Stages, overlays, runs Gradle. Invoked by `GetCompileCommand`.          |
| `Scripts/build-android-tv.bat`                    | Windows wrapper that locates Git Bash / WSL and forwards args to the .sh. |
| `Overlay/AndroidManifest.tv.xml`                  | Full-replacement TV manifest with `@@APPLICATION_ID@@` / `@@APP_LABEL@@` tokens. |
| `Overlay/res/values/strings.xml`                  | Overrides app_name with `@@APP_LABEL@@`.                              |
| `Overlay/res/drawable/tv_banner.xml`              | Placeholder vector banner (16:9). Replaced by the user PNG when present. |
| `CMakeLists.txt`, `build.sh`, `build.bat`, `*.vcxproj` | Build the addon's editor-side DLL itself.                          |
| `README.md`                                       | This file.                                                            |
