#include "SDR_handler.hpp"
#include "BPSK_engine.hpp"
#include "rrc_filter.hpp"
#include "utils.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <csignal>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <random>
#include <string>
#include <thread>
#include <vector>

// Mesmos parâmetros de RF do gs_executioner.cpp (otimizado para Raspberry Pi 4)
#define RF_FREQ       433920000
#define SAMPLE_RATE   600000                     // 600 kSPS (70% menos trafego USB/CPU que 2 MSPS)
#define BIT_RATE      5000
#define DECIMATION    30                         // 600 kSPS / 30 = 20 kSPS
#define BASEBAND_SR   (SAMPLE_RATE / DECIMATION) // 20 kSPS -> 4 sps para 5 kbps
#define SPS           (BASEBAND_SR / BIT_RATE)   // 4 amostras por símbolo

static SDR_handler* g_sdr = nullptr;
static std::atomic<bool> g_running{true};

static void signal_handler(int /*signum*/) {
    std::cout << "\nEncerrando teste de loopback...\n";
    g_running.store(false);
    if (g_sdr) {
        g_sdr->stop();
    }
}

static std::vector<uint8_t> encode_nrz_s(const std::vector<uint8_t>& bits) {
    std::vector<uint8_t> encoded;
    encoded.reserve(bits.size());
    uint8_t state = 0;
    for (uint8_t b : bits) {
        if (b == 0) state ^= 1;
        encoded.push_back(state);
    }
    return encoded;
}

// Modula em 20 kSPS (4 sps) com RRC circular (adequado para buffer cíclico do PlutoSDR)
// e interpola 100x para 2 MSPS
static std::vector<std::complex<float>> build_cyclic_tx_signal(const std::vector<uint8_t>& bits) {
    const int num_taps = 45;
    const float alpha = 0.35f;
    auto taps = DSP::rrc(num_taps, alpha, static_cast<float>(SPS), 1.0f);

    const size_t N = bits.size() * SPS;
    std::vector<std::complex<float>> upsampled(N, {0.0f, 0.0f});
    for (size_t i = 0; i < bits.size(); ++i) {
        float sym = (bits[i] == 1) ? 1.0f : -1.0f;
        upsampled[i * SPS] = {sym * static_cast<float>(SPS), 0.0f};
    }

    // Convolução circular para não haver descontinuidade na emenda do buffer cíclico
    std::vector<std::complex<float>> baseband(N, {0.0f, 0.0f});
    int half = num_taps / 2;
    float max_abs = 1e-6f;
    for (size_t n = 0; n < N; ++n) {
        std::complex<float> acc(0.0f, 0.0f);
        for (int k = 0; k < num_taps; ++k) {
            size_t idx = (n + N - static_cast<size_t>((k - half + static_cast<int>(N)) % static_cast<int>(N))) % N;
            acc += upsampled[idx] * taps[k];
        }
        baseband[n] = acc;
        max_abs = std::max(max_abs, std::abs(acc));
    }

    // Normaliza amplitude para 0.8 (evita ceifamento no DAC) e interpola linearmente 100x -> 2 MSPS
    std::vector<std::complex<float>> tx_iq;
    tx_iq.reserve(N * DECIMATION);
    for (size_t n = 0; n < N; ++n) {
        std::complex<float> a = baseband[n] * (0.8f / max_abs);
        std::complex<float> b = baseband[(n + 1) % N] * (0.8f / max_abs);
        for (int m = 0; m < DECIMATION; ++m) {
            float t = static_cast<float>(m) / static_cast<float>(DECIMATION);
            tx_iq.push_back(a + t * (b - a));
        }
    }
    return tx_iq;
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

// Remove DC offset e normaliza RMS (AGC simples)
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

int main() {
    const std::string ACCESS_CODE = "11100001010110101110100010010011"; // 32 bits (evita falsos syncs)

    // Monta quadro de 256 bits: 160 preâmbulo + 32 access code + 64 payload
    std::vector<uint8_t> frame_bits;
    for (int i = 0; i < 160; ++i) frame_bits.push_back(i % 2);
    for (char c : ACCESS_CODE) frame_bits.push_back(c == '1' ? 1 : 0);

    std::vector<uint8_t> payload;
    payload.reserve(64);
    std::mt19937 rng(12345);
    std::uniform_int_distribution<int> bit_dist(0, 1);
    for (int i = 0; i < 64; ++i) {
        uint8_t b = static_cast<uint8_t>(bit_dist(rng));
        payload.push_back(b);
        frame_bits.push_back(b);
    }

    auto tx_bits_nrzs = encode_nrz_s(frame_bits);
    auto tx_iq = build_cyclic_tx_signal(tx_bits_nrzs);

    std::cout << "=== Teste 3: Loopback PlutoSDR (433.92 MHz, 600 kSPS, 5 kbps) ===\n";
    std::cout << "Quadro TX: " << frame_bits.size() << " bits (" << tx_iq.size()
              << " amostras IQ em modo ciclico)\n";
    std::cout << "ATENCAO: Conecte TX->RX com atenuador (20-30 dB) ou duas antenas proximas.\n";
    std::cout << "Pressione Ctrl+C para encerrar.\n\n";

    SDR_handler sdr(RF_FREQ, SAMPLE_RATE, RF_FREQ);
    g_sdr = &sdr;
    std::signal(SIGINT, signal_handler);
 
    if (!sdr.configure()) {
        std::cerr << "ERRO: Falha ao configurar o PlutoSDR. Verifique a conexao USB/rede.\n";
        return 1;
    }

    if (!sdr.transmit(tx_iq, true)) {
        std::cerr << "ERRO: Falha ao iniciar transmissao ciclica no PlutoSDR.\n";
        return 1;
    }

    // Inicia recepção contínua
    std::thread sdr_thread(&SDR_handler::run, &sdr);

    BPSK_engine bpsk(0, BASEBAND_SR, BIT_RATE, true);
    bpsk.set_access_code_sync(true, ACCESS_CODE, 1);

    std::vector<std::complex<float>> accum_iq;
    const size_t TARGET_SAMPLES = 4000; // 2 blocos decimados (~200 ms = 1000 símbolos)

    uint64_t blocos_analisados = 0;
    uint64_t quadros_ok = 0;
    uint64_t quadros_perfeitos = 0;
    uint64_t bits_totais = 0;
    uint64_t bits_errados = 0;

    while (g_running.load()) {
        if (sdr.is_samples_ready()) {
            auto raw_iq = sdr.get_samples();
            if (!raw_iq.empty()) {
                auto dec = decimate_block(raw_iq);
                accum_iq.insert(accum_iq.end(), dec.begin(), dec.end());

                if (accum_iq.size() >= TARGET_SAMPLES) {
                    blocos_analisados++;
                    float rms = remove_dc_and_normalize(accum_iq);

                    auto rx_payload = bpsk.demodulate(accum_iq);
                    accum_iq.clear();

                    if (rx_payload.size() >= payload.size()) {
                        quadros_ok++;
                        size_t erros = 0;
                        for (size_t i = 0; i < payload.size(); ++i) {
                            bits_totais++;
                            if (rx_payload[i] != payload[i]) {
                                erros++;
                                bits_errados++;
                            }
                        }
                        if (erros == 0) quadros_perfeitos++;

                        double ber = (static_cast<double>(bits_errados) / static_cast<double>(bits_totais)) * 100.0;
                        std::cout << "[Bloco #" << blocos_analisados << "] RMS=" << std::fixed << std::setprecision(4) << rms
                                  << " | SYNC OK! Erros no quadro: " << erros << "/" << payload.size()
                                  << " | Quadros perfeitos: " << quadros_perfeitos << "/" << quadros_ok
                                  << " | BER acumulada: " << std::setprecision(2) << ber << "%\n";
                    } else {
                        std::cout << "[Bloco #" << blocos_analisados << "] RMS=" << std::fixed << std::setprecision(4) << rms
                                  << " | Sem sync (Access Code nao encontrado)\n";
                    }
                }
            }
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    if (sdr_thread.joinable()) sdr_thread.join();

    std::cout << "\n=== Resumo Final do Loopback ===\n";
    std::cout << "Blocos analisados : " << blocos_analisados << "\n";
    std::cout << "Quadros com sync  : " << quadros_ok << "\n";
    std::cout << "Quadros perfeitos : " << quadros_perfeitos << "\n";
    if (bits_totais > 0) {
        double ber = (static_cast<double>(bits_errados) / static_cast<double>(bits_totais)) * 100.0;
        std::cout << "BER final         : " << std::fixed << std::setprecision(3) << ber
                  << "% (" << bits_errados << "/" << bits_totais << " bits)\n";
    }
    return 0;
}
