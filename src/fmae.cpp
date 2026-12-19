#include "fmae.hpp"
#include "cpu.hpp"
#include "fmae_weights.hpp"
#include "util.hpp"
#include <ggml/ggml-cpp.h>
#if defined(_WIN32)
#include <windows.h>
#elif !defined(__APPLE__)
#include <dlfcn.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace sl::fmae {
namespace {
using Tensor = ggml_tensor*;
namespace fs = std::filesystem;

ggml_backend_reg_t registry(bool gpu) {
    // All registry writes are serialized. Dynamic backends live beside our
    // runtime, never in a user-supplied search directory or the working directory.
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    auto load = [](bool graphics) -> ggml_backend_reg_t {
#if defined(__APPLE__)
        // The arm64 build links both ggml backends at build time.
        return ggml_backend_reg_by_name(graphics ? "MTL" : "CPU");
#elif defined(_WIN32)
        std::wstring path(32768, L'\0');
        auto size = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
        if (!size || size >= path.size()) return nullptr;
        path.resize(size);
        const auto dir = fs::path(path).parent_path();
        auto loadDll = [&](const wchar_t* name) {
            const auto utf8 = (dir / name).u8string();
            return ggml_backend_load(reinterpret_cast<const char*>(utf8.c_str()));
        };
        if (graphics) return loadDll(L"ggml-vulkan.dll");
        // Windows checks OS support for AVX state. ggml checks the variant's
        // CPUID requirements before calling its backend initialization code.
        if (IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE)) {
            if (auto fast = loadDll(L"ggml-cpu-haswell.dll")) return fast;
        }
        return loadDll(L"ggml-cpu.dll");
#else
        Dl_info origin{};
        if (!dladdr(reinterpret_cast<void*>(&ggml_backend_load), &origin) || !origin.dli_fname)
            return nullptr;
        auto dir = fs::path(origin.dli_fname).parent_path();
        if (!dir.is_absolute()) return nullptr;
        return ggml_backend_load((dir / (graphics ? "libggml-vulkan.so" : "libggml-cpu.so")).c_str());
#endif
    };
    if (gpu) {
        static auto graphics = load(true);
        return graphics;
    }
    static auto cpu = load(false);
    return cpu;
}

struct Adapter {
    ggml_backend_dev_t handle;
    Processor kind;
};

// Present and run devices from the very same registry. Device discovery
// doesn't initialize compute graphs or allocate model weights.
std::vector<Adapter> adapters(bool gpu) {
    std::vector<Adapter> devices;
    auto reg = registry(gpu);
    if (!reg) return devices;
    for (size_t i = 0; i < ggml_backend_reg_dev_count(reg); ++i) {
        auto dev = ggml_backend_reg_dev_get(reg, i);
        const auto type = ggml_backend_dev_type(dev);
        if (!gpu) {
            if (type == GGML_BACKEND_DEVICE_TYPE_CPU) devices.push_back({dev, Processor::Cpu});
            continue;
        }
        if (type != GGML_BACKEND_DEVICE_TYPE_IGPU && type != GGML_BACKEND_DEVICE_TYPE_GPU) continue;
        // A forced Vulkan software adapter can be reported as a dedicated GPU.
        std::string_view name = ggml_backend_dev_description(dev);
        if (name.starts_with("llvmpipe") || name.starts_with("SwiftShader")) continue;
#ifdef __APPLE__
        // M-series Metal reports GPU, even though it uses unified memory.
        devices.push_back({dev, Processor::Integrated});
#else
        devices.push_back({dev, type == GGML_BACKEND_DEVICE_TYPE_IGPU ?
                                 Processor::Integrated : Processor::Discrete});
#endif
    }
    return devices;
}

ggml_backend_ptr backend(Adapter adapter) {
    if (adapter.kind != Processor::Cpu) {
        size_t available = 0, total = 0;
        ggml_backend_dev_memory(adapter.handle, &available, &total);
        if (available < weightBytes + 384ULL * 1024 * 1024) return {};
    }
    ggml_backend_ptr result(ggml_backend_dev_init(adapter.handle, nullptr));
    if (result && adapter.kind == Processor::Cpu) {
        auto threads = reinterpret_cast<ggml_backend_set_n_threads_t>(
            ggml_backend_reg_get_proc_address(registry(false), "ggml_backend_set_n_threads"));
        if (threads) threads(result.get(), std::min(6, availableProcessors()));
    }
    return result;
}

ggml_context_ptr context() {
    ggml_context_ptr ctx(ggml_init({4 * 1024 * 1024, nullptr, true}));
    if (!ctx) throw std::runtime_error("Cannot initialize FMAE graph.");
    return ctx;
}
} // namespace

bool cpuOverride() {
    const auto value = std::getenv("LIE2ME_FMAE_CPU");
    return value && std::string_view(value) == "1";
}

std::vector<Device> graphicsDevices() {
    std::vector<Device> result;
    if (!cpuOverride()) {
        for (auto adapter : adapters(true))
            result.push_back({"GPU", ggml_backend_dev_description(adapter.handle), adapter.kind});
    }
    return result;
}

struct Model::Impl {
    const Processor processor;
    ggml_backend_ptr engine;
    ggml_context_ptr params = context(), graphContext = context();
    ggml_context* ctx = graphContext.get();
    ggml_backend_buffer_ptr buffer;
    ggml_gallocr_ptr allocator;
    ggml_cgraph* graph = nullptr;
    std::vector<Tensor> tensors;
    Tensor input{}, output{};

    // Creation order here matches the inference-only stream in fmae_weights.cpp.
    Tensor weight(int width, int height = 1) {
        auto t = ggml_new_tensor_2d(params.get(), GGML_TYPE_F32, width, height);
        tensors.push_back(t);
        return t;
    }
    Tensor linear(Tensor x, int out) {
        auto matrix = weight(x->ne[0], out);
        auto bias = weight(out);
        return ggml_add(ctx, ggml_mul_mat(ctx, matrix, x), bias);
    }
    Tensor norm(Tensor x) {
        auto gain = weight(1024);
        auto bias = weight(1024);
        return ggml_add(ctx, ggml_mul(ctx, ggml_norm(ctx, x, 1e-6f), gain), bias);
    }
    Tensor attention(Tensor x) {
        auto qkv = linear(x, 3072);
        auto heads = [&](int index) {
            return ggml_view_3d(ctx, qkv, 64, 16, 197, 64*sizeof(float), qkv->nb[1], index*1024*sizeof(float));
        };
        auto q = ggml_cont(ctx, ggml_permute(ctx, heads(0), 0, 2, 1, 3));
        auto k = ggml_cont(ctx, ggml_permute(ctx, heads(1), 0, 2, 1, 3));
        auto v = ggml_cont(ctx, ggml_permute(ctx, heads(2), 1, 2, 0, 3));
        auto scores = ggml_soft_max(ctx, ggml_scale(ctx, ggml_mul_mat(ctx, k, q), .125f));
        auto values = ggml_permute(ctx, ggml_mul_mat(ctx, v, scores), 0, 2, 1, 3);
        return linear(ggml_cont_2d(ctx, values, 1024, 197), 1024);
    }
    void build() {
        input = ggml_new_tensor_2d(ctx, GGML_TYPE_F32, 768, 196);
        ggml_set_input(input);
        auto cls = weight(1024);
        auto positions = weight(1024, 197);
        auto projected = linear(input, 1024);
        auto x = ggml_add(ctx, ggml_concat(ctx, cls, projected, 1), positions);
        for (int i = 0; i < 24; ++i) {
            x = ggml_add(ctx, x, attention(norm(x)));
            auto mlp = ggml_gelu_erf(ctx, linear(norm(x), 4096));
            x = ggml_add(ctx, x, linear(mlp, 1024));
        }
        // RAF-DB fine-tuning uses global average pooling without the class token.
        auto patches = ggml_view_2d(ctx, x, 1024, 196, x->nb[1], x->nb[1]);
        auto pooled = ggml_mean(ctx, ggml_cont(ctx, ggml_transpose(ctx, patches)));
        output = linear(norm(ggml_reshape_2d(ctx, pooled, 1024, 1)), 7);
        ggml_set_output(output);
        graph = ggml_new_graph_custom(ctx, 4096, false);
        ggml_build_forward_expand(graph, output);
    }

    Impl(const fs::path& path, Adapter adapter) : processor(adapter.kind), engine(backend(adapter)) {
        if (!engine) throw std::runtime_error("FMAE compute device unavailable.");
        build();
        for (int i = 0; i < ggml_graph_n_nodes(graph); ++i) {
            auto node = ggml_graph_node(graph, i);
            if (node->op == GGML_OP_MUL_MAT) {
                ggml_prec_set_acc(node, GGML_PREC_F32);
            }
            if (!ggml_backend_supports_op(engine.get(), node))
                throw std::runtime_error(std::string("Unsupported FMAE operation ") + ggml_op_name(node->op));
        }
        buffer.reset(ggml_backend_alloc_ctx_tensors(params.get(), engine.get()));
        allocator.reset(ggml_gallocr_new(ggml_backend_get_default_buffer_type(engine.get())));
        if (!buffer || !allocator || !ggml_gallocr_alloc_graph(allocator.get(), graph))
            throw std::runtime_error("Insufficient memory for FMAE.");
        std::ifstream in(path, std::ios::binary);
        std::vector<float> tmp;
        for (auto t : tensors) {
            tmp.resize(ggml_nelements(t));
            if (!in.read(reinterpret_cast<char*>(tmp.data()), ggml_nbytes(t)))
                throw std::runtime_error("Incomplete FMAE weights.");
            ggml_backend_tensor_set(t, tmp.data(), 0, ggml_nbytes(t));
        }
        if (in.tellg() != std::streampos(weightBytes))
            throw std::runtime_error("Unexpected FMAE architecture.");
    }
};

Model::Model(const fs::path& file, Processor processor) {
    if (fs::file_size(file) != weightBytes)
        throw std::runtime_error("Invalid size for FMAE ViT-Large weights.");
    if (processor != Processor::Cpu && !cpuOverride()) {
        const auto devices = adapters(true);
        for (auto kind : gpuOrder(processor)) {
            for (auto adapter : devices) {
                if (kind != adapter.kind) continue;
                try {
                    impl_ = std::make_unique<Impl>(file, adapter);
                    return;
                } catch (const std::exception&) {
                    // Try the next permitted device if memory or an operation is unavailable.
                }
            }
        }
    }
#if defined(__x86_64__)
    if (!__builtin_cpu_supports("avx2") || !__builtin_cpu_supports("fma") || !__builtin_cpu_supports("f16c") ||
        !__builtin_cpu_supports("bmi2") || !__builtin_cpu_supports("sse4.2"))
        throw std::runtime_error("FMAE CPU inference requires AVX2, FMA, F16C, SSE4.2 and BMI2.");
#endif
    const auto cpus = adapters(false);
    if (cpus.empty()) throw std::runtime_error("FMAE CPU backend unavailable.");
    impl_ = std::make_unique<Impl>(file, cpus.front());
}
Model::~Model() = default;
Device Model::device() const {
    auto device = ggml_backend_get_device(impl_->engine.get());
    return {impl_->processor == Processor::Cpu ? "CPU" : "GPU", ggml_backend_dev_description(device), impl_->processor};
}

Logits Model::predict(std::span<const float> patches) {
    auto& s = *impl_;
    if (patches.size() != inputSize) throw std::invalid_argument("Invalid FMAE input shape.");
    ggml_backend_tensor_set(s.input, patches.data(), 0, patches.size_bytes());
    if (ggml_backend_graph_compute(s.engine.get(), s.graph) != GGML_STATUS_SUCCESS)
        throw std::runtime_error("FMAE inference failed.");
    Logits logits{};
    ggml_backend_tensor_get(s.output, logits.data(), 0, sizeof(logits));
    if (!std::all_of(logits.begin(), logits.end(), [](float l) { return std::isfinite(l); }))
        throw std::runtime_error("Invalid FMAE output.");
    return logits;
}

void testModel(const fs::path& file, Processor processor) {
    const auto trace = std::getenv("LIE2ME_MODEL_DIAGNOSTICS");
    const bool diagnostics = trace && std::string_view(trace) == "1";
    const auto start = now();
    Model model(file, processor);
    if (diagnostics)
        std::cerr << "FMAE loaded in " << str(now() - start) << "s requested=" << processorName(processor)
                  << " actual=" << processorName(model.device().processor) << " starting first prediction\n";
    const auto loaded = now();
    model.predict(std::vector<float>(inputSize));
    if (diagnostics)
        std::cerr << "FMAE first prediction completed in " << str(now() - loaded) << "s\n";
}
} // namespace sl::fmae
