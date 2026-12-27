// The Plugin implementation: the canonical hosting sequence of the SDK's PlugProvider
// sample (create, initialize both halves, setComponentHandler, connect the connection
// points), then stereo busses, setActive, setupProcessing and setProcessing.

#include "host.hpp"

#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <utility>

#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/vst/hosting/connectionproxy.h"
#include "public.sdk/source/vst/hosting/eventlist.h"
// The SDK header declares virtual destructors in final classes, which -Wall flags.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunnecessary-virtual-specifier"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#pragma clang diagnostic pop
#include "pluginterfaces/base/funknownimpl.h"
#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/vstspeaker.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/utility/stringconvert.h"

using namespace Steinberg;
using namespace Vst;

// StringConvert is Steinberg::Vst::StringConvert in the 3.7.11 zip this tree was
// written against (already in scope through the using-directives above) and
// VST3::StringConvert in the GitHub checkout of the release, where the Vst namespace
// never had it. The zip carries public.sdk/source/common/commonstringconvert.*, the
// checkout does not: ask for that file to tell the two apart. Qualifying the call as
// VST3:: would work on both but goes through the zip's deprecated alias, which warns.
#if !__has_include("public.sdk/source/common/commonstringconvert.h")
namespace StringConvert = VST3::StringConvert;
#endif

namespace {

// Keep in sync with the CLI's --block bound (main.cpp).
constexpr int kMaxBlockSize = 65536;

// The harness's own IComponentHandler, after the simple reference implementation in
// the SDK's editorhost sample: Aalto may call performEdit while it renders, and the
// host answers kNotImplemented while keeping its reference count high enough that the
// plugin can never destroy it.
class ComponentHandler : public IComponentHandler {
public:
    tresult PLUGIN_API beginEdit(ParamID /*id*/) override
    {
        return kNotImplemented;
    }
    tresult PLUGIN_API performEdit(ParamID /*id*/, ParamValue /*valueNormalized*/) override
    {
        return kNotImplemented;
    }
    tresult PLUGIN_API endEdit(ParamID /*id*/) override
    {
        return kNotImplemented;
    }
    tresult PLUGIN_API restartComponent(int32 /*flags*/) override
    {
        return kNotImplemented;
    }

private:
    tresult PLUGIN_API queryInterface(const TUID /*_iid*/, void** /*obj*/) override
    {
        return kNoInterface;
    }
    // The plugin's release must not destroy this class.
    uint32 PLUGIN_API addRef() override
    {
        return 1000;
    }
    uint32 PLUGIN_API release() override
    {
        return 1000;
    }
};

[[noreturn]] void fail(const std::string& what)
{
    throw std::runtime_error(what);
}

void expectOk(tresult result, const char* what)
{
    if (result != kResultOk)
        fail(std::string(what) + " failed with result " + std::to_string(result));
}

} // namespace

namespace harness {

struct Plugin::Impl {
    VST3::Hosting::Module::Ptr module;
    HostApplication hostApp;
    ComponentHandler handler;

    IPtr<IComponent> component;
    IPtr<IEditController> controller;
    IPtr<IAudioProcessor> processor;
    IPtr<ConnectionProxy> componentCP;
    IPtr<ConnectionProxy> controllerCP;

    EventList events;
    ParameterChanges paramChanges;
    ProcessData data;
    AudioBusBuffers inBus;
    std::vector<AudioBusBuffers> outBusses;          // one AudioBusBuffers per output bus
    std::vector<std::vector<Sample32*>> outChannels; // per bus: channel pointers
    std::vector<std::vector<Sample32>> outBuffers;   // per bus: de-interleaved samples
    std::vector<Sample32*> inChannelPtrs;
    std::vector<Sample32> inBuffer; // de-interleaved silence, channels * block
    ProcessContext context{};       // zeroed: every field the plugin reads is valid

    struct ParamPoint {
        ParamID id;
        ParamValue normalized;
    };
    std::vector<ParamPoint> pendingParams; // delivered through IParameterChanges at the
                                           // next process call
    std::vector<Event> pendingEvents;
    int64_t totalFrames = 0;
    int channels = 2;
    int blockSize = 0; // the stride of the de-interleaved channel buffers
    bool active = false;
    bool processing = false;

    ~Impl()
    {
        shutdown();
    }

    void shutdown()
    {
        // The reverse order of the setup.
        if (processor && processing)
            processor->setProcessing(false);
        if (component && active)
            component->setActive(false);
        processing = false;
        active = false;

        if (componentCP)
            componentCP->disconnect();
        if (controllerCP)
            controllerCP->disconnect();
        componentCP.reset();
        controllerCP.reset();

        // PlugProvider::terminatePlugin: terminate the component and the controller, but
        // only once when the controller lives inside the component.
        bool controllerIsComponent = false;
        if (component) {
            controllerIsComponent =
                FUnknownPtr<IEditController>(component).getInterface() != nullptr;

            if (auto plugBase = U::cast<IPluginBase>(component))
                plugBase->terminate();
        }
        if (controller && !controllerIsComponent) {
            if (auto plugBase = U::cast<IPluginBase>(controller))
                plugBase->terminate();
        }
        component.reset();
        controller.reset();
        processor.reset();
        module.reset(); // runs the bundle's bundleExit
    }
};

Plugin::Plugin(const std::string& bundle) : impl_(new Impl)
{
    std::string error;
    impl_->module = VST3::Hosting::Module::create(bundle, error);
    if (!impl_->module)
        fail("cannot load bundle '" + bundle + "': " + error);

    const auto& factory = impl_->module->getFactory();
    // classInfos () returns by value: copy the class, never point into the temporary.
    bool audioClassFound = false;
    VST3::Hosting::ClassInfo audioClass;
    for (auto& info : factory.classInfos()) {
        if (info.category() == "Audio Module Class") {
            audioClass = info;
            audioClassFound = true;
            break;
        }
    }
    if (!audioClassFound)
        fail("no Audio Module Class in '" + bundle + "'");

    // 1. Create the component and the controller (PlugProvider::setupPlugin).
    impl_->component = factory.createInstance<IComponent>(audioClass.ID());
    if (!impl_->component)
        fail("cannot create the component of '" + bundle + "'");
    if (auto plugBase = U::cast<IPluginBase>(impl_->component)) {
        // 2. Initialize both halves with the host context.
        expectOk(plugBase->initialize(&impl_->hostApp), "component initialize");
    }
    else
        fail("the component does not implement IPluginBase");

    // The controller, in PlugProvider's order: first ask the component itself — a united
    // plugin carries its controller (Aalto 2 does, and each extra createInstance makes a
    // second wrapper instance with its own process state). Only a split plugin is asked
    // for its controller class id.
    bool controllerIsComponent = false;
    if (auto inlineController = U::cast<IEditController>(impl_->component)) {
        impl_->controller = inlineController;
        controllerIsComponent = true;
    }
    else {
        TUID controllerCID;
        if (impl_->component->getControllerClassId(controllerCID) == kResultTrue)
            impl_->controller = factory.createInstance<IEditController>(VST3::UID(controllerCID));
        if (!impl_->controller)
            fail("no edit controller for '" + bundle + "'");
        // The controller's single initialize: the component is already running.
        if (auto plugBase = U::cast<IPluginBase>(impl_->controller))
            expectOk(plugBase->initialize(&impl_->hostApp), "controller initialize");
        else
            fail("the controller does not implement IPluginBase");
    }

    // 3. setComponentHandler.
    impl_->controller->setComponentHandler(&impl_->handler);

    // 4. Connect both IConnectionPoints (PlugProvider::connectComponents). For a united
    // component there is nothing to connect, so PlugProvider skips it — and Aalto does
    // not implement IConnectionPoint at all.
    if (!controllerIsComponent) {
        auto compICP = U::cast<IConnectionPoint>(impl_->component);
        auto contrICP = U::cast<IConnectionPoint>(impl_->controller);
        if (!compICP || !contrICP)
            fail("component or controller has no IConnectionPoint");
        impl_->componentCP = owned(new ConnectionProxy(compICP));
        impl_->controllerCP = owned(new ConnectionProxy(contrICP));
        if (impl_->componentCP->connect(contrICP) != kResultTrue)
            fail("cannot connect the component with the controller");
        if (impl_->controllerCP->connect(compICP) != kResultTrue)
            fail("cannot connect the controller with the component");
    }
}

Plugin::~Plugin() = default;

std::vector<ParamInfo> Plugin::params() const
{
    std::vector<ParamInfo> result;
    IEditController* controller = impl_->controller;
    if (!controller)
        fail("params before the plugin is loaded");
    int32 count = controller->getParameterCount();
    result.reserve(static_cast<size_t>(count));
    for (int32 index = 0; index < count; ++index) {
        ParameterInfo info;
        expectOk(controller->getParameterInfo(index, info), "getParameterInfo");
        ParamInfo row;
        row.id = info.id;
        row.title = StringConvert::convert(std::u16string(info.title));
        row.normalized = controller->getParamNormalized(info.id);
        row.plain = controller->normalizedParamToPlain(info.id, row.normalized);
        result.push_back(row);
    }
    return result;
}

void Plugin::setNormalized(uint32_t id, double v)
{
    if (!impl_->controller)
        fail("setNormalized before the plugin is loaded");
    impl_->controller->setParamNormalized(id, v);
    impl_->pendingParams.push_back({id, v});
}

void Plugin::setPlain(uint32_t id, double v)
{
    if (!impl_->controller)
        fail("setPlain before the plugin is loaded");
    setNormalized(id, impl_->controller->plainParamToNormalized(id, v));
}

void Plugin::prepare(double sampleRate, int blockSize)
{
    if (!std::isfinite(sampleRate) || !(sampleRate > 0.0) ||
        std::trunc(sampleRate) != sampleRate ||
        sampleRate > static_cast<double>(std::numeric_limits<int32_t>::max()))
        fail(
            "prepare needs a whole sample rate from 1 to 2147483647, got " +
            std::to_string(sampleRate)
        );
    if (blockSize < 1 || blockSize > kMaxBlockSize)
        fail(
            "prepare needs a block size from 1 to " + std::to_string(kMaxBlockSize) +
            ", got " + std::to_string(blockSize)
        );

    IComponent* component = impl_->component;
    impl_->processor = U::cast<IAudioProcessor>(impl_->component);
    if (!impl_->processor)
        fail("the component does not implement IAudioProcessor");
    IAudioProcessor* processor = impl_->processor;

    // 5. Stereo in and out. The arrangement is requested first, so the bus counts below
    // reflect what the plugin settled on. A plugin that rejects the arrangement keeps its
    // default busses; setBusArrangements answers kResultFalse for that.
    SpeakerArrangement inArr = SpeakerArr::kStereo;
    SpeakerArrangement outArr = SpeakerArr::kStereo;
    processor->setBusArrangements(&inArr, 1, &outArr, 1);

    int32 inputBusses = component->getBusCount(kAudio, kInput);
    int32 outputBusses = component->getBusCount(kAudio, kOutput);
    int32 eventBusses = component->getBusCount(kEvent, kInput);
    if (eventBusses > 0) {
        // The note bus: make sure it is active (busses are active by default, but the
        // plugin decides the default, so ask).
        component->activateBus(kEvent, kInput, 0, true);
    }
    if (outputBusses < 1)
        fail("the plugin has no audio output bus");
    BusInfo inInfo, outInfo;
    int32 inChannels = 0;
    if (inputBusses > 0) {
        expectOk(component->getBusInfo(kAudio, kInput, 0, inInfo), "getBusInfo input");
        inChannels = inInfo.channelCount;
        if (inChannels != 2)
            fail("input bus 0 is not stereo (" + std::to_string(inChannels) + " channels)");
        component->activateBus(kAudio, kInput, 0, true); // busses are active by default
    }
    expectOk(component->getBusInfo(kAudio, kOutput, 0, outInfo), "getBusInfo output");
    int32 outChannels = outInfo.channelCount;
    if (outChannels != 2)
        fail("output bus 0 is not stereo (" + std::to_string(outChannels) + " channels)");
    impl_->channels = outChannels;
    component->activateBus(kAudio, kOutput, 0, true);

    // 6. setupProcessing: 32-bit float, the given rate, the given block, non-realtime.
    // The standard host order is canProcessSampleSize and setupProcessing BEFORE
    // setActive: the CLAP wrapper of Aalto 2 configures its plugin from the process
    // setup when it activates, and with the reverse order the first process call is
    // swallowed along with its note events.
    if (processor->canProcessSampleSize(kSample32) != kResultOk)
        fail("the plugin cannot process 32-bit float");
    ProcessSetup setup;
    setup.processMode = kRealtime;
    setup.symbolicSampleSize = kSample32;
    setup.maxSamplesPerBlock = blockSize;
    setup.sampleRate = sampleRate;
    expectOk(processor->setupProcessing(setup), "setupProcessing");

    // 7. setActive(true).
    expectOk(component->setActive(true), "setActive true");
    impl_->active = true;

    // 8. setProcessing(true).
    expectOk(processor->setProcessing(true), "setProcessing true");
    impl_->processing = true;
    impl_->blockSize = blockSize;

    // Buffers and the process call's fixed fields: every declared output bus gets real
    // buffers (the VST3 host contract), and the WAV comes out of bus 0.
    impl_->inBuffer.assign(static_cast<size_t>(inChannels) * blockSize, 0.f);
    impl_->inChannelPtrs.assign(static_cast<size_t>(inChannels), nullptr);
    for (int32 ch = 0; ch < inChannels; ++ch)
        impl_->inChannelPtrs[ch] = impl_->inBuffer.data() + static_cast<size_t>(ch) * blockSize;

    impl_->outBusses.resize(static_cast<size_t>(outputBusses));
    impl_->outChannels.resize(static_cast<size_t>(outputBusses));
    impl_->outBuffers.resize(static_cast<size_t>(outputBusses));
    for (int32 bus = 0; bus < outputBusses; ++bus) {
        BusInfo info;
        expectOk(component->getBusInfo(kAudio, kOutput, bus, info), "getBusInfo output");
        const int32 channels = info.channelCount;
        auto& buffers = impl_->outBuffers[static_cast<size_t>(bus)];
        auto& channelPtrs = impl_->outChannels[static_cast<size_t>(bus)];
        buffers.assign(static_cast<size_t>(channels) * blockSize, 0.f);
        channelPtrs.assign(static_cast<size_t>(channels), nullptr);
        for (int32 ch = 0; ch < channels; ++ch)
            channelPtrs[static_cast<size_t>(ch)] =
                buffers.data() + static_cast<size_t>(ch) * blockSize;
        impl_->outBusses[static_cast<size_t>(bus)].numChannels = channels;
        impl_->outBusses[static_cast<size_t>(bus)].silenceFlags = 0;
        impl_->outBusses[static_cast<size_t>(bus)].channelBuffers32 = channelPtrs.data();
    }

    auto& data = impl_->data;
    data.processMode = kRealtime;
    data.symbolicSampleSize = kSample32;
    data.numInputs = inputBusses > 0 ? 1 : 0;
    data.numOutputs = outputBusses;
    data.inputs = inputBusses > 0 ? &impl_->inBus : nullptr;
    data.outputs = impl_->outBusses.data();
    if (inputBusses > 0) {
        impl_->inBus.numChannels = inChannels;
        impl_->inBus.silenceFlags = 0;
        impl_->inBus.channelBuffers32 = impl_->inChannelPtrs.data();
    }
    data.inputParameterChanges = &impl_->paramChanges;
    data.outputParameterChanges = nullptr;
    data.inputEvents = &impl_->events;
    data.outputEvents = nullptr;
    data.processContext = &impl_->context;

    auto& context = impl_->context;
    context.state = ProcessContext::kPlaying;
    context.sampleRate = sampleRate;
}

void Plugin::noteOn(int pitch, double velocity, int atFrame)
{
    Event event;
    std::memset(&event, 0, sizeof(event));
    event.busIndex = 0;
    event.sampleOffset = atFrame;
    event.type = Event::kNoteOnEvent;
    event.noteOn.channel = 0;
    event.noteOn.pitch = static_cast<int16>(pitch);
    event.noteOn.tuning = 0.f;
    event.noteOn.velocity = static_cast<float>(velocity);
    event.noteOn.length = -1;
    event.noteOn.noteId = -1;
    impl_->pendingEvents.push_back(event);
}

void Plugin::process(int frames, float* stereoOut)
{
    auto& impl = *impl_;
    if (!impl.processing)
        fail("process before prepare");
    if (frames < 1 || frames > impl.blockSize)
        fail(
            "process needs a frame count from 1 to the prepared block size (" +
            std::to_string(impl.blockSize) + "), got " + std::to_string(frames)
        );
    if (!stereoOut)
        fail("process needs a non-null stereo output buffer");

    // Deliver the note events and the parameter changes queued since the last block.
    impl.events.clear();
    for (auto& event : impl.pendingEvents) {
        Event copy = event;
        expectOk(impl.events.addEvent(copy), "addEvent");
    }
    impl.pendingEvents.clear();

    impl.paramChanges.clearQueue();
    int32 queueIndex = -1;
    for (const auto& point : impl.pendingParams) {
        if (auto* queue = impl.paramChanges.addParameterData(point.id, queueIndex)) {
            int32 index = -1;
            expectOk(queue->addPoint(0, point.normalized, index), "addPoint (parameter)");
        }
    }
    impl.pendingParams.clear();

    impl.context.projectTimeSamples = impl.totalFrames;
    impl.data.numSamples = frames;
    expectOk(impl.processor->process(impl.data), "process");

    // The WAV comes out of output bus 0, the main bus.
    const int channels = impl.channels;
    const size_t stride = static_cast<size_t>(impl.blockSize);
    const auto& bus0 = impl.outBuffers[0];
    for (int frame = 0; frame < frames; ++frame)
        for (int ch = 0; ch < channels; ++ch)
            stereoOut[static_cast<size_t>(frame) * channels + ch] =
                bus0[static_cast<size_t>(ch) * stride + frame];

    impl.totalFrames += frames;
}

void Plugin::saveState(const std::string& path)
{
    MemoryStream stream;
    expectOk(impl_->component->getState(&stream), "getState");
    std::ofstream out(path, std::ios::binary);
    if (!out)
        fail("cannot write '" + path + "'");
    out.write(stream.getData(), stream.getSize());
    if (!out)
        fail("cannot write '" + path + "'");
}

void Plugin::loadState(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        fail("cannot read '" + path + "'");
    std::vector<char> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    // MemoryStream reuses the buffer without owning it; it must not write to it, so the
    // const of the vector's storage is cast away for the constructor.
    MemoryStream stream(const_cast<char*>(data.data()), static_cast<TSize>(data.size()));
    // The component first, then the controller (the canonical host order).
    expectOk(impl_->component->setState(&stream), "setState");
    expectOk(stream.seek(0, IBStream::kIBSeekSet, nullptr), "rewind state stream");
    expectOk(impl_->controller->setComponentState(&stream), "setComponentState");
}

} // namespace harness
