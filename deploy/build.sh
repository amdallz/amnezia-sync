#!/bin/bash
set -o errexit
set +o xtrace

run_traced() {
    PS4='\033[1;34m+ \033[0m'
    set -o xtrace
    "$@"
    { set +o xtrace; } 2>/dev/null
}

all_abis_set="arm64-v8a armeabi-v7a x86_64 x86"
get_abi_folder() {
    case $1 in
        arm64-v8a)   echo "android_arm64_v8a" ;;
        armeabi-v7a) echo "android_armv7"     ;;
        x86)         echo "android_x86"       ;;
        all|x86_64)  echo "android_x86_64"    ;;
        *)           echo ""                  ;;
    esac
}

abis=()
installers=()
while [[ $# -gt 0 ]]; do
    case "$1" in
        -b|--build)         : ${BUILD_PATH:="$2"};   shift 2 ;;
        -s|--source)        : ${SOURCE_PATH:="$2"};  shift 2 ;;
        -t|--target)        TARGET="$2";             shift 2 ;;
        -f|--force)         : ${FORCE=true};         shift   ;;
        -g|--generator)     : ${CMAKE_GENERATOR=$2}; shift 2 ;;
        --installer)        installers+=("$2");      shift 2 ;;
        --abi)              abis+=("$2");            shift 2 ;;
        --sign)             : ${SIGN:=true};         shift   ;;
        --aab)              : ${BUILD_AAB=true};     shift   ;;
        --apk)              : ${BUILD_APK=true};     shift   ;;
        --play)             : ${BUILD_PLAY=true};    shift   ;;
        --configure-only)   : ${CONFIGURE_ONLY=true}; shift  ;;
        --help|-h|?)
            echo "Usage: $0 [options]"
            echo "  Options:"
            echo "  -b|--build <path>         - specify build folder"
            echo "  -s|--source <path>        - specify path to amnezia-client root folder"
            echo "  -t|--target <name>        - specify build target"
            echo "  -f|--force                - force removal of build folder prior cmake configuration"
            echo "  -g|--generator <name>     - use specified generator for CMake"
            echo "  --installer <name|all>    - specify an installer(s) to build. allowed to be used multiple times"
            echo "  --abi                     - specify Android ABIs for target to build for. all by default"
            echo "  --sign                    - whether to sign the resulting files. only appicable to Android"
            echo "  --aab                     - whether to build AAB. only applicable to Android"
            echo "  --apk                     - whether to build APK. use with --play. only applicable to Android"
            echo "  --play                    - build Play flavor (Google Play Billing). use with --aab or --apk. only applicable to Android"
            echo "  --configure-only          - run CMake configure and skip the build"
            exit 0
            ;;
        *) echo "Unknown arg \"$1\". Use $0 -h to get help"; exit 1 ;;
    esac
done

: ${SOURCE_PATH:=$(pwd)}
: ${BUILD_PATH:="$SOURCE_PATH/deploy/build"}
: ${INSTALLERS:="${installers[@]}"}
: ${ABIS:="${abis[@]}"}
: ${ABIS:="all"}
: ${HOST:="$(uname -s)"}
: ${TARGET:="$HOST"}

HOST=$(echo "$HOST" | tr '[:upper:]' '[:lower:]')
TARGET=$(echo "$TARGET" | tr '[:upper:]' '[:lower:]')
[[ "$HOST" == mingw* || "$HOST" == msys* || "$HOST" == cygwin* ]] && HOST="windows"
[[ "$TARGET" == mingw* || "$TARGET" == msys* || "$TARGET" == cygwin* ]] && TARGET="windows"

[ -d "$SOURCE_PATH/.venv/Scripts" ] && export PATH="$SOURCE_PATH/.venv/Scripts:$PATH"
[ -d "$SOURCE_PATH/.venv/bin" ] && export PATH="$SOURCE_PATH/.venv/bin:$PATH"

bases=(~/Qt /opt/Qt /c/Qt)
[ -n "${QT_INSTALL_DIR}" ] && bases=("${QT_INSTALL_DIR}/Qt" "${bases[@]}")

# seek for Qt installation in bases folders
qt_folders=()
qif_folders=()
for base in "${bases[@]}"; do
    for dir in "$base"/${QT_VERSION:-6.*}; do
        [ -d "$dir" ] && qt_folders+=("$dir")
    done
    for dir in "$base"/Tools/QtInstallerFramework/${QIF_VERSION:-*}; do
        [ -d "$dir" ] && qif_folders+=("$dir")
    done
done

: ${QT_ROOT_PATH:=$(printf '%s\n' "${qt_folders[@]}" | awk -F'/' '{print $NF, $0}' | sort -V | tail -1 | awk '{print $2}')}
: ${QIF_ROOT_PATH:=$(printf '%s\n' "${qif_folders[@]}" | awk -F'/' '{print $NF, $0}' | sort -V | tail -1 | awk '{print $2}')}

if [[ -z "$QT_ROOT_PATH" ]]; then
    echo "* Qt not found in standard paths and in QT_INSTALL_DIR"
    echo "  Please install the suitable version of Qt"
    echo "  or specify it by using QT_ROOT_PATH/QT_INSTALL_DIR variables"
    exit 1
fi

# add host options
case "$HOST" in
    linux)  [[ "$HOST" != "$TARGET" ]] && [[ -n "${QT_ROOT_PATH}" ]] && : ${QT_HOST_PATH:="$QT_ROOT_PATH/gcc_64"} ;;
    darwin) [[ "$HOST" != "$TARGET" ]] && [[ -n "${QT_ROOT_PATH}" ]] && : ${QT_HOST_PATH:="$QT_ROOT_PATH/macos"} ;;
    windows)
        if [[ "$HOST" != "$TARGET" ]] && [[ -n "${QT_ROOT_PATH}" ]]; then
            if [[ -d "$QT_ROOT_PATH/mingw_64" ]]; then
                : ${QT_HOST_PATH:="$QT_ROOT_PATH/mingw_64"}
            elif [[ -d "$QT_ROOT_PATH/msvc2022_64" ]]; then
                : ${QT_HOST_PATH:="$QT_ROOT_PATH/msvc2022_64"}
            fi
        fi
        ;;
    *) echo "Unsupported host \"$HOST\""; exit 1 ;;
esac

# add custom per-target options
case "$TARGET" in
    windows)
        [ "$INSTALLERS" = "all" ] && INSTALLERS="IFW"
        : ${CMAKE_GENERATOR:="Ninja"}
        if [[ -d "$QT_ROOT_PATH/mingw_64" ]]; then
            : ${CMAKE_PREFIX_PATH:="$QT_ROOT_PATH/mingw_64"}
            export CC="gcc"
            export CXX="g++"
        elif [[ -d "$QT_ROOT_PATH/msvc2022_64" ]]; then
            : ${CMAKE_PREFIX_PATH:="$QT_ROOT_PATH/msvc2022_64"}
        fi
        ;;
    linux)
        [ "$INSTALLERS" = "all" ] && INSTALLERS="IFW"
        : ${CMAKE_GENERATOR:="Unix Makefiles"}
        : ${CMAKE_PREFIX_PATH:="$QT_ROOT_PATH"/gcc_64}
        ;;
    darwin|macos)
        [ "$INSTALLERS" = "all" ] && INSTALLERS="productbuild"
        : ${CMAKE_GENERATOR:="Unix Makefiles"}
        : ${CMAKE_PREFIX_PATH:="$QT_ROOT_PATH"/macos}
        ;;
    macos-ne)
        MACOS_NE=TRUE
        DEPLOY=1
        no_installers=1
        : ${CMAKE_GENERATOR:="Xcode"}
        : ${CMAKE_PREFIX_PATH:="$QT_ROOT_PATH"/macos}
        ;;
    ios)
        DEPLOY=1
        no_installers=1
        : ${CMAKE_GENERATOR:="Xcode"}
        : ${CMAKE_OSX_SYSROOT=iphoneos}
        : ${CMAKE_TOOLCHAIN_FILE:="$QT_ROOT_PATH/ios/lib/cmake/Qt6/qt.toolchain.cmake"}
        ;;
    android)
        no_installers=1
        : ${CMAKE_GENERATOR:="Ninja"}
        : ${ANDROID_PLATFORM:="android-${APP_ANDROID_MIN_SDK:-28}"}

        if [[ -n "$SIGN" ]]; then
            QT_ANDROID_SIGN_APK=TRUE
            QT_ANDROID_SIGN_AAB=TRUE
        fi

        [[ "$ABIS" == "all" ]] && ABIS="$all_abis_set"

        toolchain_abi=""
        for abi in $ABIS; do
            abi_exists=$(get_abi_folder "$abi")
            if [[ -z "$abi_exists" ]]; then
                echo "Unsupported ABI \"${abi}\""
                exit 1
            fi
            : ${toolchain_abi:="$abi"}
        done

        if [[ "$ABIS" == "$all_abis_set" ]]; then
            QT_ANDROID_BUILD_ALL_ABIS=TRUE
        else
            QT_ANDROID_ABIS="${ABIS// /;}"
        fi

        toolchain_dir=$(get_abi_folder "$toolchain_abi")
        : ${CMAKE_PREFIX_PATH:="$QT_ROOT_PATH/$toolchain_dir/lib/cmake/Qt6/qt.toolchain.cmake"}
        : ${CMAKE_TOOLCHAIN_FILE:="$QT_ROOT_PATH/$toolchain_dir/lib/cmake/Qt6/qt.toolchain.cmake"}
        ;;
    *) echo "Unsupported target \"$TARGET\""; exit 1 ;;
esac

if [[ "$INSTALLERS" =~ IFW ]] && [[ -z "$QIF_ROOT_PATH" ]]; then
    echo "* Qt Installer Framework not found in standard paths and in QT_INSTALL_DIR"
    echo "  Please install the suitable version of Qt Installer Framework"
    echo "  or specify it by using QIF_ROOT_PATH/QT_INSTALL_DIR variables"
    exit 1
fi

# search for Android SDK and NDK
if [[ "$TARGET" == "android" ]]; then
    bases=()
    case "$HOST" in
        linux)   bases=(~/Android/sdk)         ;;
        darwin)  bases=(~/Library/Android/sdk) ;;
        windows)
            if [[ -n "$LOCALAPPDATA" ]] && command -v cygpath >/dev/null 2>&1; then
                bases+=("$(cygpath -u "$LOCALAPPDATA")/Android/Sdk")
            fi
            bases+=(~/AppData/Local/Android/Sdk)
            ;;
    esac
    if [[ -n "$ANDROID_HOME" ]]; then
        if [[ "$HOST" == "windows" ]] && command -v cygpath >/dev/null 2>&1; then
            bases=("$(cygpath -u "$ANDROID_HOME")" "${bases[@]}")
        else
            bases=("$ANDROID_HOME" "${bases[@]}")
        fi
    fi

    ndk_dirs=()
    for base in "${bases[@]}"; do
        for ndk_dir in "$base"/ndk/${ANDROID_NDK_VERSION:-*}; do
            [[ -d "$ndk_dir" ]] && ndk_dirs+=("$ndk_dir")
        done
    done

    : ${ANDROID_NDK_ROOT:=$(printf '%s\n' "${ndk_dirs[@]}" | awk -F'/' '{print $NF, $0}' | sort -V | tail -1 | awk '{print $2}')}
    [[ -n "$ANDROID_NDK_ROOT" ]] && : ${ANDROID_SDK_ROOT:=$(cd "$ANDROID_NDK_ROOT/../.." && pwd)}
fi

if [[ "$HOST" == "windows" ]] && command -v cygpath >/dev/null 2>&1; then
    if [[ -z "$JAVA_HOME" ]]; then
        for jdk_dir in "/c/Program Files/Java"/jdk-*; do
            [[ -d "$jdk_dir" ]] && JAVA_HOME="$jdk_dir"
        done
    fi
    [[ -n "$JAVA_HOME" ]]             && JAVA_HOME="$(cygpath -m "$JAVA_HOME")" && export JAVA_HOME && export PATH="$(cygpath -u "$JAVA_HOME")/bin:$PATH"
    for mingw_dir in "$QT_ROOT_PATH"/../Tools/mingw*_64/bin; do
        [[ -d "$mingw_dir" ]] && export PATH="$mingw_dir:$PATH"
    done
    [[ -n "$SOURCE_PATH" ]]          && SOURCE_PATH="$(cygpath -m "$SOURCE_PATH")"
    [[ -n "$BUILD_PATH" ]]           && BUILD_PATH="$(cygpath -m "$BUILD_PATH")"
    [[ -n "$CMAKE_PREFIX_PATH" ]]    && CMAKE_PREFIX_PATH="$(cygpath -m "$CMAKE_PREFIX_PATH")"
    [[ -n "$CMAKE_TOOLCHAIN_FILE" ]] && CMAKE_TOOLCHAIN_FILE="$(cygpath -m "$CMAKE_TOOLCHAIN_FILE")"
    [[ -n "$QT_HOST_PATH" ]]         && QT_HOST_PATH="$(cygpath -m "$QT_HOST_PATH")"
    [[ -n "$ANDROID_SDK_ROOT" ]]     && ANDROID_SDK_ROOT="$(cygpath -m "$ANDROID_SDK_ROOT")"
    [[ -n "$ANDROID_NDK_ROOT" ]]     && ANDROID_NDK_ROOT="$(cygpath -m "$ANDROID_NDK_ROOT")"
    export ANDROID_HOME="$ANDROID_SDK_ROOT"
    export ANDROID_NDK_HOME="$ANDROID_NDK_ROOT"
    export ANDROID_NDK_ROOT
fi

if [[ "$TARGET" == "android" ]] && [[ -z "$QT_ANDROID_KEYSTORE_PATH" ]]; then
    local_ks="$HOME/.android/debug.keystore"
    if [[ ! -f "$local_ks" ]] && command -v keytool >/dev/null 2>&1; then
        mkdir -p "$(dirname "$local_ks")"
        keytool -genkey -v -keystore "$local_ks" -storepass android -alias androiddebugkey -keypass android -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Android Debug,O=Android,C=US"
    fi
    if [[ "$HOST" == "windows" ]] && command -v cygpath >/dev/null 2>&1; then
        local_ks="$(cygpath -m "$local_ks")"
    fi
    if [[ -f "$local_ks" ]]; then
        export QT_ANDROID_KEYSTORE_PATH="$local_ks"
        export QT_ANDROID_KEYSTORE_STORE_PASS="android"
        export QT_ANDROID_KEYSTORE_ALIAS="androiddebugkey"
    fi
fi

: ${CMAKE_BUILD_TYPE:=Release}
: ${JOBS:=$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 2)}

args=()
[[ -n "$CMAKE_GENERATOR" ]]           && args+=("-G" "$CMAKE_GENERATOR")
[[ -n "$CMAKE_BUILD_TYPE" ]]          && args+=("-DCMAKE_BUILD_TYPE=$CMAKE_BUILD_TYPE")
[[ -n "$CMAKE_PREFIX_PATH" ]]         && args+=("-DCMAKE_PREFIX_PATH=$CMAKE_PREFIX_PATH")
[[ -n "$CMAKE_TOOLCHAIN_FILE" ]]      && args+=("-DCMAKE_TOOLCHAIN_FILE=$CMAKE_TOOLCHAIN_FILE")
[[ -n "$QT_HOST_PATH" ]]              && args+=("-DQT_HOST_PATH=$QT_HOST_PATH")
[[ -n "$CMAKE_OSX_SYSROOT" ]]         && args+=("-DCMAKE_OSX_SYSROOT=$CMAKE_OSX_SYSROOT")
[[ -n "$MACOS_NE" ]]                  && args+=("-DMACOS_NE=$MACOS_NE")
[[ -n "$DEPLOY" ]]                    && args+=("-DDEPLOY=$DEPLOY")
[[ -n "$AMNEZIA_BUILD_TESTS" ]]       && args+=("-DAMNEZIA_BUILD_TESTS=$AMNEZIA_BUILD_TESTS")
[[ -n "$ANDROID_ABI" ]]               && args+=("-DANDROID_ABI=$ANDROID_ABI")
[[ -n "$ANDROID_SDK_ROOT" ]]          && args+=("-DANDROID_SDK_ROOT=$ANDROID_SDK_ROOT")
[[ -n "$ANDROID_NDK_ROOT" ]]          && args+=("-DANDROID_NDK_ROOT=$ANDROID_NDK_ROOT")
[[ -n "$ANDROID_PLATFORM" ]]          && args+=("-DANDROID_PLATFORM=$ANDROID_PLATFORM")
[[ -n "$APP_ANDROID_MIN_SDK" ]]       && args+=("-DAPP_ANDROID_MIN_SDK=$APP_ANDROID_MIN_SDK")
[[ -n "$APP_ANDROID_MAX_SDK" ]]       && args+=("-DAPP_ANDROID_MAX_SDK=$APP_ANDROID_MAX_SDK")
[[ -n "$APP_ANDROID_VERSION_CODE_OFFSET" ]] && args+=("-DAPP_ANDROID_VERSION_CODE_OFFSET=$APP_ANDROID_VERSION_CODE_OFFSET")
[[ -n "$QT_ANDROID_SIGN_APK" ]]       && args+=("-DQT_ANDROID_SIGN_APK=$QT_ANDROID_SIGN_APK")
[[ -n "$QT_ANDROID_SIGN_AAB" ]]       && args+=("-DQT_ANDROID_SIGN_AAB=$QT_ANDROID_SIGN_AAB")
[[ -n "$QT_ANDROID_ABIS" ]]           && args+=("-DQT_ANDROID_ABIS=$QT_ANDROID_ABIS")
[[ -n "$QT_ANDROID_BUILD_ALL_ABIS" ]] && args+=("-DQT_ANDROID_BUILD_ALL_ABIS=$QT_ANDROID_BUILD_ALL_ABIS")
[[ -n "$BUILD_PLAY" ]]                && args+=("-DANDROID_BUILD_PLAY=ON")

if [[ -n "$FORCE" ]]; then
    run_traced rm -rf "$BUILD_PATH"
fi

run_traced cmake -S "$SOURCE_PATH" -B "$BUILD_PATH" "${args[@]}"
[[ -n "$CONFIGURE_ONLY" ]] && exit 0
run_traced cmake --build "$BUILD_PATH" --config "$CMAKE_BUILD_TYPE" --parallel "$JOBS"

if [[ -n "$BUILD_AAB" ]]; then
    if [[ -n "$BUILD_PLAY" ]]; then
        run_traced cmake --build "$BUILD_PATH" --config "$CMAKE_BUILD_TYPE" --parallel "$JOBS" -t "android_play_aab"
    else
        run_traced cmake --build "$BUILD_PATH" --config "$CMAKE_BUILD_TYPE" --parallel "$JOBS" -t "aab"
    fi
fi

if [[ -n "$BUILD_APK" ]] && [[ -n "$BUILD_PLAY" ]]; then
    run_traced cmake --build "$BUILD_PATH" --config "$CMAKE_BUILD_TYPE" -t "android_play_apk"
fi

if [ -z "$no_installers" ]; then
    for installer in $INSTALLERS; do
        args=()
        [[ "$installer" == IFW ]] && args+=(-D "QTIFWDIR=$QIF_ROOT_PATH")

        (cd "$BUILD_PATH" && run_traced cpack -G "$installer" "${args[@]}")
    done
fi
