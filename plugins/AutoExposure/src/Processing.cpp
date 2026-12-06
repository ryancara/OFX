#include "Processing.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace ae {

namespace {

double decodeDI(double v) {
    return v <= 0.02740668 ? v / 10.44426855
        : std::exp2(v / 0.07329248 - 7.0) - 0.0075;
}

double encodeDI(double v) {
    return v <= 0.00262409 ? v * 10.44426855
        : (std::log2(v + 0.0075) + 7.0) * 0.07329248;
}

double decodeCct(double v) {
    return v <= 0.155251141552511 ? (v - 0.0729055341958355) / 10.5402377416545
        : std::exp2(v * 17.52 - 9.72);
}

double encodeCct(double v) {
    return v <= 0.0078125 ? v * 10.5402377416545 + 0.0729055341958355
        : (std::log2(v) + 9.72) / 17.52;
}

struct Cell {
    int position;
    int length;
};

struct Zone {
    double luminance;
    double mass;
};

// Integer mixing gives each two-dimensional stratum a reproducible sample.
// Varying the phase in both axes reduces aliasing on regular repeating textures.
std::uint32_t mix(std::uint32_t value) {
    value ^= value >> 16;
    value *= 0x7feb352dU;
    value ^= value >> 15;
    value *= 0x846ca68bU;
    return value ^ (value >> 16);
}

int edge(int index, int count, int size) {
    return static_cast<int>(std::int64_t{index} * size / count);
}

Cell sampleCell(int index, int count, int size, std::uint32_t phase) {
    const int start = edge(index, count, size);
    const int length = edge(index + 1, count, size) - start;
    return {start + static_cast<int>((std::uint64_t{phase} * length) >> 32), length};
}

double centreCoordinate(int start, int limit, int count, int size) {
    return (static_cast<double>(edge(start, count, size)) + edge(limit, count, size)) / size - 1.0;
}

double exclusion(double value) {
    return std::isfinite(value) ? std::clamp(value, 0.0, maxExclusion) : defaultExclusion;
}

double averageZones(std::vector<Zone>& zones, const Settings& settings) {
    double mass = 0;
    for (const auto& zone : zones) {
        mass += zone.mass;
    }
    if (mass == 0) {
        return 0;
    }

    const double shadows = settings.strategy == Strategy::Trimmed ? exclusion(settings.shadows) : 0;
    const double highlights = settings.strategy == Strategy::Trimmed ? exclusion(settings.highlights) : 0;
    const bool trim = shadows > 0 || highlights > 0;
    const double first = mass * shadows, last = mass * (1.0 - highlights);
    if (trim) {
        std::sort(zones.begin(), zones.end(), [](const Zone& a, const Zone& b) {
            return a.luminance < b.luminance;
        });
    }

    double sum = 0, retained = 0, position = 0;
    for (const auto& zone : zones) {
        double weight = zone.mass;
        if (trim) {
            const double end = position + zone.mass;
            weight = std::max(0.0, std::min(end, last) - std::max(position, first));
            position = end;
        }
        sum += weight * (settings.average == Average::Geometric ? std::log2(zone.luminance)
                                                               : zone.luminance);
        retained += weight;
    }
    const double mean = sum / retained;
    return settings.average == Average::Geometric ? std::exp2(mean) : mean;
}

bool finiteRGB(const Pixel& p) {
    return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
}

template<double (*Decode)(double), double (*Encode)(double), bool Premultiplied>
void applyPixels(const std::byte* from, std::byte* to, int count, double gain) {
    for (int x = 0; x < count; ++x, from += sizeof(Pixel), to += sizeof(Pixel)) {
        Pixel input;
        std::memcpy(&input, from, sizeof(input));
        double alpha = 1;
        if constexpr (Premultiplied && Decode != nullptr) {
            alpha = input[3];
        }
        if (alpha > 0 && std::isfinite(alpha) && finiteRGB(input)) {
            double rgb[3];
            for (int i = 0; i < 3; ++i) {
                if constexpr (Decode != nullptr) {
                    rgb[i] = Encode(Decode(input[i] / alpha) * gain) * alpha;
                } else {
                    rgb[i] = input[i] * gain;
                }
            }
            constexpr double max = std::numeric_limits<float>::max();
            if (std::abs(rgb[0]) <= max && std::abs(rgb[1]) <= max && std::abs(rgb[2]) <= max) {
                for (int i = 0; i < 3; ++i) {
                    input[i] = static_cast<float>(rgb[i]);
                }
            }
        }
        // Write RGB and copy alpha directly, including any NaN payload.
        std::memcpy(to, &input, 3 * sizeof(float));
        if (to != from) {
            std::memcpy(to + 3 * sizeof(float), from + 3 * sizeof(float), sizeof(float));
        }
    }
}

} // namespace

std::array<double, 3> luminanceCoefficients(ColourSpace colour) {
    switch (colour) {
    case ColourSpace::DavinciIntermediate:
    case ColourSpace::DavinciLinear: return {0.27411851, 0.87363190, -0.14775041};
    case ColourSpace::AP0: return {0.3439664498, 0.7281660966, -0.0721325464};
    case ColourSpace::AP1:
    case ColourSpace::ACEScct: return {0.2722287168, 0.6740817658, 0.0536895174};
    case ColourSpace::Rec2020: return {0.2627002120, 0.6779980715, 0.0593017165};
    case ColourSpace::Rec709: return {0.2126390059, 0.7151686788, 0.0721923153};
    }
    return {};
}

double decode(ColourSpace colour, double value) {
    switch (colour) {
    case ColourSpace::DavinciIntermediate: return decodeDI(value);
    case ColourSpace::ACEScct: return decodeCct(value);
    default: return value;
    }
}

double encode(ColourSpace colour, double value) {
    switch (colour) {
    case ColourSpace::DavinciIntermediate: return encodeDI(value);
    case ColourSpace::ACEScct: return encodeCct(value);
    default: return value;
    }
}

bool meter(Source source, Alpha alpha, const Settings& settings, Abort abort, double& luminance) {
    luminance = 0;
    if (abort.requested()) {
        return false;
    }
    if (source.bounds.empty() || settings.strength == 0 || settings.maxAuto == 0) {
        return true;
    }
    const int width = static_cast<int>(source.bounds.width());
    const int height = static_cast<int>(source.bounds.height());
    const int nx = std::min(width, 256), ny = std::min(height, 256);
    const auto coeff = luminanceCoefficients(settings.colour);
    std::vector<Zone> zones;
    zones.reserve(((nx + 3) / 4) * ((ny + 3) / 4));
    const double centre = settings.strategy == Strategy::Centre ? settings.centre : 0;
    for (int zy = 0; zy < ny; zy += 4) {
        if (abort.requested()) {
            return false;
        }
        const int yEnd = std::min(zy + 4, ny);
        const double v = centreCoordinate(zy, yEnd, ny, height);
        for (int zx = 0; zx < nx; zx += 4) {
            const int xEnd = std::min(zx + 4, nx);
            double sum = 0, mass = 0;
            for (int iy = zy; iy < yEnd; ++iy) {
                for (int ix = zx; ix < xEnd; ++ix) {
                    const std::uint32_t index = static_cast<std::uint32_t>(iy * 256 + ix);
                    const auto x = sampleCell(ix, nx, width, mix(index));
                    const auto y = sampleCell(iy, ny, height, mix(index + 65536U));
                    Pixel pixel;
                    std::memcpy(&pixel, source.at(source.bounds.x1 + x.position,
                                                  source.bounds.y1 + y.position), sizeof(pixel));
                    const double coverage = alpha == Alpha::Opaque ? 1.0 : pixel[3];
                    if (coverage <= 0 || !std::isfinite(coverage) || !finiteRGB(pixel)) {
                        continue;
                    }
                    const double divisor = alpha == Alpha::Premultiplied ? coverage : 1.0;
                    const double r = decode(settings.colour, pixel[0] / divisor);
                    const double g = decode(settings.colour, pixel[1] / divisor);
                    const double b = decode(settings.colour, pixel[2] / divisor);
                    const double yValue = coeff[0] * r + coeff[1] * g + coeff[2] * b;
                    const double weight = static_cast<double>(x.length) * y.length * std::min(coverage, 1.0);
                    if (std::isfinite(yValue) &&
                        std::abs(yValue) <= std::numeric_limits<double>::max() /
                                            (2.0 * width * height)) {
                        sum += yValue * weight;
                        mass += weight;
                    }
                }
            }
            const double mean = mass > 0 ? sum / mass : 0;
            if (std::isfinite(mean) && mean > 0) {
                if (centre > 0) {
                    const double u = centreCoordinate(zx, xEnd, nx, width);
                    mass *= std::exp(-4.0 * centre * (u * u + v * v));
                }
                zones.push_back({mean, mass});
            }
        }
    }
    if (abort.requested()) {
        return false;
    }
    luminance = averageZones(zones, settings);
    return true;
}

double exposureEV(double luminance, const Settings& settings) {
    const double automatic = luminance > 0
        ? std::clamp(std::log2(0.18) - std::log2(luminance), -settings.maxAuto, settings.maxAuto)
        : 0.0;
    return settings.strength * automatic + settings.compensation;
}

bool apply(Source source, Destination output, Rect window, Alpha alpha, ColourSpace colour,
           double totalEV, Abort abort, int fieldParity) {
    if (window.empty()) {
        return !abort.requested();
    }
    auto transform = applyPixels<nullptr, nullptr, false>;
    if (colour == ColourSpace::DavinciIntermediate) {
        transform = alpha == Alpha::Premultiplied ? applyPixels<decodeDI, encodeDI, true>
                                                  : applyPixels<decodeDI, encodeDI, false>;
    } else if (colour == ColourSpace::ACEScct) {
        transform = alpha == Alpha::Premultiplied ? applyPixels<decodeCct, encodeCct, true>
                                                  : applyPixels<decodeCct, encodeCct, false>;
    }
    const double gain = std::exp2(totalEV);
    for (int y = window.y1; y < window.y2; ++y) {
        if (fieldParity >= 0 && (y & 1) != fieldParity) {
            continue;
        }
        const bool hasRow = !source.bounds.empty() && y >= source.bounds.y1 && y < source.bounds.y2;
        for (int x = window.x1; x < window.x2;) {
            if (abort.requested()) {
                return false;
            }
            int end = static_cast<int>(std::min(std::int64_t{x} + 4096, std::int64_t{window.x2}));
            auto* to = output.at(x, y);
            if (!hasRow || x >= source.bounds.x2) {
                std::memset(to, 0, (end - x) * sizeof(Pixel));
            } else if (x < source.bounds.x1) {
                end = std::min(end, source.bounds.x1);
                std::memset(to, 0, (end - x) * sizeof(Pixel));
            } else {
                end = std::min(end, source.bounds.x2);
                const auto* from = source.at(x, y);
                if (totalEV == 0) {
                    std::memmove(to, from, (end - x) * sizeof(Pixel));
                } else {
                    transform(from, to, end - x, gain);
                }
            }
            x = end;
        }
    }
    return true;
}

} // namespace ae
