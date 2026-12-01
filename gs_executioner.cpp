#include "SDR_handler.hpp"
#include "BPSK_engine.hpp"
#include "utils.hpp"
#include <iostream>
#include <iomanip>
#include <csignal>
#include <thread>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <vector>
#include <string>
#include <fstream>

// Defines — TEVEL2-1 (436.400 MHz, BPSK 9600 bps; 576 kSPS / 15 = 38.4 kSPS -> 4 sps)
#define RX_FREQ       436400000
#define SAMPLE_RATE   576000
#define DEMOD_FREQ    50000
#define DEMOD_BITRATE 9600
#define DECIMATION    15                         // 576 kSPS / 15 = 38.4 kSPS (60000 % 15 == 0)
#define BASEBAND_SR   (SAMPLE_RATE / DECIMATION) // 38.4 kSPS -> 4 sps para 9600 bps

static SDR_handler* g_receiver = nullptr;
static std::atomic<bool> g_app_running{true};

void signal_handler(int /*signum*/) {
    logging("A encerrar aplicacao...", "INFO");
    g_app_running.store(false);
    if (g_receiver) {
        g_receiver->stop();
    }
}

// Decima por DECIMATION usando média móvel (boxcar)
static std::vector<std::complex<float>> decimate_block(const std::vector<std::complex<float>>& in) {
    size_t out_len = in.size() / DECIMATION;
    std::vector<std::complex<float>> out;
    out.reserve(out_len);

    for (size_t i = 0; i < out_len; ++i) {
        std::complex<float> sum(0.0f, 0.0f);
        size_t base = i * DECIMATION;
        for (size_t k = 0; k < DECIMATION; ++k) {
            sum += in[base + k];
        }
        out.push_back(sum / static_cast<float>(DECIMATION));
    }
    return out;
}

// Remove DC offset e normaliza RMS (AGC em banda-base)
static float remove_dc_and_normalize(std::vector<std::complex<float>>& iq) {
    if (iq.empty()) return 0.0f;

    std::complex<float> mean(0.0f, 0.0f);
    for (const auto& s : iq) mean += s;
    mean /= static_cast<float>(iq.size());

    float power = 0.0f;
    for (auto& s : iq) {
        s -= mean;
        power += std::norm(s);
    }

    float rms = std::sqrt(power / static_cast<float>(iq.size()));
    if (rms > 1e-6f) {
        for (auto& s : iq) s /= rms;
    }
    return rms;
}

void bpsk_recv(SDR_handler& sdr, BPSK_engine& bpsk) {
    logging("[BPSK] Thread de recepcao ativa — TEVEL2-1 (436.4 MHz, 576 kSPS -> decima 15x -> 38.4 kSPS @ 4 sps, 9600 bps).", "INFO");

    // Abre o arquivo em modo binário
    std::ofstream output_file("bits_recebidos.bin", std::ios::binary | std::ios::app);
    if (!output_file.is_open()) {
        logging("[BPSK] Erro ao abrir arquivo para salvar bits!", "ERROR");
        return;
    }

    std::vector<std::complex<float>> accum_iq;
    const size_t TARGET_SAMPLES = 4000; // 1 bloco decimado (~104 ms = 1000 símbolos a 4 sps)

    while (g_app_running.load()) {
        if (sdr.is_samples_ready()) {
            std::vector<std::complex<float>> raw_iq = sdr.get_samples();

            if (!raw_iq.empty()) {
                auto dec = decimate_block(raw_iq);
                accum_iq.insert(accum_iq.end(), dec.begin(), dec.end());

                if (accum_iq.size() >= TARGET_SAMPLES) {
                    remove_dc_and_normalize(accum_iq);

                    std::vector<uint8_t> bits = bpsk.demodulate(accum_iq);
                    accum_iq.clear();

                    if (!bits.empty()) {
                        output_file.write(reinterpret_cast<const char*>(bits.data()), bits.size());
                        output_file.flush();
                    }
                }
            }
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    output_file.close();
    logging("[BPSK] Arquivo de bits fechado e salvo.", "INFO");
}

int main() {
    // 433.92 MHz, 2 MSPS no PlutoSDR (FIFO + rf_bandwidth 200 kHz + AGC slow_attack)
    SDR_handler sdr(RX_FREQ, SAMPLE_RATE);
    g_receiver = &sdr;

    // BPSK_engine operando na taxa decimada (20 kSPS / 5 kbps = 4 sps) com NRZ-S ativo
    BPSK_engine bpsk(DEMOD_FREQ, BASEBAND_SR, DEMOD_BITRATE, true);

    // Opcional: descomente para gravar apenas payloads apos um Access Code especifico
    // bpsk.set_access_code_sync(true, "11100001010110101110100010010011", 1);

    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    if (!sdr.configure()) {
        logging("Falha ao configurar o PlutoSDR.", "ERROR");
        return 1;
    }

    // Inicia as threads de captura (FIFO) e demodulacao
    std::thread sdr_thread(&SDR_handler::run, &sdr);
    std::thread recv_thread(bpsk_recv, std::ref(sdr), std::ref(bpsk));

    if (sdr_thread.joinable()) sdr_thread.join();
    if (recv_thread.joinable()) recv_thread.join();

    return 0;
}
