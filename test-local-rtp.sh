#!/usr/bin/env bash
set -euo pipefail

HOST="127.0.0.1"
PORT="5600"
CODEC="h264"
PAYLOAD_TYPE="96"
AUDIO_ENABLED=0
AUDIO_PAYLOAD_TYPE="98"
AUDIO_BITRATE="64k"
INPUT=""
SIZE="1280x720"
FPS="60"
BITRATE="4000k"
PKT_SIZE="1200"
LOCAL_ADDR=""

usage() {
  cat <<EOF
Usage: $(basename "$0") [options]

Stream test video over RTP/UDP for the APFPV tab using ffmpeg.
By default, generates a live 720p60 test pattern and streams H.264 to 127.0.0.1:5600.

Options:
  -c, --codec <h264|h265>   Video codec (default: ${CODEC})
  -i, --input <file>        Loop a local video file instead of built-in testsrc
  -H, --host <ip>           Destination IP (default: ${HOST})
  -m, --multicast           Stream to APFPV multicast group 224.0.0.1
      --local-addr <ip>     Local interface IP for outgoing RTP/multicast
  -p, --port <port>         Destination UDP port (default: ${PORT})
      --pt <num>            Video RTP payload type (default: ${PAYLOAD_TYPE})
  -a, --audio               Also stream Opus audio on the same RTP port
      --audio-pt <num>      Audio RTP payload type (default: ${AUDIO_PAYLOAD_TYPE})
  -b, --bitrate <rate>      Video bitrate (default: ${BITRATE})
      --pkt-size <bytes>    Max RTP packet size (default: ${PKT_SIZE})
  -h, --help                Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    -c|--codec)
      CODEC="$(printf '%s' "$2" | tr '[:upper:]' '[:lower:]')"
      shift 2
      ;;
    -i|--input)
      INPUT="$2"
      shift 2
      ;;
    -H|--host)
      HOST="$2"
      shift 2
      ;;
    -m|--multicast)
      HOST="224.0.0.1"
      shift
      ;;
    --local-addr)
      LOCAL_ADDR="$2"
      shift 2
      ;;
    -p|--port)
      PORT="$2"
      shift 2
      ;;
    --pt)
      PAYLOAD_TYPE="$2"
      shift 2
      ;;
    -a|--audio)
      AUDIO_ENABLED=1
      shift
      ;;
    --audio-pt)
      AUDIO_PAYLOAD_TYPE="$2"
      shift 2
      ;;
    -b|--bitrate)
      BITRATE="$2"
      shift 2
      ;;
    --pkt-size)
      PKT_SIZE="$2"
      shift 2
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "Unknown option: $1" >&2
      usage >&2
      exit 1
      ;;
  esac
done

if ! command -v ffmpeg >/dev/null 2>&1; then
  echo "Error: ffmpeg not found in PATH." >&2
  exit 1
fi

if [[ -n "$INPUT" ]]; then
  if [[ ! -f "$INPUT" ]]; then
    echo "Error: input file not found: $INPUT" >&2
    exit 1
  fi
  INPUT_ARGS=(-re -stream_loop -1 -i "$INPUT")
else
  INPUT_ARGS=(-re -f lavfi -i "testsrc=size=${SIZE}:rate=${FPS}")
  if [[ "$AUDIO_ENABLED" -eq 1 ]]; then
    INPUT_ARGS+=(-re -f lavfi -i "sine=frequency=440:sample_rate=48000")
  fi
fi

case "$CODEC" in
  h264)
    CODEC_ARGS=(
      -c:v libx264
      -pix_fmt yuv420p
      -preset ultrafast
      -tune zerolatency
      -g "$FPS"
      -b:v "$BITRATE"
    )
    ;;
  h265|hevc)
    CODEC_ARGS=(
      -c:v libx265
      -pix_fmt yuv420p
      -preset ultrafast
      -tune zerolatency
      -g "$FPS"
      -b:v "$BITRATE"
      -x265-params "repeat-headers=1:keyint=${FPS}:min-keyint=${FPS}"
    )
    ;;
  *)
    echo "Error: unsupported codec '$CODEC' (expected h264 or h265)." >&2
    exit 1
    ;;
esac

RTP_URL="rtp://${HOST}:${PORT}?pkt_size=${PKT_SIZE}&connect=0"
if [[ -n "$LOCAL_ADDR" ]]; then
  RTP_URL="${RTP_URL}&localaddr=${LOCAL_ADDR}"
fi

if [[ "$AUDIO_ENABLED" -eq 1 ]]; then
  echo "Streaming ${CODEC} (PT=${PAYLOAD_TYPE}) + Opus audio (PT=${AUDIO_PAYLOAD_TYPE}) -> ${RTP_URL}"
  if [[ -n "$INPUT" ]]; then
    AUDIO_MAP_ARGS=(-map 0:a:0?)
  else
    AUDIO_MAP_ARGS=(-map 1:a:0)
  fi
  exec ffmpeg \
    "${INPUT_ARGS[@]}" \
    -map 0:v:0 \
    -an \
    "${CODEC_ARGS[@]}" \
    -payload_type "$PAYLOAD_TYPE" \
    -f rtp "$RTP_URL" \
    "${AUDIO_MAP_ARGS[@]}" \
    -vn \
    -c:a libopus \
    -ar 48000 \
    -ac 2 \
    -b:a "$AUDIO_BITRATE" \
    -payload_type "$AUDIO_PAYLOAD_TYPE" \
    -f rtp "$RTP_URL" > /dev/null
else
  echo "Streaming ${CODEC} (PT=${PAYLOAD_TYPE}) -> ${RTP_URL}"
  exec ffmpeg \
    "${INPUT_ARGS[@]}" \
    -an \
    "${CODEC_ARGS[@]}" \
    -payload_type "$PAYLOAD_TYPE" \
    -f rtp "$RTP_URL" > /dev/null
fi
