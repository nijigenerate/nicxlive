#include "nodes/drawable.hpp"
#include "nodes/part.hpp"
#include "nodes/retained_graph.hpp"
#include "texture_binding.hpp"
#include <future>
#include "render/shared_deform_buffer.hpp"
#include "runtime_state.hpp"
#include "timing.hpp"
#include "render/command_emitter.hpp"
#include "puppet.hpp"
#include "texture.hpp"
#include "render/backend_queue.hpp"
#include "unity_native.hpp"
#include <filesystem>
#include <algorithm>
#include <chrono>
#include <map>
#include <iostream>
#include <stdexcept>
using namespace nicxlive::core;
namespace r=nicxlive::core::render;
template<class T>
concept HasTextureSlots = requires(T& node) { node.textures[0]; };
static_assert(!HasTextureSlots<nodes::Drawable>);
static_assert(HasTextureSlots<nodes::Part>);
struct TestDrawable : nodes::Drawable {
    using nodes::Drawable::Drawable;
    void renderMask(bool = false) override {}
};
void check(bool b,const char* m){if(!b)throw std::runtime_error(m);}
struct Backend:r::QueueRenderBackend {
    uint32_t next=1;size_t vertex=0,uv=0,deform=0,uploads=0;
    std::map<RenderResourceHandle,std::vector<uint16_t>> indices;
    std::map<uint32_t,std::vector<uint8_t>> textures;
    uint32_t createTexture(const std::vector<uint8_t>& data,int,int,int,bool)override {
        auto id=next++;textures[id]=data;return id;
    }
    void updateTexture(uint32_t id,const std::vector<uint8_t>& data,int,int,int)override {textures.at(id)=data;}
    void readTextureData(uint32_t id,int,bool,std::vector<uint8_t>& out)override {
        const auto& data=textures.at(id);
        std::fill(out.begin(),out.end(),uint8_t{0});
        std::copy_n(data.begin(),std::min(data.size(),out.size()),out.begin());
    }
    void uploadTextureData(uint32_t id,int,int,int,int,bool,const std::vector<uint8_t>& data)override {
        textures.at(id)=data;
    }
    void generateTextureMipmap(uint32_t)override {}
    void disposeTexture(uint32_t id)override {textures.erase(id);}
    void createDrawableBuffers(RenderResourceHandle& id)override{id=next++;}
    void uploadDrawableIndices(RenderResourceHandle id,const std::vector<uint16_t>& data)override{indices[id]=data;}
    void uploadDrawableIndices(RenderResourceHandle id,common::SharedArray<uint16_t> data)override{indices[id]={data.begin(),data.end()};}
    void disposeDrawableBuffers(RenderResourceHandle id)override{indices.erase(id);}
    void uploadSharedVertexBuffer(const common::Vec2Array& v)override{++uploads;vertex=v.size();}
    void uploadSharedUvBuffer(const common::Vec2Array& v)override{++uploads;uv=v.size();}
    void uploadSharedDeformBuffer(const common::Vec2Array& v)override{++uploads;deform=v.size();}
};
// Exercise the existing frame path, without any explicit resource collection API.
void drawFrame(const std::shared_ptr<RenderBackend>& backend) {
    r::QueueCommandEmitter emitter(nullptr);
    RenderGpuState state;
    emitter.beginFrame(backend.get(), state);
    emitter.endFrame(backend.get(), state);
}
int main(int argc, char** argv){try{
    inSetTimingFunc([] { return 0.0; });
    if(argc>1){
        auto queue=std::make_shared<r::QueueRenderBackend>(); inSetRenderBackend(queue);
        initRendererCommon();
        for(int i=0;i<8;++i){
            std::vector<std::weak_ptr<Texture>> textures;
            std::vector<std::weak_ptr<nodes::Node>> nodes;
            {
                auto p=fmt::inLoadPuppet<Puppet>(argv[1+i%(argc-1)]);
                for(auto& t:p->textureSlots) textures.push_back(t);
                std::function<void(std::shared_ptr<nodes::Node>)> visit=[&](auto n){nodes.push_back(n);for(auto& c:n->childrenList())visit(c);};
                visit(p->actualRoot());
                p->actualRoot()->build(true);
                p->update();
                queue->resourceQueue.clear();queue->clear();
            }
            inDrainPendingTextureDisposals();queue->resourceQueue.clear();queue->clear();
            check(std::all_of(textures.begin(),textures.end(),[](auto& w){return w.expired();}),"model unload retained textures");
            check(std::all_of(nodes.begin(),nodes.end(),[](auto& w){return w.expired();}),"model unload retained nodes");
            std::cout<<i<<" textures alive "<<std::count_if(textures.begin(),textures.end(),[](auto& w){return !w.expired();})<<" nodes alive "<<std::count_if(nodes.begin(),nodes.end(),[](auto& w){return !w.expired();})<<std::endl;
        }
        return 0;
    }
    inSetRenderBackend(nullptr);
    {
        auto standalone=std::make_shared<Puppet>();
        check(getCurrentRenderBackend()!=nullptr,"standalone Puppet has no default backend");
    }
    auto backend=std::make_shared<Backend>();inSetRenderBackend(backend);
    initRendererCommon();
#ifndef __EMSCRIPTEN__
    {
        auto* editorVertices = &r::sharedVertexBufferData();
        inBeginConcurrentModelAccess();
        auto worker = std::async(std::launch::async, [editorVertices] {
            inUseWorkerRenderAtlases();
            auto local = std::make_shared<Backend>();
            inUseWorkerRenderBackend(local);
            check(&r::sharedVertexBufferData() != editorVertices, "worker shares editor vertices");
            check(getCurrentRenderBackend() == local, "worker uses editor backend");
            auto slot = std::make_shared<Texture>(std::vector<uint8_t>{1,2,3,255},1,1,4,4,false,false);
            inBeginTextureLoading();
            inBindLoadedTexture(slot);
            check(inGetTextureFromId(0) == slot, "worker texture slot changed");
            inEndTextureLoading();
            setCurrentRenderBackend(nullptr);
            check(!getCurrentRenderBackend(), "detached worker inherited editor backend");
        });
        worker.get();
        check(!nodes::collectRetainedNodeCycles(), "collected nodes during concurrent access");
        inEndConcurrentModelAccess();
        check(nodes::collectRetainedNodeCycles(), "collection did not resume after worker exit");
        check(getCurrentRenderBackend() == backend, "worker replaced editor backend");
    }
#endif
    {
        auto puppet=std::make_shared<Puppet>();
        check(getCurrentRenderBackend()==backend,"Puppet construction replaced host backend");
        puppet->getRootParts().clear();puppet->getDrivers().clear();
        auto texture=std::make_shared<Texture>(std::vector<uint8_t>{12,34,56},1,1,3,4,false,false);
        const auto id=texture->backendId();
        check(backend->textures.at(id)==std::vector<uint8_t>({12,34,56,255}),"RGB input was not converted to RGBA");
        texture->lock();texture->setData(std::vector<uint8_t>{7,8,9,10},-1);
        check(backend->textures.at(id)[0]==12,"locked texture updated early");
        texture->unlock();
        check(backend->textures.at(id)==std::vector<uint8_t>({7,8,9,10}),"unlock lost texture data");
        texture->setData(std::vector<uint8_t>{21,22,23},3);
        check(texture->channels()==4 && backend->textures.at(id)==std::vector<uint8_t>({21,22,23,255}),"input channels changed stored format");
        bool rejected=false;try{texture->setData(std::vector<uint8_t>{1},3);}catch(const std::invalid_argument&){rejected=true;}
        check(rejected,"truncated texture data accepted");
        texture->setData(std::vector<uint8_t>{37,99},2);
        check(backend->textures.at(id)==std::vector<uint8_t>({37,37,37,99}),"gray alpha expansion lost luminance or alpha");
        texture->setData(std::vector<uint8_t>{42},1);
        check(backend->textures.at(id)==std::vector<uint8_t>({42,42,42,255}),"gray expansion lost luminance");
        texture.reset();check(backend->textures.contains(id),"texture destructor disposed synchronously");
        inDrainPendingTextureDisposals();check(backend->textures.empty(),"texture not retired");
    }
    {
        auto other=std::make_shared<Backend>();
        auto texture=std::make_shared<Texture>(std::vector<uint8_t>{1,2,3,255},1,1,4,4,false,false);
        auto id=texture->backendId(); texture.reset();
        inSetRenderBackend(other); inDrainPendingTextureDisposals();
        check(backend->textures.contains(id),"texture disposal ran on wrong current context");
        inSetRenderBackend(backend); inDrainPendingTextureDisposals();
        check(!backend->textures.contains(id),"texture disposal missing on owner context");
        inSetRenderBackend(other);
        auto late=std::make_shared<Texture>(std::vector<uint8_t>{1,2,3,255},1,1,4,4,false,false);
        late.reset(); std::weak_ptr<Backend> weakOther=other;
        inSetRenderBackend(backend); other.reset();
        check(weakOther.expired(),"pending texture disposal owns backend");
        inDrainPendingTextureDisposals();
    }
    {
        // Ancestor masks retain their source during use, but not past model unload.
        std::weak_ptr<nodes::Part> parentWeak, childWeak;
        std::weak_ptr<Texture> textureWeak;
        {
            auto parent=std::make_shared<nodes::Part>();
            auto child=std::make_shared<nodes::Part>();
            parentWeak=parent; childWeak=child;
            parent->addChild(child);
            auto owner=Puppet::create(parent);
            parent->textures[0]=std::make_shared<Texture>(std::vector<uint8_t>{1,2,3,255},1,1,4,4,false,false);
            textureWeak=parent->textures[0];
            child->masks.push_back({parent->uuid,std::static_pointer_cast<nodes::Drawable>(parent),nodes::MaskingMode::Mask});
            check(child->maskCount()==1 && child->masks[0].maskSrc.lock()==parent,"live ancestor mask was lost");
            child.reset();
            check(!childWeak.expired(),"parent did not retain its child");
            parent.reset();
        }
        inUpdate(); // External local owners have now left scope; collect at the host safe point.
        check(parentWeak.expired() && childWeak.expired(),"ancestor mask retained node hierarchy");
        check(textureWeak.expired(),"ancestor mask retained texture");
        inDrainPendingTextureDisposals();
        check(backend->textures.empty(),"ancestor mask retained backend texture");
        auto target=std::make_shared<nodes::Part>();
        { auto mask=std::make_shared<nodes::Part>(); target->masks.push_back({mask->uuid,std::static_pointer_cast<nodes::Drawable>(mask),nodes::MaskingMode::DodgeMask}); }
        check(target->maskCount()==1,"detached mask lost its retaining reference");
        std::weak_ptr<nodes::Drawable> retainedMask=target->masks[0].maskSrc.lock();
        target.reset();
        check(retainedMask.expired(),"detached mask retained after its owner was released");
    }
    {
        // Detached mask sources may themselves mask against the model root.
        std::weak_ptr<nodes::Part> rootWeak, detachedWeak;
        {
            auto root=nodes::Part::create();
            auto detached=nodes::Part::create();
            auto owner=Puppet::create(root);
            rootWeak=root; detachedWeak=detached;
            root->masks.push_back({detached->uuid,std::static_pointer_cast<nodes::Drawable>(detached),nodes::MaskingMode::Mask});
            detached->masks.push_back({root->uuid,std::static_pointer_cast<nodes::Drawable>(root),nodes::MaskingMode::Mask});
            detached.reset();
            check(!detachedWeak.expired(),"live model lost its detached mask source");
        }
        inUpdate();
        check(rootWeak.expired() && detachedWeak.expired(),"model unload retained a detached mask cycle");
    }
    nodes::MeshData mesh;mesh.vertices={{0,0},{1,0},{0,1}};mesh.uvs=mesh.vertices;mesh.indices={0,1,2};
    {
        auto drawable=std::make_shared<TestDrawable>(mesh,14,nullptr);
        nodes::inSetUpdateBounds(false);
        auto fallback=drawable->getCombinedBounds();
        for(float value:fallback)check(std::isfinite(value),"missing cached bounds returned NaN");
        auto puppet=std::make_shared<Puppet>();drawable->setPuppet(puppet);
        drawable->bounds=std::array<float,4>{1,2,3,4};
        puppet->transform.scale={-1,-1};puppet->transform.update();
        auto mirrored=drawable->getCombinedBounds(false,true);
        check(mirrored[0]==-3 && mirrored[1]==-4 && mirrored[2]==-1 && mirrored[3]==-2,"mirrored bounds not normalized");
    }
    inUpdate();
    for(int cycle=0;cycle<8;++cycle){
        auto first=std::make_shared<TestDrawable>(mesh,10,nullptr);
        auto second=std::make_shared<TestDrawable>(mesh,11,nullptr);
        inUpdate();
        check(backend->indices.size()==2,"two drawables not allocated");
        drawFrame(backend);
        const auto uploads = backend->uploads;
        drawFrame(backend);
        inUpdate();
        check(backend->uploads==uploads,"clean atlas uploaded again");
        r::sharedDeformMarkDirty();
        drawFrame(backend);
        check(backend->uploads==uploads+1,"dirty deform did not upload exactly once");
        auto remaining=second->ibo;first.reset();
        check(backend->indices.size()==2,"destructor called backend directly");
        inUpdate();
        check(backend->indices.size()==1&&std::ranges::equal(backend->indices.at(remaining),mesh.indices),"remaining drawable changed");
        second.reset();inUpdate();
        check(backend->indices.empty(),"index retirement leak");
        check(!backend->vertex&&!backend->uv&&!backend->deform,"empty atlas was not sent to backend");
        check(!r::sharedVertexAtlasStride()&&!r::sharedUvAtlasStride()&&!r::sharedDeformAtlasStride(),"CPU atlas retained data");
    }
    {
        auto other=std::make_shared<Backend>();
        auto first=std::make_shared<TestDrawable>(mesh,16,nullptr);
        inSetRenderBackend(other);
        auto second=std::make_shared<TestDrawable>(mesh,17,nullptr);
        drawFrame(backend); drawFrame(other);
        first.reset(); inUpdate();
        check(backend->indices.size()==1,"retirement ran on the wrong current context");
        inSetRenderBackend(backend); inUpdate();
        check(backend->indices.empty(),"owner context failed to retire indices");
        drawFrame(other);
        second.reset(); inUpdate(); drawFrame(other);
        check(other->indices.size()==1,"second retirement ran on wrong context");
        inSetRenderBackend(other); inUpdate();
        check(other->indices.empty(),"second owner failed to collect");
        inSetRenderBackend(backend);
    }
    {
        auto drawable=std::make_shared<TestDrawable>(mesh,18,nullptr);
        drawFrame(backend);
        drawable.reset();
        // No extra frame or explicit collection is required at renderer shutdown.
        inSetRenderBackend(nullptr);
        check(backend->indices.empty(),"renderer detach retained indices");
        check(!backend->vertex&&!backend->uv&&!backend->deform,"renderer detach retained shared buffers");
        inSetRenderBackend(backend);
    }
    {
        auto queue=std::make_shared<r::QueueRenderBackend>();
        inSetRenderBackend(queue);
        auto puppet=std::make_shared<Puppet>();
        check(puppet->commandEmitter()!=nullptr,"queue puppet has no emitter");
        nodes::PartDrawPacket packet{};
        puppet->commandEmitter()->drawPartPacket(packet);
        check(queue->queue.size()==1,"Puppet emitter did not adopt the host queue");
        auto drawable=std::make_shared<TestDrawable>(mesh,13,nullptr);
        packet.textureCount = 3;
        packet.hasEmissionOrBumpmap = true;
        std::ranges::fill(packet.textureUUIDs, 11u);
        std::ranges::fill(packet.textureBackendIds, 12u);
        drawable->fillDrawPacket(*drawable, packet, false);
        check(packet.textureCount == 0 && !packet.hasEmissionOrBumpmap, "drawable retained material flags");
        for (unsigned i = 0; i < 3; ++i)
            check(!packet.textureUUIDs[i] && !packet.textureBackendIds[i], "drawable reused a material slot");
        check(queue->drawableIndexBufferCount()==1,"queue geometry not registered");
        drawable.reset();inUpdate();
        check(queue->drawableIndexBufferCount()==0,"queue backend retained retired indices");
        inSetRenderBackend(backend);
    }
    {
        const auto path=std::filesystem::temp_directory_path()/(
            "nicxlive-retirement-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".inp");
        struct TempFile {std::filesystem::path path;~TempFile(){std::error_code error;std::filesystem::remove(path,error);}} cleanup{path};
        // An empty puppet suffices to exercise the last-handle unload path.
        { Puppet fixture;
          fixture.textureSlots={nullptr, std::make_shared<Texture>(), std::make_shared<Texture>(std::vector<uint8_t>{3,4,5,255},1,1,4,4,false,false)};
          nicxlive::core::fmt::inWriteINPPuppet(fixture,path.string()); }
        { auto loaded=fmt::inLoadPuppet<Puppet>(path.string());
          check(loaded->textureSlots.size()==3 && loaded->textureSlots[0]->width()==0 &&
                loaded->textureSlots[1]->width()==0 && loaded->textureSlots[2]->width()==1,
                "empty texture slot positions failed roundtrip");
          const auto resaved=fmt::inWriteINPPuppetMemory(*loaded);
          auto reloaded=fmt::inLoadPuppetFromMemory<Puppet>(resaved);
          const auto pixels=reloaded->textureSlots[2]->getSourceTextureData();
          check(pixels.size()==4 && pixels[0]==3 && pixels[1]==4 && pixels[2]==5 && pixels[3]==255,
                "resaving a loaded source texture lost its pixels"); }
        inDrainPendingTextureDisposals();
        UnityRendererConfig config{32,32};void* renderer=nullptr;void* puppet=nullptr;
        check(njgCreateRenderer(&config,nullptr,&renderer)==NjgResult::Ok,"C API renderer creation failed");
        auto queue=std::dynamic_pointer_cast<r::QueueRenderBackend>(getCurrentRenderBackend());
        void* otherRenderer=nullptr;
        check(njgCreateRenderer(&config,nullptr,&otherRenderer)==NjgResult::Ok,"second renderer creation failed");
        auto otherQueue=std::dynamic_pointer_cast<r::QueueRenderBackend>(getCurrentRenderBackend());
        queue->resourceQueue.clear(); otherQueue->resourceQueue.clear();
        check(njgLoadPuppet(renderer,path.string().c_str(),&puppet)==NjgResult::Ok,"C API puppet load failed");
        check(!queue->resourceQueue.empty() && otherQueue->resourceQueue.empty(),"load allocated textures on wrong renderer");
        check(getCurrentRenderBackend()==otherQueue,"load did not restore calling backend");
        inSetRenderBackend(queue);
        std::weak_ptr<Texture> pendingTexture;
        { DynamicCompositePass pass;
          pass.textures.push_back(std::make_shared<Texture>(std::vector<uint8_t>{1,2,3,255},1,1,4,4,false,false));
          pendingTexture=pass.textures[0]; queue->beginDynamicComposite(pass); queue->endDynamicComposite(pass); }
        check(!pendingTexture.expired(),"test did not retain queued surface");
        otherQueue->beginMask(false);
        check(njgUnloadPuppet(otherRenderer,puppet)==NjgResult::InvalidArgument,"cross-renderer unload accepted");
        check(otherQueue->queue.size()==1,"invalid unload erased unrelated renderer commands");
        // Queue a real Drawable retirement before unload; no subsequent tick is allowed.
        { auto drawable=std::make_shared<TestDrawable>(mesh,15,nullptr); }
        check(queue->drawableIndexBufferCount()==1,"C API renderer has no pending retirement");
        check(njgUnloadPuppet(renderer,puppet)==NjgResult::Ok,"C API unload failed");
        check(queue->drawableIndexBufferCount()==0,"last C API puppet unload left pending indices");
        check(pendingTexture.expired(),"unload retained queued surface texture");
        check(std::any_of(queue->resourceQueue.begin(),queue->resourceQueue.end(),[](const auto& command){return command.kind==r::TextureCommandKind::Dispose;}),"unload did not drain surface texture disposal");
        queue->beginMask(false);
        check(njgUnloadPuppet(renderer,puppet)==NjgResult::InvalidArgument,"double unload accepted");
        check(queue->queue.size()==1,"double unload erased renderer commands");
        // A late texture error must retire geometry and earlier valid textures
        // before restoring the caller's backend, without a subsequent tick.
        const std::string geometry=[&] {
            auto part=std::make_shared<nodes::Part>(mesh,
                std::array<std::shared_ptr<Texture>,3>{},91);
            auto fixture=Puppet::create();
            fixture->root->addChild(part);
            serde::TypedJsonWriter writer;
            fixture->serialize(writer);
            writer.flush();
            return std::move(writer).takeString();
        }();
        inUpdate();
        inSetRenderBackend(queue);
        { auto probe=fmt::inLoadTypedPuppetJson<Puppet>(geometry);
          check(queue->drawableIndexBufferCount()>0,"failure fixture contains no allocated geometry"); }
        inUpdate();
        std::vector<uint8_t> invalid(fmt::MAGIC_BYTES.begin(),fmt::MAGIC_BYTES.end());
        auto append32=[&](uint32_t n){for(int shift:{24,16,8,0})invalid.push_back(static_cast<uint8_t>(n>>shift));};
        append32(static_cast<uint32_t>(geometry.size())); invalid.insert(invalid.end(),geometry.begin(),geometry.end());
        invalid.insert(invalid.end(),fmt::TEX_SECTION.begin(),fmt::TEX_SECTION.end()); append32(2);
        auto good=fmt::encodeTga({1,2,3,255},1,1,4);
        append32(static_cast<uint32_t>(good.size())); invalid.push_back(0); invalid.insert(invalid.end(),good.begin(),good.end());
        append32(3); invalid.push_back(0); invalid.insert(invalid.end(),{1,2,3});
        { std::ofstream file(path,std::ios::binary|std::ios::trunc); file.write(reinterpret_cast<const char*>(invalid.data()),static_cast<std::streamsize>(invalid.size())); }
        inSetRenderBackend(otherQueue);
        for(int attempt=0;attempt<3;++attempt) {
            queue->resourceQueue.clear(); void* failed=nullptr;
            check(njgLoadPuppet(renderer,path.string().c_str(),&failed)==NjgResult::Failure,"invalid texture load succeeded");
            check(getCurrentRenderBackend()==otherQueue,"failed load did not restore caller");
            check(queue->drawableIndexBufferCount()==0,"failed load retained indices");
            check(std::count_if(queue->resourceQueue.begin(),queue->resourceQueue.end(),[](const auto& c){return c.kind==r::TextureCommandKind::Dispose;})==1,"failed load retained earlier valid texture");
        }
        njgDestroyRenderer(otherRenderer);
        njgDestroyRenderer(renderer);njgRuntimeTerm();inSetRenderBackend(backend);
    }
    auto last=std::make_shared<TestDrawable>(mesh,12,nullptr);
    last.reset();std::weak_ptr<Backend> weak=backend;
    inSetRenderBackend(nullptr);backend.reset();check(weak.expired(),"retirement queue owns backend");
    inUpdate();
    std::cout<<"PASS: deferred retirement, survivor integrity, empty atlases and repeated load/delete\n";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
