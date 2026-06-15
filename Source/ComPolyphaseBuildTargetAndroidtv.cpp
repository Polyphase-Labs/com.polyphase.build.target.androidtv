// MSVC SDL deprecation suppression — every CRT call is bounds-checked.
#define _CRT_SECURE_NO_WARNINGS

/**
 * @file ComPolyphaseBuildTargetAndroidtv.cpp
 * @brief Android TV build-target addon for Polyphase Engine.
 *
 * Adds an "Android TV" entry to the editor's Build Profile dropdown that
 * produces a TV-launcher-ready APK. Builds on top of the engine's existing
 * Android NativeActivity / Vulkan runtime — no new core platform enum, no
 * second Android renderer. The deltas vs. the built-in Android target are:
 *
 *   - Stages the Android project into <projectDir>/Intermediate/BuildTargets/AndroidTV/
 *     instead of mutating <engineDir>/Standalone/Android in place.
 *   - Applies an Android TV manifest overlay so the APK shows up under the
 *     Leanback launcher (LEANBACK_LAUNCHER intent category), declares
 *     touchscreen as not required, declares android.software.leanback support,
 *     and references an android:banner drawable.
 *   - Lets the user supply a TV banner PNG (320x180+, 16:9). Falls back to a
 *     placeholder banner shipped inside the addon.
 *   - Patches build.gradle's applicationId / namespace / versionCode /
 *     versionName / minSdk / targetSdk / compileSdk from per-profile options.
 *
 * Toolchain expectations:
 *   - Android SDK at $ANDROID_SDK_ROOT (or $ANDROID_HOME, or set per-profile).
 *     Must contain platform-tools/adb.
 *   - JDK 17+ on PATH (Gradle 8 baseline).
 *   - The engine's Standalone/Android/gradlew (or gradlew.bat on Windows)
 *     exists — the addon does not vendor its own copy.
 *   - Optional: adb on PATH (or under the SDK) for Run On Device / Emulator.
 *
 * Out of scope (per .dev/AndroidTVPlan.md):
 *   - .aab output (flip gradleTask to bundleRelease — switch is plumbed, but
 *     binary path swap and verification are not wired).
 *   - Release keystore signing.
 *   - Editor on Android TV.
 *   - Programmatic D-pad/gamepad input checks (engine input path already
 *     handles AKEYCODE_DPAD_* / AKEYCODE_BUTTON_*).
 *
 * Maintainer: Polyphase addons team.
 */

#include "Plugins/PolyphasePluginAPI.h"
#include "Plugins/PolyphaseEngineAPI.h"

#if EDITOR
#include "Plugins/EditorUIHooks.h"
#include "Plugins/PolyphaseBuildTargetAPI.h"
#include "imgui.h"
#endif

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

static PolyphaseEngineAPI* sEngineAPI = nullptr;

#if EDITOR
namespace
{
    // ----- Helpers ----------------------------------------------------------

    std::string GetEnvOrEmpty(const char* name)
    {
        const char* v = std::getenv(name);
        return v ? std::string(v) : std::string();
    }

    bool FileExists(const std::string& path)
    {
        if (path.empty()) return false;
        FILE* f = std::fopen(path.c_str(), "rb");
        if (f) { std::fclose(f); return true; }
        return false;
    }

    // Single-quote-wrap a host path for embedding inside `bash -lc "..."`.
    // On Windows this is consumed by the platform shell that invokes the
    // build script; the build script itself does its own quoting once inside
    // bash / cmd. No /mnt/<drv> translation here — unlike PSP, Android Gradle
    // runs natively on Windows so we never hand a Windows path to WSL.
    std::string ShellPath(const std::string& path)
    {
        return std::string("\"") + path + "\"";
    }

    // ----- Per-profile option keys -----------------------------------------

    constexpr const char* kAndroidSdkRootKey  = "androidtv.androidSdkRoot";   // optional override; else ANDROID_SDK_ROOT / ANDROID_HOME
    constexpr const char* kAndroidNdkRootKey  = "androidtv.androidNdkRoot";   // optional override; else Gradle's NDK resolution
    constexpr const char* kGradleTaskKey      = "androidtv.gradleTask";       // assembleRelease | assembleDebug | bundleRelease
    constexpr const char* kApplicationIdKey   = "androidtv.applicationId";    // e.g. "com.example.game"
    constexpr const char* kVersionCodeKey     = "androidtv.versionCode";      // integer as string
    constexpr const char* kVersionNameKey     = "androidtv.versionName";      // e.g. "1.0.0"
    constexpr const char* kAppLabelKey        = "androidtv.appLabel";         // shown in launcher
    constexpr const char* kTvBannerPathKey    = "androidtv.tvBannerPath";     // project-relative or absolute PNG; placeholder if empty
    constexpr const char* kMinSdkKey          = "androidtv.minSdk";           // 21+ recommended for TV
    constexpr const char* kTargetSdkKey       = "androidtv.targetSdk";
    constexpr const char* kCompileSdkKey      = "androidtv.compileSdk";
    constexpr const char* kSigningModeKey     = "androidtv.signingMode";      // debug | release (release = follow-up)
    constexpr const char* kDeviceSerialKey    = "androidtv.deviceSerial";     // optional adb -s serial
    constexpr const char* kAbiFiltersKey      = "androidtv.abiFilters";       // comma-separated NDK ABIs

    constexpr const char* kGradleTaskDefault     = "assembleRelease";
    constexpr const char* kApplicationIdDefault  = "com.example.polyphasegame";
    constexpr const char* kVersionCodeDefault    = "1";
    constexpr const char* kVersionNameDefault    = "1.0.0";
    constexpr const char* kAppLabelDefault       = "Polyphase Game";
    constexpr const char* kMinSdkDefault         = "24";   // matches engine Standalone baseline
    constexpr const char* kTargetSdkDefault      = "33";
    constexpr const char* kCompileSdkDefault     = "33";
    constexpr const char* kSigningModeDefault    = "debug";
    // Default to BOTH 64-bit and 32-bit ARM. Some single-board Android TV
    // devices (Orange Pi, Khadas Vim, etc) ship 32-bit-only Android images
    // even on 64-bit-capable hardware; covering both ABIs lets the same APK
    // install everywhere at the cost of a larger .apk (~2x .so payload).
    // Drop the 32-bit half for production Play Store builds where size matters.
    constexpr const char* kAbiFiltersDefault     = "arm64-v8a,armeabi-v7a";

    std::string ReadOption(const PolyphaseBuildContext* ctx, const char* key, const char* fallback)
    {
        if (ctx == nullptr || ctx->GetProfileSetting == nullptr) return fallback ? fallback : "";
        char buf[512] = {0};
        if (ctx->GetProfileSetting(key, buf, sizeof(buf)) == 0 || buf[0] == '\0')
        {
            return fallback ? fallback : "";
        }
        return std::string(buf);
    }

    // Resolve the SDK root: profile option first, then ANDROID_SDK_ROOT,
    // then ANDROID_HOME. Empty string if none of those produce a value.
    std::string ResolveSdkRoot(const PolyphaseBuildContext* ctx)
    {
        std::string sdk = ReadOption(ctx, kAndroidSdkRootKey, "");
        if (!sdk.empty()) return sdk;
        sdk = GetEnvOrEmpty("ANDROID_SDK_ROOT");
        if (!sdk.empty()) return sdk;
        return GetEnvOrEmpty("ANDROID_HOME");
    }

    // Locate the addon's root on disk (the directory containing package.json).
    // Convention: the addon lives at <projectDir>/Packages/com.polyphase.build.target.androidtv/.
    // This mirrors the PSP addon's Makefile_PSP resolution strategy.
    std::string ResolveAddonDir(const PolyphaseBuildContext* ctx)
    {
        if (ctx == nullptr || ctx->projectDir == nullptr) return std::string();
        return std::string(ctx->projectDir) +
               "/Packages/com.polyphase.build.target.androidtv";
    }

    // ----- Build-target callbacks ------------------------------------------

    int32_t AndroidTv_Validate(char* outReason, size_t cap)
    {
        // Profile-aware SDK root resolution. Because Validate doesn't get a
        // PolyphaseBuildContext, fall back to env-only here — if the user has
        // set the profile override but not the env var, the build itself
        // (which does get a ctx) will still pick up the override. Validate's
        // job is to catch the "no SDK anywhere" case.
        std::string sdk = GetEnvOrEmpty("ANDROID_SDK_ROOT");
        if (sdk.empty()) sdk = GetEnvOrEmpty("ANDROID_HOME");

        if (sdk.empty())
        {
            std::snprintf(outReason, cap,
                "Android SDK not found. Set ANDROID_SDK_ROOT (or ANDROID_HOME) to your "
                "SDK install, or set the Target Options 'Android SDK Root' field. "
                "Download: https://developer.android.com/studio");
            return 0;
        }

#if defined(_WIN32)
        const std::string adb = sdk + "/platform-tools/adb.exe";
#else
        const std::string adb = sdk + "/platform-tools/adb";
#endif
        if (!FileExists(adb))
        {
            std::snprintf(outReason, cap,
                "Android SDK root='%s' but platform-tools/adb is missing. "
                "Install platform-tools via Android SDK Manager: sdkmanager 'platform-tools'.",
                sdk.c_str());
            return 0;
        }

        // Java probe — Gradle requires a JDK on PATH (or via JAVA_HOME). Run
        // `java -version` which writes to stderr; rc=0 means a JDK launcher
        // was found. We don't enforce a minimum version here — the build
        // script will surface Gradle's own version-mismatch message if needed.
#if defined(_WIN32)
        const int javaRc = std::system("java -version >NUL 2>&1");
#else
        const int javaRc = std::system("java -version >/dev/null 2>&1");
#endif
        if (javaRc != 0)
        {
            std::snprintf(outReason, cap,
                "JDK not on PATH ('java -version' failed). Install JDK 17+ (Android "
                "Gradle Plugin 8 baseline) and add its bin/ to PATH, or set JAVA_HOME.");
            return 0;
        }

        return 1;
    }

    // Build the command line that runs the addon's build script. Path
    // strategy mirrors PSP's Psp_GetCompileCommand: derive the addon root
    // from ctx->projectDir under the conventional Packages/<id>/ layout, then
    // shell out to the script with --key value args. On Windows we invoke
    // the .bat variant directly; on POSIX we run the .sh under bash.
    int32_t AndroidTv_GetCompileCommand(const PolyphaseBuildContext* ctx, char* outCmd, size_t cap)
    {
        if (ctx == nullptr || ctx->projectDir == nullptr) return 0;

        const std::string addonDir = ResolveAddonDir(ctx);
        const std::string sdkRoot  = ResolveSdkRoot(ctx);
        const std::string ndkRoot  = ReadOption(ctx, kAndroidNdkRootKey, "");
        const std::string gradleTask    = ReadOption(ctx, kGradleTaskKey,     kGradleTaskDefault);
        const std::string applicationId = ReadOption(ctx, kApplicationIdKey,  kApplicationIdDefault);
        const std::string appLabel      = ReadOption(ctx, kAppLabelKey,       kAppLabelDefault);
        const std::string versionCode   = ReadOption(ctx, kVersionCodeKey,    kVersionCodeDefault);
        const std::string versionName   = ReadOption(ctx, kVersionNameKey,    kVersionNameDefault);
        const std::string tvBannerPath  = ReadOption(ctx, kTvBannerPathKey,   "");
        const std::string minSdk        = ReadOption(ctx, kMinSdkKey,         kMinSdkDefault);
        const std::string targetSdk     = ReadOption(ctx, kTargetSdkKey,      kTargetSdkDefault);
        const std::string compileSdk    = ReadOption(ctx, kCompileSdkKey,     kCompileSdkDefault);
        const std::string signingMode   = ReadOption(ctx, kSigningModeKey,    kSigningModeDefault);
        const std::string abiFilters    = ReadOption(ctx, kAbiFiltersKey,     kAbiFiltersDefault);

        // Args-file dispatch.
        //
        // We learned the hard way that piping a long quoted arg list through
        // popen() → cmd /c → .bat → bash → script on Windows hits two
        // independent quote-mangling layers:
        //   1. cmd /c strips first + last `"` when the line has >2 quotes
        //      (documented behavior, workaroundable with an outer "" wrap).
        //   2. Git Bash (Cygwin/MSYS2 argv parser) doesn't use MS CRT rules
        //      — it has its own quote handling that splits `"Polyphase Game"`
        //      and merges adjacent `""` empty values into preceding strings.
        //
        // Sidestep both by writing args to a file. The compile command then
        // contains only short token-safe paths (no spaces inside any single
        // arg), making the cmd / Git Bash quote rules a no-op:
        //
        //   <bash> "<script>" --args-file "<argsfile>"
        //
        // The argsfile has KEY=VALUE pairs, one per line. Values are
        // preserved literally — spaces, backslashes, anything except
        // embedded newlines (none of our values have newlines).
        const std::string argsDir  = std::string(ctx->projectDir) + "/Intermediate/BuildTargets/AndroidTV";
        const std::string argsFile = argsDir + "/buildargs.txt";

        // Create the directory. mkdir() returns non-zero if it already
        // exists; the std::ofstream open below will report a real failure.
        // Using snprintf + system() avoids pulling in <filesystem> here.
        {
            char mkdirCmd[2048];
#if defined(_WIN32)
            // Windows mkdir doesn't accept -p; create each segment via the
            // recursive-friendly form. cmd's mkdir creates intermediates by
            // default when given a backslashed path.
            std::string winArgsDir = argsDir;
            for (char& c : winArgsDir) if (c == '/') c = '\\';
            std::snprintf(mkdirCmd, sizeof(mkdirCmd),
                          "if not exist \"%s\" mkdir \"%s\"",
                          winArgsDir.c_str(), winArgsDir.c_str());
#else
            std::snprintf(mkdirCmd, sizeof(mkdirCmd),
                          "mkdir -p \"%s\"", argsDir.c_str());
#endif
            std::system(mkdirCmd);
        }

        {
            // Binary mode so `\n` stays `\n` on Windows. Text mode would
            // translate to `\r\n`, and the bash reader would leave the
            // `\r` glued to every value — that trailing CR then ends up
            // inside sed-substituted strings (e.g. `namespace 'appid\r'`)
            // and Gradle's parser chokes on the mismatched quote.
            std::ofstream af(argsFile, std::ios::trunc | std::ios::binary);
            if (!af.is_open())
            {
                if (sEngineAPI) sEngineAPI->LogError(
                    "AndroidTV: could not open buildargs.txt for write.");
                return 0;
            }
            auto emit = [&](const char* key, const std::string& val) {
                if (val.empty()) return;
                af << key << "=" << val << "\n";
            };
            emit("PROJECT_DIR",        std::string(ctx->projectDir));
            emit("ENGINE_DIR",         ctx->engineDir         ? std::string(ctx->engineDir)         : std::string());
            emit("ADDON_DIR",          addonDir);
            emit("PACKAGE_OUTPUT_DIR", ctx->packageOutputDir  ? std::string(ctx->packageOutputDir)  : std::string());
            emit("PROJECT_NAME",       ctx->projectName       ? std::string(ctx->projectName)       : std::string("Polyphase"));
            emit("GRADLE_TASK",        gradleTask);
            emit("APPLICATION_ID",     applicationId);
            emit("APP_LABEL",          appLabel);
            emit("VERSION_CODE",       versionCode);
            emit("VERSION_NAME",       versionName);
            emit("TV_BANNER_PATH",     tvBannerPath);
            emit("MIN_SDK",            minSdk);
            emit("TARGET_SDK",         targetSdk);
            emit("COMPILE_SDK",        compileSdk);
            emit("SIGNING_MODE",       signingMode);
            emit("ANDROID_SDK_ROOT_OVR", sdkRoot);
            emit("ANDROID_NDK_ROOT_OVR", ndkRoot);
            emit("ABI_FILTERS",        abiFilters);
            af << "FORCE_REBUILD=" << (ctx->forceRebuild ? "1" : "0") << "\n";
        }

        // Build the launcher. argsFile has no spaces (we control the path),
        // so the quoting here is conservative but safe.
#if defined(_WIN32)
        const std::string script = addonDir + "/Scripts/build-android-tv.bat";
        // Outer wrap protects against cmd /c behavior 2 stripping first +
        // last `"`. With only 4 quotes total (script + argsfile pairs),
        // behavior 2 still strips the outer pair safely.
        std::snprintf(outCmd, cap,
            "\"\"%s\" --args-file \"%s\"\"",
            script.c_str(), argsFile.c_str());
#else
        const std::string script = addonDir + "/Scripts/build-android-tv.sh";
        std::snprintf(outCmd, cap,
            "bash \"%s\" --args-file \"%s\"",
            script.c_str(), argsFile.c_str());
#endif
        return 1;
    }

    int32_t AndroidTv_GetCompiledBinaryPath(const PolyphaseBuildContext* ctx, char* outPath, size_t cap)
    {
        if (ctx == nullptr || ctx->projectDir == nullptr || ctx->projectName == nullptr) return 0;

        // .aab when gradleTask = bundleRelease; .apk otherwise. The
        // descriptor's binaryExtension is just a hint to the engine UI —
        // GetCompiledBinaryPath is the source of truth for what the engine
        // copies into packageOutputDir, so we switch the extension here.
        const std::string gradleTask = ReadOption(ctx, kGradleTaskKey, kGradleTaskDefault);
        const char* ext = (gradleTask == "bundleRelease") ? ".aab" : ".apk";

        std::snprintf(outPath, cap, "%s/Build/AndroidTV/%s-android-tv%s",
                      ctx->projectDir, ctx->projectName, ext);
        return 1;
    }

    int32_t AndroidTv_PostPackage(const PolyphaseBuildContext* ctx)
    {
        if (ctx == nullptr || ctx->packageOutputDir == nullptr) return 0;

        const std::string applicationId = ReadOption(ctx, kApplicationIdKey, kApplicationIdDefault);
        const std::string appLabel      = ReadOption(ctx, kAppLabelKey,      kAppLabelDefault);
        const std::string versionCode   = ReadOption(ctx, kVersionCodeKey,   kVersionCodeDefault);
        const std::string versionName   = ReadOption(ctx, kVersionNameKey,   kVersionNameDefault);
        const std::string tvBannerPath  = ReadOption(ctx, kTvBannerPathKey,  "");
        const std::string gradleTask    = ReadOption(ctx, kGradleTaskKey,    kGradleTaskDefault);

        const std::string readmePath = std::string(ctx->packageOutputDir) + "/ANDROID_TV_README.txt";
        std::ofstream o(readmePath, std::ios::trunc);
        if (!o.is_open())
        {
            if (ctx->Log != nullptr)
            {
                char msg[512];
                std::snprintf(msg, sizeof(msg),
                    "AndroidTV: could not write %s — APK is still valid; "
                    "this README is informational only.", readmePath.c_str());
                ctx->Log(POLYPHASE_BT_LOG_WARNING, msg);
            }
            return 1;
        }

        o << "Polyphase Android TV package\n"
          << "============================\n\n"
          << "Target id     : polyphase.androidtv\n"
          << "Gradle task   : " << gradleTask    << "\n"
          << "Application id: " << applicationId << "\n"
          << "Version       : " << versionName   << " (code " << versionCode << ")\n"
          << "App label     : " << appLabel      << "\n"
          << "TV banner     : " << (tvBannerPath.empty()
                                    ? std::string("(placeholder banner shipped with addon)")
                                    : tvBannerPath) << "\n\n"
          << "Install on an Android TV device or emulator:\n"
          << "  adb install -r " << ctx->packageOutputDir
              << "/" << (ctx->projectName ? ctx->projectName : "Polyphase")
              << "-android-tv.apk\n"
          << "  adb shell monkey -p " << applicationId << " 1\n\n"
          << "Inspect logcat:\n"
          << "  adb logcat | grep -i Polyphase\n\n"
          << "Verify the APK:\n"
          << "  aapt dump badging <apk> | grep -E 'leanback|touchscreen|application-label|package'\n";
        o.close();

        if (ctx->Log != nullptr)
        {
            char msg[512];
            std::snprintf(msg, sizeof(msg),
                "AndroidTV: wrote %s", readmePath.c_str());
            ctx->Log(POLYPHASE_BT_LOG_DEBUG, msg);
        }
        return 1;
    }

    int32_t AndroidTv_RunOnDevice(const PolyphaseBuildContext* ctx, char* outCmd, size_t cap)
    {
        if (ctx == nullptr || ctx->projectDir == nullptr || ctx->projectName == nullptr) return 0;

        const std::string applicationId = ReadOption(ctx, kApplicationIdKey, kApplicationIdDefault);
        const std::string deviceSerial  = ReadOption(ctx, kDeviceSerialKey,  "");
        const std::string gradleTask    = ReadOption(ctx, kGradleTaskKey,    kGradleTaskDefault);

        // Bundle output isn't directly installable via adb install; tell the
        // user rather than fail opaquely.
        if (gradleTask == "bundleRelease")
        {
            std::snprintf(outCmd, cap,
                "echo \"Run on Device requires an APK (assembleRelease / assembleDebug). "
                "Bundle (.aab) builds need bundletool to extract a device-specific APK first.\" && exit 1");
            return 1;
        }

        char apkPath[1024];
        std::snprintf(apkPath, sizeof(apkPath),
            "%s/Build/AndroidTV/%s-android-tv.apk",
            ctx->projectDir, ctx->projectName);

        const std::string serialArg = deviceSerial.empty()
            ? std::string()
            : (std::string(" -s ") + deviceSerial);

        std::snprintf(outCmd, cap,
            "adb%s install -r \"%s\" && adb%s shell monkey -p %s 1",
            serialArg.c_str(), apkPath,
            serialArg.c_str(), applicationId.c_str());
        return 1;
    }

    int32_t AndroidTv_RunInEmulator(const PolyphaseBuildContext* ctx, char* outCmd, size_t cap)
    {
        if (ctx == nullptr) return 0;

        const std::string deviceSerial = ReadOption(ctx, kDeviceSerialKey, "");

        // Emulator launch is the same `adb install + monkey` flow once an
        // emulator is running. We do NOT spawn the emulator — picking the
        // right AVD is project-specific. If a serial isn't set, surface a
        // clear instruction instead of silently installing onto whatever
        // adb finds first.
        if (deviceSerial.empty())
        {
            std::snprintf(outCmd, cap,
                "echo \"Run in Emulator: set Target Options 'Device Serial' "
                "(e.g. emulator-5554) after starting your Android TV AVD "
                "with: emulator -avd <Android_TV_AVD_name>\" && exit 1");
            return 1;
        }
        return AndroidTv_RunOnDevice(ctx, outCmd, cap);
    }

    void AndroidTv_DrawProfileOptions(const PolyphaseBuildContext* ctx)
    {
        if (ctx == nullptr || ctx->SetProfileSetting == nullptr) return;

        auto textField = [&](const char* label, const char* key, const char* fallback,
                             size_t bufSize, const char* tooltip)
        {
            std::string current = ReadOption(ctx, key, fallback);
            // Stack-allocate per call so ImGui never sees a shared buffer
            // (it would race with itself across multiple text fields).
            char buf[1024] = {0};
            const size_t cap = bufSize < sizeof(buf) ? bufSize : sizeof(buf);
            std::strncpy(buf, current.c_str(), cap - 1);
            if (ImGui::InputText(label, buf, cap))
            {
                ctx->SetProfileSetting(key, buf);
            }
            if (tooltip != nullptr && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", tooltip);
        };

        // ----- Identity --------------------------------------------------
        textField("Application ID", kApplicationIdKey, kApplicationIdDefault, 256,
                  "Android package id (e.g. com.example.game). Replaces both "
                  "applicationId and namespace in build.gradle, and applicationId "
                  "in the manifest. Must be a valid reverse-DNS identifier.");
        textField("App Label", kAppLabelKey, kAppLabelDefault, 128,
                  "Shown in the Android TV launcher under the banner. "
                  "Substituted into res/values/strings.xml's app_name.");
        textField("Version Name", kVersionNameKey, kVersionNameDefault, 32,
                  "Human-readable version string (e.g. 1.0.0). Substituted into build.gradle.");
        textField("Version Code", kVersionCodeKey, kVersionCodeDefault, 16,
                  "Integer version code that monotonically increases per release. "
                  "Substituted into build.gradle.");

        // ----- Gradle task / signing --------------------------------------
        {
            static const char* kTasks[] = { "assembleRelease", "assembleDebug", "bundleRelease" };
            std::string current = ReadOption(ctx, kGradleTaskKey, kGradleTaskDefault);
            int idx = 0;
            for (int i = 0; i < IM_ARRAYSIZE(kTasks); ++i)
            {
                if (current == kTasks[i]) { idx = i; break; }
            }
            if (ImGui::Combo("Gradle Task", &idx, kTasks, IM_ARRAYSIZE(kTasks)))
            {
                ctx->SetProfileSetting(kGradleTaskKey, kTasks[idx]);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("assembleRelease (APK, default) | assembleDebug (APK, debug-signed) | "
                                  "bundleRelease (AAB). bundleRelease disables Run on Device.");
        }
        {
            static const char* kModes[] = { "debug", "release" };
            std::string current = ReadOption(ctx, kSigningModeKey, kSigningModeDefault);
            int idx = 0;
            for (int i = 0; i < IM_ARRAYSIZE(kModes); ++i)
            {
                if (current == kModes[i]) { idx = i; break; }
            }
            if (ImGui::Combo("Signing Mode", &idx, kModes, IM_ARRAYSIZE(kModes)))
            {
                ctx->SetProfileSetting(kSigningModeKey, kModes[idx]);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("First-pass uses the engine template's debug signingConfig. "
                                  "Release keystore support is a follow-up — set via env vars "
                                  "ANDROIDTV_KEYSTORE / ANDROIDTV_KEY_ALIAS once implemented.");
        }

        // ----- SDK levels ------------------------------------------------
        textField("Min SDK", kMinSdkKey, kMinSdkDefault, 8,
                  "Minimum Android API level. 21 is the typical Android TV floor; "
                  "the engine template ships with 24.");
        textField("Target SDK", kTargetSdkKey, kTargetSdkDefault, 8,
                  "Target API level for compatibility shims. Match compileSdk for current Play Store policy.");
        textField("Compile SDK", kCompileSdkKey, kCompileSdkDefault, 8,
                  "API level the app is compiled against. 33+ recommended.");

        // ----- TV banner --------------------------------------------------
        textField("TV Banner Path", kTvBannerPathKey, "", 512,
                  "Absolute or project-relative path to a 320x180 (16:9) PNG. "
                  "Shown on the Android TV launcher tile. Leave empty to use the "
                  "addon's placeholder banner — the build will log a warning.");

        // ----- ABI filters ------------------------------------------------
        textField("ABI Filters", kAbiFiltersKey, kAbiFiltersDefault, 128,
                  "Comma-separated NDK ABIs to package. Default 'arm64-v8a,armeabi-v7a' "
                  "covers any ARM Android TV device (64- or 32-bit).\n"
                  "Common values:\n"
                  "  arm64-v8a              -> modern TV boxes (Google TV, Shield TV)\n"
                  "  armeabi-v7a            -> 32-bit-only images (Allwinner H618, etc)\n"
                  "  arm64-v8a,armeabi-v7a  -> both ARM ABIs (default; ~2x .so size)\n"
                  "  x86_64                 -> Android TV emulator\n"
                  "Check your device with: adb shell getprop ro.product.cpu.abilist");

        // ----- Device / SDK overrides ------------------------------------
        ImGui::Separator();
        textField("Android SDK Root", kAndroidSdkRootKey, "", 512,
                  "Override for ANDROID_SDK_ROOT / ANDROID_HOME. Leave empty to use env vars.");
        textField("Android NDK Root", kAndroidNdkRootKey, "", 512,
                  "Optional NDK root override. Leave empty to let Gradle resolve from SDK Manager.");
        textField("Device Serial (adb -s)", kDeviceSerialKey, "", 64,
                  "Optional adb -s serial for Run on Device / Emulator (e.g. emulator-5554 "
                  "or a device serial from `adb devices`). Empty = use whatever adb finds.");

        ImGui::Spacing();
        ImGui::TextDisabled("Builds via the engine's Standalone/Android Gradle template, staged into");
        ImGui::TextDisabled("<project>/Intermediate/BuildTargets/AndroidTV/. The original template is untouched.");
        ImGui::TextDisabled("Requires Android SDK + JDK 17+ on PATH. ANDROID_SDK_ROOT or ANDROID_HOME must be set");
        ImGui::TextDisabled("(or set via the Android SDK Root field above).");
    }

    // Canonical descriptor. Strings are deep-copied by the registry; this
    // static instance just needs to outlive the RegisterBuildTarget call.
    static PolyphaseBuildTargetDesc gAndroidTvTarget{};
}
#endif // EDITOR

// ----- Plugin lifecycle -----------------------------------------------------

static int OnLoad(PolyphaseEngineAPI* api)
{
    sEngineAPI = api;
    if (api) api->LogDebug("com.polyphase.build.target.androidtv loaded.");
    return 0;
}

static void OnUnload()
{
    if (sEngineAPI) sEngineAPI->LogDebug("com.polyphase.build.target.androidtv unloaded.");
    sEngineAPI = nullptr;
}

static void RegisterTypes(void* /*nodeFactory*/) {}
static void RegisterScriptFuncs(lua_State* L) { (void)L; }

#if EDITOR
static void RegisterEditorUI(EditorUIHooks* hooks, uint64_t hookId)
{
    if (hooks == nullptr) return;

    if (hooks->RegisterBuildTarget == nullptr)
    {
        if (sEngineAPI)
        {
            sEngineAPI->LogWarning("com.polyphase.build.target.androidtv: this engine "
                                   "build predates the build-target API (need plugin "
                                   "apiVersion >= 4). Target not registered.");
        }
        return;
    }

    gAndroidTvTarget = {};
    gAndroidTvTarget.apiVersion            = POLYPHASE_BUILD_TARGET_API_VERSION;
    gAndroidTvTarget.targetId              = "polyphase.androidtv";
    gAndroidTvTarget.displayName           = "Android TV";
    gAndroidTvTarget.iconText              = "";
    gAndroidTvTarget.category              = "Android";
    // Platform::Android — same enum value the built-in Android target uses
    // (BuiltInBuildTargets.cpp registers it via Platform::Android). Cooking
    // and asset paths follow the existing Android path.
    gAndroidTvTarget.basePlatform          = 2; /* Platform::Android (Windows=0, Linux=1, Android=2) */
    gAndroidTvTarget.binaryExtension       = ".apk";
    gAndroidTvTarget.requiresDocker        = 0;
    gAndroidTvTarget.supportsRunOnDevice   = 1;
    gAndroidTvTarget.supportsEmulator      = 1;
    gAndroidTvTarget.Validate              = &AndroidTv_Validate;
    gAndroidTvTarget.PreCook               = nullptr;
    gAndroidTvTarget.CookAsset             = nullptr; // Android cook is fine for TV
    gAndroidTvTarget.GetCompileCommand     = &AndroidTv_GetCompileCommand;
    gAndroidTvTarget.GetCompiledBinaryPath = &AndroidTv_GetCompiledBinaryPath;
    gAndroidTvTarget.PostPackage           = &AndroidTv_PostPackage;
    gAndroidTvTarget.RunOnDevice           = &AndroidTv_RunOnDevice;
    gAndroidTvTarget.RunInEmulator         = &AndroidTv_RunInEmulator;
    gAndroidTvTarget.DrawProfileOptions    = &AndroidTv_DrawProfileOptions;
    gAndroidTvTarget.SerializeProfileOptions   = nullptr;
    gAndroidTvTarget.DeserializeProfileOptions = nullptr;
    // No platform extension dir — Android TV reuses the existing Android
    // runtime (PLATFORM_ANDROID=1, API_VULKAN=1) verbatim. The build script
    // applies all TV deltas at the manifest / resource / gradle layer.
    gAndroidTvTarget.platformExtensionDir = nullptr;

    hooks->RegisterBuildTarget(hookId, &gAndroidTvTarget);
}
#endif

extern "C" OCTAVE_PLUGIN_API int PolyphasePlugin_GetDesc(PolyphasePluginDesc* desc)
{
    if (desc == nullptr) return 1;
    desc->apiVersion          = OCTAVE_PLUGIN_API_VERSION;
    desc->pluginName          = "com.polyphase.build.target.androidtv";
    desc->pluginVersion       = "0.1.0";
    desc->OnLoad              = OnLoad;
    desc->OnUnload            = OnUnload;
    desc->Tick                = nullptr;
    desc->TickEditor          = nullptr;
    desc->RegisterTypes       = RegisterTypes;
    desc->RegisterScriptFuncs = RegisterScriptFuncs;
#if EDITOR
    desc->RegisterEditorUI    = RegisterEditorUI;
#else
    desc->RegisterEditorUI    = nullptr;
#endif
    desc->OnEditorPreInit     = nullptr;
    desc->OnEditorReady       = nullptr;
    return 0;
}
