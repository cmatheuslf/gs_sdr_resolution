#!/usr/bin/env bash

# --- CONFIGURAÇÕES ---
ROTCTLD_BIN="/usr/bin/rotctld"
ROT_MODEL="204"
ROT_PORT_DEV="/dev/ttyUSB0"
ROT_BAUD="19200"
ROT_HOST="127.0.0.1"
ROT_PORT="4533"

BASE_DIR="/home/nascerrgs/GS"
PYTHON_BIN="$BASE_DIR/satTracker/gs_env/bin/python"
TRACKER_SCRIPT="$BASE_DIR/satTracker/sandbox.py"
SDR_BIN="$BASE_DIR/sdr_app"
LOG_FILE="$BASE_DIR/scripts/log/station_startup.log"
SDR_LOG="$BASE_DIR/scripts/log/sdr_app.log"

PID_ROTCTLD=""
PID_TRACKER=""
PID_SDR=""

init_log() {
    local log_dir
    log_dir=$(dirname "$LOG_FILE")
    [ ! -d "$log_dir" ] && mkdir -p "$log_dir"
    [ ! -f "$LOG_FILE" ] && touch "$LOG_FILE"
}

log_msg() {
    local level="$1"
    local message="$2"
    local timestamp
    timestamp=$(date '+%Y-%m-%d %H:%M:%S')
    local formatted="[$timestamp] [$level] $message"

    echo "$formatted" >> "$LOG_FILE"
}

cleanup() {
    log_msg "INFO" "Rotina de encerramento chamada."

    if [ -n "$PID_SDR" ] && kill -0 "$PID_SDR" 2>/dev/null; then
        kill -INT "$PID_SDR" 2>/dev/null
        log_msg "INFO" "sdr_app finalizado com SIGINT (PID $PID_SDR)."
    fi

    if [ -n "$PID_TRACKER" ] && kill -0 "$PID_TRACKER" 2>/dev/null; then
        kill -TERM "$PID_TRACKER" 2>/dev/null
        log_msg "INFO" "Tracker finalizado (PID $PID_TRACKER)."
    fi

    if [ -n "$PID_ROTCTLD" ] && kill -0 "$PID_ROTCTLD" 2>/dev/null; then
        kill -TERM "$PID_ROTCTLD" 2>/dev/null
        log_msg "INFO" "rotctld finalizado (PID $PID_ROTCTLD)."
    fi

    wait 2>/dev/null
    log_msg "INFO" "Processos encerrados."
}
trap cleanup SIGTERM SIGINT

# --- EXECUÇÃO DO FLUXO COMPLETO ---
cd "$BASE_DIR" || exit 1
init_log
log_msg "INFO" "=== Iniciando validações e inicialização da estação ==="

# 1. Checagens do ambiente e hardware
CAN_START_ROTCTLD=true
CAN_START_TRACKER=true
CAN_START_SDR=true

if [ -e "$ROT_PORT_DEV" ]; then
    log_msg "INFO" "Dispositivo serial $ROT_PORT_DEV encontrado com sucesso."
else
    log_msg "ERRO" "Dispositivo serial $ROT_PORT_DEV não foi encontrado! Cabo desconectado?"
    CAN_START_ROTCTLD=false
fi

if [ -f "$ROTCTLD_BIN" ]; then
    log_msg "INFO" "Binário rotctld encontrado em: $ROTCTLD_BIN."
else
    log_msg "ERRO" "Binário rotctld não encontrado em: $ROTCTLD_BIN."
    CAN_START_ROTCTLD=false
fi

if [ -f "$PYTHON_BIN" ]; then
    log_msg "INFO" "Interpretador Python venv encontrado em: $PYTHON_BIN."
else
    log_msg "ERRO" "Interpretador Python venv não encontrado em: $PYTHON_BIN."
    CAN_START_TRACKER=false
fi

if [ -f "$TRACKER_SCRIPT" ]; then
    log_msg "INFO" "Script do tracker encontrado em: $TRACKER_SCRIPT."
else
    log_msg "ERRO" "Script do tracker não encontrado em: $TRACKER_SCRIPT."
    CAN_START_TRACKER=false
fi

if [ -x "$SDR_BIN" ]; then
    log_msg "INFO" "Binário sdr_app encontrado em: $SDR_BIN."
else
    log_msg "ERRO" "Binário sdr_app não encontrado ou sem permissão em: $SDR_BIN."
    CAN_START_SDR=false
fi

# 2. Inicialização do rotctld
if [ "$CAN_START_ROTCTLD" = true ]; then
    log_msg "INFO" "Iniciando rotctld (Modelo: $ROT_MODEL, Porta: $ROT_PORT_DEV, Baud: $ROT_BAUD)..."
    "$ROTCTLD_BIN" -m "$ROT_MODEL" -r "$ROT_PORT_DEV" -s "$ROT_BAUD" -T "$ROT_HOST" -t "$ROT_PORT" &
    PID_ROTCTLD=$!

    ROT_READY=false
    for i in {1..10}; do
        if nc -z "$ROT_HOST" "$ROT_PORT" 2>/dev/null; then
            ROT_READY=true
            break
        fi
        sleep 1
    done

    if [ "$ROT_READY" = true ]; then
        log_msg "INFO" "rotctld respondendo na porta $ROT_PORT com sucesso (PID $PID_ROTCTLD)."
    else
        log_msg "ERRO" "Timeout: rotctld não respondeu na porta $ROT_PORT dentro de 10 segundos."
    fi
else
    log_msg "AVISO" "Inicialização do rotctld ignorada devido aos erros acima."
fi

# 3. Inicialização do Tracker Python
if [ "$CAN_START_TRACKER" = true ]; then
    log_msg "INFO" "Iniciando script do tracker..."
    "$PYTHON_BIN" "$TRACKER_SCRIPT" >> "$LOG_FILE" 2>&1 &
    PID_TRACKER=$!

    sleep 1
    if kill -0 "$PID_TRACKER" 2>/dev/null; then
        log_msg "INFO" "Tracker Python iniciado e ativo (PID $PID_TRACKER)."
    else
        log_msg "ERRO" "O Tracker Python falhou logo após a inicialização! Verifique station_startup.log."
        PID_TRACKER=""
    fi
else
    log_msg "AVISO" "Inicialização do Tracker Python ignorada devido aos erros acima."
fi

# 4. Inicialização do receptor SDR (sdr_app)
if [ "$CAN_START_SDR" = true ]; then
    log_msg "INFO" "Iniciando sdr_app..."
    "$SDR_BIN" >> "$SDR_LOG" 2>&1 &
    PID_SDR=$!

    sleep 2
    if kill -0 "$PID_SDR" 2>/dev/null; then
        log_msg "INFO" "sdr_app iniciado e ativo (PID $PID_SDR)."
    else
        log_msg "ERRO" "O sdr_app falhou logo após a inicialização! Verifique $SDR_LOG."
        PID_SDR=""
    fi
else
    log_msg "AVISO" "Inicialização do sdr_app ignorada devido aos erros acima."
fi

# 5. Monitoramento dos processos iniciados
log_msg "INFO" "=== Resumo da inicialização concluído ==="

PIDS=()
[ -n "$PID_ROTCTLD" ] && PIDS+=("$PID_ROTCTLD")
[ -n "$PID_TRACKER" ] && PIDS+=("$PID_TRACKER")
[ -n "$PID_SDR" ]     && PIDS+=("$PID_SDR")

if [ "${#PIDS[@]}" -gt 1 ]; then
    wait -n "${PIDS[@]}"
elif [ "${#PIDS[@]}" -eq 1 ]; then
    wait "${PIDS[0]}"
else
    log_msg "AVISO" "Nenhum processo em segundo plano foi iniciado com sucesso."
fi

cleanup
