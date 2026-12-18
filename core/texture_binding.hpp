#pragma once
#include <memory>

namespace nicxlive::core {
class Texture;
class RenderBackend;
// A model worker has its own renderer and vertex storage for its lifetime.
// The host must bracket the worker with begin/join on the model owner.
void inBeginConcurrentModelAccess();
void inEndConcurrentModelAccess();
void inUseWorkerRenderBackend(std::shared_ptr<RenderBackend> backend);
void inUseWorkerRenderAtlases();
// Append an existing slot to this thread's load pass without uploading pixels.
void inBindLoadedTexture(const std::shared_ptr<Texture>& texture);
}
