#include "application.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <imgui.h>

namespace application {
namespace {

using graphics::internal::context;

constexpr uint16_t segments = 12;
constexpr uint16_t rings = 8;
constexpr uint16_t vertexCount = segments * rings + 2;
constexpr float panelWidth = 300.0f;

struct Buffer {
    VkBuffer handle{};
    VmaAllocation allocation{};
};

struct Uniform {
    glm::mat4 mvp;
    glm::vec4 tint;
};
static_assert(offsetof(Uniform, tint) == 64 && sizeof(Uniform) == 80);

struct Object {
    glm::vec3 position;
    glm::vec3 rotation{0};
    glm::vec3 scale{1};
    glm::vec3 tint;
    Buffer uniform;
    VkDescriptorSet set{};
};

std::array<Object, 2> objects{{
    {.position = {-1.35f, 0, 0}, .tint = {0.25f, 0.85f, 1}},
    {.position = {1.35f, 0, 0}, .scale = glm::vec3(0.82f), .tint = {1, 0.62f, 0.3f}},
}};
Buffer vertices;
Buffer indices;
uint32_t indexCount{};
VkDescriptorSetLayout setLayout{};
VkDescriptorPool descriptorPool{};
VkPipelineLayout pipelineLayout{};
VkPipeline pipeline{};
VkShaderModule vertexShader{}, fragmentShader{};

int projection{};
int selected{};
bool playing = true;
float speed = 1.0f;
float radius = 0.65f;
float height = 0.35f;
double phase{};
double lastTime = -1;

void check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) {
        throw std::runtime_error(std::string(operation) + ": " + std::to_string(result));
    }
}

void writeBuffer(const Buffer& buffer, const void* data, VkDeviceSize size) {
    check(vmaCopyMemoryToAllocation(context.allocator, data, buffer.allocation, 0, size),
          "vmaCopyMemoryToAllocation");
}

void createBuffer(Buffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage) {
    const VkBufferCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    const VmaAllocationCreateInfo allocation{
        .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO,
    };
    check(vmaCreateBuffer(context.allocator, &info, &allocation, &buffer.handle,
                          &buffer.allocation, nullptr), "vmaCreateBuffer");
}

void createMesh() {
    std::array<glm::vec3, vertexCount> positions;
    positions.front() = {0, 1, 0};
    positions.back() = {0, -1, 0};

    for (uint16_t ring = 0; ring < rings; ++ring) {
        const float theta = glm::pi<float>() * (ring + 1) / (rings + 1);
        for (uint16_t segment = 0; segment < segments; ++segment) {
            const float phi = glm::two_pi<float>() * segment / segments;
            positions[1 + ring * segments + segment] = {
                std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi),
            };
        }
    }

    std::vector<uint16_t> elements;
    elements.reserve(6 * rings * segments);
    for (uint16_t segment = 0; segment < segments; ++segment) {
        const uint16_t next = (segment + 1) % segments;
        elements.insert(elements.end(), {0, uint16_t(1 + next), uint16_t(1 + segment)});
        for (uint16_t ring = 0; ring + 1 < rings; ++ring) {
            const uint16_t a = 1 + ring * segments + segment;
            const uint16_t b = 1 + ring * segments + next;
            const uint16_t c = a + segments;
            const uint16_t d = b + segments;
            elements.insert(elements.end(), {a, b, c, b, d, c});
        }
        const uint16_t lastRing = 1 + (rings - 1) * segments;
        elements.insert(elements.end(), {vertexCount - 1, uint16_t(lastRing + segment),
                                         uint16_t(lastRing + next)});
    }

    const VkDeviceSize indexBytes = elements.size() * sizeof(elements[0]);
    createBuffer(vertices, sizeof(positions), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    writeBuffer(vertices, positions.data(), sizeof(positions));
    createBuffer(indices, indexBytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    writeBuffer(indices, elements.data(), indexBytes);
    indexCount = static_cast<uint32_t>(elements.size());
}

void createDescriptors() {
    const VkDescriptorSetLayoutBinding binding{
        .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
    };
    const VkDescriptorSetLayoutCreateInfo layoutInfo{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1, .pBindings = &binding,
    };
    check(vkCreateDescriptorSetLayout(context.device, &layoutInfo, nullptr, &setLayout),
          "vkCreateDescriptorSetLayout");

    constexpr uint32_t count = objects.size();
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, count};
    const VkDescriptorPoolCreateInfo poolInfo{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = count, .poolSizeCount = 1, .pPoolSizes = &size,
    };
    check(vkCreateDescriptorPool(context.device, &poolInfo, nullptr, &descriptorPool),
          "vkCreateDescriptorPool");

    const std::array layouts{setLayout, setLayout};
    std::array<VkDescriptorSet, count> sets;
    const VkDescriptorSetAllocateInfo allocInfo{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = descriptorPool, .descriptorSetCount = count, .pSetLayouts = layouts.data(),
    };
    check(vkAllocateDescriptorSets(context.device, &allocInfo, sets.data()),
          "vkAllocateDescriptorSets");

    for (size_t i = 0; i < objects.size(); ++i) {
        auto& object = objects[i];
        object.set = sets[i];
        createBuffer(object.uniform, sizeof(Uniform), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        const VkDescriptorBufferInfo bufferInfo{object.uniform.handle, 0, sizeof(Uniform)};
        const VkWriteDescriptorSet write{
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = object.set, .dstBinding = 0,
            .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            .pBufferInfo = &bufferInfo,
        };
        vkUpdateDescriptorSets(context.device, 1, &write, 0, nullptr);
    }
}

VkShaderModule loadShader(const char* filename) {
    std::ifstream file(filename, std::ios::binary | std::ios::ate);
    const auto size = file.tellg();
    if (size <= 0 || size % sizeof(uint32_t) != 0) {
        throw std::runtime_error(std::string("Invalid SPIR-V file: ") + filename);
    }
    std::vector<uint32_t> code(static_cast<size_t>(size) / sizeof(uint32_t));
    if (!file.seekg(0).read(reinterpret_cast<char*>(code.data()), size)) {
        throw std::runtime_error(std::string("Cannot read SPIR-V file: ") + filename);
    }
    const VkShaderModuleCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = static_cast<size_t>(size), .pCode = code.data(),
    };
    VkShaderModule shader{};
    check(vkCreateShaderModule(context.device, &info, nullptr, &shader), "vkCreateShaderModule");
    return shader;
}

void createPipeline() {
    vertexShader = loadShader(LAB_SHADER_DIR "/sphere.vert.spv");
    fragmentShader = loadShader(LAB_SHADER_DIR "/sphere.frag.spv");
    const VkPipelineShaderStageCreateInfo stages[] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
         VK_SHADER_STAGE_VERTEX_BIT, vertexShader, "main", nullptr},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
         VK_SHADER_STAGE_FRAGMENT_BIT, fragmentShader, "main", nullptr},
    };
    const VkVertexInputBindingDescription binding{0, sizeof(glm::vec3), VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription attribute{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0};
    const VkPipelineVertexInputStateCreateInfo vertexInput{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount = 1, .pVertexAttributeDescriptions = &attribute,
    };
    const VkPipelineInputAssemblyStateCreateInfo assembly{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    const VkPipelineViewportStateCreateInfo viewportState{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .scissorCount = 1,
    };
    const VkPipelineRasterizationStateCreateInfo rasterization{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_BACK_BIT,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1,
    };
    const VkPipelineMultisampleStateCreateInfo multisample{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    const VkPipelineDepthStencilStateCreateInfo depth{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS,
    };
    const VkPipelineColorBlendAttachmentState colorAttachment{
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    const VkPipelineColorBlendStateCreateInfo blend{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &colorAttachment,
    };
    const VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    const VkPipelineDynamicStateCreateInfo dynamic{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2, .pDynamicStates = states,
    };
    const VkPipelineLayoutCreateInfo layoutInfo{
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &setLayout,
    };
    check(vkCreatePipelineLayout(context.device, &layoutInfo, nullptr, &pipelineLayout),
          "vkCreatePipelineLayout");
    const VkGraphicsPipelineCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2, .pStages = stages, .pVertexInputState = &vertexInput,
        .pInputAssemblyState = &assembly, .pViewportState = &viewportState,
        .pRasterizationState = &rasterization, .pMultisampleState = &multisample,
        .pDepthStencilState = &depth, .pColorBlendState = &blend, .pDynamicState = &dynamic,
        .layout = pipelineLayout, .renderPass = context.render_pass,
    };
    check(vkCreateGraphicsPipelines(context.device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline),
          "vkCreateGraphicsPipelines");

    vkDestroyShaderModule(context.device, fragmentShader, nullptr);
    vkDestroyShaderModule(context.device, vertexShader, nullptr);
    vertexShader = fragmentShader = VK_NULL_HANDLE;
}

glm::mat4 modelMatrix(size_t index) {
    const auto& object = objects[index];
    const float t = static_cast<float>(phase);
    glm::vec3 position = object.position;
    glm::vec3 rotation = glm::radians(object.rotation);
    if (index == 0) {
        position += glm::vec3(radius * std::sin(t), height * std::sin(3 * t),
                              radius * std::sin(2 * t));
        rotation += glm::vec3(t, 2 * t, 0.35f * std::sin(3 * t));
    }

    glm::mat4 model = glm::translate(glm::mat4(1), position);
    model = glm::rotate(model, rotation.z, {0, 0, 1});
    model = glm::rotate(model, rotation.y, {0, 1, 0});
    model = glm::rotate(model, rotation.x, {1, 0, 0});
    return glm::scale(model, object.scale);
}

} // namespace

bool initialize() {
    try {
        createMesh();
        createDescriptors();
        createPipeline();
        return true;
    } catch (const std::exception& error) {
        std::cerr << "Lab initialization failed: " << error.what() << '\n';
        shutdown();
        return false;
    }
}

void shutdown() {
    vkDeviceWaitIdle(context.device);
    vkDestroyPipeline(context.device, pipeline, nullptr);
    vkDestroyShaderModule(context.device, fragmentShader, nullptr);
    vkDestroyShaderModule(context.device, vertexShader, nullptr);
    vkDestroyPipelineLayout(context.device, pipelineLayout, nullptr);
    vkDestroyDescriptorPool(context.device, descriptorPool, nullptr);
    vkDestroyDescriptorSetLayout(context.device, setLayout, nullptr);
    for (auto& object : objects) {
        vmaDestroyBuffer(context.allocator, object.uniform.handle, object.uniform.allocation);
    }
    vmaDestroyBuffer(context.allocator, indices.handle, indices.allocation);
    vmaDestroyBuffer(context.allocator, vertices.handle, vertices.allocation);
}

void update(double time) {
    if (playing && lastTime >= 0) {
        phase = std::fmod(phase + (time - lastTime) * speed, glm::two_pi<double>());
    }
    lastTime = time;

    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize({panelWidth, ImGui::GetIO().DisplaySize.y});
    ImGui::Begin("Sphere controls", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                 ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);

    ImGui::Text("%u vertices / %u triangles per sphere", unsigned(vertexCount), indexCount / 3);
    ImGui::SeparatorText("Projection");
    ImGui::Combo("Mode", &projection, "Perspective\0Orthographic\0");
    ImGui::SeparatorText("Transform and color");
    ImGui::Combo("Object", &selected, "Sphere 1\0Sphere 2\0");
    auto& object = objects[selected];
    ImGui::DragFloat3("Position", glm::value_ptr(object.position), 0.02f, -5, 5, "%.2f",
                      ImGuiSliderFlags_AlwaysClamp);
    ImGui::DragFloat3("Rotation", glm::value_ptr(object.rotation), 0.5f, -180, 180, "%.0f deg",
                      ImGuiSliderFlags_AlwaysClamp);
    ImGui::DragFloat3("Scale", glm::value_ptr(object.scale), 0.01f, 0.15f, 3, "%.2f",
                      ImGuiSliderFlags_AlwaysClamp);
    ImGui::ColorEdit3("Tint", glm::value_ptr(object.tint));
    ImGui::SeparatorText("Animation / Sphere 1");
    if (ImGui::Button(playing ? "Pause" : "Play", {90, 0})) {
        playing = !playing;
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset phase")) {
        phase = 0;
    }
    ImGui::SliderFloat("Speed", &speed, 0.1f, 3);
    ImGui::SliderFloat("Radius", &radius, 0, 2);
    ImGui::SliderFloat("Height", &height, 0, 1.5f);
    ImGui::Text("Phase %.2f rad", phase);
    ImGui::End();
}

void render(const graphics::internal::FrameData& frame) {
    const auto extent = context.swapchain_extent;
    const auto margin = static_cast<uint32_t>(panelWidth * ImGui::GetIO().DisplayFramebufferScale.x);
    const uint32_t left = extent.width > margin ? margin : 0;
    const float width = static_cast<float>(extent.width - left);
    const float screenHeight = static_cast<float>(extent.height);
    const float aspect = width / screenHeight;
    const float halfHeight = 2.8f * glm::max(1.0f, 1.1f / aspect);
    constexpr float cameraDistance = 7.5f;
    glm::mat4 proj = projection == 0
        ? glm::perspectiveRH_ZO(2 * std::atan(halfHeight / cameraDistance), aspect, 0.1f, 50.0f)
        : glm::orthoRH_ZO(-halfHeight * aspect, halfHeight * aspect,
                          -halfHeight, halfHeight, 0.1f, 50.0f);
    proj[1][1] *= -1;
    const glm::mat4 view = glm::lookAt(glm::vec3(0, 1.2f, cameraDistance), glm::vec3(0),
                                     glm::vec3(0, 1, 0));

    // prepare() waited for the previous frame before these uniform writes.
    for (size_t i = 0; i < objects.size(); ++i) {
        const Uniform uniform{proj * view * modelMatrix(i), glm::vec4(objects[i].tint, 1)};
        writeBuffer(objects[i].uniform, &uniform, sizeof(uniform));
    }

    const auto cmd = frame.command_buffer;
    const VkCommandBufferBeginInfo begin{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    check(vkBeginCommandBuffer(cmd, &begin), "vkBeginCommandBuffer");
    const VkClearValue clears[] = {
        {.color = {{0.013f, 0.020f, 0.033f, 1}}},
        {.depthStencil = {1, 0}},
    };
    const VkRenderPassBeginInfo pass{
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = context.render_pass, .framebuffer = frame.framebuffer,
        .renderArea = {{0, 0}, extent}, .clearValueCount = 2, .pClearValues = clears,
    };
    vkCmdBeginRenderPass(cmd, &pass, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport viewport{static_cast<float>(left), 0, width, screenHeight, 0, 1};
    const VkRect2D scissor{{static_cast<int32_t>(left), 0}, {extent.width - left, extent.height}};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    constexpr VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vertices.handle, &offset);
    vkCmdBindIndexBuffer(cmd, indices.handle, 0, VK_INDEX_TYPE_UINT16);
    for (const auto& object : objects) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout,
                                0, 1, &object.set, 0, nullptr);
        vkCmdDrawIndexed(cmd, indexCount, 1, 0, 0, 0);
    }
    vkCmdEndRenderPass(cmd);
    check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");
}

} // namespace application
