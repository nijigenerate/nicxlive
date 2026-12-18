#include "common.hpp"
#include "../texture_binding.hpp"
#include <optional>

namespace nicxlive::core {

std::unique_ptr<RenderCommandEmitter> RenderBackend::createCommandEmitter() {
    return {};
}

namespace {
std::shared_ptr<RenderBackend> gCurrentBackend{};
// A detached worker backend must not fall back to the editor's renderer.
thread_local std::optional<std::shared_ptr<RenderBackend>> workerBackend;
}

std::shared_ptr<RenderBackend> getCurrentRenderBackend() {
    return workerBackend ? *workerBackend : gCurrentBackend;
}

void inUseWorkerRenderBackend(std::shared_ptr<RenderBackend> backend) {
    workerBackend = std::move(backend);
}

void setCurrentRenderBackend(const std::shared_ptr<RenderBackend>& backend) {
    if (workerBackend) workerBackend = backend;
    else gCurrentBackend = backend;
}

} // namespace nicxlive::core
