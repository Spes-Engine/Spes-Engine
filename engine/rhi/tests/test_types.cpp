#include <doctest.h>

#include <type_traits>

#include "spes/rhi/types.h"

using namespace spes;
using namespace spes::rhi;

TEST_CASE("default handles are invalid and compare by value") {
    const BufferHandle none;
    CHECK_FALSE(none.isValid());

    const BufferHandle a{3, 1};
    const BufferHandle b{3, 1};
    const BufferHandle c{3, 2};
    CHECK(a.isValid());
    CHECK(a == b);
    CHECK(a != c);
}

TEST_CASE("handle types are distinct") {
    static_assert(!std::is_same_v<BufferHandle, TextureHandle>);
    static_assert(!std::is_same_v<ShaderHandle, PipelineHandle>);
    CHECK(sizeof(BufferHandle) == 8);
}

TEST_CASE("flag enums combine and test bits") {
    const BufferUsage usage = BufferUsage::Vertex | BufferUsage::CopyDest;
    CHECK(hasFlag(usage, BufferUsage::Vertex));
    CHECK(hasFlag(usage, BufferUsage::CopyDest));
    CHECK_FALSE(hasFlag(usage, BufferUsage::Index));
    CHECK(hasFlag(usage, BufferUsage::Vertex | BufferUsage::CopyDest));
    CHECK_FALSE(hasFlag(usage, BufferUsage::Vertex | BufferUsage::Index));
    CHECK((usage & BufferUsage::Index) == BufferUsage::None);

    TextureUsage textureUsage = TextureUsage::Sampled;
    textureUsage |= TextureUsage::RenderTarget;
    CHECK(hasFlag(textureUsage, TextureUsage::RenderTarget));
}

TEST_CASE("descriptors have safe defaults") {
    const GraphicsPipelineDesc pipeline{};
    CHECK_FALSE(pipeline.vertexShader.isValid());
    CHECK(pipeline.colorFormatCount == 0);
    CHECK(pipeline.colorFormats[0] == Format::Undefined);
    CHECK(pipeline.depthCompare == CompareOp::GreaterEqual);  // reverse-Z
    CHECK(pipeline.frontFace == FrontFace::CounterClockwise);

    const RenderPassDesc pass{};
    CHECK(pass.colorAttachmentCount == 0);
    CHECK_FALSE(pass.depthAttachment.texture.isValid());
    CHECK(pass.depthAttachment.clearDepth == 0.0f);
}
