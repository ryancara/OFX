#include "Processing.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <vector>

int main() {
    using Clock = std::chrono::steady_clock;
    using Milliseconds = std::chrono::duration<double, std::milli>;
    std::puts("Dimensions          Input   Analysis ms  Output ms  (median of 3)");
    for (const auto size : {std::array<int, 2>{3840, 2160}, {6000, 4000}, {8256, 5504}, {10000, 6000}}) {
        const auto count = std::size_t(size[0]) * size[1];
        const ae::Rect bounds{0, 0, size[0], size[1]};
        const auto stride = std::ptrdiff_t(size[0]) * sizeof(ae::Pixel);
        std::vector<ae::Pixel> source(count), output(count);
        for (auto colour : {ae::ColourSpace::Rec709, ae::ColourSpace::DavinciIntermediate}) {
            std::array<ae::Pixel, 256> pattern;
            for (std::size_t i = 0; i < pattern.size(); ++i) {
                const double v = 0.001 + 0.001 * i;
                pattern[i] = {static_cast<float>(ae::encode(colour, v * 1.3)),
                              static_cast<float>(ae::encode(colour, v)),
                              static_cast<float>(ae::encode(colour, v * 0.7)), 1};
            }
            for (std::size_t i = 0; i < count; ++i) {
                source[i] = pattern[i % pattern.size()];
            }
            const ae::Source input{reinterpret_cast<const std::byte*>(source.data()), bounds,
                                   static_cast<std::ptrdiff_t>(stride)};
            const ae::Destination destination{reinterpret_cast<std::byte*>(output.data()), bounds,
                                              static_cast<std::ptrdiff_t>(stride)};
            ae::Settings settings;
            settings.colour = colour;
            double analysis[3], application[3], ev = 0;
            for (int i = 0; i < 4; ++i) {
                double y = 0;
                const auto start = Clock::now();
                ae::meter(input, ae::Alpha::Opaque, settings, {}, y);
                ev = ae::exposureEV(y, settings);
                const auto metered = Clock::now();
                ae::apply(input, destination, bounds, ae::Alpha::Opaque, colour, ev);
                const auto applied = Clock::now();
                if (i > 0) {
                    analysis[i - 1] = Milliseconds(metered - start).count();
                    application[i - 1] = Milliseconds(applied - metered).count();
                }
            }
            std::sort(analysis, analysis + 3);
            std::sort(application, application + 3);
            std::printf("%5d x %-5d  %8s %10.3f %10.3f  (EV %+.2f, output probe %.3f)\n",
                        size[0], size[1], colour == ae::ColourSpace::Rec709 ? "linear" : "DI",
                        analysis[1], application[1], ev, output[count / 2][0]);
            std::fflush(stdout);
        }
    }
}
