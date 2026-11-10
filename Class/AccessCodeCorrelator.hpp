#pragma once
#include <vector>
#include <string>
#include <cstdint>
#include <bit> // C++20 para std::popcount (ou use __builtin_popcountll no GCC/Clang)

class AccessCodeCorrelator {
private:
    uint64_t access_code_mask{0};
    uint64_t access_code_value{0};
    size_t code_len{0};
    int threshold{0};

public:
    /**
     * @param code_str Sequência de bits como string, ex: "1110001010" ou no estilo GNU Radio
     * @param max_errors Número máximo de bits incorretos tolerados (threshold)
     */
    AccessCodeCorrelator(const std::string& code_str = "11100001010110101110100010010011", int max_errors = 0)
        : threshold(max_errors) {
        set_access_code(code_str, max_errors);
    }

    void set_access_code(const std::string& code_str, int max_errors = 0) {
        code_len = code_str.size();
        threshold = max_errors;
        access_code_mask = (code_len == 64) ? ~0ULL : ((1ULL << code_len) - 1ULL);
        access_code_value = 0;

        for (char c : code_str) {
            access_code_value = (access_code_value << 1) | (c == '1' ? 1ULL : 0ULL);
        }
    }

    /**
     * @brief Procura o access code e retorna apenas os bits a partir do primeiro match.
     * @param in_bits Vetor de bits desmodulados
     * @return Vetor contendo apenas o payload a partir do fim do access code
     */
    std::vector<uint8_t> find_payload(const std::vector<uint8_t>& in_bits) {
        if (in_bits.size() < code_len) return {};

        uint64_t reg = 0;

        for (size_t i = 0; i < in_bits.size(); ++i) {
            reg = ((reg << 1) | (in_bits[i] & 1)) & access_code_mask;

            // Só avalia após ter lido pelo menos 'code_len' bits
            if (i >= code_len - 1) {
                uint64_t diff = (reg ^ access_code_value) & access_code_mask;
                int errors = __builtin_popcountll(diff); // Conta quantos bits diferem

                if (errors <= threshold) {
                    // Match encontrado: retorna todos os bits após o término do código de acesso
                    return std::vector<uint8_t>(in_bits.begin() + i + 1, in_bits.end());
                }
            }
        }

        return {}; // Nenhum access code válido encontrado
    }
};