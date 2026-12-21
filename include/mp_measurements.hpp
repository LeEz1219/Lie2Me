#pragma once

#include "common.hpp"
#include "fmae.hpp"
#include "mp_abi.hpp"
#include <memory>

namespace sl::mp {

// Separate measurement logic from detector execution. Input result arrays
// are borrowed only during process(), allowing tests to inject landmarks.
class Measurements {
public:
    explicit Measurements(bool overlay = true, const std::filesystem::path& expressionModel = {});
    ~Measurements();
    fmae::Device useFmae(const std::filesystem::path& file, bool realtime, Processor processor = Processor::Auto);
    void limitCpuCost();
    Json process(const Frame&, const FaceResult&, const PoseResult&, double poseAge = 0.);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace sl::mp
