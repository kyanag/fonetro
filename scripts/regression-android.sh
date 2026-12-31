#!/usr/bin/env sh
# Fonetro Android regression entry (T4.1, placeholder until T2.1/T2.2).
#
# Android packaging/tests require the Gradle + NDK project from T2.1/T2.2,
# which is currently blocked on Android SDK/NDK availability. This script
# validates the prerequisites and exits non-zero with a clear reason instead
# of reporting a false success.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
ANDROID_HOME=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}
ANDROID_NDK_HOME=${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-}}
GRADLE_TASKS=${GRADLE_TASKS:-assembleDebug testDebugUnitTest}

if [ -z "$ANDROID_HOME" ] || [ ! -d "$ANDROID_HOME" ]; then
    echo "BLOCKED: Android SDK not found (set ANDROID_HOME); see T2.1." >&2
    exit 2
fi
if [ -z "$ANDROID_NDK_HOME" ] || [ ! -d "$ANDROID_NDK_HOME" ]; then
    echo "BLOCKED: Android NDK not found (set ANDROID_NDK_HOME); see T2.1." >&2
    exit 2
fi
if [ ! -f "$ROOT/android/gradlew" ]; then
    echo "BLOCKED: android/gradlew missing; Android Gradle project (T2.1/T2.2) is not implemented yet." >&2
    exit 2
fi

cd "$ROOT/android"
# Invoke via sh so the wrapper works on filesystems without an executable bit (NTFS).
# shellcheck disable=SC2086
exec sh ./gradlew --no-daemon $GRADLE_TASKS
