#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace ae {

enum class ColourSpace { DavinciIntermediate, DavinciLinear, AP0, AP1, ACEScct, Rec2020, Rec709 };
enum class Average { Arithmetic, Geometric };
enum class Strategy { Uniform, Centre, Trimmed };
enum class Alpha { Opaque, Straight, Premultiplied };

inline constexpr double defaultExclusion = 0.05;
inline constexpr double maxExclusion = 0.45;

struct Settings {
    ColourSpace colour = ColourSpace::DavinciIntermediate;
    Average average = Average::Arithmetic;
    Strategy strategy = Strategy::Uniform;
    double centre = 0.5;
    // Exclusions are fractions of eligible mass and are clamped when metering.
    double shadows = defaultExclusion, highlights = defaultExclusion;
    double compensation = 0.0, strength = 1.0, maxAuto = 4.0;
};

struct Rect {
    int x1, y1, x2, y2;
    bool empty() const { return x1 >= x2 || y1 >= y2; }
    std::int64_t width() const { return std::int64_t{x2} - x1; }
    std::int64_t height() const { return std::int64_t{y2} - y1; }
};

using Pixel = std::array<float, 4>;
static_assert(sizeof(Pixel) == 16);

template<class Byte>
struct Raster {
    Byte* data;
    Rect bounds;
    std::ptrdiff_t stride;
    Byte* at(int x, int y) const {
        return data + (std::ptrdiff_t{y} - bounds.y1) * stride
                    + (std::ptrdiff_t{x} - bounds.x1) * sizeof(Pixel);
    }
};
using Source = Raster<const std::byte>;
using Destination = Raster<std::byte>;

struct Abort {
    bool (*poll)(void*) = nullptr;
    void* context = nullptr;
    bool requested() const { return poll && poll(context); }
};

std::array<double, 3> luminanceCoefficients(ColourSpace colour);
double decode(ColourSpace colour, double value);
double encode(ColourSpace colour, double value);

// Returns false on cancellation. A luminance of zero indicates an empty distribution.
bool meter(Source source, Alpha alpha, const Settings& settings, Abort abort, double& luminance);
double exposureEV(double luminance, const Settings& settings);

// Source and destination coordinates coincide. An empty source supplies transparent black.
bool apply(Source source, Destination output, Rect window, Alpha alpha, ColourSpace colour,
           double totalEV, Abort abort = {}, int fieldParity = -1);

} // namespace ae
