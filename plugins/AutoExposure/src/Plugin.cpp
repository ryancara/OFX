#include "Processing.h"

#include <ofxImageEffect.h>
#include <ofxParam.h>
#include <ofxMultiThread.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <new>

namespace {

const OfxHost* host = nullptr;
const OfxPropertySuiteV1* prop = nullptr;
const OfxImageEffectSuiteV1* effect = nullptr;
const OfxParameterSuiteV1* param = nullptr;
const OfxMultiThreadSuiteV1* threads = nullptr;

using Props = OfxPropertySetHandle;
constexpr char sourceName[] = kOfxImageEffectSimpleSourceClipName;
constexpr char outputName[] = kOfxImageEffectOutputClipName;

enum Control { Colour, Averaging, Metering, Centre, Shadows, Highlights, Compensation, Strength, Maximum, Count };
constexpr const char* names[] = {"inputColourSpace", "averagingMethod", "meteringStrategy",
    "centreWeighting", "shadowExclusion", "highlightExclusion", "compensationEV", "autoStrength", "maxAutoEV"};
constexpr const char* labels[] = {"Input Colour Space", "Averaging Method", "Metering Strategy",
    "Centre Weighting (%)", "Shadow Exclusion (%)", "Highlight Exclusion (%)", "Exposure Compensation (EV)",
    "Automatic Strength (%)", "Maximum Automatic Correction (EV)"};
constexpr const char* colours[] = {"DaVinci Wide Gamut / DaVinci Intermediate", "DaVinci Wide Gamut Linear",
    "ACES AP0 Linear (ACES2065-1)", "ACES AP1 Linear (ACEScg)", "ACEScct", "Linear Rec.2020", "Linear Rec.709"};
constexpr const char* averages[] = {"Arithmetic", "Geometric"};
constexpr const char* strategies[] = {"Uniform", "Centre Weighted", "Percentile Trimmed"};

struct Slider { double initial, minimum, maximum; };
constexpr Slider sliders[] = {{50, 0, 100}, {5, 0, 100}, {5, 0, 100},
    {0, -12, 12}, {100, 0, 100}, {4, 0, 12}};

struct Instance {
    OfxImageClipHandle source = nullptr, output = nullptr;
    std::array<OfxParamHandle, Count> controls{};
};

struct Image {
    Props handle = nullptr;
    ~Image() { if (handle) effect->clipReleaseImage(handle); }
};

void require(OfxStatus status) {
    if (status != kOfxStatOK) {
        throw status;
    }
}

bool is(const char* a, const char* b) { return a && std::strcmp(a, b) == 0; }

const char* string(Props props, const char* name) {
    char* value = nullptr;
    require(prop->propGetString(props, name, 0, &value));
    return value;
}

double number(Props props, const char* name) {
    double value = 0;
    require(prop->propGetDouble(props, name, 0, &value));
    return value;
}

Props properties(OfxImageEffectHandle handle) {
    Props props = nullptr;
    require(effect->getPropertySet(handle, &props));
    return props;
}

ae::Rect rectangle(Props props, const char* name) {
    int v[4];
    require(prop->propGetIntN(props, name, 4, v));
    return {v[0], v[1], v[2], v[3]};
}

bool covers(ae::Rect outer, ae::Rect inner) {
    return inner.empty() || (outer.x1 <= inner.x1 && outer.y1 <= inner.y1 &&
                            outer.x2 >= inner.x2 && outer.y2 >= inner.y2);
}

ae::Rect rasterRegion(OfxRectD rod, const double (&scale)[2], double par) {
    if (!(par > 0 && std::isfinite(par) && scale[0] > 0 && scale[1] > 0 &&
          std::isfinite(scale[0]) && std::isfinite(scale[1]))) {
        throw kOfxStatErrValue;
    }
    if (rod.x1 >= rod.x2 || rod.y1 >= rod.y2) {
        return {};
    }
    const double v[] = {std::floor(rod.x1 * scale[0] / par), std::floor(rod.y1 * scale[1]),
                        std::ceil(rod.x2 * scale[0] / par), std::ceil(rod.y2 * scale[1])};
    for (double coordinate : v) {
        if (!(coordinate >= std::numeric_limits<int>::min() &&
              coordinate <= std::numeric_limits<int>::max())) {
            throw kOfxStatErrValue;
        }
    }
    return {static_cast<int>(v[0]), static_cast<int>(v[1]),
            static_cast<int>(v[2]), static_cast<int>(v[3])};
}

ae::Destination raster(Props props) {
    if (!is(string(props, kOfxImageEffectPropPixelDepth), kOfxBitDepthFloat) ||
        !is(string(props, kOfxImageEffectPropComponents), kOfxImageComponentRGBA)) {
        throw kOfxStatErrImageFormat;
    }
    const auto bounds = rectangle(props, kOfxImagePropBounds);
    int stride = 0;
    void* data = nullptr;
    require(prop->propGetInt(props, kOfxImagePropRowBytes, 0, &stride));
    require(prop->propGetPointer(props, kOfxImagePropData, 0, &data));
    const auto strideMagnitude = std::abs(std::int64_t{stride});
    if (!bounds.empty() && (!data || strideMagnitude < bounds.width() * std::int64_t{sizeof(ae::Pixel)} ||
        bounds.height() > std::numeric_limits<int>::max() ||
        (bounds.height() - 1) * strideMagnitude + bounds.width() * std::int64_t{sizeof(ae::Pixel)} >
            std::numeric_limits<std::ptrdiff_t>::max())) {
        throw kOfxStatErrImageFormat;
    }
    return {static_cast<std::byte*>(data), bounds, stride};
}

template<std::size_t N>
int choice(const Instance& instance, Control id, OfxTime time, const char* const (&)[N]) {
    int value = 0;
    require(param->paramGetValueAtTime(instance.controls[id], time, &value));
    return value >= 0 && value < static_cast<int>(N) ? value : 0;
}

double slider(const Instance& instance, Control id, OfxTime time) {
    const auto range = sliders[id - Centre];
    double value = 0;
    require(param->paramGetValueAtTime(instance.controls[id], time, &value));
    return std::isfinite(value) ? std::clamp(value, range.minimum, range.maximum) : range.initial;
}

ae::Settings snapshot(const Instance& instance, OfxTime time) {
    ae::Settings settings;
    settings.colour = static_cast<ae::ColourSpace>(choice(instance, Colour, time, colours));
    settings.average = static_cast<ae::Average>(choice(instance, Averaging, time, averages));
    settings.strategy = static_cast<ae::Strategy>(choice(instance, Metering, time, strategies));
    if (settings.strategy == ae::Strategy::Centre) {
        settings.centre = slider(instance, Centre, time) / 100;
    } else if (settings.strategy == ae::Strategy::Trimmed) {
        settings.shadows = slider(instance, Shadows, time) / 100;
        settings.highlights = slider(instance, Highlights, time) / 100;
    }
    settings.compensation = slider(instance, Compensation, time);
    settings.strength = slider(instance, Strength, time) / 100;
    settings.maxAuto = slider(instance, Maximum, time);
    return settings;
}

void updateControls(const Instance& instance, OfxTime time) {
    const int strategy = choice(instance, Metering, time, strategies);
    for (Control id : {Centre, Shadows, Highlights}) {
        Props props = nullptr;
        if (param->paramGetPropertySet(instance.controls[id], &props) == kOfxStatOK) {
            prop->propSetInt(props, kOfxParamPropEnabled, 0, strategy == (id == Centre ? 1 : 2));
        }
    }
}

OfxStatus describe(OfxImageEffectHandle handle) {
    const auto props = properties(handle);
    require(prop->propSetString(props, kOfxPropLabel, 0, "Auto Exposure"));
    require(prop->propSetString(props, kOfxImageEffectPluginPropGrouping, 0, "Colour"));
    require(prop->propSetString(props, kOfxImageEffectPropSupportedContexts, 0, kOfxImageEffectContextFilter));
    require(prop->propSetString(props, kOfxImageEffectPropSupportedPixelDepths, 0, kOfxBitDepthFloat));
    require(prop->propSetString(props, kOfxImageEffectPluginRenderThreadSafety, 0, kOfxImageEffectRenderFullySafe));
    require(prop->propSetInt(props, kOfxImageEffectPropSupportsTiles, 0, 0));
    require(prop->propSetInt(props, kOfxImageEffectPluginPropHostFrameThreading, 0, 0));
    require(prop->propSetInt(props, kOfxImageEffectPropSupportsMultiResolution, 0, 1));
    return kOfxStatOK;
}

OfxStatus describeContext(OfxImageEffectHandle handle) {
    for (auto name : {sourceName, outputName}) {
        Props clip = nullptr;
        require(effect->clipDefine(handle, name, &clip));
        require(prop->propSetString(clip, kOfxImageEffectPropSupportedComponents, 0, kOfxImageComponentRGBA));
        require(prop->propSetInt(clip, kOfxImageEffectPropSupportsTiles, 0, 0));
        if (name == sourceName) {
            require(prop->propSetString(clip, kOfxImageClipPropFieldExtraction, 0, kOfxImageFieldBoth));
        }
    }
    OfxParamSetHandle parameters = nullptr;
    require(effect->getParamSet(handle, &parameters));
    for (int i = 0; i < Count; ++i) {
        Props props = nullptr;
        require(param->paramDefine(parameters, i < Centre ? kOfxParamTypeChoice : kOfxParamTypeDouble,
                                   names[i], &props));
        require(prop->propSetString(props, kOfxPropLabel, 0, labels[i]));
        if (i < Centre) {
            const char* const* options = i == Colour ? colours : i == Averaging ? averages : strategies;
            const int count = i == Colour ? 7 : i == Averaging ? 2 : 3;
            require(prop->propSetStringN(props, kOfxParamPropChoiceOption, count, options));
            require(prop->propSetInt(props, kOfxParamPropDefault, 0, 0));
            if (i == Metering) {
                // Keep UI enablement tied to one current strategy for the instance.
                require(prop->propSetInt(props, kOfxParamPropAnimates, 0, 0));
            }
        } else {
            const auto range = sliders[i - Centre];
            require(prop->propSetDouble(props, kOfxParamPropDefault, 0, range.initial));
            require(prop->propSetDouble(props, kOfxParamPropMin, 0, range.minimum));
            require(prop->propSetDouble(props, kOfxParamPropMax, 0, range.maximum));
            require(prop->propSetDouble(props, kOfxParamPropDisplayMin, 0, range.minimum));
            require(prop->propSetDouble(props, kOfxParamPropDisplayMax, 0, range.maximum));
        }
    }
    return kOfxStatOK;
}

OfxStatus createInstance(OfxImageEffectHandle handle) {
    auto instance = std::make_unique<Instance>();
    require(effect->clipGetHandle(handle, sourceName, &instance->source, nullptr));
    require(effect->clipGetHandle(handle, outputName, &instance->output, nullptr));
    OfxParamSetHandle parameters = nullptr;
    require(effect->getParamSet(handle, &parameters));
    for (int i = 0; i < Count; ++i) {
        require(param->paramGetHandle(parameters, names[i], &instance->controls[i], nullptr));
    }
    updateControls(*instance, 0);
    require(prop->propSetPointer(properties(handle), kOfxPropInstanceData, 0, instance.get()));
    instance.release();
    return kOfxStatOK;
}

OfxRectD sourceRod(const Instance& instance, OfxTime time) {
    OfxRectD rod{};
    require(effect->clipGetRegionOfDefinition(instance.source, time, &rod));
    return rod;
}

bool cancelled(void* handle) { return effect->abort(static_cast<OfxImageEffectHandle>(handle)) != 0; }

ae::Alpha alphaMode(Props source) {
    const auto mode = string(source, kOfxImageEffectPropPreMultiplication);
    if (is(mode, kOfxImageOpaque)) return ae::Alpha::Opaque;
    if (is(mode, kOfxImageUnPreMultiplied)) return ae::Alpha::Straight;
    if (is(mode, kOfxImagePreMultiplied)) return ae::Alpha::Premultiplied;
    throw kOfxStatErrImageFormat;
}

struct Output {
    ae::Source source;
    ae::Destination destination;
    ae::Rect window;
    ae::Alpha alpha;
    ae::ColourSpace colour;
    double ev;
    ae::Abort abort;
    int parity;
};

void applyBand(unsigned index, unsigned count, void* context) {
    const auto& job = *static_cast<const Output*>(context);
    auto band = job.window;
    band.y1 += static_cast<int>(job.window.height() * index / count);
    band.y2 = job.window.y1 + static_cast<int>(job.window.height() * (index + 1) / count);
    ae::apply(job.source, job.destination, band, job.alpha, job.colour, job.ev, job.abort, job.parity);
}

void renderOutput(Output job) {
    unsigned available = 0;
    const auto pixels = job.window.width() * job.window.height();
    constexpr auto pixelsPerWorker = 256 * 1024;
    if (pixels >= 2 * pixelsPerWorker && threads && !threads->multiThreadIsSpawnedThread() &&
        threads->multiThreadNumCPUs(&available) == kOfxStatOK) {
        const auto count = std::min({std::int64_t{available}, job.window.height(), pixels / pixelsPerWorker});
        if (count > 1) {
            const auto status = threads->multiThread(applyBand, static_cast<unsigned>(count), &job);
            if (status == kOfxStatOK) return;
            if (status != kOfxStatFailed && status != kOfxStatErrExists) require(status);
        }
    }
    applyBand(0, 1, &job);
}

OfxStatus render(OfxImageEffectHandle handle, const Instance& instance, Props args) {
    const double time = number(args, kOfxPropTime);
    const auto window = rectangle(args, kOfxImageEffectPropRenderWindow);
    const ae::Abort abort{cancelled, handle};
    if (const char* trace = std::getenv("OFX_AUTO_EXPOSURE_TRACE"); is(trace, "1")) {
        std::fprintf(stderr, "AutoExposure render instance=%p time=%.9g window=%d,%d,%d,%d\n",
                     static_cast<void*>(handle), time, window.x1, window.y1, window.x2, window.y2);
    }
    if (window.empty() || abort.requested()) {
        return kOfxStatOK;
    }

    double scale[2];
    require(prop->propGetDoubleN(args, kOfxImageEffectPropRenderScale, 2, scale));
    const auto field = string(args, kOfxImageEffectPropFieldToRender);
    const int parity = is(field, kOfxImageFieldLower) ? 0 : is(field, kOfxImageFieldUpper) ? 1 : -1;
    const ae::Settings settings = snapshot(instance, time);

    Image input, output;
    const auto status = effect->clipGetImage(instance.output, time, nullptr, &output.handle);
    if (status != kOfxStatOK && abort.requested()) {
        return kOfxStatOK;
    }
    require(status);
    const auto destination = raster(output.handle);
    if (!covers(destination.bounds, window)) {
        return kOfxStatFailed;
    }

    OfxRectD rod{};
    const auto rodStatus = effect->clipGetRegionOfDefinition(instance.source, time, &rod);
    if (rodStatus != kOfxStatFailed) {
        require(rodStatus);
    }
    const auto sourceStatus = effect->clipGetImage(instance.source, time,
                                                  rodStatus == kOfxStatOK ? &rod : nullptr, &input.handle);
    ae::Source source{};
    ae::Alpha alpha = ae::Alpha::Opaque;
    if (sourceStatus != kOfxStatFailed) {
        require(sourceStatus);
        require(rodStatus);
        const auto pixels = raster(input.handle);
        const double par = number(input.handle, kOfxImagePropPixelAspectRatio);
        const auto required = rasterRegion(rod, scale, par);
        const auto imageRod = rectangle(input.handle, kOfxImagePropRegionOfDefinition);
        if (!covers(pixels.bounds, required) || !covers(pixels.bounds, imageRod)) {
            return abort.requested() ? kOfxStatOK : kOfxStatFailed;
        }
        alpha = alphaMode(input.handle);
        source = {pixels.data, pixels.bounds, pixels.stride};
    }

    double luminance = 0;
    if (ae::meter(source, alpha, settings, abort, luminance)) {
        renderOutput({source, destination, window, alpha, settings.colour,
                      ae::exposureEV(luminance, settings), abort, parity});
    }
    return kOfxStatOK;
}

void setHost(OfxHost* value) { host = value; }

OfxStatus entry(const char* action, const void* rawHandle, Props in, Props out) {
    try {
        if (is(action, kOfxActionLoad)) {
            if (!host) return kOfxStatErrMissingHostFeature;
            prop = static_cast<const OfxPropertySuiteV1*>(host->fetchSuite(host->host, kOfxPropertySuite, 1));
            effect = static_cast<const OfxImageEffectSuiteV1*>(host->fetchSuite(host->host, kOfxImageEffectSuite, 1));
            param = static_cast<const OfxParameterSuiteV1*>(host->fetchSuite(host->host, kOfxParameterSuite, 1));
            threads = static_cast<const OfxMultiThreadSuiteV1*>(host->fetchSuite(host->host, kOfxMultiThreadSuite, 1));
            return prop && effect && param ? kOfxStatOK : kOfxStatErrMissingHostFeature;
        }
        if (is(action, kOfxActionUnload)) return kOfxStatOK;
        auto handle = static_cast<OfxImageEffectHandle>(const_cast<void*>(rawHandle));
        if (is(action, kOfxActionDescribe)) return describe(handle);
        if (is(action, kOfxImageEffectActionDescribeInContext)) return describeContext(handle);
        if (is(action, kOfxActionCreateInstance)) return createInstance(handle);
        if (!is(action, kOfxImageEffectActionRender) && !is(action, kOfxActionDestroyInstance) &&
            !is(action, kOfxImageEffectActionGetRegionsOfInterest) && !is(action, kOfxActionInstanceChanged)) {
            return kOfxStatReplyDefault;
        }
        void* data = nullptr;
        require(prop->propGetPointer(properties(handle), kOfxPropInstanceData, 0, &data));
        auto* instance = static_cast<Instance*>(data);
        if (!instance) return kOfxStatErrBadHandle;
        if (is(action, kOfxImageEffectActionRender)) return render(handle, *instance, in);
        if (is(action, kOfxActionDestroyInstance)) {
            require(prop->propSetPointer(properties(handle), kOfxPropInstanceData, 0, nullptr));
            delete instance;
            return kOfxStatOK;
        }
        if (is(action, kOfxImageEffectActionGetRegionsOfInterest)) {
            const auto rod = sourceRod(*instance, number(in, kOfxPropTime));
            const double roi[] = {rod.x1, rod.y1, rod.x2, rod.y2};
            require(prop->propSetDoubleN(out, "OfxImageClipPropRoI_Source", 4, roi));
            return kOfxStatOK;
        }
        if (is(string(in, kOfxPropName), names[Metering])) {
            updateControls(*instance, number(in, kOfxPropTime));
            return kOfxStatOK;
        }
        return kOfxStatReplyDefault;
    } catch (OfxStatus status) {
        return status;
    } catch (const std::bad_alloc&) {
        return kOfxStatErrMemory;
    } catch (...) {
        return kOfxStatFailed;
    }
}

OfxPlugin plugin{kOfxImageEffectPluginApi, 1, "com.ryancara.ofx.AutoExposure", 0, 1, setHost, entry};

} // namespace

extern "C" __attribute__((visibility("default"))) int OfxGetNumberOfPlugins() { return 1; }
extern "C" __attribute__((visibility("default"))) OfxPlugin* OfxGetPlugin(int index) {
    return index == 0 ? &plugin : nullptr;
}
