#include "shared_deform_buffer.hpp"
#include "resource_lifetime_internal.hpp"
#include "common.hpp"
#include "../runtime_state.hpp"
#include "../texture_binding.hpp"
#include <mutex>
#include "../debug_log.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace nicxlive::core::render {
using ::nicxlive::core::nodes::Vec2Array;

namespace {
bool traceSharedEnabled() {
    static int enabled = -1;
    if (enabled >= 0) return enabled != 0;
    const char* v = std::getenv("NJCX_TRACE_SHARED");
    if (!v) {
        enabled = 0;
        return false;
    }
    enabled = (std::strcmp(v, "1") == 0 || std::strcmp(v, "true") == 0 || std::strcmp(v, "TRUE") == 0) ? 1 : 0;
    return enabled != 0;
}

struct SharedVecAtlas {
    struct Binding {
        Vec2Array* target{nullptr};
        std::size_t* offsetSink{nullptr};
        std::size_t length{0};
        std::size_t offset{0};
    };

    Vec2Array storage{};
    std::vector<Binding> bindings{};
    std::unordered_map<Vec2Array*, std::size_t> lookup{};
    bool dirty{false};
    bool needsRebuild{false};

    void registerArray(Vec2Array& target, std::size_t* offsetSink) {
        auto ptr = &target;
        auto it = lookup.find(ptr);
        if (it != lookup.end()) {
            bindings[it->second].offsetSink = offsetSink;
            return;
        }
        std::size_t idx = bindings.size();
        lookup[ptr] = idx;
        bindings.push_back(Binding{ptr, offsetSink, target.size(), 0});
        rebuild();
        if (traceSharedEnabled()) {
            NJCX_DBG_LOG("[nicxlive][shared-atlas] register target=%p len=%zu bindings=%zu stride=%zu\n",
                         static_cast<void*>(ptr), target.size(), bindings.size(), storage.size());
        }
    }

    void unregisterArray(Vec2Array& target) {
        auto ptr = &target;
        auto it = lookup.find(ptr);
        if (it == lookup.end()) return;
        std::size_t idx = it->second;
        std::size_t last = bindings.size() - 1;
        lookup.erase(it);
        if (idx != last) {
            bindings[idx] = bindings[last];
            lookup[bindings[idx].target] = idx;
        }
        bindings.pop_back();
        if (bindings.empty()) {
            std::vector<Binding>().swap(bindings);
            std::unordered_map<Vec2Array*, std::size_t>().swap(lookup);
        }
        // Removal must not allocate from a Drawable destructor. Keep the
        // surviving arrays at their existing valid offsets until a safe point.
        needsRebuild = true;
        dirty = true;
        if (bindings.empty()) { storage.clear(); needsRebuild = false; }
        if (traceSharedEnabled()) {
            NJCX_DBG_LOG("[nicxlive][shared-atlas] unregister target=%p bindings=%zu stride=%zu\n",
                         static_cast<void*>(ptr), bindings.size(), storage.size());
        }
    }

    void resizeArray(Vec2Array& target, std::size_t newLength) {
        auto ptr = &target;
        auto it = lookup.find(ptr);
        if (it == lookup.end()) return;
        auto idx = it->second;
        if (bindings[idx].length == newLength) return;
        bindings[idx].length = newLength;
        rebuild();
        if (traceSharedEnabled()) {
            NJCX_DBG_LOG("[nicxlive][shared-atlas] resize target=%p newLen=%zu bindings=%zu stride=%zu\n",
                         static_cast<void*>(ptr), newLength, bindings.size(), storage.size());
        }
    }

    std::size_t stride() const { return storage.size(); }
    Vec2Array& data() { if (needsRebuild) rebuild(); return storage; }
    bool isDirty() const { return dirty; }
    void markDirty() {
        dirty = true;
    }
    void markUploaded() { dirty = false; }

private:

    void rebuild() {
        std::size_t total = 0;
        for (const auto& binding : bindings) total += binding.length;
        Vec2Array newStorage;
        if (total) {
            newStorage.setLength(total);
            std::size_t offset = 0;
            for (auto& binding : bindings) {
                auto len = binding.length;
                if (len) {
                    auto copyLen = std::min(len, binding.target->size());
                    auto dstX = newStorage.dataXMutable() + offset;
                    auto dstY = newStorage.dataYMutable() + offset;
                    const float* srcX = binding.target->dataX();
                    const float* srcY = binding.target->dataY();
                    if (copyLen && srcX && srcY) {
                        std::copy_n(srcX, copyLen, dstX);
                        std::copy_n(srcY, copyLen, dstY);
                    }
                    if (copyLen < len) {
                        std::fill(dstX + static_cast<std::ptrdiff_t>(copyLen), dstX + static_cast<std::ptrdiff_t>(len), 0.0f);
                        std::fill(dstY + static_cast<std::ptrdiff_t>(copyLen), dstY + static_cast<std::ptrdiff_t>(len), 0.0f);
                    }
                } else {
                    binding.target->clear();
                }
                binding.offset = offset;
                offset += len;
            }
        } else {
            for (auto& binding : bindings) {
                binding.offset = 0;
                binding.target->clear();
            }
        }
        storage = std::move(newStorage);
        for (auto& binding : bindings) {
            if (binding.length) {
                binding.target->bindExternalStorage(storage, binding.offset, binding.length);
            } else {
                binding.target->clear();
            }
            if (binding.offsetSink) *binding.offsetSink = binding.offset;
        }
        needsRebuild = false;
        dirty = true;
        if (traceSharedEnabled()) {
            std::size_t maxEnd = 0;
            for (const auto& binding : bindings) {
                const auto end = binding.offset + binding.length;
                if (end > maxEnd) maxEnd = end;
            }
            NJCX_DBG_LOG("[nicxlive][shared-atlas] rebuild bindings=%zu stride=%zu maxEnd=%zu dirty=%d\n",
                         bindings.size(), storage.size(), maxEnd, dirty ? 1 : 0);
        }
    }
};

struct Atlases {
    SharedVecAtlas deform, vertex, uv;
};
Atlases editorAtlases;
thread_local Atlases* activeAtlases = &editorAtlases;
} // namespace
} // namespace nicxlive::core::render

namespace nicxlive::core {
void inUseWorkerRenderAtlases() {
    // Initialize before any model TLS. Its drawables then retire before these arrays.
    static thread_local render::Atlases workerAtlases;
    render::activeAtlases = &workerAtlases;
}
}

namespace nicxlive::core::render {
std::array<std::uint64_t, 6> ngSharedRenderAtlasMemoryInfo() {
    // Native registration is retired synchronously; there is no D GC-finalizer pending list.
    return {static_cast<std::uint64_t>(activeAtlases->deform.bindings.size()),
        static_cast<std::uint64_t>(activeAtlases->vertex.bindings.size()),
        static_cast<std::uint64_t>(activeAtlases->uv.bindings.size()),
        static_cast<std::uint64_t>(activeAtlases->deform.storage.size()) * 2 * sizeof(float),
        static_cast<std::uint64_t>(activeAtlases->vertex.storage.size()) * 2 * sizeof(float),
        static_cast<std::uint64_t>(activeAtlases->uv.storage.size()) * 2 * sizeof(float)};
}

void sharedDeformRegister(Vec2Array& target, std::size_t* offsetSink) { activeAtlases->deform.registerArray(target, offsetSink); }
void sharedDeformUnregister(Vec2Array& target) { activeAtlases->deform.unregisterArray(target); }
void sharedDeformResize(Vec2Array& target, std::size_t newLength) { activeAtlases->deform.resizeArray(target, newLength); }
std::size_t sharedDeformAtlasStride() { return activeAtlases->deform.stride(); }
Vec2Array& sharedDeformBufferData() { return activeAtlases->deform.data(); }
bool sharedDeformBufferDirty() { return activeAtlases->deform.isDirty(); }
void sharedDeformMarkDirty() { activeAtlases->deform.markDirty(); }
void sharedDeformMarkUploaded() { activeAtlases->deform.markUploaded(); }

void sharedVertexRegister(Vec2Array& target, std::size_t* offsetSink) { activeAtlases->vertex.registerArray(target, offsetSink); }
void sharedVertexUnregister(Vec2Array& target) { activeAtlases->vertex.unregisterArray(target); }
void sharedVertexResize(Vec2Array& target, std::size_t newLength) { activeAtlases->vertex.resizeArray(target, newLength); }
std::size_t sharedVertexAtlasStride() { return activeAtlases->vertex.stride(); }
Vec2Array& sharedVertexBufferData() { return activeAtlases->vertex.data(); }
bool sharedVertexBufferDirty() { return activeAtlases->vertex.isDirty(); }
void sharedVertexMarkDirty() { activeAtlases->vertex.markDirty(); }
void sharedVertexMarkUploaded() { activeAtlases->vertex.markUploaded(); }

void sharedUvRegister(Vec2Array& target, std::size_t* offsetSink) { activeAtlases->uv.registerArray(target, offsetSink); }
void sharedUvUnregister(Vec2Array& target) { activeAtlases->uv.unregisterArray(target); }
void sharedUvResize(Vec2Array& target, std::size_t newLength) { activeAtlases->uv.resizeArray(target, newLength); }
std::size_t sharedUvAtlasStride() { return activeAtlases->uv.stride(); }
Vec2Array& sharedUvBufferData() { return activeAtlases->uv.data(); }
bool sharedUvBufferDirty() { return activeAtlases->uv.isDirty(); }
void sharedUvMarkDirty() { activeAtlases->uv.markDirty(); }
void sharedUvMarkUploaded() { activeAtlases->uv.markUploaded(); }

namespace {
struct Retirement { std::weak_ptr<RenderBackend> backend; std::size_t handle; };
struct RetirementQueue { std::mutex mutex; std::vector<Retirement> items; };
// Remains valid during late global/TLS Drawable destruction; no backend is owned.
RetirementQueue& retirements() { static auto* queue=new RetirementQueue;return *queue; }
}
namespace detail {
static void uploadDirtySharedBuffers(const std::shared_ptr<RenderBackend>& backend);
void reserveDrawableReleases(std::size_t additional) {
    auto& queue=retirements(); std::lock_guard lock(queue.mutex);
    queue.items.reserve(queue.items.size()+additional);
}
void enqueueDrawableRelease(std::weak_ptr<RenderBackend> backend,std::size_t handle) {
    if(!handle || backend.expired())return;
    auto& queue=retirements();std::lock_guard lock(queue.mutex);
    queue.items.push_back({std::move(backend),handle});
}
void drainDrawableReleases() {
    std::vector<Retirement> pending;
    {auto& queue=retirements();std::lock_guard lock(queue.mutex);pending.swap(queue.items);}
    const auto current = getCurrentRenderBackend();
    std::vector<Retirement> deferred;
    bool disposed = false;
    for (auto& entry : pending) if (auto backend = entry.backend.lock()) {
        if (backend != current) {
            deferred.push_back(std::move(entry));
            continue;
        }
        backend->disposeDrawableBuffers(entry.handle);
        disposed = true;
    }
    if (!deferred.empty()) {
        auto& queue = retirements(); std::lock_guard lock(queue.mutex);
        queue.items.insert(queue.items.end(), deferred.begin(), deferred.end());
    }
    if (disposed) uploadDirtySharedBuffers(current);
}

static void uploadDirtySharedBuffers(const std::shared_ptr<RenderBackend>& backend) {
    if (!backend) return;
    // Preserve dirty-based uploads, including an empty atlas after deletion.
    if (sharedVertexBufferDirty()) {
        backend->uploadSharedVertexBuffer(sharedVertexBufferData());
        sharedVertexMarkUploaded();
    }
    if (sharedUvBufferDirty()) {
        backend->uploadSharedUvBuffer(sharedUvBufferData());
        sharedUvMarkUploaded();
    }
    if (sharedDeformBufferDirty()) {
        backend->uploadSharedDeformBuffer(sharedDeformBufferData());
        sharedDeformMarkUploaded();
    }
}

} // namespace detail
} // namespace nicxlive::core::render
