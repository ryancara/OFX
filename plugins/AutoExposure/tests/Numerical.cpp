#include "Check.h"
#include "Processing.h"

#include <algorithm>
#include <cstring>
#include <iomanip>
#include <limits>
#include <numeric>
#include <vector>

namespace {

using namespace ae;

struct Frame {
    int w, h;
    std::vector<Pixel> pixels;
    Frame(int width, int height) : w(width), h(height), pixels(std::size_t(w) * h) {}
    Pixel& at(int x, int y) { return pixels[y * w + x]; }
    const Pixel& at(int x, int y) const { return pixels[y * w + x]; }
    Rect bounds() const { return {0, 0, w, h}; }
    Source source() const {
        return {reinterpret_cast<const std::byte*>(pixels.data()), bounds(), w * 16};
    }
    Destination dest() { return {reinterpret_cast<std::byte*>(pixels.data()), bounds(), w * 16}; }
};

Pixel grey(float y, float alpha = 1) { return {y, y, y, alpha}; }

double measure(const Frame& frame, Settings s, Alpha alpha = Alpha::Opaque) {
    double y = -1;
    CHECK(meter(frame.source(), alpha, s, {}, y));
    return y;
}

void colourTests() {
    const std::array<std::array<double, 3>, 7> yRows{{
        {0.27411851, 0.87363190, -0.14775041},
        {0.27411851, 0.87363190, -0.14775041},
        {0.3439664498, 0.7281660966, -0.0721325464},
        {0.2722287168, 0.6740817658, 0.0536895174},
        {0.2722287168, 0.6740817658, 0.0536895174},
        {0.2627002120, 0.6779980715, 0.0593017165},
        {0.2126390059, 0.7151686788, 0.0721923153}
    }};
    for (std::size_t i = 0; i < yRows.size(); ++i) {
        const auto colour = static_cast<ColourSpace>(i);
        const auto y = luminanceCoefficients(colour);
        // Equal scene-linear RGB at the native white point must preserve its Y.
        near(std::accumulate(y.begin(), y.end(), 0.0), 1.0, 1e-8);
        CHECK(y == yRows[i]);
        Frame input(7, 3), output(7, 3);
        Settings s;
        s.colour = colour;
        for (auto& pixel : input.pixels) {
            pixel = {float(encode(colour, -0.125)), float(encode(colour, 0.43)),
                     float(encode(colour, 1.31)), 0.8f};
        }
        const double expectedY = -0.125 * yRows[i][0] + 0.43 * yRows[i][1] + 1.31 * yRows[i][2];
        near(measure(input, s), std::max(0.0, expectedY), 4e-7);
        CHECK(apply(input.source(), output.dest(), output.bounds(), Alpha::Straight, colour, 2));
        const auto p = output.at(0, 0);
        near(decode(colour, p[0]), -0.5, 2e-6);
        near(decode(colour, p[1]), 1.72, 2e-6);
        near(decode(colour, p[2]), 5.24, 4e-6);
        CHECK(p[3] == 0.8f);
    }
    const auto di = ColourSpace::DavinciIntermediate;
    const auto cct = ColourSpace::ACEScct;
    near(encode(di, -0.01), -0.1044426855, 1e-13);
    near(encode(di, 0.18), 0.3360432723848553, 1e-13);
    near(encode(di, 1), 0.5138374411162252, 1e-13);
    near(encode(di, 10), 0.756599, 5e-7); // Published white-paper mapping.
    near(encode(di, 100), 1.000000, 5e-7);
    near(encode(di, 0.00262408), 0.0274065962166840, 1e-13);
    near(encode(di, 0.00262410), 0.0274068047584259, 1e-13);
    near(decode(di, 0.02740667), 0.0026240870644790, 1e-13);
    near(decode(di, 0.02740669), 0.0026240890122994, 1e-13);
    near(encode(cct, 0), 0.0729055341958355, 1e-13);
    near(encode(cct, 0.18), 0.4135884024924423, 1e-13);
    near(encode(cct, 4), 0.6689497716894978, 1e-13);
    near(encode(cct, 0.00781249), 0.1552510361501339, 1e-13);
    near(encode(cct, 0.00781251), 0.1552512469548214, 1e-13);
    near(decode(cct, 0.15525113), 0.0078124989039610, 1e-13);
    near(decode(cct, 0.15525115), 0.0078125008014515, 1e-13);
    near(decode(cct, encode(cct, 1e6)), 1e6, 1e-8);
    for (auto colour : {di, cct}) {
        Frame input(1, 1), output(1, 1);
        input.at(0, 0) = grey(float(encode(colour, 1000)));
        CHECK(input.at(0, 0)[0] > 1);
        CHECK(apply(input.source(), output.dest(), output.bounds(), Alpha::Opaque, colour, 1));
        near(decode(colour, output.at(0, 0)[0]), 2000, 0.004);
    }
}

void estimatorTests() {
    Frame frame(12, 4);
    for (int y = 0; y < frame.h; ++y) {
        for (int x = 0; x < frame.w; ++x) {
            frame.at(x, y) = grey(x < 4 ? 1.f : x < 8 ? 4.f : 16.f);
        }
    }
    Settings s;
    s.colour = ColourSpace::Rec709;
    for (auto avg : {Average::Arithmetic, Average::Geometric}) {
        s.average = avg;
        const bool arithmetic = avg == Average::Arithmetic;
        s.strategy = Strategy::Uniform;
        const double uniform = measure(frame, s);
        near(uniform, arithmetic ? 7.0 : 4.0, 1e-12);
        s.strategy = Strategy::Centre;
        s.centre = 0;
        CHECK(measure(frame, s) == uniform);
        s.centre = 1;
        constexpr double edgeWeight = 0.1690133154060661; // exp(-4 * (2/3)^2)
        near(measure(frame, s), arithmetic ? (17 * edgeWeight + 4) / (2 * edgeWeight + 1) : 4, 1e-12);
        s.strategy = Strategy::Trimmed;
        s.shadows = s.highlights = 0;
        CHECK(measure(frame, s) == uniform);
        s.shadows = 1.0 / 6; // discard half of the darkest zone
        near(measure(frame, s), arithmetic ? 8.2 : std::exp2(2.4), 1e-12);
        s.shadows = 0;
        s.highlights = 1.0 / 6; // discard half of the brightest zone
        near(measure(frame, s), arithmetic ? 5.2 : std::exp2(1.6), 1e-12);
    }
    Frame unequal(5, 1);
    unequal.pixels = {grey(1), grey(1), grey(1), grey(1), grey(16)};
    s.average = Average::Arithmetic;
    s.strategy = Strategy::Uniform;
    near(measure(unequal, s), 4, 1e-12);
    s.strategy = Strategy::Trimmed;
    s.shadows = 0;
    s.highlights = 0.1;
    near(measure(unequal, s), 12.0 / 4.5, 1e-12);

    Frame surrounds(12, 4);
    for (int y = 0; y < 4; ++y) {
        for (int x = 4; x < 8; ++x) surrounds.at(x, y) = grey(0.5f);
    }
    s.strategy = Strategy::Uniform;
    for (auto avg : {Average::Arithmetic, Average::Geometric}) {
        s.average = avg;
        near(measure(surrounds, s), 0.5, 1e-12);
        auto almost = surrounds;
        for (auto& pixel : almost.pixels) {
            if (pixel[0] == 0) pixel = grey(1.0f / 65536);
        }
        near(measure(almost, s), avg == Average::Arithmetic ? (0.5 + 2.0 / 65536) / 3
                                                          : std::exp2(-11), 1e-12);
        Frame black(4, 4);
        CHECK(measure(black, s) == 0);
        CHECK(exposureEV(0, s) == 0);
    }

    Settings exposure;
    exposure.colour = ColourSpace::Rec709;
    exposure.maxAuto = 12;
    Frame scene(7, 19);
    for (auto average : {Average::Arithmetic, Average::Geometric}) {
        exposure.average = average;
        for (auto strategy : {Strategy::Uniform, Strategy::Centre, Strategy::Trimmed}) {
            exposure.strategy = strategy;
            for (auto colour : {ColourSpace::Rec709, ColourSpace::DavinciIntermediate, ColourSpace::ACEScct}) {
                exposure.colour = colour;
                for (int stops = -6; stops <= 6; ++stops) {
                    for (auto& p : scene.pixels) p = grey(float(encode(colour, std::ldexp(0.18, stops))));
                    near(exposureEV(measure(scene, exposure), exposure), -stops, 2e-6);
                    for (int x = 0; x < scene.w; ++x) {
                        for (int y = 0; y < scene.h; ++y) {
                            scene.at(x, y) = grey(float(encode(colour, std::ldexp(0.04 + 0.005 * (x + y), stops))));
                        }
                    }
                    const double ev = exposureEV(measure(scene, exposure), exposure);
                    Frame graded(scene.w, scene.h);
                    CHECK(apply(scene.source(), graded.dest(), graded.bounds(), Alpha::Opaque, colour, ev));
                    near(measure(graded, exposure), 0.18, 4e-7);
                }
            }
        }
    }
    exposure.maxAuto = 2;
    exposure.strength = 0.5;
    exposure.compensation = 0.75;
    near(exposureEV(1e-40, exposure), 1.75, 1e-12);
    near(exposureEV(30, exposure), -0.25, 1e-12);
    near(exposureEV(0, exposure), 0.75, 1e-12);
    exposure.strength = 0;
    near(exposureEV(30, exposure), 0.75, 1e-12);
    exposure.strength = 1;
    exposure.maxAuto = 0;
    near(exposureEV(1e-40, exposure), 0.75, 1e-12);
}

void centreWeightTest() {
    Frame frame(12, 4);
    for (int y = 0; y < frame.h; ++y) {
        for (int x = 0; x < frame.w; ++x) {
            frame.at(x, y) = grey(x < 4 ? 1 : x < 8 ? 4 : 8);
        }
    }
    Settings s;
    s.colour = ColourSpace::Rec709;
    s.strategy = Strategy::Centre;
    // At the 50% default, each edge zone is 4 pixels from centre, or 4/3 sigma.
    constexpr double edgeWeight = 0.41111229050718745;
    near(measure(frame, s), (4 + 9 * edgeWeight) / (1 + 2 * edgeWeight), 1e-12);
    s.average = Average::Geometric;
    near(measure(frame, s), std::pow(2, (2 + 3 * edgeWeight) / (1 + 2 * edgeWeight)), 1e-12);
}

void trimLimits() {
    Frame frame(12, 4);
    for (int y = 0; y < frame.h; ++y) {
        for (int x = 0; x < frame.w; ++x) {
            frame.at(x, y) = grey(x < 4 ? 1 : x < 8 ? 4 : 8);
        }
    }
    Settings s;
    s.colour = ColourSpace::Rec709;
    s.strategy = Strategy::Trimmed;
    for (const auto average : {Average::Arithmetic, Average::Geometric}) {
        s.average = average;
        s.shadows = s.highlights = 1.0;
        near(measure(frame, s), 4, 1e-12); // Clamp to [.45, .55], wholly within the middle zone.
        s.shadows = 0.45;
        s.highlights = -1;
        const auto lowTrimmed = average == Average::Arithmetic ? (13 * 4 + 20 * 8) / 33.0
                                                               : std::exp2((13 * 2 + 20 * 3) / 33.0);
        near(measure(frame, s), lowTrimmed, 1e-12);
        s.shadows = s.highlights = 0.05;
        const double expected = measure(frame, s);
        s.shadows = s.highlights = std::numeric_limits<double>::quiet_NaN();
        CHECK(measure(frame, s) == expected);
    }
}

void linearFloatBoundaries() {
    const float max = std::numeric_limits<float>::max();
    const float tiny = std::numeric_limits<float>::denorm_min();
    const float half = max / 2;
    const float justOverHalf = std::nextafter(half, max);
    Frame frame(5, 1), output(5, 1);
    frame.pixels = {{half, -half, -0.0f, -0.0f},
                    {justOverHalf, 1, -1, 0.25f},
                    {1, -justOverHalf, 2, 0.5f},
                    {tiny, -tiny, 3 * tiny, 1},
                    {1, -2, std::numeric_limits<float>::infinity(), 1}};
    const std::uint32_t payload = 0x7fc12345;
    std::memcpy(&frame.pixels[0][3], &payload, sizeof(float));
    const auto applyEV = [&](double ev) {
        CHECK(apply(frame.source(), output.dest(), output.bounds(), Alpha::Opaque, ColourSpace::Rec709, ev));
        for (int x = 0; x < frame.w; ++x) {
            CHECK(std::memcmp(&frame.at(x, 0)[3], &output.at(x, 0)[3], sizeof(float)) == 0);
        }
    };
    const auto copied = [&](int x) {
        CHECK(std::memcmp(&frame.at(x, 0), &output.at(x, 0), sizeof(Pixel)) == 0);
    };

    applyEV(1);
    CHECK(output.at(0, 0)[0] == max && output.at(0, 0)[1] == -max);
    CHECK(std::signbit(output.at(0, 0)[2]));
    copied(1);
    copied(2);
    copied(4);

    applyEV(-1);
    CHECK(output.at(3, 0)[0] == 0 && !std::signbit(output.at(3, 0)[0]));
    CHECK(output.at(3, 0)[1] == 0 && std::signbit(output.at(3, 0)[1]));
    CHECK(output.at(3, 0)[2] == 2 * tiny);

    // The product is slightly above FLT_MAX and rounds to FLT_MAX in float32.
    // The strict range policy checks before rounding and retains the entire pixel.
    frame.at(0, 0)[2] = 0.75f;
    applyEV(std::log2(2.0 + std::ldexp(1.0, -25)));
    copied(0);

    applyEV(0);
    for (int x = 0; x < frame.w; ++x) copied(x);
}

void alphaAndRangeTests() {
    Settings s;
    s.colour = ColourSpace::Rec709;
    Frame frame(4, 1), output(4, 1);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const float max = std::numeric_limits<float>::max();
    frame.pixels = {grey(0.5f), grey(-0.5f, 0.5f), grey(10, 0), grey(nan)};
    near(measure(frame, s, Alpha::Straight), 1.0 / 6, 1e-12);
    CHECK(measure(frame, s, Alpha::Premultiplied) == 0);
    near(measure(frame, s), 10.0 / 3, 1e-12);
    s.colour = ColourSpace::DavinciIntermediate;
    const float encoded = float(encode(s.colour, 0.25));
    frame.pixels = {grey(encoded * 0.5f, 0.5f), grey(100, 0), grey(0, nan), grey(inf)};
    near(measure(frame, s, Alpha::Premultiplied), 0.25, 2e-7);
    CHECK(apply(frame.source(), output.dest(), output.bounds(), Alpha::Premultiplied, s.colour, 1));
    near(output.at(0, 0)[0], encode(s.colour, 0.5) * 0.5, 2e-7);
    CHECK(std::memcmp(&frame.pixels[1], &output.pixels[1], 3 * sizeof(Pixel)) == 0);

    frame.pixels = {{max, -1, 0, nan}, {1, -0.0f, inf, 0}, {nan, 1, 2, 0}, {1, 2, 3, -0.0f}};
    const std::uint32_t payload = 0x7fc12345;
    std::memcpy(&frame.pixels[0][3], &payload, sizeof(float));
    CHECK(apply(frame.source(), output.dest(), output.bounds(), Alpha::Straight, ColourSpace::Rec709, 1));
    CHECK(std::memcmp(frame.pixels.data(), output.pixels.data(), 3 * sizeof(Pixel)) == 0);
    CHECK(output.pixels[3][2] == 6 && std::signbit(output.pixels[3][3]));
    for (auto colour : {ColourSpace::DavinciIntermediate, ColourSpace::ACEScct, ColourSpace::Rec709}) {
        CHECK(apply(frame.source(), output.dest(), output.bounds(), Alpha::Premultiplied, colour, -0.0));
        CHECK(std::memcmp(frame.pixels.data(), output.pixels.data(), 4 * sizeof(Pixel)) == 0);
    }
    CHECK(apply(frame.source(), output.dest(), output.bounds(), Alpha::Opaque, s.colour, 1));
    CHECK(std::memcmp(&frame.pixels[0], &output.pixels[0], sizeof(Pixel)) == 0);
    frame.pixels[3] = grey(encoded);
    CHECK(measure(frame, s) > 0); // Gross transfer overflow, NaN and infinity leave a valid sample.
    Frame tiny(1, 1);
    tiny.pixels.front() = grey(std::numeric_limits<float>::denorm_min());
    s.colour = ColourSpace::Rec709;
    CHECK(measure(tiny, s) > 0);
    for (const auto size : {std::array<int, 2>{1, 30001}, {30001, 1}, {1, 1}, {253, 2}}) {
        Frame flat(size[0], size[1]);
        std::fill(flat.pixels.begin(), flat.pixels.end(), grey(0.125f));
        near(measure(flat, s), 0.125, 1e-12);
    }
}

// Reference integrates every pixel before applying eligibility, weighting and trimming.
// Test scenes are opaque; the partition matches the production zone boundaries.
double fullResolution(const Frame& f, const Settings& s) {
    const int nx = std::min(256, f.w), ny = std::min(256, f.h);
    const auto coeff = luminanceCoefficients(s.colour);
    std::vector<std::pair<double, double>> zones;
    double total = 0;
    for (int y = 0; y < ny; y += 4) {
        for (int x = 0; x < nx; x += 4) {
            const int x1 = x * f.w / nx, x2 = std::min(x + 4, nx) * f.w / nx;
            const int y1 = y * f.h / ny, y2 = std::min(y + 4, ny) * f.h / ny;
            double sum = 0, area = (x2 - x1) * (y2 - y1);
            for (int row = y1; row < y2; ++row) {
                for (int col = x1; col < x2; ++col) {
                    const auto p = f.at(col, row);
                    for (int c = 0; c < 3; ++c) sum += coeff[c] * decode(s.colour, p[c]);
                }
            }
            const double mean = sum / area;
            if (mean <= 0) continue;
            if (s.strategy == Strategy::Centre && s.centre > 0) {
                const double u = (x1 + x2) / double(f.w) - 1, v = (y1 + y2) / double(f.h) - 1;
                const double sigma = 1 / std::sqrt(8 * s.centre);
                area *= std::exp(-(u * u + v * v) / (2 * sigma * sigma));
            }
            zones.emplace_back(mean, area);
            total += area;
        }
    }
    if (total == 0) return 0;
    if (s.strategy == Strategy::Trimmed) std::sort(zones.begin(), zones.end());
    double sum = 0, denominator = 0, prefix = 0;
    for (auto [y, weight] : zones) {
        if (s.strategy == Strategy::Trimmed) {
            const double start = std::max(prefix, s.shadows * total);
            prefix += weight;
            weight = std::max(0.0, std::min(prefix, (1 - s.highlights) * total) - start);
        }
        sum += weight * (s.average == Average::Arithmetic ? y : std::log(y));
        denominator += weight;
    }
    return s.average == Average::Arithmetic ? sum / denominator : std::exp(sum / denominator);
}

Frame preview(const Frame& source, ColourSpace colour, bool linearArea) {
    constexpr int factor = 4;
    Frame resized(source.w / factor, source.h / factor);
    for (int y = 0; y < resized.h; ++y) {
        for (int x = 0; x < resized.w; ++x) {
            Pixel p{0, 0, 0, 1};
            for (int c = 0; c < 3; ++c) {
                double sum = 0;
                // Integer box average in scene-linear, or bilinear at the encoded-space pixel centre.
                const int begin = linearArea ? 0 : 1, end = linearArea ? 4 : 3;
                for (int dy = begin; dy < end; ++dy) {
                    for (int dx = begin; dx < end; ++dx) {
                        const double v = source.at(x * factor + dx, y * factor + dy)[c];
                        sum += linearArea ? decode(colour, v) : v;
                    }
                }
                p[c] = float(linearArea ? encode(colour, sum / 16) : sum / 4);
            }
            resized.at(x, y) = p;
        }
    }
    return resized;
}

Frame fixture(std::size_t scene, ColourSpace colour) {
    Frame image(772, 516);
    for (int y = 0; y < image.h; ++y) {
        for (int x = 0; x < image.w; ++x) {
            const double u = double(x) / image.w, v = double(y) / image.h;
            const double glow = std::exp(-65 * ((u - 0.52) * (u - 0.52) + (v - 0.47) * (v - 0.47)));
            const double gradient = 0.02 + 0.13 * u + 0.08 * v;
            Pixel p{};
            switch (scene) {
            case 0: p = grey(0.18f); break;
            case 1: p = grey(float(0.65 + 1.1 * u * v)); break;
            case 2: p = grey(float(0.0002 + 0.2 * glow)); break;
            case 3: p = {float(2 * glow), float(0.008 + 0.16 * u), float(0.65 * glow), 1}; break;
            case 4: p = {float(0.004 + (x % 71 < 3 ? 0.7 : 0.0)), float(0.005 + glow * 0.15),
                         float(1.9 * glow), 1}; break;
            case 5: p = grey(x >= 302 && x < 305 && y >= 236 && y < 239 ? 90.f : 0.012f); break;
            case 6: p = {0.003f, float(0.004 + 0.8 * u), float(0.04 + 0.65 * v), 1}; break;
            case 7: p = grey(x % 4 == 0 ? 0.8f : 0.005f); break;
            case 8: p = grey(float(glow > 0.18 ? gradient : 0)); break;
            case 9: p = grey(float(glow > 0.18 ? gradient : 1.0e-6)); break;
            case 10: p = grey(float(y >= 59 && y < 453 ? gradient : 0)); break;
            case 11: { // Centred dark subject in front of a bright background.
                const double radius = std::hypot((u - 0.5) / 0.25, (v - 0.5) / 0.37);
                p = grey(float(radius < 1 ? 0.006 + gradient * 0.15 : 0.18 + gradient));
                break;
            }
            case 12: { // Side-lit peripheral subject against a subdued scene.
                const double radius = std::hypot((u - 0.86) / 0.105, (v - 0.48) / 0.32);
                p = grey(float(radius < 1 ? 0.38 + gradient : 0.025 + gradient * 0.04));
                break;
            }
            }
            for (int c = 0; c < 3; ++c) p[c] = float(encode(colour, p[c]));
            image.at(x, y) = p;
        }
    }
    return image;
}

void samplingAndPreviewTests() {
    constexpr std::array names{"flat", "high-key", "low-key", "concert", "nightclub", "small highlight",
        "saturated", "fine stripes", "black surround", "near-black surround", "letterbox", "backlight",
        "peripheral subject"};
    constexpr const char* methods[] = {"arithmetic", "geometric"};
    constexpr const char* strategies[] = {"uniform", "centre", "trimmed"};
    std::vector<double> sampling, areaPreview, hostPreview;
    std::cout << std::fixed << std::setprecision(3);
    for (auto colour : {ColourSpace::Rec709, ColourSpace::DavinciIntermediate}) {
        for (std::size_t i = 0; i < names.size(); ++i) {
            const auto source = fixture(i, colour);
            const auto area = preview(source, colour, true);
            const auto bilinear = preview(source, colour, false);
            Settings s;
            s.colour = colour;
            s.maxAuto = 12;
            for (auto avg : {Average::Arithmetic, Average::Geometric}) {
                double uniformEV = 0;
                for (auto strategy : {Strategy::Uniform, Strategy::Centre, Strategy::Trimmed}) {
                    s.average = avg;
                    s.strategy = strategy;
                    const double measured = measure(source, s);
                    CHECK(measured == measure(source, s));
                    const double fullEV = exposureEV(measured, s);
                    if (strategy == Strategy::Uniform) uniformEV = fullEV;
                    if (i >= 11 && strategy == Strategy::Centre) {
                        std::cout << names[i] << " / " << (colour == ColourSpace::Rec709 ? "linear" : "DI")
                                  << " / " << methods[int(avg)] << " centre vs uniform: "
                                  << (fullEV - uniformEV) << " EV\n";
                        CHECK(fullEV > uniformEV + 0.05);
                    }
                    const double same = std::abs(fullEV - exposureEV(fullResolution(source, s), s));
                    const double a = std::abs(fullEV - exposureEV(measure(area, s), s));
                    const double b = std::abs(fullEV - exposureEV(measure(bilinear, s), s));
                    CHECK(std::isfinite(same) && std::isfinite(a) && std::isfinite(b));
                    CHECK(same < (i == 7 ? 0.25 : 0.15));
                    if (i == 0) CHECK(same < 1e-12 && a < 1e-12 && b < 1e-12);
                    if (same > 0.10 || a > 0.10 || b > 0.10) {
                        std::cout << names[i] << " / " << (colour == ColourSpace::Rec709 ? "linear" : "DI")
                                  << " / " << methods[int(avg)] << " " << strategies[int(strategy)]
                                  << ": same " << same << ", area " << a << ", bilinear " << b << " EV\n";
                    }
                    sampling.push_back(same);
                    areaPreview.push_back(a);
                    hostPreview.push_back(b);
                }
            }
        }
    }
    for (auto* results : {&sampling, &areaPreview, &hostPreview}) {
        std::sort(results->begin(), results->end());
        const auto rank = std::ceil(static_cast<double>(results->size()) * 0.95);
        std::cout << "P95 " << (*results)[std::size_t(rank) - 1]
                  << " EV, maximum " << results->back() << " EV, n=" << results->size() << '\n';
    }
}

} // namespace

int main() {
    colourTests();
    estimatorTests();
    centreWeightTest();
    trimLimits();
    alphaAndRangeTests();
    linearFloatBoundaries();
    samplingAndPreviewTests();
}
