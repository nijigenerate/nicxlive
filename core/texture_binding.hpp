#pragma once
#include <functional>
#include <memory>

namespace nicxlive::core {
class Texture;
class RenderBackend;
// The host must bracket the worker with begin/join on the model owner.
void inBeginConcurrentModelAccess();
void inEndConcurrentModelAccess();
// A worker sharing the live renderer must run target mutations synchronously
// on the renderer owner. Standalone rendering keeps the direct path.
using RenderTargetAction = std::function<void()>;
inline thread_local void (*inDispatchRenderTarget)(RenderTargetAction) = nullptr;
void inUseWorkerRenderBackend(std::shared_ptr<RenderBackend> backend);
void inUseWorkerRenderAtlases();
// Append an existing slot to this thread's load pass without uploading pixels.
void inBindLoadedTexture(const std::shared_ptr<Texture>& texture);
}
