#ifndef OA_BINK_AUDIO_IDCT_H
#define OA_BINK_AUDIO_IDCT_H

#include <math.h>
#include <stdint.h>

enum { OA_BINK_MAX_COEFFICIENTS = 2048 };

static int oa_bink_idct_supported(uint32_t count)
{
    return count >= 2 && count <= OA_BINK_MAX_COEFFICIENTS && (count & (count - 1)) == 0;
}

/* Bink DCT audio uses a full-weight DC coefficient. A conjugate spectrum of
 * length 2N yields x[0] + sum(x[k] * cos(pi*k*(i+0.5)/N)) after the inverse FFT. */
static void oa_bink_audio_idct(float *output, const float *input, uint32_t count)
{
    static int twiddles_ready;
    static float stage_cos[13];
    static float stage_sin[13];
    if (!twiddles_ready) {
        const double pi = 3.14159265358979323846;
        for (uint32_t s = 0; s < 13; ++s) {
            const double angle = 2.0 * pi / (double)(1u << (s + 1));
            stage_cos[s] = (float)cos(angle);
            stage_sin[s] = (float)sin(angle);
        }
        twiddles_ready = 1;
    }
    const uint32_t size = 2 * count;
    float real[2 * OA_BINK_MAX_COEFFICIENTS];
    float imag[2 * OA_BINK_MAX_COEFFICIENTS];

    real[0] = 2.0f * input[0];
    imag[0] = 0.0f;
    real[count] = 0.0f;
    imag[count] = 0.0f;
    uint32_t log2_size = (uint32_t)__builtin_ctz(size);
    const float step_real = (log2_size < 13) ? stage_cos[log2_size] : (float)cos(3.14159265358979323846 / size);
    const float step_imag = (log2_size < 13) ? stage_sin[log2_size] : (float)sin(3.14159265358979323846 / size);
    float phase_real = step_real;
    float phase_imag = step_imag;
    for (uint32_t k = 1; k < count; ++k) {
        real[k] = real[size - k] = input[k] * phase_real;
        imag[k] = input[k] * phase_imag;
        imag[size - k] = -imag[k];
        const float next_real = phase_real * step_real - phase_imag * step_imag;
        phase_imag = phase_real * step_imag + phase_imag * step_real;
        phase_real = next_real;
    }

    for (uint32_t i = 1, j = 0; i < size; ++i) {
        uint32_t bit = size / 2;
        while (j & bit) {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if (i < j) {
            const float r = real[i], z = imag[i];
            real[i] = real[j];
            imag[i] = imag[j];
            real[j] = r;
            imag[j] = z;
        }
    }

    for (uint32_t stage = 0, length = 2; length <= size; ++stage, length *= 2) {
        const uint32_t half = length / 2;
        const float rotation_real = stage_cos[stage];
        const float rotation_imag = stage_sin[stage];
        float w_real = 1.0f, w_imag = 0.0f;
        for (uint32_t j = 0; j < half; ++j) {
            for (uint32_t i = j; i < size; i += length) {
                const uint32_t other = i + half;
                const float r = real[other] * w_real - imag[other] * w_imag;
                const float z = real[other] * w_imag + imag[other] * w_real;
                real[other] = real[i] - r;
                imag[other] = imag[i] - z;
                real[i] += r;
                imag[i] += z;
            }
            const float next_real = w_real * rotation_real - w_imag * rotation_imag;
            w_imag = w_real * rotation_imag + w_imag * rotation_real;
            w_real = next_real;
        }
    }
    for (uint32_t i = 0; i < count; ++i)
        output[i] = 0.5f * real[i];
}

#endif
