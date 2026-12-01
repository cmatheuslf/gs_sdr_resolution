#!/usr/bin/env bash
set -e

# 1. Atualização e instalação de dependências do sistema (Raspberry Pi 4)
BASE_DIR="/home/nascerrgs/GS"
sudo apt update -y
sudo apt install -y \
    libhamlib-utils \
    libhamlib-dev \
    netcat-openbsd \
    build-essential \
    libiio-dev \
    python3-venv

sudo usermod -aG dialout "$USER"

# 2. Compilação nativa na Raspberry Pi 4 (limpa .o de x86_64 e compila para ARM)
make -C "$BASE_DIR" re
make -C "$BASE_DIR" test_offline test_loopback

# 3. Criação do ambiente virtual Python e instalação do Skyfield
python3 -m venv "$BASE_DIR/satTracker/gs_env"
source "$BASE_DIR/satTracker/gs_env/bin/activate"
pip install --upgrade pip
pip install -r "$BASE_DIR/satTracker/requirements.txt"
deactivate

# 4. Permissões de execução para os scripts
chmod +x "$BASE_DIR/scripts/start_gs.sh" 2>/dev/null || true
chmod +x "$BASE_DIR/scripts/watchdog.sh" 2>/dev/null || true

# 5. Instalação, recarregamento e inicialização do serviço no systemd
sudo cp "$BASE_DIR/scripts/services/tracker.service" /etc/systemd/system/tracker.service
sudo systemctl daemon-reload
sudo systemctl enable tracker.service
sudo systemctl start tracker.service

# 6. Adição do watchdog ao crontab (roda a cada minuto sem duplicar entradas)
CRON_CMD="* * * * * $BASE_DIR/scripts/watchdog.sh"
(crontab -l 2>/dev/null | grep -Fv "$CRON_CMD" ; echo "$CRON_CMD") | crontab -
