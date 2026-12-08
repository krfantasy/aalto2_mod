// Offline VST3 host: loads a bundle, keeps the component and its edit controller
// connected, and renders note events to interleaved stereo floats.
//
// The host never opens an editor. All failures throw std::runtime_error with a
// message meant for the harness's stderr.

#ifndef HARNESS_HOST_HPP
#define HARNESS_HOST_HPP

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace harness {

struct ParamInfo {
    uint32_t id;
    std::string title;
    double normalized, plain;
};

class Plugin { // loads a VST3 bundle, never opens an editor
public:
    explicit Plugin(const std::string& bundle);
    ~Plugin();

    std::vector<ParamInfo> params() const;
    void setPlain(uint32_t id, double v);
    void setNormalized(uint32_t id, double v);
    void prepare(double sampleRate, int blockSize);
    void noteOn(int pitch, double velocity, int atFrame);
    void process(int frames, float* stereoOut);
    void saveState(const std::string& path);
    void loadState(const std::string& path);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace harness

#endif // HARNESS_HOST_HPP
