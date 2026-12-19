#include "animation/player.hpp"
#include "automation/sine.hpp"
#include "nodes/part.hpp"
#include "puppet.hpp"
#include "render/backend_queue.hpp"
#include "runtime_state.hpp"
#include "timing.hpp"
#include "../fmt/fmt.hpp"
#include <iostream>
#include <stdexcept>
#include <string_view>

using namespace nicxlive::core;
using nodes::Node;

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

void run(std::string_view scenario) {
    if (scenario == "pin_unload") {
        std::weak_ptr<Node> parent, child;
        {
            auto owner = Puppet::create();
            auto mesh = nodes::Part::create(owner->root);
            auto pinned = nodes::Part::create(mesh);
            pinned->setPinToMesh(true);
            require(!pinned->preProcessFilters.empty() && !pinned->deformPreProcessFilters.empty(),
                "missing pin filters");
            parent = mesh;
            child = pinned;
        }
        inUpdate();
        require(parent.expired() && child.expired(), "attachment retained the model after unload");
    } else if (scenario == "automation_unload") {
        auto owner = Puppet::create();
        std::weak_ptr<Puppet> weak = owner;
        owner->automation.push_back(std::make_shared<SineAutomation>(owner));
        owner.reset();
        inUpdate();
        require(weak.expired(), "automation retained its puppet");
    } else if (scenario == "sine_roundtrip") {
        auto owner = Puppet::create();
        for (auto type : {SineType::Sin, SineType::Cos, SineType::Tan}) {
            auto sine = std::make_shared<SineAutomation>(owner);
            sine->sineType = type;
            owner->automation.push_back(sine);
        }
        auto loaded = fmt::inLoadPuppetFromMemory<Puppet>(fmt::inWriteINPPuppetMemory(*owner));
        require(loaded->automation.size() == 3, "missing automation");
        for (int i = 0; i < 3; ++i) {
            auto sine = std::dynamic_pointer_cast<SineAutomation>(loaded->automation[i]);
            require(sine && sine->sineType == static_cast<SineType>(i), "sine type changed");
        }
    } else if (scenario == "clone_children") {
        auto src = Node::create(), dst = Node::create();
        auto first = Node::create(src), second = Node::create(src);
        first->localTransform.translation.x = 12;
        second->localTransform.translation.x = 34;
        dst->copyFrom(*src, true, true);
        require(src->childrenList().empty() && dst->childrenList().size() == 2, "children not transferred");
        require(dst->childrenList()[0] == first && dst->childrenList()[1] == second, "child order changed");
        require(first->localTransform.translation.x == 12 && second->localTransform.translation.x == 34,
            "child transform changed");
    } else if (scenario == "shallow_transform") {
        auto src = Node::create();
        src->localTransform.translation.x = 12;
        src->localTransform.update();
        src->transformChanged();
        for (bool clone : {false, true}) {
            auto dst = Node::create();
            dst->copyFrom(*src, clone, false);
            require(dst->localTransform.translation.x == 12, "shallow copy lost translation");
        }
    } else if (scenario == "playback_end") {
        auto owner = Puppet::create();
        auto& clip = owner->getAnimations()["clip"];
        clip.length = 5;
        clip.timestep = 0.25f;
        auto player = AnimationPlayer::create(owner);
        auto playback = player->createOrGet(AnimationName::fromStaticLiteral("clip"));
        require(bool(playback), "missing clip");
        for (bool leadOut : {false, true}) {
            playback->play(false, leadOut);
            player->update(0.5f);
            require(playback->playing(), "playback ended early");
            player->update(0.5f);
            require(!playback->playing() && !playback->isRunning(), "one-shot did not stop");
        }
        playback->play(true, false);
        player->update(2.f);
        require(playback->playing(), "loop stopped");
    } else if (scenario == "queue_channels") {
        SourceTextureBytes rgb(6, 0);
        for (int i = 0; i < 6; ++i) rgb[i] = i + 1;
        auto texture = Texture::createSource(rgb, 2, 1, 3, 4, false, false);
        auto pixels = texture->getSourceTextureData();
        require(pixels.size() == 8 && pixels[3] == 255 && pixels[4] == 4 && pixels[7] == 255,
            "packed RGB upload lost pixel alignment");
        texture->setData(SourceTextureBytes(2, 42), 1);
        pixels = texture->getSourceTextureData();
        require(pixels[2] == 42 && pixels[3] == 255 && pixels[4] == 42 && pixels[7] == 255,
            "gray upload lost pixel alignment");
    } else if (scenario == "texture_owner") {
        auto a = Texture::createSource(SourceTextureBytes(4, 12), 1, 1, 4, 4, false, false);
        auto other = std::make_shared<render::QueueRenderBackend>();
        setCurrentRenderBackend(other);
        auto b = Texture::createSource(SourceTextureBytes(4, 34), 1, 1, 4, 4, false, false);
        require(a->getSourceTextureData()[0] == 12 && b->getSourceTextureData()[0] == 34,
            "read used the wrong renderer");
    } else {
        throw std::runtime_error("unknown scenario");
    }
}
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    inSetTimingFunc([] { return 0.0; });
    auto backend = std::make_shared<render::QueueRenderBackend>();
    inSetRenderBackend(backend);
    initRendererCommon();
    try {
        run(argv[1]);
        inUpdate();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    } catch (...) {
        std::cerr << "Unexpected exception in " << argv[1] << '\n';
        return 1;
    }
}
