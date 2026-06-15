#!/usr/bin/env bash
# build-android-tv.sh
#
# Stages the engine's Standalone/Android project into the user's project
# Intermediate/ tree, applies an Android TV manifest/resource overlay, patches
# build.gradle from per-profile settings, runs Gradle, and copies the resulting
# APK into the project's Build/AndroidTV/ folder.
#
# Invoked by ComPolyphaseBuildTargetAndroidtv::AndroidTv_GetCompileCommand.
#
# Required args (each takes one value):
#   --project-dir        Absolute path to <projectDir>
#   --engine-dir         Absolute path to <engineDir> (the Polyphase install root)
#   --addon-dir          Absolute path to this addon's package root
#   --package-output-dir Absolute path to the cooked-asset output dir (the engine
#                        cooks into this before invoking us)
#   --project-name       Project name (used for APK filename)
#   --gradle-task        assembleRelease | assembleDebug | bundleRelease
#   --application-id     Android package id (com.example.game)
#   --app-label          Launcher label
#   --version-code       Integer
#   --version-name       Human version string
#   --tv-banner-path     Absolute or project-relative PNG; empty = placeholder
#   --min-sdk            Integer (>=21 for Android TV; engine ships 24)
#   --target-sdk         Integer
#   --compile-sdk        Integer
#   --signing-mode       debug | release (release is a follow-up)
#   --android-sdk-root   SDK root override (empty = use env var)
#   --android-ndk-root   NDK root override (empty = let Gradle resolve)
#   --force-rebuild      0 | 1
#
# Exit codes: 0 = success, non-zero on failure. Stderr is preserved.

set -euo pipefail

# ----- arg parse ------------------------------------------------------------
#
# Two supported invocation styles:
#   1. --args-file <path>     (preferred — sidesteps Windows cmd / Git Bash
#                              quote-mangling layers; the C++ side writes a
#                              KEY=VALUE-per-line file)
#   2. --key value pairs      (POSIX-friendly, used by CI / manual runs)
#
# Defaults below match the C++ ReadOption() defaults — if a key is missing
# from the args file or arg list, the script falls back to these.

PROJECT_DIR=""; ENGINE_DIR=""; ADDON_DIR=""; PACKAGE_OUTPUT_DIR=""
PROJECT_NAME="Polyphase"; GRADLE_TASK="assembleRelease"
APPLICATION_ID="com.example.polyphasegame"; APP_LABEL="Polyphase Game"
VERSION_CODE="1"; VERSION_NAME="1.0.0"; TV_BANNER_PATH=""
MIN_SDK="24"; TARGET_SDK="33"; COMPILE_SDK="33"
SIGNING_MODE="debug"; ANDROID_SDK_ROOT_OVR=""; ANDROID_NDK_ROOT_OVR=""
ABI_FILTERS="arm64-v8a,armeabi-v7a"
FORCE_REBUILD="0"

# Read KEY=VALUE pairs from a file into the script's vars. Skips blank lines
# and `#` comment lines. Values are everything after the first `=` (so values
# containing `=` are preserved). No quote stripping — values are literal.
load_args_file() {
    local file="$1"
    if [[ ! -f "$file" ]]; then
        echo "build-android-tv.sh: args-file not found: $file" >&2
        exit 2
    fi
    local line key val
    while IFS= read -r line || [[ -n "$line" ]]; do
        # Strip trailing carriage return (defensive — C++ side opens the
        # file in binary mode now, but earlier args files written before
        # the C++ DLL is rebuilt may still have CRLF endings).
        line="${line%$'\r'}"
        # Skip blank lines and comments.
        [[ -z "$line" || "$line" == \#* ]] && continue
        key="${line%%=*}"
        val="${line#*=}"
        case "$key" in
            PROJECT_DIR)          PROJECT_DIR="$val" ;;
            ENGINE_DIR)           ENGINE_DIR="$val" ;;
            ADDON_DIR)            ADDON_DIR="$val" ;;
            PACKAGE_OUTPUT_DIR)   PACKAGE_OUTPUT_DIR="$val" ;;
            PROJECT_NAME)         PROJECT_NAME="$val" ;;
            GRADLE_TASK)          GRADLE_TASK="$val" ;;
            APPLICATION_ID)       APPLICATION_ID="$val" ;;
            APP_LABEL)            APP_LABEL="$val" ;;
            VERSION_CODE)         VERSION_CODE="$val" ;;
            VERSION_NAME)         VERSION_NAME="$val" ;;
            TV_BANNER_PATH)       TV_BANNER_PATH="$val" ;;
            MIN_SDK)              MIN_SDK="$val" ;;
            TARGET_SDK)           TARGET_SDK="$val" ;;
            COMPILE_SDK)          COMPILE_SDK="$val" ;;
            SIGNING_MODE)         SIGNING_MODE="$val" ;;
            ANDROID_SDK_ROOT_OVR) ANDROID_SDK_ROOT_OVR="$val" ;;
            ANDROID_NDK_ROOT_OVR) ANDROID_NDK_ROOT_OVR="$val" ;;
            ABI_FILTERS)          ABI_FILTERS="$val" ;;
            FORCE_REBUILD)        FORCE_REBUILD="$val" ;;
            *) echo "build-android-tv.sh: unknown args-file key: $key" >&2 ;;
        esac
    done < "$file"
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --args-file)          load_args_file "$2"; shift 2 ;;
        --project-dir)        PROJECT_DIR="$2"; shift 2 ;;
        --engine-dir)         ENGINE_DIR="$2"; shift 2 ;;
        --addon-dir)          ADDON_DIR="$2"; shift 2 ;;
        --package-output-dir) PACKAGE_OUTPUT_DIR="$2"; shift 2 ;;
        --project-name)       PROJECT_NAME="$2"; shift 2 ;;
        --gradle-task)        GRADLE_TASK="$2"; shift 2 ;;
        --application-id)     APPLICATION_ID="$2"; shift 2 ;;
        --app-label)          APP_LABEL="$2"; shift 2 ;;
        --version-code)       VERSION_CODE="$2"; shift 2 ;;
        --version-name)       VERSION_NAME="$2"; shift 2 ;;
        --tv-banner-path)     TV_BANNER_PATH="$2"; shift 2 ;;
        --min-sdk)            MIN_SDK="$2"; shift 2 ;;
        --target-sdk)         TARGET_SDK="$2"; shift 2 ;;
        --compile-sdk)        COMPILE_SDK="$2"; shift 2 ;;
        --signing-mode)       SIGNING_MODE="$2"; shift 2 ;;
        --android-sdk-root)   ANDROID_SDK_ROOT_OVR="$2"; shift 2 ;;
        --android-ndk-root)   ANDROID_NDK_ROOT_OVR="$2"; shift 2 ;;
        --force-rebuild)      FORCE_REBUILD="$2"; shift 2 ;;
        *) echo "build-android-tv.sh: unknown arg: $1" >&2; exit 2 ;;
    esac
done

missing_arg() {
    echo "build-android-tv.sh: $1 is required" >&2
    exit 2
}
[[ -z "$PROJECT_DIR"        ]] && missing_arg "PROJECT_DIR (--project-dir)"
[[ -z "$ENGINE_DIR"         ]] && missing_arg "ENGINE_DIR (--engine-dir)"
[[ -z "$ADDON_DIR"          ]] && missing_arg "ADDON_DIR (--addon-dir)"
[[ -z "$PACKAGE_OUTPUT_DIR" ]] && missing_arg "PACKAGE_OUTPUT_DIR (--package-output-dir)"

echo "[android-tv] project=$PROJECT_NAME task=$GRADLE_TASK appId=$APPLICATION_ID v=$VERSION_NAME ($VERSION_CODE)"

# ----- normalize path separators -------------------------------------------
#
# The engine passes paths with native separators (backslashes on Windows) and
# sometimes a trailing slash. Concatenating those with the addon's
# forward-slash literals produces mixed paths like
# `M:\engine\/Standalone/Android` that some bash file tests reject. Normalize
# every path arg to forward-slash + no-trailing-slash form.
normalize_path() {
    local p="$1"
    # backslash -> forward slash
    p="${p//\\//}"
    # strip trailing slashes (but never strip the only character if it's `/`)
    while [[ "${p}" == *"/" && "${#p}" -gt 1 ]]; do
        p="${p%/}"
    done
    echo "$p"
}
PROJECT_DIR="$(normalize_path "$PROJECT_DIR")"
ENGINE_DIR="$(normalize_path "$ENGINE_DIR")"
ADDON_DIR="$(normalize_path "$ADDON_DIR")"
PACKAGE_OUTPUT_DIR="$(normalize_path "$PACKAGE_OUTPUT_DIR")"
[[ -n "$TV_BANNER_PATH"        ]] && TV_BANNER_PATH="$(normalize_path "$TV_BANNER_PATH")"
[[ -n "$ANDROID_SDK_ROOT_OVR"  ]] && ANDROID_SDK_ROOT_OVR="$(normalize_path "$ANDROID_SDK_ROOT_OVR")"
[[ -n "$ANDROID_NDK_ROOT_OVR"  ]] && ANDROID_NDK_ROOT_OVR="$(normalize_path "$ANDROID_NDK_ROOT_OVR")"

# ----- SDK resolution ------------------------------------------------------

if [[ -n "$ANDROID_SDK_ROOT_OVR" ]]; then
    export ANDROID_SDK_ROOT="$ANDROID_SDK_ROOT_OVR"
elif [[ -z "${ANDROID_SDK_ROOT:-}" && -n "${ANDROID_HOME:-}" ]]; then
    export ANDROID_SDK_ROOT="$ANDROID_HOME"
fi
if [[ -z "${ANDROID_SDK_ROOT:-}" ]]; then
    echo "[android-tv] ERROR: ANDROID_SDK_ROOT (or ANDROID_HOME) not set." >&2
    exit 3
fi
if [[ -n "$ANDROID_NDK_ROOT_OVR" ]]; then
    export ANDROID_NDK_ROOT="$ANDROID_NDK_ROOT_OVR"
fi

# ----- staging dir ---------------------------------------------------------
#
# Windows MAX_PATH (260 chars) bites hard here. CMake encodes every source
# file's ABSOLUTE PATH into the .o path under
# `.cxx/<cfg>/<hash>/<abi>/CMakeFiles/<lib>.dir/<encoded-abs-source-path>.o`.
# The engine has source files at paths like
# `M:/.../polyphase-engine/External/recastnavigation/.../Source/...cpp` (~125
# chars). Add the .cxx subdirectory structure (~65 chars) and the project
# Intermediate/BuildTargets/AndroidTV/Android prefix (~50 chars in-project)
# and the total blows past MAX_PATH — ninja's mkdir() fails with "No such
# file or directory".
#
# On Windows we stage under %LOCALAPPDATA%\PolyAndroidTV\<projName>\Android
# instead. That prefix is ~50 chars vs ~130 in-project, well under MAX_PATH.
# On POSIX hosts MAX_PATH is irrelevant — stay in-project where the user
# expects to find intermediate artifacts.
SRC_TEMPLATE="$ENGINE_DIR/Standalone/Android"

if [[ -n "${LOCALAPPDATA:-}" ]]; then
    # Git Bash on Windows: $LOCALAPPDATA is set, but typically with native
    # backslashes — normalize first so the rest of the script's forward-slash
    # operations don't produce mixed-separator paths.
    STAGING_ROOT="$(normalize_path "$LOCALAPPDATA")/PolyAndroidTV/$PROJECT_NAME"
    STAGING="$STAGING_ROOT/Android"
    echo "[android-tv] Windows host: staging under \$LOCALAPPDATA to avoid MAX_PATH (260 char) limits"
    echo "[android-tv] staging root: $STAGING_ROOT"
else
    STAGING_ROOT="$PROJECT_DIR/Intermediate/BuildTargets/AndroidTV"
    STAGING="$STAGING_ROOT/Android"
fi

if [[ ! -d "$SRC_TEMPLATE" ]]; then
    echo "[android-tv] ERROR: engine template missing: $SRC_TEMPLATE" >&2
    exit 4
fi

if [[ "$FORCE_REBUILD" == "1" && -d "$STAGING" ]]; then
    echo "[android-tv] force-rebuild: removing $STAGING"
    rm -rf "$STAGING"
fi

mkdir -p "$STAGING_ROOT"

# Copy the template if missing OR if force-rebuild wiped it. Otherwise reuse
# the existing staging to keep incremental Gradle builds fast.
if [[ ! -d "$STAGING" ]]; then
    echo "[android-tv] staging $SRC_TEMPLATE -> $STAGING"
    mkdir -p "$STAGING"
    # cp -a preserves perms (gradlew executable bit) and symlinks.
    cp -a "$SRC_TEMPLATE/." "$STAGING/"
fi

# Always re-copy gradlew and gradle-wrapper to make sure the executable bit
# survives across hosts. The earlier `cp -a` is enough on POSIX; on Windows
# (Git Bash) the executable bit on gradlew isn't always preserved.
chmod +x "$STAGING/gradlew" 2>/dev/null || true

# ----- patch cpp/CMakeLists.txt --------------------------------------------
#
# The engine's CMakeLists at app/src/main/cpp/CMakeLists.txt uses 6-level
# relative paths (../../../../../../External/Lua/*.c, etc.) that resolve to
# the engine root ONLY when the staged Android tree sits directly under
# <engineDir>/Standalone/. Our staging is under <projectDir>/Intermediate/,
# so those relatives land in the wrong directory. Rewrite them to absolute
# engine paths via a single sed pass. Idempotent: if the rewrite has already
# been done (no more `../../../../../../` markers), the sed substitution is
# a no-op.
CPP_CMAKE="$STAGING/app/src/main/cpp/CMakeLists.txt"
if [[ -f "$CPP_CMAKE" ]]; then
    # Normalize ENGINE_DIR (strip trailing slash, forward-slash separators).
    ENGINE_ABS="${ENGINE_DIR%/}"
    ENGINE_ABS="${ENGINE_ABS//\\//}"
    # Two passes — the engine's cpp/CMakeLists has TWO forms of 6-level
    # relative paths:
    #   Form A (bare):           "../../../../../../External/Lua/*.c"
    #   Form B (with CMAKE_CSD): "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../../Standalone/Generated/EmbeddedScripts.cpp"
    # Form B appears in EXISTS() guards. Naively rewriting just Form A leaves
    # Form B as `${CMAKE_CURRENT_SOURCE_DIR}/<abs-path>` which CMake evaluates
    # to a non-existent path — EXISTS returns false and the guarded
    # list(APPEND) is skipped, which is exactly what broke the
    # gNumEmbeddedScripts / gEmbeddedScripts link.
    # Replace the longer-prefix Form B FIRST so it doesn't get half-rewritten
    # by the Form A pass. Use \$ to make sed treat $ as a literal (bash
    # already protects $ via the surrounding double-quote + \$ escape).
    sed -i.bak \
        -e "s|\\\${CMAKE_CURRENT_SOURCE_DIR}/\.\./\.\./\.\./\.\./\.\./\.\./|${ENGINE_ABS}/|g" \
        -e "s|\.\./\.\./\.\./\.\./\.\./\.\./|${ENGINE_ABS}/|g" \
        "$CPP_CMAKE"
    rm -f "$CPP_CMAKE.bak"
    echo "[android-tv] patched cpp/CMakeLists.txt relative paths -> $ENGINE_ABS/"
fi

# ----- stage Standalone/Generated/ files -----------------------------------
#
# The engine's patched cpp/CMakeLists references
# <engineDir>/Standalone/Generated/{EmbeddedScripts.cpp, AddonInject.cmake,
# AddonPlugins.cpp}. These are produced by the engine itself during the
# cook + native-addon-regen phases and written to <projectDir>/Generated/.
# The built-in Android target copies them to <engineDir>/Standalone/Generated/
# right before invoking Gradle (ActionManager.cpp ~lines 3163-3164 and
# ~2934-2939). Our addon target inherits the cook output but not that copy
# step — we have to do it ourselves, or the link fails with undefined
# symbols (gNumEmbeddedScripts / gEmbeddedScripts) and project-specific
# engine addons silently drop out.
#
# Files are copied unconditionally so a fresh cook always wins over a stale
# previous staging.
GEN_SRC_DIR="$PROJECT_DIR/Generated"
GEN_DST_DIR="$ENGINE_DIR/Standalone/Generated"
mkdir -p "$GEN_DST_DIR"

stage_generated() {
    local name="$1"
    local src="$GEN_SRC_DIR/$name"
    local dst="$GEN_DST_DIR/$name"
    if [[ -f "$src" ]]; then
        cp -f "$src" "$dst"
        echo "[android-tv] staged Generated/$name"
    elif [[ -f "$dst" ]]; then
        echo "[android-tv] Generated/$name: project copy missing; using existing $dst"
    else
        echo "[android-tv] Generated/$name: not present in project OR engine. Build may fail or link incomplete." >&2
    fi
}

# EmbeddedScripts.{cpp,h} are required for the link — Main.cpp references
# the symbols they define. Without these, the link fails with the very
# specific 'undefined symbol: gNumEmbeddedScripts' / 'gEmbeddedScripts' errors.
stage_generated "EmbeddedScripts.cpp"
stage_generated "EmbeddedScripts.h"

# AddonInject + AddonPlugins are optional — the CMakeLists has an EXISTS()
# guard. Missing files just mean engine addons aren't linked. Generated by
# Tools -> Addons -> Regenerate Native Addon Dependencies in the editor.
stage_generated "AddonInject.cmake"
stage_generated "AddonPlugins.cpp"

# ----- copy cooked assets -------------------------------------------------
#
# The engine cooks into PACKAGE_OUTPUT_DIR before calling our compile command.
# Mirror the built-in Android path: copy the package contents into
# app/src/main/assets, then duplicate Config.ini + <project>.octp into a
# <projectName>/ subdirectory so the runtime's "<projectName>/<file>" lookups
# resolve against AAssetManager.
ASSETS_DIR="$STAGING/app/src/main/assets"
mkdir -p "$ASSETS_DIR"

# Wipe stale assets so removed files don't survive into the new APK.
if [[ -d "$ASSETS_DIR" ]]; then
    find "$ASSETS_DIR" -mindepth 1 -delete 2>/dev/null || true
fi

if [[ -d "$PACKAGE_OUTPUT_DIR" ]]; then
    echo "[android-tv] staging cooked assets from $PACKAGE_OUTPUT_DIR"
    cp -a "$PACKAGE_OUTPUT_DIR/." "$ASSETS_DIR/"

    # Duplicate Config.ini + <project>.octp under <projectName>/ if present.
    SUB="$ASSETS_DIR/$PROJECT_NAME"
    mkdir -p "$SUB"
    for f in "Config.ini" "$PROJECT_NAME.octp"; do
        if [[ -f "$ASSETS_DIR/$f" ]]; then
            cp -f "$ASSETS_DIR/$f" "$SUB/$f"
        fi
    done
else
    echo "[android-tv] WARNING: cooked-asset dir not found: $PACKAGE_OUTPUT_DIR" >&2
fi

# ----- overlay: manifest, banner, strings, gradle --------------------------

OVERLAY_DIR="$ADDON_DIR/Overlay"
MANIFEST_SRC="$OVERLAY_DIR/AndroidManifest.tv.xml"
MANIFEST_DST="$STAGING/app/src/main/AndroidManifest.xml"
STRINGS_SRC="$OVERLAY_DIR/res/values/strings.xml"
STRINGS_DST="$STAGING/app/src/main/res/values/strings.xml"
BANNER_PNG_DST="$STAGING/app/src/main/res/drawable-nodpi/tv_banner.png"
BANNER_XML_DST="$STAGING/app/src/main/res/drawable/tv_banner.xml"
BANNER_PLACEHOLDER_XML="$OVERLAY_DIR/res/drawable/tv_banner.xml"
BUILD_GRADLE="$STAGING/app/build.gradle"

# Helper: substitute @@TOKEN@@ tokens via sed without breaking on path chars.
substitute() {
    local file="$1"; local token="$2"; local value="$3"
    # Use | as sed delimiter; escape | and & in the value.
    local v_escaped="${value//\\/\\\\}"
    v_escaped="${v_escaped//|/\\|}"
    v_escaped="${v_escaped//&/\\&}"
    sed -i.bak "s|$token|$v_escaped|g" "$file" && rm -f "$file.bak"
}

# Manifest overlay — full replacement (engine's built-in branding sed-pass
# does NOT run for our target). Token substitutions: @@APPLICATION_ID@@
# rewrites the activity's android:name attribute's package prefix; @@APP_LABEL@@
# only matters if the manifest hardcodes it (we keep @string/app_name).
if [[ -f "$MANIFEST_SRC" ]]; then
    cp -f "$MANIFEST_SRC" "$MANIFEST_DST"
    substitute "$MANIFEST_DST" "@@APPLICATION_ID@@" "$APPLICATION_ID"
    substitute "$MANIFEST_DST" "@@APP_LABEL@@"      "$APP_LABEL"
    echo "[android-tv] applied TV manifest overlay"
else
    echo "[android-tv] ERROR: manifest overlay missing: $MANIFEST_SRC" >&2
    exit 5
fi

# strings.xml overlay (app_name).
if [[ -f "$STRINGS_SRC" ]]; then
    mkdir -p "$(dirname "$STRINGS_DST")"
    cp -f "$STRINGS_SRC" "$STRINGS_DST"
    substitute "$STRINGS_DST" "@@APP_LABEL@@" "$APP_LABEL"
fi

# TV banner.
#
# Two staging slots, mutually exclusive (AGP errors on duplicate resource names
# across density buckets):
#   - User-supplied PNG  -> res/drawable-nodpi/tv_banner.png (preferred)
#   - Placeholder vector -> res/drawable/tv_banner.xml (fallback)
#
# Always clear both slots first so a previous build's choice can't survive.
rm -f "$BANNER_PNG_DST" "$BANNER_XML_DST"
mkdir -p "$(dirname "$BANNER_PNG_DST")" "$(dirname "$BANNER_XML_DST")"

USER_BANNER=""
if [[ -n "$TV_BANNER_PATH" ]]; then
    if [[ -f "$TV_BANNER_PATH" ]]; then
        USER_BANNER="$TV_BANNER_PATH"
    elif [[ -f "$PROJECT_DIR/$TV_BANNER_PATH" ]]; then
        USER_BANNER="$PROJECT_DIR/$TV_BANNER_PATH"
    else
        echo "[android-tv] WARNING: TV banner not found ($TV_BANNER_PATH); using placeholder" >&2
    fi
fi

if [[ -n "$USER_BANNER" ]]; then
    cp -f "$USER_BANNER" "$BANNER_PNG_DST"
    echo "[android-tv] banner (user PNG) -> $USER_BANNER"
elif [[ -f "$BANNER_PLACEHOLDER_XML" ]]; then
    cp -f "$BANNER_PLACEHOLDER_XML" "$BANNER_XML_DST"
    echo "[android-tv] banner (placeholder vector) -> $BANNER_PLACEHOLDER_XML"
else
    echo "[android-tv] ERROR: no TV banner and no placeholder ($BANNER_PLACEHOLDER_XML missing). APK will fail resource compilation." >&2
    exit 8
fi

# Convert "arm64-v8a,armeabi-v7a" (comma list) into Gradle syntax
# ("arm64-v8a", "armeabi-v7a"). Whitespace around entries is stripped.
ABI_GRADLE=""
IFS=',' read -ra _abi_arr <<< "$ABI_FILTERS"
for _abi in "${_abi_arr[@]}"; do
    _abi="${_abi// /}"  # strip spaces
    [[ -z "$_abi" ]] && continue
    if [[ -z "$ABI_GRADLE" ]]; then
        ABI_GRADLE="\"$_abi\""
    else
        ABI_GRADLE="$ABI_GRADLE, \"$_abi\""
    fi
done

# build.gradle patches — applicationId, namespace, version*, *Sdk, abiFilters.
# Each sed replaces the quoted value after the keyword. The template uses
# single-quoted strings for namespace/applicationId and bare numerics for
# version codes and sdk levels.
if [[ -f "$BUILD_GRADLE" ]]; then
    # namespace 'com.foo.bar' → namespace 'APPLICATION_ID'
    sed -i.bak "s|namespace '[^']*'|namespace '$APPLICATION_ID'|g" "$BUILD_GRADLE"
    # applicationId "com.foo.bar" → applicationId "APPLICATION_ID"
    sed -i.bak "s|applicationId \"[^\"]*\"|applicationId \"$APPLICATION_ID\"|g" "$BUILD_GRADLE"
    # versionCode N → versionCode VERSION_CODE
    sed -i.bak "s|versionCode [0-9]\+|versionCode $VERSION_CODE|g" "$BUILD_GRADLE"
    # versionName "x.y.z" → versionName "VERSION_NAME"
    sed -i.bak "s|versionName \"[^\"]*\"|versionName \"$VERSION_NAME\"|g" "$BUILD_GRADLE"
    # minSdk N
    sed -i.bak "s|minSdk [0-9]\+|minSdk $MIN_SDK|g" "$BUILD_GRADLE"
    # targetSdk N
    sed -i.bak "s|targetSdk [0-9]\+|targetSdk $TARGET_SDK|g" "$BUILD_GRADLE"
    # compileSdk N
    sed -i.bak "s|compileSdk [0-9]\+|compileSdk $COMPILE_SDK|g" "$BUILD_GRADLE"
    # abiFilters "arm64-v8a"  -OR-  abiFilters "armeabi-v7a", "arm64-v8a"
    # Match `abiFilters` through end-of-line so we handle both single and
    # multi-ABI initial values without leaving dangling quoted entries.
    sed -i.bak "s|abiFilters .*|abiFilters $ABI_GRADLE|g" "$BUILD_GRADLE"
    rm -f "$BUILD_GRADLE.bak"
    echo "[android-tv] patched build.gradle (appId=$APPLICATION_ID, version=$VERSION_NAME/$VERSION_CODE, sdk=$MIN_SDK/$TARGET_SDK/$COMPILE_SDK, abi=$ABI_FILTERS)"
fi

# ----- gradle build --------------------------------------------------------

cd "$STAGING"

GRADLE_TASKS="$GRADLE_TASK"
if [[ "$FORCE_REBUILD" == "1" ]]; then
    GRADLE_TASKS="clean $GRADLE_TASK"
fi

echo "[android-tv] running: ./gradlew $GRADLE_TASKS"
./gradlew $GRADLE_TASKS

# ----- locate + publish output --------------------------------------------

OUT_DIR="$PROJECT_DIR/Build/AndroidTV"
mkdir -p "$OUT_DIR"

case "$GRADLE_TASK" in
    assembleRelease)
        SRC_APK="$STAGING/app/build/outputs/apk/release/Polyphase.apk"
        # AGP also produces app-release.apk for some configurations; check both.
        [[ ! -f "$SRC_APK" ]] && SRC_APK="$STAGING/app/build/outputs/apk/release/app-release.apk"
        DST="$OUT_DIR/$PROJECT_NAME-android-tv.apk"
        ;;
    assembleDebug)
        SRC_APK="$STAGING/app/build/outputs/apk/debug/Polyphase.apk"
        [[ ! -f "$SRC_APK" ]] && SRC_APK="$STAGING/app/build/outputs/apk/debug/app-debug.apk"
        DST="$OUT_DIR/$PROJECT_NAME-android-tv.apk"
        ;;
    bundleRelease)
        SRC_APK="$STAGING/app/build/outputs/bundle/release/app-release.aab"
        DST="$OUT_DIR/$PROJECT_NAME-android-tv.aab"
        ;;
    *)
        echo "[android-tv] ERROR: unknown gradleTask: $GRADLE_TASK" >&2
        exit 6
        ;;
esac

if [[ ! -f "$SRC_APK" ]]; then
    echo "[android-tv] ERROR: build output not found: $SRC_APK" >&2
    echo "[android-tv] check $STAGING/app/build/outputs/ for actual filename." >&2
    exit 7
fi

cp -f "$SRC_APK" "$DST"
echo "[android-tv] BUILD OK: $DST"
