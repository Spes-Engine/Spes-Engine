#include <doctest.h>

#include <cstddef>
#include <cstdint>
#include <vector>

#include "spes/rhi_vulkan/vulkan_device.h"

namespace {

TEST_CASE("vulkan device creates when a Vulkan driver is available") {
    spes::rhi_vulkan::VulkanDeviceDesc desc{};
    desc.appName = "spes_rhi_vulkan_tests";
    desc.enableValidation = false;

    auto deviceResult = spes::rhi_vulkan::createVulkanDevice(desc);
    if (!deviceResult.hasValue()) {
        // No Vulkan loader/driver/GPU on this machine (common on CI runners). The API must
        // report failure cleanly rather than crashing.
        MESSAGE("Vulkan device not available: ", deviceResult.error().message);
        return;
    }

    auto& device = *deviceResult.value();
    CHECK(deviceResult.value() != nullptr);

    SUBCASE("buffer create/write/destroy") {
        spes::rhi::BufferDesc bd{};
        bd.size = 64;
        bd.usage = static_cast<spes::u8>(spes::rhi::BufferUsage::CopyDestination) |
                   static_cast<spes::u8>(spes::rhi::BufferUsage::Vertex);
        bd.cpuWritable = true;
        auto buf = device.createBuffer(bd);
        REQUIRE(buf.hasValue());
        CHECK(buf.value().isValid());

        const std::uint32_t words[4] = {1u, 2u, 3u, 4u};
        const auto bytes = std::as_bytes(std::span{words});
        auto wr = device.writeBuffer(buf.value(), 0, bytes);
        CHECK(wr.hasValue());

        device.destroyBuffer(buf.value());
    }

    SUBCASE("command list record and submit") {
        auto cl = device.createCommandList();
        REQUIRE(cl.hasValue());
        CHECK(cl.value().isValid());

        spes::rhi::CommandList* cmd = device.commandList(cl.value());
        REQUIRE(cmd != nullptr);
        cmd->begin();
        cmd->end();

        auto submit = device.submit(cl.value());
        CHECK(submit.hasValue());

        auto idle = device.waitIdle();
        CHECK(idle.hasValue());

        device.destroyCommandList(cl.value());
    }

    device.waitIdle();
}

}  // namespace
