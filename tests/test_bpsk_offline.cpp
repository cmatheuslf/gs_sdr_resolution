#include "BPSK_engine.hpp"
#include "rrc_filter.hpp"

#include <cmath>
#include <complex>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#ifndef M_PI
#define M_PI 3.14159265358979323846f
#endif

// Codifica bits em NRZ-S (inverso do DifferentialDecoder::process_nrz_s):
// bit 0 -> inverte estado; bit 1 -> mantém estado
static std::vector<uint8_t> encode_nrz_s(const std::vector<uint8_t>& bits) {
    std::vector<uint8_t> encoded;
    encoded.reserve(bits.size());
    uint8_t state = 0;
    for (uint8_t b : bits) {
        if (b == 0) {
            state ^= 1;
        }
        encoded.push_back(state);
    }
    return encoded;
}

// Modula bits BPSK com upsampling por sps e filtro RRC transmissor
static std::vector<std::complex<float>> modulate_bpsk_rrc(
    const std::vector<uint8_t>& bits,
    int sps,
    float alpha = 0.35f,
    int num_taps = 45
) {
    std::vector<std::complex<float>> upsampled;
    upsampled.reserve(bits.size() * sps + num_taps);

    for (uint8_t b : bits) {
        float sym = (b == 1) ? 1.0f : -1.0f;
        upsampled.emplace_back(sym * static_cast<float>(sps), 0.0f);
        for (int i = 1; i < sps; ++i) {
            upsampled.emplace_back(0.0f, 0.0f);
        }
    }
    // Padding no final para esvaziar o atraso de grupo dos dois filtros RRC (TX + RX)
    for (int i = 0; i < num_taps * 2; ++i) {
        upsampled.emplace_back(0.0f, 0.0f);
    }

    auto tx_taps = DSP::rrc(num_taps, alpha, static_cast<float>(sps), 1.0f);
    return DSP::apply_fir(upsampled, tx_taps);
}

// Aplica canal: deslocamento de tempo (amostras), offset de fase, offset de frequência e ruído AWGN
static std::vector<std::complex<float>> apply_channel(
    const std::vector<std::complex<float>>& tx_iq,
    uint32_t sample_rate,
    float phase_deg,
    float freq_offset_hz,
    float noise_std,
    size_t sample_shift = 0,
    uint32_t seed = 42
) {
    std::mt19937 rng(seed);
    std::normal_distribution<float> gauss(0.0f, noise_std);

    float phase_rad = phase_deg * static_cast<float>(M_PI) / 180.0f;
    std::vector<std::complex<float>> rx_iq;
    rx_iq.reserve(tx_iq.size());

    for (size_t n = sample_shift; n < tx_iq.size(); ++n) {
        float angle = phase_rad + 2.0f * static_cast<float>(M_PI) * freq_offset_hz * static_cast<float>(n) / static_cast<float>(sample_rate);
        std::complex<float> rot(std::cos(angle), std::sin(angle));
        std::complex<float> noise = (noise_std > 0.0f) ? std::complex<float>(gauss(rng), gauss(rng)) : std::complex<float>(0.0f, 0.0f);
        rx_iq.push_back(tx_iq[n] * rot + noise);
    }
    return rx_iq;
}

static bool run_scenario(
    const std::string& name,
    const std::vector<std::complex<float>>& tx_iq,
    const std::string& access_code,
    const std::vector<uint8_t>& expected_payload,
    uint32_t sample_rate,
    uint32_t bit_rate,
    float phase_deg,
    float freq_offset_hz,
    float noise_std,
    size_t sample_shift = 0
) {
    auto rx_iq = apply_channel(tx_iq, sample_rate, phase_deg, freq_offset_hz, noise_std, sample_shift);

    BPSK_engine bpsk(0, sample_rate, bit_rate, true);
    bpsk.set_access_code_sync(true, access_code, 1);

    auto rx_payload = bpsk.demodulate(rx_iq);

    std::cout << "------------------------------------------------------------\n";
    std::cout << "Cenario: " << name << "\n";
    std::cout << "  Canal: fase=" << phase_deg << " deg, df=" << freq_offset_hz
              << " Hz, noise_std=" << noise_std << ", shift=" << sample_shift << " amostras\n";

    if (rx_payload.size() < expected_payload.size()) {
        std::cout << "  RESULTADO: FALHA (Access Code nao encontrado ou payload curto: "
                  << rx_payload.size() << "/" << expected_payload.size() << " bits)\n";
        return false;
    }

    size_t errors = 0;
    for (size_t i = 0; i < expected_payload.size(); ++i) {
        if (rx_payload[i] != expected_payload[i]) {
            errors++;
        }
    }

    double ber = (static_cast<double>(errors) / static_cast<double>(expected_payload.size())) * 100.0;
    std::cout << "  Bits comparados: " << expected_payload.size()
              << " | Erros: " << errors
              << " | BER: " << std::fixed << std::setprecision(2) << ber << "%\n";
    std::cout << "  RESULTADO: " << (errors == 0 ? "PASSOU (0 erros)" : "COM ERROS") << "\n";

    return errors == 0;
}

int main() {
    const uint32_t BIT_RATE = 5000;
    const int SPS = 4;
    const uint32_t SAMPLE_RATE = BIT_RATE * SPS; // 20 kSPS (4 sps)
    const std::string ACCESS_CODE = "1110000101011010";

    // 1. Monta o quadro: Preâmbulo (200 bits alternados) + Access Code + Payload (128 bits)
    std::vector<uint8_t> frame_bits;
    for (int i = 0; i < 200; ++i) {
        frame_bits.push_back(i % 2); // gera muitas transições para convergir Gardner e Costas
    }
    for (char c : ACCESS_CODE) {
        frame_bits.push_back(c == '1' ? 1 : 0);
    }

    std::vector<uint8_t> payload;
    payload.reserve(128);
    std::mt19937 payload_rng(12345);
    std::uniform_int_distribution<int> bit_dist(0, 1);
    for (int i = 0; i < 128; ++i) {
        uint8_t b = static_cast<uint8_t>(bit_dist(payload_rng));
        payload.push_back(b);
        frame_bits.push_back(b);
    }

    // 2. Codifica em NRZ-S e modula em BPSK com RRC
    auto nrzs_bits = encode_nrz_s(frame_bits);
    auto tx_iq = modulate_bpsk_rrc(nrzs_bits, SPS);

    std::cout << "=== Teste Offline do BPSK_engine (sr=" << SAMPLE_RATE
              << " Hz, br=" << BIT_RATE << " bps, sps=" << SPS << ") ===\n";

    bool ok1 = run_scenario("A) Canal ideal", tx_iq, ACCESS_CODE, payload, SAMPLE_RATE, BIT_RATE, 0.0f, 0.0f, 0.0f, 0);
    bool ok2 = run_scenario("B1) Offset de fase +45 graus", tx_iq, ACCESS_CODE, payload, SAMPLE_RATE, BIT_RATE, 45.0f, 0.0f, 0.0f, 1);
    bool ok3 = run_scenario("B2) Inversao de fase 180 graus (NRZ-S)", tx_iq, ACCESS_CODE, payload, SAMPLE_RATE, BIT_RATE, 180.0f, 0.0f, 0.0f, 2);
    bool ok4 = run_scenario("C) Offset freq (5 Hz) + fase (30 deg) + AWGN", tx_iq, ACCESS_CODE, payload, SAMPLE_RATE, BIT_RATE, 30.0f, 5.0f, 0.25f, 1);

    std::cout << "------------------------------------------------------------\n";
    std::cout << "Resumo: " << (ok1 && ok2 && ok3 && ok4 ? "TODOS OS CENARIOS PASSARAM!" : "ALGUNS CENARIOS FALHARAM.") << "\n";

    return (ok1 && ok2 && ok3 && ok4) ? 0 : 1;
}
