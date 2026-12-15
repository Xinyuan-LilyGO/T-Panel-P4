#pragma once

#include <cstdint>
#include <numeric>

namespace music_pcm
{
    struct Stereo
    {
        std::int16_t left, right;
    };
    static_assert(sizeof(Stereo) == 4);

    // Carry the fractional position and previous frame across decoder callbacks.
    template<unsigned InputHz, unsigned OutputHz>
    struct LinearResampler
    {
        static_assert(InputHz > 0 && OutputHz >= InputHz, "Linear interpolation supports upsampling only");
        static constexpr unsigned divisor = std::gcd(InputHz, OutputHz);
        static constexpr unsigned step = InputHz / divisor;
        static constexpr unsigned scale = OutputHz / divisor;
        static constexpr unsigned max_output_frames = 1U + (scale - 1U) / step;
        static_assert(scale <= 65536U, "PCM16 interpolation must fit in int32_t");

        Stereo previous{};
        unsigned phase{};
        bool started{};

        constexpr unsigned push(Stereo input, Stereo *output)
        {
            if constexpr (InputHz == OutputHz)
            {
                output[0] = input;
                return 1;
            }
            if (!started)
            {
                previous = input;
                started = true;
            }
            unsigned count = 0;
            while (phase < scale)
            {
                const auto mix = [fraction = static_cast<int>(phase)](int a, int b)
                {
                    constexpr int denominator = static_cast<int>(scale);
                    return static_cast<std::int16_t>((a * (denominator - fraction) + b * fraction) / denominator);
                };
                output[count++] = {mix(previous.left, input.left), mix(previous.right, input.right)};
                phase += step;
            }
            phase -= scale;
            previous = input;
            return count;
        }
    };

    using Upsample44100 = LinearResampler<44100, 48000>;
}
