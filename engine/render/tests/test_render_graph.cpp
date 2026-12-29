#include <doctest.h>

#include <string>
#include <vector>

#include "spes/render/render_graph.h"

using namespace spes;
using namespace spes::rhi;
using namespace spes::render;

namespace {

class RecordingCommandList final : public CommandList {
public:
    enum class TransitionKind : u8 { Texture, Buffer };

    struct RecordedTransition {
        TransitionKind kind = TransitionKind::Texture;
        u32 index = 0;
        u32 generation = 0;
        ResourceState state = ResourceState::Undefined;
    };

    std::vector<RecordedTransition> transitions;
    u32 executeMarkers = 0;

    void begin() override {}
    Result<void> end() override { return {}; }

    void transition(BufferHandle buffer, ResourceState newState) override {
        transitions.push_back({TransitionKind::Buffer, buffer.index, buffer.generation, newState});
    }
    void transition(TextureHandle texture, ResourceState newState) override {
        transitions.push_back({TransitionKind::Texture, texture.index, texture.generation, newState});
    }

    void copyBuffer(BufferHandle, BufferHandle, usize, usize, usize) override {}
    void copyBufferToTexture(BufferHandle, TextureHandle, u32, usize, u32) override {}
    void copyTextureToBuffer(TextureHandle, BufferHandle) override {}
    void generateMips(TextureHandle) override {}
    void beginRendering(const RenderPassDesc&) override {}
    void endRendering() override {}
    void setViewport(f32, f32, f32, f32, f32, f32) override {}
    void setScissor(i32, i32, u32, u32) override {}
    void bindPipeline(PipelineHandle) override {}
    void bindVertexBuffer(u32, BufferHandle, usize) override {}
    void bindIndexBuffer(BufferHandle, IndexType, usize) override {}
    void setPushConstants(const void*, u32) override {}
    void draw(u32, u32, u32, u32) override {}
    void drawIndexed(u32, u32, u32, i32, u32) override {}
    void clearBuffer(BufferHandle, u32) override {}
    void drawIndexedIndirect(BufferHandle, usize, u32, u32) override {}
    void drawIndexedIndirectCount(BufferHandle, usize, BufferHandle, usize, u32, u32) override {}
    void drawMeshTasks(u32, u32, u32) override {}
    void bindComputePipeline(PipelineHandle) override {}
    void dispatch(u32, u32, u32) override {}
    void dispatchIndirect(BufferHandle, usize) override {}
};

void requireOk(const Result<void>& result) {
    REQUIRE(result.hasValue());
}

TextureDesc colorDesc(u32 width = 64, u32 height = 64) {
    return TextureDesc{.width = width,
                       .height = height,
                       .format = Format::RGBA8Unorm,
                       .usage = TextureUsage::RenderTarget | TextureUsage::CopySource};
}

}  // namespace

TEST_CASE("passes run in declaration order and transitions are emitted") {
    RenderGraph graph;
    graph.beginFrame();

    const GraphTexture transient = graph.createTexture("color", colorDesc());
    const GraphTexture backbuffer =
        graph.importTexture("backbuffer", TextureHandle{7, 1}, ResourceState::RenderTarget);

    bool drawRan = false;
    bool copyRan = false;
    TextureHandle seenHandle;
    graph.addPass(
        "draw", [&](PassBuilder& pass) { pass.write(transient); },
        [&](PassContext& context) {
            drawRan = true;
            seenHandle = context.texture(transient);
        });
    graph.addPass(
        "copy",
        [&](PassBuilder& pass) {
            pass.read(transient, ResourceState::CopySource);
            pass.write(backbuffer);
        },
        [&](PassContext&) { copyRan = true; });

    requireOk(graph.compile());
    RecordingCommandList commands;
    requireOk(graph.execute(commands));

    CHECK(drawRan);
    CHECK(copyRan);
    CHECK(seenHandle == (TextureHandle{1, 1}));
    REQUIRE(commands.transitions.size() == 4);
    CHECK(commands.transitions[0].index == seenHandle.index);
    CHECK(commands.transitions[0].generation == seenHandle.generation);
    CHECK(commands.transitions[0].state == ResourceState::RenderTarget);
    CHECK(commands.transitions[1].state == ResourceState::CopySource);
    CHECK(commands.transitions[2].state == ResourceState::RenderTarget);
    CHECK(commands.transitions[2].index == 7);
    CHECK(commands.transitions[3].state == ResourceState::RenderTarget);  // final transition

    const std::string dump(graph.dump().c_str());
    CHECK(dump.find("pass[0] \"draw\" kept") != std::string::npos);
    CHECK(dump.find("lifetime=passes[0,1]") != std::string::npos);
}

TEST_CASE("unused passes are culled while side effects and transitive producers survive") {
    RenderGraph graph;
    graph.beginFrame();
    const GraphTexture a = graph.createTexture("a", colorDesc());
    const GraphTexture b = graph.createTexture("b", colorDesc());
    const GraphBuffer output = graph.importBuffer("output", BufferHandle{3, 1}, ResourceState::ShaderRead);

    u32 ran = 0;
    graph.addPass("make-a", [&](PassBuilder& pass) { pass.write(a); }, [&](PassContext&) { ++ran; });
    graph.addPass(
        "make-b",
        [&](PassBuilder& pass) {
            pass.read(a);
            pass.write(b);
        },
        [&](PassContext&) { ++ran; });
    graph.addPass(
        "write-output", [&](PassBuilder& pass) { pass.write(output, ResourceState::CopyDest); },
        [&](PassContext&) { ++ran; });
    graph.addPass(
        "side-effect", [&](PassBuilder& pass) { pass.markSideEffect(); }, [&](PassContext&) { ++ran; });

    requireOk(graph.compile());
    RecordingCommandList commands;
    requireOk(graph.execute(commands));
    CHECK(ran == 2);  // write-output and side-effect only

    const std::string dump(graph.dump().c_str());
    CHECK(dump.find("pass[0] \"make-a\" culled") != std::string::npos);
    CHECK(dump.find("pass[1] \"make-b\" culled") != std::string::npos);
    CHECK(dump.find("pass[3] \"side-effect\" kept") != std::string::npos);
    CHECK(graph.poolEntryCount() == 0);

    RenderGraph transitive;
    transitive.beginFrame();
    const GraphTexture t = transitive.createTexture("t", colorDesc());
    const GraphBuffer finalBuffer =
        transitive.importBuffer("final", BufferHandle{4, 1}, ResourceState::ShaderRead);
    u32 transitiveRan = 0;
    transitive.addPass(
        "producer", [&](PassBuilder& pass) { pass.write(t); }, [&](PassContext&) { ++transitiveRan; });
    transitive.addPass(
        "consumer",
        [&](PassBuilder& pass) {
            pass.read(t);
            pass.write(finalBuffer, ResourceState::CopyDest);
        },
        [&](PassContext&) { ++transitiveRan; });
    requireOk(transitive.compile());
    RecordingCommandList secondCommands;
    requireOk(transitive.execute(secondCommands));
    CHECK(transitiveRan == 2);
    CHECK(transitive.poolEntryCount() == 1);
}

TEST_CASE("compile validates foreign ids, unwritten transients and incompatible accesses") {
    RenderGraph graph;
    RenderGraph other;
    graph.beginFrame();
    other.beginFrame();

    const GraphBuffer foreign = other.importBuffer("foreign", BufferHandle{9, 1}, ResourceState::ShaderRead);
    graph.addPass("foreign", [&](PassBuilder& pass) { pass.read(foreign); }, [](PassContext&) {});
    Result<void> result = graph.compile();
    CHECK(!result);
    CHECK(std::string(result.error().message).find("foreign") != std::string::npos);

    RenderGraph unwritten;
    unwritten.beginFrame();
    const GraphTexture t = unwritten.createTexture("t", colorDesc());
    unwritten.addPass("bad", [&](PassBuilder& pass) { pass.read(t); }, [](PassContext&) {});
    result = unwritten.compile();
    CHECK(!result);
    CHECK(std::string(result.error().message).find("earlier pass writes") != std::string::npos);

    RenderGraph incompatible;
    incompatible.beginFrame();
    const GraphTexture output =
        incompatible.importTexture("output", TextureHandle{5, 1}, ResourceState::RenderTarget);
    incompatible.addPass(
        "bad",
        [&](PassBuilder& pass) {
            pass.read(output);
            pass.write(output);
        },
        [](PassContext&) {});
    result = incompatible.compile();
    CHECK(!result);
    CHECK(std::string(result.error().message).find("incompatible") != std::string::npos);
}

TEST_CASE("non-overlapping transients reuse one pooled texture within a frame") {
    RenderGraph graph;
    graph.beginFrame();
    const TextureDesc desc = colorDesc();
    const GraphTexture a = graph.createTexture("a", desc);
    const GraphTexture b = graph.createTexture("b", desc);
    const GraphBuffer output = graph.importBuffer("output", BufferHandle{6, 1}, ResourceState::ShaderRead);

    TextureHandle handleA;
    TextureHandle handleB;
    graph.addPass(
        "write-a", [&](PassBuilder& pass) { pass.write(a); },
        [&](PassContext& context) { handleA = context.texture(a); });
    graph.addPass(
        "consume-a",
        [&](PassBuilder& pass) {
            pass.read(a, ResourceState::CopySource);
            pass.write(output, ResourceState::CopyDest);
        },
        [](PassContext&) {});
    graph.addPass(
        "write-b", [&](PassBuilder& pass) { pass.write(b); },
        [&](PassContext& context) { handleB = context.texture(b); });
    graph.addPass(
        "consume-b",
        [&](PassBuilder& pass) {
            pass.read(b, ResourceState::CopySource);
            pass.write(output, ResourceState::CopyDest);
        },
        [](PassContext&) {});

    requireOk(graph.compile());
    RecordingCommandList commands;
    requireOk(graph.execute(commands));
    CHECK(handleA.isValid());
    CHECK(handleA == handleB);
    CHECK(graph.poolEntryCount() == 1);
}

TEST_CASE("pool trims textures after three unused frames") {
    RenderGraph graph;
    graph.beginFrame();
    const GraphTexture transient = graph.createTexture("t", colorDesc(128, 128));
    const GraphBuffer output = graph.importBuffer("output", BufferHandle{8, 1}, ResourceState::ShaderRead);
    graph.addPass(
        "use",
        [&](PassBuilder& pass) {
            pass.write(transient);
            pass.write(output, ResourceState::CopyDest);
        },
        [](PassContext&) {});
    requireOk(graph.compile());
    RecordingCommandList commands;
    requireOk(graph.execute(commands));
    REQUIRE(graph.poolEntryCount() == 1);

    for (u32 frame = 0; frame < RenderGraph::kPoolRetentionFrames; ++frame) {
        graph.beginFrame();
        const GraphBuffer idle = graph.importBuffer("idle", BufferHandle{9, 1}, ResourceState::ShaderRead);
        graph.addPass(
            "idle", [&](PassBuilder& pass) { pass.write(idle, ResourceState::CopyDest); },
            [](PassContext&) {});
        requireOk(graph.compile());
        RecordingCommandList idleCommands;
        requireOk(graph.execute(idleCommands));
    }
    CHECK(graph.poolEntryCount() == 0);
}

TEST_CASE("execute requires compile") {
    RenderGraph graph;
    graph.beginFrame();
    RecordingCommandList commands;
    const Result<void> result = graph.execute(commands);
    CHECK(!result);
}
