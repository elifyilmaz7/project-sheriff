#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

usage() {
    cat <<'EOF'
Usage: ./run_sheriff.sh <stage 1..5> [monitor] [extra kalman_tracker args...]

Stages:
  1  Pan servo only (wheels = 0)
  2  Vehicle heading + speed only (pan fixed at 0 deg)
  3  Stage 2 + ToF obstacle avoidance
  4  Pan servo + vehicle heading/speed together
  5  Full autonomous mission (search + track + avoid + 0.60 m capture/alert + lost)

Options / Env:
  monitor             Enable OpenCV display window (default is --headless for SSH)
  SHERIFF_PORT        Override default ESP32 serial port (default: /dev/ttyUSB0)
  SHERIFF_MODEL       Override NCNN model directory
  SHERIFF_CONFIG      Override control_tuning.cfg path

Examples:
  ./run_sheriff.sh 1
  ./run_sheriff.sh 4 monitor
  ./run_sheriff.sh 5 --server ws://192.168.1.10:8000/ws/vehicle
  ./run_sheriff.sh 2 --dry-run
EOF
}

if [ $# -lt 1 ]; then
    usage >&2
    exit 1
fi

case "$1" in
    -h|--help)
        usage
        exit 0
        ;;
    1|2|3|4|5)
        STAGE="$1"
        shift
        ;;
    *)
        echo "[ERROR] Invalid stage '$1'. Expected integer 1..5." >&2
        usage >&2
        exit 1
        ;;
esac

MONITOR=0
if [ $# -ge 1 ] && [ "$1" = "monitor" ]; then
    MONITOR=1
    shift
fi

EXTRA_ARGS=("$@")
DRY_RUN=0
SHOW_HELP=0
HAS_PORT_ARG=0
HAS_MODEL_ARG=0
HAS_CONFIG_ARG=0
HAS_HEADLESS_ARG=0
PORT="${SHERIFF_PORT:-/dev/ttyUSB0}"
MODEL_ARG=""

i=0
while [ $i -lt ${#EXTRA_ARGS[@]} ]; do
    arg="${EXTRA_ARGS[$i]}"
    case "$arg" in
        -h|--help)
            SHOW_HELP=1
            ;;
        --dry-run)
            DRY_RUN=1
            ;;
        --headless)
            HAS_HEADLESS_ARG=1
            ;;
        --port)
            HAS_PORT_ARG=1
            if [ $((i + 1)) -ge ${#EXTRA_ARGS[@]} ] || [ -z "${EXTRA_ARGS[$((i + 1))]}" ] || [[ "${EXTRA_ARGS[$((i + 1))]}" == -* ]]; then
                echo "[ERROR] Missing device path after --port." >&2
                exit 1
            fi
            PORT="${EXTRA_ARGS[$((i + 1))]}"
            i=$((i + 1))
            ;;
        --model)
            HAS_MODEL_ARG=1
            if [ $((i + 1)) -ge ${#EXTRA_ARGS[@]} ] || [ -z "${EXTRA_ARGS[$((i + 1))]}" ]; then
                echo "[ERROR] Missing model directory after --model." >&2
                exit 1
            fi
            MODEL_ARG="${EXTRA_ARGS[$((i + 1))]}"
            i=$((i + 1))
            ;;
        --config)
            HAS_CONFIG_ARG=1
            if [ $((i + 1)) -ge ${#EXTRA_ARGS[@]} ] || [ -z "${EXTRA_ARGS[$((i + 1))]}" ]; then
                echo "[ERROR] Missing config path after --config." >&2
                exit 1
            fi
            i=$((i + 1))
            ;;
    esac
    i=$((i + 1))
done

# 1. Raspberry Pi power / throttling check
if command -v vcgencmd >/dev/null 2>&1; then
    THROTTLED="$(vcgencmd get_throttled 2>&1 || true)"
    echo "[SHERIFF] Pi power check: ${THROTTLED}"
    if [ "${THROTTLED}" != "throttled=0x0" ]; then
        echo "[WARN] Raspberry Pi throttling/undervoltage detected (${THROTTLED})! Expected throttled=0x0 (XL4015 ~5.18 V)." >&2
    fi
else
    echo "[SHERIFF] Pi power check: vcgencmd not available (non-Pi host)"
fi

# 2. Serial port check (skipped in --dry-run or --help mode)
if [ "${DRY_RUN}" -eq 0 ] && [ "${SHOW_HELP}" -eq 0 ]; then
    if [ ! -e "${PORT}" ]; then
        echo "[ERROR] ESP32 serial port not found: ${PORT}" >&2
        echo "        Connect ESP32 USB, set SHERIFF_PORT=/dev/ttyUSBx, or pass --dry-run." >&2
        exit 1
    fi
    if [ ! -r "${PORT}" ] || [ ! -w "${PORT}" ]; then
        echo "[ERROR] Missing read/write permissions on ${PORT}." >&2
        echo "        Fix with: sudo usermod -aG dialout ${USER:-$(id -un)}  (then log out and back in)" >&2
        exit 1
    fi
    if command -v stty >/dev/null 2>&1; then
        if ! stty -F "${PORT}" 115200 cs8 -cstopb -parenb -crtscts raw -echo -ixon -ixoff -hupcl 2>/dev/null; then
            echo "[WARN] Could not apply 'stty -F ${PORT} 115200 raw -echo -hupcl' (Esp32Serial also configures termios on open)." >&2
        fi
        STTY_INFO="$(stty -F "${PORT}" 2>&1 | tr '\n' ' ' || true)"
        echo "[SHERIFF] Serial ${PORT}: ${STTY_INFO}"
    else
        echo "[WARN] stty not found; skipping serial flag check on ${PORT}." >&2
    fi
elif [ "${DRY_RUN}" -eq 1 ]; then
    echo "[SHERIFF] Dry-run mode: skipping serial port checks."
fi

# 3. Auto-locate kalman_tracker binary
BIN=""
for candidate in \
    "${SCRIPT_DIR}/build/kalman_tracker" \
    "${SCRIPT_DIR}/kalman_tracker" \
    "./build/kalman_tracker" \
    "./kalman_tracker"
do
    if [ -x "${candidate}" ]; then
        BIN="${candidate}"
        break
    fi
done

if [ -z "${BIN}" ]; then
    echo "[ERROR] kalman_tracker binary not found." >&2
    echo "        Build it first:" >&2
    echo "          cd \"${SCRIPT_DIR}\" && cmake -S . -B build && cmake --build build -j4" >&2
    exit 1
fi

# 4. Auto-locate NCNN model directory
MODEL_DIR=""
if [ "${HAS_MODEL_ARG}" -eq 1 ]; then
    MODEL_DIR="${MODEL_ARG}"
elif [ -n "${SHERIFF_MODEL:-}" ]; then
    if [ ! -f "${SHERIFF_MODEL}/model.ncnn.param" ] || [ ! -f "${SHERIFF_MODEL}/model.ncnn.bin" ]; then
        echo "[ERROR] SHERIFF_MODEL='${SHERIFF_MODEL}' is invalid (missing model.ncnn.param or model.ncnn.bin)." >&2
        exit 1
    fi
    MODEL_DIR="${SHERIFF_MODEL}"
else
    for candidate in \
        "./best_320_int8_ncnn_model" \
        "${SCRIPT_DIR}/best_320_int8_ncnn_model" \
        "${SCRIPT_DIR}/../control/cpp_model_training/best_320_int8_ncnn_model"
    do
        if [ -f "${candidate}/model.ncnn.param" ] && [ -f "${candidate}/model.ncnn.bin" ]; then
            MODEL_DIR="${candidate}"
            break
        fi
    done
fi

if [ "${SHOW_HELP}" -eq 0 ] && { [ -z "${MODEL_DIR}" ] || [ ! -f "${MODEL_DIR}/model.ncnn.param" ] || [ ! -f "${MODEL_DIR}/model.ncnn.bin" ]; }; then
    echo "[ERROR] Valid NCNN model directory not found (requires model.ncnn.param and model.ncnn.bin)." >&2
    echo "        Checked: SHERIFF_MODEL, ./best_320_int8_ncnn_model, ../control/cpp_model_training/best_320_int8_ncnn_model" >&2
    echo "        Set SHERIFF_MODEL=/path/to/best_320_int8_ncnn_model or pass --model <dir>." >&2
    exit 1
fi

# 5. Auto-locate control_tuning.cfg
CONFIG_PATH=""
if [ "${HAS_CONFIG_ARG}" -eq 0 ]; then
    if [ -n "${SHERIFF_CONFIG:-}" ]; then
        if [ ! -f "${SHERIFF_CONFIG}" ] || [ ! -r "${SHERIFF_CONFIG}" ]; then
            echo "[ERROR] SHERIFF_CONFIG='${SHERIFF_CONFIG}' is not a readable file." >&2
            exit 1
        fi
        CONFIG_PATH="${SHERIFF_CONFIG}"
    else
        for candidate in \
            "${SCRIPT_DIR}/../control/config/control_tuning.cfg" \
            "${SCRIPT_DIR}/config/control_tuning.cfg" \
            "./config/control_tuning.cfg"
        do
            if [ -f "${candidate}" ]; then
                CONFIG_PATH="${candidate}"
                break
            fi
        done
        if [ -z "${CONFIG_PATH}" ]; then
            echo "[WARN] control_tuning.cfg not found; kalman_tracker will fall back to safe compiled defaults." >&2
        fi
    fi
fi

CMD_ARGS=(--stage "${STAGE}")
if [ -n "${CONFIG_PATH}" ]; then
    CMD_ARGS+=(--config "${CONFIG_PATH}")
fi
if [ "${HAS_MODEL_ARG}" -eq 0 ] && [ -n "${MODEL_DIR}" ]; then
    CMD_ARGS+=(--model "${MODEL_DIR}")
fi
if [ "${DRY_RUN}" -eq 0 ] && [ "${SHOW_HELP}" -eq 0 ] && [ "${HAS_PORT_ARG}" -eq 0 ]; then
    CMD_ARGS+=(--port "${PORT}")
fi
if [ "${MONITOR}" -eq 0 ] && [ "${HAS_HEADLESS_ARG}" -eq 0 ]; then
    CMD_ARGS+=(--headless)
fi
if [ ${#EXTRA_ARGS[@]} -gt 0 ]; then
    CMD_ARGS+=("${EXTRA_ARGS[@]}")
fi

echo "[SHERIFF] Launching: ${BIN} ${CMD_ARGS[*]}"
exec "${BIN}" "${CMD_ARGS[@]}"
