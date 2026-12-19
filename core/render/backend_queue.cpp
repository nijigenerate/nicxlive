#include "backend_queue.hpp"
#include "../runtime_state.hpp"
#include "../texture_channels.hpp"

#include <algorithm>

namespace nicxlive::core::render {

namespace {
struct QueueTextureHandle final : RenderTextureHandle {
    explicit QueueTextureHandle(uint32_t value) : id(value) {}
    uint32_t id;
};
uint32_t queueTextureId(const std::shared_ptr<RenderTextureHandle>& handle) {
    auto value = std::dynamic_pointer_cast<QueueTextureHandle>(handle);
    if (!value) throw std::invalid_argument("Texture belongs to a different backend");
    return value->id;
}
}

std::shared_ptr<RenderTextureHandle> QueueRenderBackend::createTextureHandle() {
    return std::make_shared<QueueTextureHandle>(createTexture({}, 1, 1, 4, false));
}
void QueueRenderBackend::destroyTextureHandle(std::shared_ptr<RenderTextureHandle> handle) {
    if (handle) disposeTexture(queueTextureId(handle));
}
std::size_t QueueRenderBackend::textureNativeHandle(std::shared_ptr<RenderTextureHandle> handle) {
    return handle ? queueTextureId(handle) : 0;
}
void QueueRenderBackend::uploadTextureData(std::shared_ptr<RenderTextureHandle> handle,
    int width, int height, int input, int output, bool stencil, SourceTextureBytes data) {
    uploadTextureData(queueTextureId(handle), width, height, input, output, stencil,
                      std::vector<uint8_t>(data.begin(), data.end()));
}
void QueueRenderBackend::readTextureData(std::shared_ptr<RenderTextureHandle> handle,
    int channels, bool stencil, SourceTextureBytes data) {
    readTextureData(queueTextureId(handle), channels, stencil, data);
}
void QueueRenderBackend::readTextureData(uint32_t id,
    int channels, bool stencil, SourceTextureBytes data) {
    std::vector<uint8_t> bytes(data.size());
    readTextureData(id, channels, stencil, bytes);
    std::copy_n(bytes.begin(), std::min(bytes.size(), data.size()), data.begin());
}
void QueueRenderBackend::applyTextureFiltering(std::shared_ptr<RenderTextureHandle> handle,
    Filtering filtering, bool) {
    const auto id = queueTextureId(handle);
    if (const auto* texture = getTexture(id)) setTextureParams(id, filtering, texture->wrapping, texture->anisotropy);
}
void QueueRenderBackend::applyTextureWrapping(std::shared_ptr<RenderTextureHandle> handle, Wrapping wrapping) {
    const auto id = queueTextureId(handle);
    if (const auto* texture = getTexture(id)) setTextureParams(id, texture->filtering, wrapping, texture->anisotropy);
}
void QueueRenderBackend::applyTextureAnisotropy(std::shared_ptr<RenderTextureHandle> handle, float anisotropy) {
    const auto id = queueTextureId(handle);
    if (const auto* texture = getTexture(id)) setTextureParams(id, texture->filtering, texture->wrapping, anisotropy);
}

void QueueRenderBackend::clear() { queue.clear(); dynamicStack.clear(); lastDynamic.reset(); }
// resourceQueue は applyTextureCommands 後に caller で明示的に clearResourceQueue される
void QueueRenderBackend::initializeDrawableResources() {}
void QueueRenderBackend::bindDrawableVao() {}
void QueueRenderBackend::createDrawableBuffers(RenderResourceHandle& outHandle) { outHandle = nextIndexId++; }
void QueueRenderBackend::disposeDrawableBuffers(RenderResourceHandle id) {
    indexBuffers.erase(id);
    lastDraw.erase(id);
}
void QueueRenderBackend::uploadDrawableIndices(RenderResourceHandle id, const std::vector<uint16_t>& indices) { indexBuffers[id] = indices; }
void QueueRenderBackend::uploadDrawableIndices(RenderResourceHandle id,
        common::SharedArray<std::uint16_t> indices) {
    // Materialize the independent queue-owned copy at this authored producer.
    std::vector<std::uint16_t> copy;
    if (!indices.empty()) copy.assign(indices.begin(), indices.end());
    indexBuffers[id] = std::move(copy);
}
void QueueRenderBackend::uploadSharedVertexBuffer(const ::nicxlive::core::nodes::Vec2Array& v) { sharedVertices = v.dup(); }
void QueueRenderBackend::uploadSharedUvBuffer(const ::nicxlive::core::nodes::Vec2Array& u) { sharedUvs = u.dup(); }
void QueueRenderBackend::uploadSharedDeformBuffer(const ::nicxlive::core::nodes::Vec2Array& d) { sharedDeform = d.dup(); }
void QueueRenderBackend::drawDrawableElements(RenderResourceHandle id, std::size_t count) { lastDraw[id] = count; }
void QueueRenderBackend::setDebugPointSize(float v) { debugPointSize = v; }
void QueueRenderBackend::setDebugLineWidth(float v) { debugLineWidth = v; }
void QueueRenderBackend::uploadDebugBuffer(const std::vector<nodes::Vec3>& positions, const std::vector<uint16_t>& indices) {
    debugPositions = positions;
    debugIndices = indices;
}
void QueueRenderBackend::drawDebugPoints(const nodes::Vec4&, const nodes::Mat4&) {}
void QueueRenderBackend::drawDebugLines(const nodes::Vec4&, const nodes::Mat4&) {}
// The Source Queue debug operations intentionally do nothing.
void QueueRenderBackend::initDebugRenderer() {}
void QueueRenderBackend::setDebugPointSizeSource(float) {}
void QueueRenderBackend::setDebugLineWidthSource(float) {}
void QueueRenderBackend::uploadDebugBuffer(math::Vec3Array, common::SharedArray<std::uint16_t>) {}
void QueueRenderBackend::setDebugExternalBuffer(RenderResourceHandle, RenderResourceHandle, int) {}
void QueueRenderBackend::beginMask(bool useStencil) {
    QueuedCommand cmd;
    cmd.kind = RenderCommandKind::BeginMask;
    cmd.usesStencil = useStencil;
    queue.push_back(cmd);
}
void QueueRenderBackend::applyMask(const MaskApplyPacket& packet) {
    QueuedCommand cmd;
    cmd.kind = RenderCommandKind::ApplyMask;
    cmd.maskApplyPacket = packet;
    queue.push_back(cmd);
}
void QueueRenderBackend::beginMaskContent() {
    QueuedCommand cmd;
    cmd.kind = RenderCommandKind::BeginMaskContent;
    queue.push_back(cmd);
}
void QueueRenderBackend::endMask() {
    QueuedCommand cmd;
    cmd.kind = RenderCommandKind::EndMask;
    queue.push_back(cmd);
}
void QueueRenderBackend::beginDynamicComposite(::nicxlive::core::DynamicCompositePass& pass) {
    auto passCopy = pass;
    passCopy.origBuffer = framebufferHandle();
    int vw = 0;
    int vh = 0;
    inGetViewport(vw, vh);
    passCopy.origViewport[0] = 0;
    passCopy.origViewport[1] = 0;
    passCopy.origViewport[2] = vw;
    passCopy.origViewport[3] = vh;

    dynamicStack.push_back(passCopy);
    QueuedCommand cmd;
    cmd.kind = RenderCommandKind::BeginDynamicComposite;
    cmd.dynamicPass = passCopy;
    queue.push_back(cmd);
}
void QueueRenderBackend::endDynamicComposite(::nicxlive::core::DynamicCompositePass& pass) {
    auto passCopy = pass;
    if (!dynamicStack.empty()) {
        passCopy = dynamicStack.back();
        dynamicStack.pop_back();
    }
    lastDynamic = passCopy;
    QueuedCommand cmd;
    cmd.kind = RenderCommandKind::EndDynamicComposite;
    cmd.dynamicPass = passCopy;
    queue.push_back(cmd);
}
void QueueRenderBackend::destroyDynamicComposite(const std::shared_ptr<::nicxlive::core::DynamicCompositeSurface>&) {}
void QueueRenderBackend::drawPartPacket(const nodes::PartDrawPacket& packet) {
    QueuedCommand cmd;
    cmd.kind = RenderCommandKind::DrawPart;
    cmd.partPacket = packet;
    queue.push_back(std::move(cmd));
}
void QueueRenderBackend::resizeViewportTargets(int, int) {}
void QueueRenderBackend::dumpViewport(std::vector<uint8_t>& dumpTo, int width, int height) {
    const auto required = static_cast<std::size_t>(std::max(0, width)) * static_cast<std::size_t>(std::max(0, height)) * 4;
    if (dumpTo.size() < required) return;
    std::fill_n(dumpTo.begin(), static_cast<std::ptrdiff_t>(required), static_cast<uint8_t>(0));
}
RenderResourceHandle QueueRenderBackend::renderImageHandle() {
    return static_cast<RenderResourceHandle>(renderTargetHandle);
}
RenderResourceHandle QueueRenderBackend::framebufferHandle() {
    return static_cast<RenderResourceHandle>(renderTargetHandle);
}
RenderResourceHandle QueueRenderBackend::mainAlbedoHandle() {
    return static_cast<RenderResourceHandle>(renderTargetHandle);
}
RenderResourceHandle QueueRenderBackend::mainEmissiveHandle() { return 0; }
RenderResourceHandle QueueRenderBackend::mainBumpHandle() { return 0; }
RenderResourceHandle QueueRenderBackend::blendFramebufferHandle() { return 0; }
RenderResourceHandle QueueRenderBackend::blendAlbedoHandle() { return 0; }
RenderResourceHandle QueueRenderBackend::blendEmissiveHandle() { return 0; }
RenderResourceHandle QueueRenderBackend::blendBumpHandle() { return 0; }
void QueueRenderBackend::drawTextureAtPart(const Texture&, const std::shared_ptr<nodes::Part>&) {}
void QueueRenderBackend::drawTextureAtPosition(const Texture&, const nodes::Vec2&, float, const nodes::Vec3&, const nodes::Vec3&) {}
void QueueRenderBackend::drawTextureAtRect(const Texture&, const Rect&, const Rect&, float, const nodes::Vec3&, const nodes::Vec3&, void*, void*) {}
void QueueRenderBackend::setDifferenceAggregationEnabled(bool enabled) { differenceAggregationEnabled = enabled; }
bool QueueRenderBackend::isDifferenceAggregationEnabled() { return differenceAggregationEnabled; }
void QueueRenderBackend::setDifferenceAggregationRegion(const DifferenceEvaluationRegion& region) { differenceRegion = region; }
DifferenceEvaluationRegion QueueRenderBackend::getDifferenceAggregationRegion() { return differenceRegion; }
bool QueueRenderBackend::evaluateDifferenceAggregation(RenderResourceHandle, int, int) { return false; }
bool QueueRenderBackend::fetchDifferenceAggregationResult(DifferenceEvaluationResult& out) {
    out = differenceResult;
    return false;
}

uint32_t QueueRenderBackend::createTexture(const std::vector<uint8_t>& data, int width, int height, int channels, bool stencil) {
    TextureHandle handle;
    handle.id = nextId++;
    handle.width = width;
    handle.height = height;
    handle.inChannels = channels;
    handle.outChannels = channels;
    handle.stencil = stencil;
    auto expected = static_cast<std::size_t>(std::max(0, width)) * static_cast<std::size_t>(std::max(0, height)) * static_cast<std::size_t>(std::max(0, channels));
    handle.data.resize(expected);
    if (!data.empty()) {
        auto copyLen = std::min(expected, data.size());
        std::copy_n(data.begin(), copyLen, handle.data.begin());
        if (copyLen < expected) std::fill(handle.data.begin() + static_cast<std::ptrdiff_t>(copyLen), handle.data.end(), 0);
    }
    textures[handle.id] = handle;
    TextureCommand cmd;
    cmd.kind = TextureCommandKind::Create;
    cmd.id = handle.id;
    cmd.width = width;
    cmd.height = height;
    cmd.inChannels = channels;
    cmd.outChannels = channels;
    cmd.stencil = stencil;
    cmd.data = handle.data;
    resourceQueue.push_back(std::move(cmd));
    return handle.id;
}

void QueueRenderBackend::updateTexture(uint32_t id, const std::vector<uint8_t>& data, int width, int height, int channels) {
    auto it = textures.find(id);
    if (it == textures.end()) return;
    it->second.width = width;
    it->second.height = height;
    it->second.inChannels = channels;
    it->second.outChannels = channels;
    auto expected = static_cast<std::size_t>(std::max(0, width)) * static_cast<std::size_t>(std::max(0, height)) * static_cast<std::size_t>(std::max(0, channels));
    it->second.data.resize(expected);
    if (!data.empty()) {
        auto copyLen = std::min(expected, data.size());
        std::copy_n(data.begin(), copyLen, it->second.data.begin());
        if (copyLen < expected) std::fill(it->second.data.begin() + static_cast<std::ptrdiff_t>(copyLen), it->second.data.end(), 0);
    }
    TextureCommand cmd;
    cmd.kind = TextureCommandKind::Update;
    cmd.id = id;
    cmd.width = width;
    cmd.height = height;
    cmd.inChannels = channels;
    cmd.outChannels = channels;
    cmd.data = it->second.data;
    resourceQueue.push_back(std::move(cmd));
}

void QueueRenderBackend::readTextureData(uint32_t id, int, bool, std::vector<uint8_t>& buffer) {
    const auto it = textures.find(id);
    if (it == textures.end() || buffer.empty()) return;
    const auto count = std::min(buffer.size(), it->second.data.size());
    std::copy_n(it->second.data.begin(), count, buffer.begin());
    std::fill(buffer.begin() + static_cast<std::ptrdiff_t>(count), buffer.end(), uint8_t{0});
}

void QueueRenderBackend::uploadTextureData(uint32_t id, int width, int height, int inChannels,
    int outChannels, bool stencil, const std::vector<uint8_t>& data) {
    const auto it = textures.find(id);
    if (it == textures.end()) throw std::invalid_argument("Texture handle is not available");
    // Both the readback mirror and queued upload contain output-format pixels.
    auto converted = inChannels != outChannels
        ? ::nicxlive::core::detail::convertTextureChannels(data, width, height, inChannels, outChannels)
        : std::vector<uint8_t>{};
    auto& texture = it->second;
    texture.width = width;
    texture.height = height;
    texture.inChannels = outChannels;
    texture.outChannels = outChannels;
    texture.stencil = stencil;
    const auto expected = static_cast<std::size_t>(std::max(0, width))
        * static_cast<std::size_t>(std::max(0, height)) * static_cast<std::size_t>(std::max(0, outChannels));
    if (inChannels != outChannels) texture.data = std::move(converted);
    else texture.data.assign(data.begin(), data.begin() + std::min(expected, data.size()));
    texture.data.resize(expected, 0);
    if (!expected) return;
    TextureCommand command;
    command.kind = TextureCommandKind::Update;
    command.id = id;
    command.width = width;
    command.height = height;
    command.inChannels = outChannels;
    command.outChannels = outChannels;
    command.stencil = stencil;
    command.data = texture.data;
    resourceQueue.push_back(std::move(command));
}

// The D queue backend intentionally does not generate mipmaps.
void QueueRenderBackend::generateTextureMipmap(uint32_t) {}

void QueueRenderBackend::setTextureParams(uint32_t id, ::nicxlive::core::Filtering filtering, ::nicxlive::core::Wrapping wrapping, float anisotropy) {
    auto it = textures.find(id);
    if (it == textures.end()) return;
    it->second.filtering = filtering;
    it->second.wrapping = wrapping;
    it->second.anisotropy = anisotropy;
    TextureCommand cmd;
    cmd.kind = TextureCommandKind::Params;
    cmd.id = id;
    cmd.filtering = filtering;
    cmd.wrapping = wrapping;
    cmd.anisotropy = anisotropy;
    resourceQueue.push_back(std::move(cmd));
}

void QueueRenderBackend::disposeTexture(uint32_t id) {
    textures.erase(id);
    TextureCommand cmd;
    cmd.kind = TextureCommandKind::Dispose;
    cmd.id = id;
    resourceQueue.push_back(std::move(cmd));
}
bool QueueRenderBackend::hasTexture(uint32_t id) const { return textures.find(id) != textures.end(); }
const TextureHandle* QueueRenderBackend::getTexture(uint32_t id) const {
    auto it = textures.find(id);
    if (it == textures.end()) return nullptr;
    return &it->second;
}

} // namespace nicxlive::core::render
