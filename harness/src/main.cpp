// The command line of aalto2_harness:
//
//   aalto2_harness info <bundle>
//   aalto2_harness params <bundle>
//   aalto2_harness render <bundle> --out f.wav [--seconds s] [--rate hz] [--block n]
//       [--note p:v] [--plain k=v[@seconds]]... [--norm k=v[@seconds]]...
//       [--save-state f] [--load-state f]
//   aalto2_harness stats f.wav
//   aalto2_harness compare a.wav b.wav
//   aalto2_harness tone f.wav --freq hz
//
// Machine-readable output: `params` is one TSV line per parameter, `stats`, `compare`
// and `tone` are one JSON object each, `info` is text. Errors go to stderr and the
// exit code is non-zero on any failure.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <limits>
#include <string>
#include <vector>

#include "analysis.hpp"
#include "host.hpp"
#include "public.sdk/source/vst/hosting/module.h"
#include "wav.hpp"

namespace {

constexpr double kDefaultSeconds = 2.0;
constexpr double kDefaultRate = 48000.0;
constexpr int kDefaultBlock = 64;
constexpr int kDefaultNote = 69;
constexpr double kDefaultVelocity = 0.8;
constexpr int kMaxBlock = 65536;

int usage(const char* message = nullptr)
{
    if (message)
        std::fprintf(stderr, "aalto2_harness: %s\n", message);
    std::fprintf(
        stderr, "usage:\n"
                "  aalto2_harness info <bundle>\n"
                "  aalto2_harness params <bundle> [--load-state f]\n"
                "  aalto2_harness render <bundle> --out f.wav [--seconds s] [--rate hz]\n"
                "      [--block n] [--note p:v] [--plain k=v[@seconds]]... "
                "[--norm k=v[@seconds]]...\n"
                "      [--save-state f] [--load-state f]\n"
                "  aalto2_harness stats f.wav\n"
                "  aalto2_harness compare a.wav b.wav\n"
                "  aalto2_harness tone f.wav --freq hz\n"
    );
    return 2;
}

[[noreturn]] void fail(const std::string& what)
{
    throw std::runtime_error(what);
}

std::string nextValue(int argc, char** argv, int& i, const char* flag)
{
    if (i + 1 >= argc)
        fail(std::string(flag) + " needs a value");
    return argv[++i];
}

double parseNumber(const std::string& text, const char* what)
{
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || *end != '\0')
        fail(std::string(what) + " is not a number: '" + text + "'");
    if (!std::isfinite(value))
        fail(std::string(what) + " is not a finite number: '" + text + "'");
    return value;
}

// --- parameter lookup ---------------------------------------------------------

/// A parameter addressed by --plain/--norm: an exact title match wins; otherwise `key`
/// must be a substring of exactly one title; otherwise the command fails and lists the
/// candidates.
uint32_t resolveParam(const std::vector<harness::ParamInfo>& params, const std::string& key)
{
    std::vector<const harness::ParamInfo*> candidates;
    for (const auto& p : params) {
        if (p.title == key)
            return p.id;
        if (p.title.find(key) != std::string::npos)
            candidates.push_back(&p);
    }
    std::string message;
    if (candidates.size() == 1)
        return candidates.front()->id;
    if (candidates.empty()) {
        message = "no parameter matches '" + key + "', candidates:";
        for (const auto& p : params)
            message += "\n  " + p.title;
    }
    else {
        message = "parameter key '" + key + "' is ambiguous, candidates:";
        for (const auto* p : candidates)
            message += "\n  " + p->title;
    }
    fail(message);
}

struct Change {
    std::string key;
    uint32_t id = 0;
    double value = 0.0;
    bool normalized = false; // --norm, else --plain
    double seconds = 0.0;    // the value applies at the first block starting at or after this
    bool done = false;
};

// --- commands -----------------------------------------------------------------

int cmdInfo(const std::string& bundle)
{
    std::string error;
    auto module = VST3::Hosting::Module::create(bundle, error);
    if (!module)
        fail("cannot load bundle '" + bundle + "': " + error);
    const auto& factory = module->getFactory();
    const auto factoryInfo = factory.info();
    std::printf("vendor: %s\n", factoryInfo.vendor().c_str());
    std::printf("url: %s\n", factoryInfo.url().c_str());
    for (const auto& info : factory.classInfos()) {
        std::printf(
            "class: %s\t%s\t%s\t%s\t%s\n", info.category().c_str(), info.name().c_str(),
            info.ID().toString().c_str(), info.vendor().c_str(), info.version().c_str()
        );
    }
    return 0;
}

int cmdParams(int argc, char** argv)
{
    const std::string bundle = argv[2];
    std::string loadPath;
    for (int arg = 3; arg < argc; ++arg) {
        const std::string flag = argv[arg];
        if (flag == "--load-state")
            loadPath = nextValue(argc, argv, arg, flag.c_str());
        else
            return usage(("unknown flag '" + flag + "'").c_str());
    }
    harness::Plugin plugin(bundle);
    if (!loadPath.empty())
        plugin.loadState(loadPath); // the TSV then lists the values as loaded
    for (const auto& p : plugin.params())
        std::printf("%u\t%s\t%.17g\t%.17g\n", p.id, p.title.c_str(), p.normalized, p.plain);
    return 0;
}

int cmdRender(int argc, char** argv)
{
    const std::string bundle = argv[2];
    int arg = 3;
    std::string outPath, savePath, loadPath;
    double seconds = kDefaultSeconds;
    double rate = kDefaultRate;
    int block = kDefaultBlock;
    int note = kDefaultNote;
    double velocity = kDefaultVelocity;
    std::vector<Change> changes;
    for (; arg < argc; ++arg) {
        const std::string flag = argv[arg];
        if (flag == "--out")
            outPath = nextValue(argc, argv, arg, flag.c_str());
        else if (flag == "--seconds")
            seconds = parseNumber(nextValue(argc, argv, arg, flag.c_str()), "--seconds");
        else if (flag == "--rate")
            rate = parseNumber(nextValue(argc, argv, arg, flag.c_str()), "--rate");
        else if (flag == "--block") {
            const double value = parseNumber(nextValue(argc, argv, arg, flag.c_str()), "--block");
            if (!(value >= 1.0) || value > static_cast<double>(kMaxBlock) ||
                std::trunc(value) != value)
                fail(
                    "--block must be a whole number from 1 to " + std::to_string(kMaxBlock)
                );
            block = static_cast<int>(value);
        }
        else if (flag == "--note") {
            const std::string value = nextValue(argc, argv, arg, flag.c_str());
            const auto colon = value.find(':');
            if (colon == std::string::npos)
                fail("--note needs pitch:velocity, got '" + value + "'");
            const double pitch = parseNumber(value.substr(0, colon), "--note pitch");
            if (!(pitch >= 0.0) || pitch > 127.0 || std::trunc(pitch) != pitch)
                fail("--note pitch must be a whole MIDI note from 0 to 127");
            note = static_cast<int>(pitch);
            velocity = parseNumber(value.substr(colon + 1), "--note velocity");
            if (std::fabs(velocity) > static_cast<double>(std::numeric_limits<float>::max()))
                fail("--note velocity is too large to fit a 32-bit float");
        }
        else if (flag == "--plain" || flag == "--norm") {
            const std::string value = nextValue(argc, argv, arg, flag.c_str());
            const auto equals = value.find('=');
            if (equals == std::string::npos)
                fail(std::string(flag) + " needs key=value, got '" + value + "'");
            Change change;
            change.key = value.substr(0, equals);
            std::string number = value.substr(equals + 1);
            const auto at = number.find('@');
            if (at != std::string::npos) {
                change.seconds = parseNumber(number.substr(at + 1), "@seconds");
                number = number.substr(0, at);
            }
            change.value = parseNumber(number, flag.c_str());
            change.normalized = flag == "--norm";
            changes.push_back(change);
        }
        else if (flag == "--save-state")
            savePath = nextValue(argc, argv, arg, flag.c_str());
        else if (flag == "--load-state")
            loadPath = nextValue(argc, argv, arg, flag.c_str());
        else
            return usage(("unknown flag '" + flag + "'").c_str());
    }
    if (outPath.empty())
        fail("render needs --out");
    if (!(seconds > 0.0))
        fail("--seconds must be a finite positive number");
    if (!(rate > 0.0) || std::trunc(rate) != rate ||
        rate > static_cast<double>(std::numeric_limits<int32_t>::max()))
        fail("--rate must be a whole positive number no greater than 2147483647");
    const double frameEstimate = seconds * rate;
    if (!std::isfinite(frameEstimate) ||
        frameEstimate >= static_cast<double>(std::numeric_limits<long long>::max()))
        fail("render is too long: --seconds times --rate does not fit a frame count");
    const long long totalFrames = std::llround(frameEstimate);
    if (totalFrames < 1)
        fail("--seconds is too short to render one frame at --rate");
    if (static_cast<uint64_t>(totalFrames) >
        static_cast<uint64_t>(std::numeric_limits<size_t>::max() / (2u * sizeof(float))))
        fail("render is too long: the output sample buffer does not fit in memory");

    harness::Plugin plugin(bundle);
    if (!loadPath.empty())
        plugin.loadState(loadPath);

    const auto params = plugin.params();
    for (auto& change : changes)
        change.id = resolveParam(params, change.key);

    plugin.prepare(rate, block);

    std::vector<float> samples;
    samples.reserve(static_cast<size_t>(totalFrames) * 2u);

    // The CLAP wrapper under Aalto 2 swallows the plugin's first process call, note
    // events included, so render one silent block first and throw it away. A real host
    // runs empty blocks between instantiation and the first note; this is that warm-up.
    // The note then starts at frame 0 of the frames below, as the default render says.
    {
        std::vector<float> warm(static_cast<size_t>(block) * 2u);
        plugin.process(block, warm.data());
    }

    // The note runs from frame 0 to the end; there is no note-off.
    plugin.noteOn(note, velocity, 0);

    long long frame = 0;
    while (frame < totalFrames) {
        // A --plain/--norm value with @seconds applies at the first block that starts at
        // or after that time; without @seconds it applies before processing starts.
        for (auto& change : changes) {
            if (!change.done && static_cast<double>(frame) >= change.seconds * rate - 1e-9) {
                if (change.normalized)
                    plugin.setNormalized(change.id, change.value);
                else
                    plugin.setPlain(change.id, change.value);
                change.done = true;
            }
        }
        const int chunk = static_cast<int>(std::min<long long>(block, totalFrames - frame));
        std::vector<float> blockOut(static_cast<size_t>(chunk) * 2u);
        plugin.process(chunk, blockOut.data());
        samples.insert(samples.end(), blockOut.begin(), blockOut.end());
        frame += chunk;
    }

    if (!savePath.empty())
        plugin.saveState(savePath);

    harness::wav::write(outPath, samples, 2, static_cast<int32_t>(rate));
    return 0;
}

int cmdStats(const std::string& path)
{
    const auto file = harness::wav::read(path);
    const auto s = harness::analysis::stats(file.samples, file.channels);
    std::printf(
        "{\"frames\": %lld, \"peak\": %.17g, \"rms\": %.17g, "
        "\"first_nonzero\": %lld, \"nonfinite\": %lld}\n",
        s.frames, s.peak, s.rms, s.first_nonzero, s.nonfinite
    );
    return 0;
}

int cmdCompare(const std::string& pathA, const std::string& pathB)
{
    const auto a = harness::wav::read(pathA);
    const auto b = harness::wav::read(pathB);
    if (a.channels != b.channels || a.sampleRate != b.sampleRate || a.frames() != b.frames())
        fail("cannot compare '" + pathA + "' and '" + pathB + "': the files differ in shape");
    const auto d = harness::analysis::compare(a.samples, b.samples);
    std::printf(
        "{\"max_abs_diff\": %.17g, \"num_diff\": %lld, \"nonfinite_diff\": %lld}\n",
        d.max_abs_diff, d.num_diff, d.nonfinite_diff
    );
    return 0;
}

int cmdTone(int argc, char** argv)
{
    const std::string path = argv[2];
    int arg = 3;
    bool freqSeen = false;
    double freq = 0.0;
    for (; arg < argc; ++arg) {
        const std::string flag = argv[arg];
        if (flag == "--freq") {
            freq = parseNumber(nextValue(argc, argv, arg, flag.c_str()), "--freq");
            freqSeen = true;
        }
        else
            return usage(("unknown flag '" + flag + "'").c_str());
    }
    if (!freqSeen)
        fail("tone needs --freq");
    const auto file = harness::wav::read(path);
    const double amplitude =
        harness::analysis::goertzelAmplitude(file.samples, file.channels, file.sampleRate, freq);
    std::printf("{\"amplitude\": %.17g}\n", amplitude);
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
        return usage();
    const std::string command = argv[1];
    try {
        if (command == "info" && argc == 3)
            return cmdInfo(argv[2]);
        if (command == "params" && argc >= 3)
            return cmdParams(argc, argv);
        if (command == "render" && argc >= 4)
            return cmdRender(argc, argv);
        if (command == "stats" && argc == 3)
            return cmdStats(argv[2]);
        if (command == "compare" && argc == 4)
            return cmdCompare(argv[2], argv[3]);
        if (command == "tone" && argc >= 4)
            return cmdTone(argc, argv);
        return usage(("unknown command or wrong number of arguments: " + command).c_str());
    }
    catch (const std::exception& e) {
        std::fprintf(stderr, "aalto2_harness: %s\n", e.what());
        return 1;
    }
}
