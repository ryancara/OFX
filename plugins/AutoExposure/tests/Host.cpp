#include "Check.h"

#include <ofxImageEffect.h>
#include <ofxMultiThread.h>
#include <ofxParam.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <limits>
#include <map>
#include <string>
#include <thread>
#include <vector>

template<class T> using Values = std::map<std::string, std::vector<T>>;

struct OfxPropertySetStruct {
    Values<int> ints;
    Values<double> doubles;
    Values<std::string> strings;
    Values<void*> pointers;
};

struct OfxParamStruct {
    OfxPropertySetStruct props;
    bool choice;
    double value = 0;
    double rate = 0;
};

struct OfxParamSetStruct {
    std::map<std::string, OfxParamStruct> controls;
};

struct OfxImageClipStruct {
    OfxPropertySetStruct descriptor, image;
    OfxRectD rod{};
    OfxRectD request{};
    OfxStatus fetchStatus = kOfxStatOK, rodStatus = kOfxStatOK;
    int fetched = 0, released = 0;
};

struct OfxImageEffectStruct {
    OfxPropertySetStruct props;
    OfxParamSetStruct params;
    std::map<std::string, OfxImageClipStruct> clips;
    std::atomic<int> polls{0};
    int abortOn = 0;
};

namespace {

using Pixel = std::array<float, 4>;
constexpr Pixel sentinel{-999, -999, -999, -999};
using Props = OfxPropertySetHandle;

template<class T>
OfxStatus set(Values<T>& values, const char* name, int index, T value) {
    auto& items = values[name];
    if (index >= int(items.size())) items.resize(index + 1);
    items[index] = value;
    return kOfxStatOK;
}

template<class T>
OfxStatus get(const Values<T>& values, const char* name, int index, T* value) {
    const auto it = values.find(name);
    if (it == values.end() || index >= int(it->second.size())) return kOfxStatErrUnknown;
    *value = it->second[index];
    return kOfxStatOK;
}

template<class T>
OfxStatus getN(const Values<T>& values, const char* name, int count, T* result) {
    for (int i = 0; i < count; ++i) {
        const auto status = get(values, name, i, result + i);
        if (status != kOfxStatOK) return status;
    }
    return kOfxStatOK;
}

const OfxPropertySuiteV1 properties = [] {
    OfxPropertySuiteV1 s{};
    s.propSetInt = [](Props p, const char* n, int i, int v) { return set(p->ints, n, i, v); };
    s.propSetDouble = [](Props p, const char* n, int i, double v) { return set(p->doubles, n, i, v); };
    s.propSetString = [](Props p, const char* n, int i, const char* v) { return set(p->strings, n, i, std::string(v)); };
    s.propSetPointer = [](Props p, const char* n, int i, void* v) { return set(p->pointers, n, i, v); };
    s.propSetDoubleN = [](Props p, const char* n, int c, const double* v) {
        p->doubles[n] = {v, v + c};
        return kOfxStatOK;
    };
    s.propSetStringN = [](Props p, const char* n, int c, const char* const* v) {
        p->strings[n] = {v, v + c};
        return kOfxStatOK;
    };
    s.propGetInt = [](Props p, const char* n, int i, int* v) { return get(p->ints, n, i, v); };
    s.propGetDouble = [](Props p, const char* n, int i, double* v) { return get(p->doubles, n, i, v); };
    s.propGetPointer = [](Props p, const char* n, int i, void** v) { return get(p->pointers, n, i, v); };
    s.propGetString = [](Props p, const char* n, int i, char** v) {
        const auto it = p->strings.find(n);
        if (it == p->strings.end() || i >= int(it->second.size())) return kOfxStatErrUnknown;
        *v = it->second[i].data();
        return kOfxStatOK;
    };
    s.propGetIntN = [](Props p, const char* n, int c, int* v) { return getN(p->ints, n, c, v); };
    s.propGetDoubleN = [](Props p, const char* n, int c, double* v) { return getN(p->doubles, n, c, v); };
    return s;
}();

const OfxImageEffectSuiteV1 images = [] {
    OfxImageEffectSuiteV1 s{};
    s.getPropertySet = [](OfxImageEffectHandle e, Props* p) { *p = &e->props; return kOfxStatOK; };
    s.getParamSet = [](OfxImageEffectHandle e, OfxParamSetHandle* p) { *p = &e->params; return kOfxStatOK; };
    s.clipDefine = [](OfxImageEffectHandle e, const char* name, Props* p) {
        *p = &e->clips[name].descriptor;
        return kOfxStatOK;
    };
    s.clipGetHandle = [](OfxImageEffectHandle e, const char* name, OfxImageClipHandle* c, Props* p) {
        auto& clip = e->clips.at(name);
        *c = &clip;
        if (p) *p = &clip.descriptor;
        return kOfxStatOK;
    };
    s.clipGetRegionOfDefinition = [](OfxImageClipHandle c, OfxTime, OfxRectD* rod) {
        *rod = c->rod;
        return c->rodStatus;
    };
    s.clipGetImage = [](OfxImageClipHandle c, OfxTime, const OfxRectD* request, Props* p) {
        if (request) c->request = *request;
        if (c->fetchStatus != kOfxStatOK) return c->fetchStatus;
        ++c->fetched;
        *p = &c->image;
        return kOfxStatOK;
    };
    s.clipReleaseImage = [](Props p) {
        void* owner = nullptr;
        CHECK(get(p->pointers, "mockOwner", 0, &owner) == kOfxStatOK);
        ++static_cast<OfxImageClipHandle>(owner)->released;
        return kOfxStatOK;
    };
    s.abort = [](OfxImageEffectHandle e) -> int {
        const int count = ++e->polls;
        return e->abortOn > 0 && count >= e->abortOn;
    };
    return s;
}();

OfxStatus paramAtTime(OfxParamHandle p, OfxTime time, ...) {
    va_list args;
    va_start(args, time);
    if (p->choice) {
        *va_arg(args, int*) = int(p->value);
    } else {
        *va_arg(args, double*) = p->value + time * p->rate;
    }
    va_end(args);
    return kOfxStatOK;
}

const OfxParameterSuiteV1 parameters = [] {
    OfxParameterSuiteV1 s{};
    s.paramDefine = [](OfxParamSetHandle set, const char* type, const char* name, Props* p) {
        auto& control = set->controls[name];
        control.choice = std::strcmp(type, kOfxParamTypeChoice) == 0;
        *p = &control.props;
        return kOfxStatOK;
    };
    s.paramGetHandle = [](OfxParamSetHandle s, const char* n, OfxParamHandle* p, Props* props) {
        *p = &s->controls.at(n);
        if (props) *props = &(*p)->props;
        return kOfxStatOK;
    };
    s.paramGetPropertySet = [](OfxParamHandle p, Props* props) { *props = &p->props; return kOfxStatOK; };
    s.paramGetValueAtTime = paramAtTime;
    return s;
}();

std::atomic<int> workerCalls{0};

const OfxMultiThreadSuiteV1 threading = [] {
    OfxMultiThreadSuiteV1 s{};
    s.multiThreadNumCPUs = [](unsigned* count) { *count = 4; return kOfxStatOK; };
    s.multiThreadIsSpawnedThread = [] { return 0; };
    // Deliberately launch fewer workers than requested, as the OFX host is allowed to.
    s.multiThread = [](OfxThreadFunctionV1 function, unsigned requested, void* job) {
        CHECK(requested >= 2);
        ++workerCalls;
        std::thread worker([&] { function(1, 2, job); });
        function(0, 2, job);
        worker.join();
        return kOfxStatOK;
    };
    return s;
}();

const void* fetch(Props, const char* suite, int version) {
    if (version != 1) return nullptr;
    if (std::strcmp(suite, kOfxPropertySuite) == 0) return &properties;
    if (std::strcmp(suite, kOfxImageEffectSuite) == 0) return &images;
    if (std::strcmp(suite, kOfxParameterSuite) == 0) return &parameters;
    if (std::strcmp(suite, kOfxMultiThreadSuite) == 0) return &threading;
    return nullptr;
}

struct Buffer {
    int x, y, w, h, stride;
    std::vector<Pixel> data;
    Buffer(OfxImageClipStruct& clip, int left, int bottom, int width, int height, bool reversed)
        : x(left), y(bottom), w(width), h(height), stride((width + 3) * (reversed ? -1 : 1)),
          data(std::size_t(width + 3) * height, sentinel) {
        auto& image = clip.image;
        image.ints[kOfxImagePropBounds] = {x, y, x + w, y + h};
        image.ints[kOfxImagePropRegionOfDefinition] = image.ints[kOfxImagePropBounds];
        image.ints[kOfxImagePropRowBytes] = {stride * int(sizeof(Pixel))};
        image.pointers[kOfxImagePropData] = {&at(x, y)};
        image.pointers["mockOwner"] = {&clip};
        image.doubles[kOfxImagePropPixelAspectRatio] = {2};
        image.strings[kOfxImageEffectPropPixelDepth] = {kOfxBitDepthFloat};
        image.strings[kOfxImageEffectPropComponents] = {kOfxImageComponentRGBA};
        image.strings[kOfxImageEffectPropPreMultiplication] = {kOfxImageOpaque};
        // Render scale is (0.5, 0.25). Non-square pixels produce a 4x conversion in x.
        clip.rod = {4.0 * x, 4.0 * y, 4.0 * (x + w), 4.0 * (y + h)};
    }

    Pixel& at(int col, int row) {
        const auto base = stride < 0 ? (h - 1) * -stride : 0;
        return data[base + (row - y) * stride + col - x];
    }
};

struct Fixture {
    OfxPlugin& plugin;
    OfxImageEffectStruct instance;
    OfxImageClipStruct& source = instance.clips["Source"];
    OfxImageClipStruct& output = instance.clips["Output"];
    Buffer input, result;
    OfxPropertySetStruct args;

    Fixture(OfxPlugin& p, const OfxImageEffectStruct& descriptor, int width = 8, int height = 4, bool reversed = false)
        : plugin(p), input(source, -4, 6, width, height, !reversed),
          result(output, -4, 6, width, height, reversed) {
        instance.params = descriptor.params;
        for (auto& [name, control] : instance.params.controls) {
            control.value = control.choice ? control.props.ints.at(kOfxParamPropDefault)[0]
                                           : control.props.doubles.at(kOfxParamPropDefault)[0];
        }
        args.doubles[kOfxPropTime] = {3};
        args.doubles[kOfxImageEffectPropRenderScale] = {0.5, 0.25};
        args.strings[kOfxImageEffectPropFieldToRender] = {kOfxImageFieldNone};
        args.ints[kOfxImageEffectPropRenderWindow] = {-4, 6, -4 + width, 6 + height};
        CHECK(action(kOfxActionCreateInstance) == kOfxStatOK);
    }

    ~Fixture() { CHECK(action(kOfxActionDestroyInstance) == kOfxStatOK); }

    OfxStatus action(const char* name, Props out = nullptr) {
        return plugin.mainEntry(name, &instance, &args, out);
    }

    OfxStatus render() {
        instance.polls = 0;
        const auto status = action(kOfxImageEffectActionRender);
        CHECK(source.fetched == source.released && output.fetched == output.released);
        return status;
    }

    OfxParamStruct& control(const char* name) { return instance.params.controls.at(name); }
    void fill(bool flat = false) {
        for (int y = input.y; y < input.y + input.h; ++y) {
            for (int x = input.x; x < input.x + input.w; ++x) {
                const float shade = flat || x < input.x + input.w / 2 ? 0.0625f : 0.4375f;
                input.at(x, y) = {shade, shade, shade, -0.0f};
            }
        }
    }
};

void validate(OfxPlugin& plugin, const OfxImageEffectStruct& descriptor) {
    Fixture first(plugin, descriptor), second(plugin, descriptor, 8, 4, true);
    CHECK(first.control("inputColourSpace").props.strings.at(kOfxParamPropChoiceOption).size() == 7);
    CHECK(first.control("autoStrength").value == 100 && first.control("maxAutoEV").value == 4);
    CHECK(first.control("shadowExclusion").value == 5 && first.control("highlightExclusion").value == 5);
    CHECK(first.control("centreWeighting").value == 50);
    CHECK(first.control("centreWeighting").props.ints.at(kOfxParamPropEnabled)[0] == 0);
    first.control("meteringStrategy").value = 1;
    first.args.strings[kOfxPropName] = {"meteringStrategy"};
    CHECK(first.action(kOfxActionInstanceChanged) == kOfxStatOK);
    CHECK(first.control("centreWeighting").props.ints.at(kOfxParamPropEnabled)[0] == 1);
    CHECK(first.control("shadowExclusion").props.ints.at(kOfxParamPropEnabled)[0] == 0);
    first.control("meteringStrategy").value = 2;
    CHECK(first.action(kOfxActionInstanceChanged) == kOfxStatOK);
    CHECK(first.control("centreWeighting").props.ints.at(kOfxParamPropEnabled)[0] == 0);
    CHECK(first.control("shadowExclusion").props.ints.at(kOfxParamPropEnabled)[0] == 1);

    first.control("meteringStrategy").value = 0;
    first.control("shadowExclusion").value = 99;
    first.control("highlightExclusion").value = 99;
    first.control("inputColourSpace").value = second.control("inputColourSpace").value = 6;
    first.fill();
    second.fill(true);
    second.control("autoStrength").value = 0;
    second.control("compensationEV").rate = 1.0 / 3;
    first.args.doubles[kOfxImageEffectPropRegionOfInterest] = {-12, 24, 0, 36};
    first.args.ints[kOfxImageEffectPropRenderWindow] = {-3, 7, -1, 9};
    OfxPropertySetStruct roi;
    CHECK(first.action(kOfxImageEffectActionGetRegionsOfInterest, &roi) == kOfxStatOK);
    CHECK(roi.doubles.at("OfxImageClipPropRoI_Source") == (std::vector<double>{-16, 24, 16, 40}));
    std::thread another([&] { CHECK(second.render() == kOfxStatOK); });
    CHECK(first.render() == kOfxStatOK);
    another.join();
    CHECK(first.source.request.x1 == -16 && first.source.request.x2 == 16);
    CHECK(first.source.request.y1 == 24 && first.source.request.y2 == 40);
    for (int y = 6; y < 10; ++y) {
        for (int x = -4; x < 7; ++x) { // Includes row padding.
            const auto p = first.result.at(x, y);
            if (x >= -3 && x < -1 && y >= 7 && y < 9) {
                near(p[0], 0.045, 2e-8);
                CHECK(std::signbit(p[3]));
            } else {
                CHECK(p == sentinel);
            }
        }
    }
    CHECK(second.result.at(-4, 6)[0] == 0.125f);
    const auto previous = first.result.data;
    CHECK(first.render() == kOfxStatOK);
    CHECK(std::memcmp(previous.data(), first.result.data.data(), previous.size() * sizeof(Pixel)) == 0);

    std::fill(first.result.data.begin(), first.result.data.end(), sentinel);
    first.source.image.ints[kOfxImagePropBounds] = {-4, 6, 0, 10};
    CHECK(first.render() == kOfxStatFailed);
    CHECK(first.result.at(-3, 7) == sentinel);
    // Even a falsely narrowed image RoD does not override the canonical request.
    first.source.image.ints[kOfxImagePropRegionOfDefinition] = {-4, 6, 0, 10};
    CHECK(first.render() == kOfxStatFailed);
    first.source.image.ints[kOfxImagePropBounds] = {-4, 6, 4, 10};
    first.source.image.ints[kOfxImagePropRegionOfDefinition] = {-4, 6, 4, 10};

    first.source.fetchStatus = kOfxStatFailed;
    CHECK(first.render() == kOfxStatOK);
    CHECK(first.result.at(-3, 7) == Pixel{});
    CHECK(first.result.at(-4, 7) == sentinel);
    first.source.rodStatus = kOfxStatFailed;
    CHECK(first.render() == kOfxStatOK);
    first.source.fetchStatus = kOfxStatOK;
    CHECK(first.render() == kOfxStatFailed);
    first.source.rodStatus = kOfxStatOK;
    first.source.fetchStatus = kOfxStatErrMemory;
    CHECK(first.render() == kOfxStatErrMemory);
    first.source.fetchStatus = kOfxStatOK;
    first.output.fetchStatus = kOfxStatFailed;
    CHECK(first.render() == kOfxStatFailed);
    first.output.fetchStatus = kOfxStatOK;

    std::fill(first.result.data.begin(), first.result.data.end(), sentinel);
    first.instance.abortOn = 3;
    CHECK(first.render() == kOfxStatOK);
    CHECK(first.result.at(-3, 7) == sentinel);
    first.instance.abortOn = 6;
    CHECK(first.render() == kOfxStatOK);
    near(first.result.at(-3, 7)[0], 0.045, 2e-8);
    CHECK(first.result.at(-3, 8) == sentinel);
    first.instance.abortOn = 0;

    // Read animated numeric values at render time, and retain manual EV with max automatic EV zero.
    first.control("maxAutoEV").value = 0;
    first.control("compensationEV").rate = 2.0 / 3;
    CHECK(first.render() == kOfxStatOK);
    CHECK(first.result.at(-3, 7)[0] == 0.25f);
    first.control("compensationEV").rate = 0;
    first.control("inputColourSpace").value = 99; // Safe fallback to DI, with byte identity.
    first.input.at(-3, 7)[1] = std::numeric_limits<float>::quiet_NaN();
    CHECK(first.render() == kOfxStatOK);
    CHECK(std::memcmp(&first.result.at(-3, 7), &first.input.at(-3, 7), sizeof(Pixel)) == 0);
    first.control("compensationEV").value = 200;
    first.control("inputColourSpace").value = 6;
    CHECK(first.render() == kOfxStatOK);
    CHECK(first.result.at(-2, 7)[0] == 256);

    Fixture large(plugin, descriptor, 1024, 768);
    large.control("inputColourSpace").value = 6;
    large.fill(true);
    CHECK(large.render() == kOfxStatOK);
    CHECK(workerCalls == 1);
    for (int y = 6; y < 774; ++y) {
        near(large.result.at(-4, y)[0], 0.18, 1e-8);
        near(large.result.at(1019, y)[0], 0.18, 1e-8);
        CHECK(large.result.at(1020, y) == sentinel);
    }
}

} // namespace

int main(int argc, char** argv) {
    CHECK(argc == 2);
    auto* library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!library) std::cerr << dlerror() << '\n';
    CHECK(library);
    auto count = reinterpret_cast<int (*)()>(dlsym(library, "OfxGetNumberOfPlugins"));
    auto getPlugin = reinterpret_cast<OfxPlugin* (*)(int)>(dlsym(library, "OfxGetPlugin"));
    CHECK(count && count() == 1 && getPlugin && getPlugin(1) == nullptr);
    auto& plugin = *getPlugin(0);
    CHECK(std::strcmp(plugin.pluginApi, kOfxImageEffectPluginApi) == 0);
    OfxHost host{nullptr, fetch};
    plugin.setHost(&host);
    CHECK(plugin.mainEntry(kOfxActionLoad, nullptr, nullptr, nullptr) == kOfxStatOK);
    OfxImageEffectStruct descriptor;
    CHECK(plugin.mainEntry(kOfxActionDescribe, &descriptor, nullptr, nullptr) == kOfxStatOK);
    CHECK(descriptor.props.ints.at(kOfxImageEffectPropSupportsTiles)[0] == 0);
    CHECK(descriptor.props.ints.at(kOfxImageEffectPluginPropHostFrameThreading)[0] == 0);
    CHECK(descriptor.props.strings.at(kOfxImageEffectPropSupportedContexts)[0] == kOfxImageEffectContextFilter);
    CHECK(descriptor.props.strings.at(kOfxImageEffectPropSupportedPixelDepths)[0] == kOfxBitDepthFloat);
    CHECK(plugin.mainEntry(kOfxImageEffectActionDescribeInContext, &descriptor, nullptr, nullptr) == kOfxStatOK);
    for (auto& [name, clip] : descriptor.clips) {
        CHECK(clip.descriptor.ints.at(kOfxImageEffectPropSupportsTiles)[0] == 0);
        CHECK(clip.descriptor.strings.at(kOfxImageEffectPropSupportedComponents)[0] == kOfxImageComponentRGBA);
    }
    validate(plugin, descriptor);
    CHECK(plugin.mainEntry(kOfxActionUnload, nullptr, nullptr, nullptr) == kOfxStatOK);
    CHECK(dlclose(library) == 0);
}
