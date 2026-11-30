#!/system/bin/sh
#
# rkremote-start.sh - run the patched scrcpy server as root with TCP sockets.
#
# This is the M1 "no adb" prototype: the server listens on TCP ports directly,
# so the client does not need adb forward/reverse or abstract-socket fd passing.
#
# Usage (on device, as root, e.g. over SSH):
#   sh /data/local/tmp/rkremote-start.sh
#
# Optional environment variables:
#   JAR=/data/local/tmp/scrcpy-server.jar
#   VIDEO_PORT=18788
#   CONTROL_PORT=18789
#   SIZE=1280x720
#   DPI=213
#   MAX_FPS=30
#   BITRATE=4000000
#   LOG_LEVEL=info
#
# The server runs in the foreground. Redirect output if needed:
#   sh /data/local/tmp/rkremote-start.sh >/data/local/tmp/rkremote.log 2>&1 &
#
# The client must connect to VIDEO_PORT first, then CONTROL_PORT.
# To launch an app on the new virtual display, send a scrcpy START_APP control
# message (tools/probe.py --start-app com.android.settings does this).

set -eu

JAR="${JAR:-/data/local/tmp/scrcpy-server.jar}"
VIDEO_PORT="${VIDEO_PORT:-18788}"
CONTROL_PORT="${CONTROL_PORT:-18789}"
SIZE="${SIZE:-1280x720}"
DPI="${DPI:-213}"
MAX_FPS="${MAX_FPS:-30}"
BITRATE="${BITRATE:-4000000}"
LOG_LEVEL="${LOG_LEVEL:-info}"

if [ "$(id -u)" != "0" ]; then
    echo "rkremote: must run as root" >&2
    exit 1
fi

if [ ! -r "$JAR" ]; then
    echo "rkremote: cannot read $JAR" >&2
    exit 1
fi

# app_process launched from an init/SSH context may not inherit the full
# Android environment. These are the Android 14 defaults.
export ANDROID_ROOT="${ANDROID_ROOT:-/system}"
export ANDROID_DATA="${ANDROID_DATA:-/data}"
export ANDROID_ART_ROOT="${ANDROID_ART_ROOT:-/apex/com.android.art}"
export ANDROID_I18N_ROOT="${ANDROID_I18N_ROOT:-/apex/com.android.i18n}"
export ANDROID_TZDATA_ROOT="${ANDROID_TZDATA_ROOT:-/apex/com.android.tzdata}"

export CLASSPATH="$JAR"

exec /system/bin/app_process /system/bin \
    com.genymobile.scrcpy.Server 5.0.1 \
    log_level="$LOG_LEVEL" \
    video=true \
    audio=false \
    control=true \
    video_codec=h264 \
    video_bit_rate="$BITRATE" \
    max_fps="$MAX_FPS" \
    tunnel_forward=false \
    send_device_meta=false \
    send_stream_meta=false \
    send_frame_meta=true \
    send_dummy_byte=false \
    stay_awake=true \
    new_display="${SIZE}/${DPI}" \
    tcp_video_port="$VIDEO_PORT" \
    tcp_control_port="$CONTROL_PORT"
