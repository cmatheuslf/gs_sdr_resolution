#pragma once

#include <vector>
#include <complex>
#include <cstdint>
#include <string>

// Forward declarations: o cabeçalho sabe apenas que as classes existem
class CostasLoop;
class GardnerClockRecovery;
class DifferentialDecoder;
class AccessCodeCorrelator;

class BPSK_engine {
private:
    uint32_t freq;
    uint32_t sampleRate;
    uint32_t bitRate;

    bool enable_diff_decoding{true};
    bool enable_access_code{false};

    std::vector<float> rrc_taps;
    CostasLoop* costas;
    GardnerClockRecovery* timing_rec;
    DifferentialDecoder* diff_dec;
    AccessCodeCorrelator* correlator;

public:
    BPSK_engine(uint32_t f, uint32_t sr, uint32_t br, bool use_diff_dec = true);
    ~BPSK_engine();

    void set_differential_decoding(bool enable);
    void set_access_code_sync(bool enable, const std::string& code = "1110000101011010", int threshold = 1);

    std::vector<uint8_t> demodulate(const std::vector<std::complex<float>>& rx_iq);
};