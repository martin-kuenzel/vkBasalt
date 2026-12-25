#include "overlay.hpp"

#include <algorithm>
#include <cfloat>
#include <string>
#include <utility>

#include "imgui.h"

#include "keyboard_input.hpp"
#include "overlay_input_x11.hpp"

namespace vkBasalt
{
    Overlay::Overlay(
        LogicalDevice* pLogicalDevice, VkFormat format, VkExtent2D imageExtent, std::vector<VkImage> images, uint32_t window, bool blockInput) :
        imageExtent(imageExtent), window(window), blockInput(blockInput)
    {
        pContext = ImGui::CreateContext();
        ImGui::SetCurrentContext(pContext);

        ImGuiIO& io    = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.DisplaySize = ImVec2(imageExtent.width, imageExtent.height);
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;

        // keep it readable on high resolutions, the font only looks good at multiples of its size
        float scale = std::max(1u, (imageExtent.height + 360) / 1080);
        ImGui::GetStyle().ScaleAllSizes(scale);

        ImFontConfig fontConfig;
        fontConfig.SizePixels = 13.0f * scale;
        io.Fonts->AddFontDefault(&fontConfig);

        pRenderer = std::make_unique<OverlayRenderer>(pLogicalDevice, format, imageExtent, images, io.Fonts);
        lastFrame = std::chrono::steady_clock::now();
    }

    Overlay::~Overlay()
    {
        unblockInputX11(window);
        pRenderer.reset();
        ImGui::DestroyContext(pContext);
    }

    void Overlay::show()
    {
        appearing = true;
    }

    void Overlay::hide()
    {
        if (blockInput)
            blockInputX11(window, nullptr);
    }

    void Overlay::updateInput()
    {
        static const std::pair<ImGuiKey, uint32_t> keys[] = {
            {ImGuiKey_UpArrow, convertToKeySym("Up")},
            {ImGuiKey_DownArrow, convertToKeySym("Down")},
            {ImGuiKey_LeftArrow, convertToKeySym("Left")},
            {ImGuiKey_RightArrow, convertToKeySym("Right")},
            {ImGuiKey_Space, convertToKeySym("space")},
            {ImGuiKey_Enter, convertToKeySym("Return")},
        };

        ImGuiIO& io = ImGui::GetIO();

        auto now     = std::chrono::steady_clock::now();
        io.DeltaTime = std::clamp(std::chrono::duration<float>(now - lastFrame).count(), 0.0001f, 0.1f);
        lastFrame    = now;

        PointerState pointer = getPointerStateX11(window);
        for (const auto& [key, keySym] : keys)
        {
            io.AddKeyEvent(key, pointer.focused && isKeyPressed(keySym));
        }

        // Most games hide the cursor
        io.MouseDrawCursor = pointer.valid && pointer.focused;
        if (pointer.valid && pointer.focused)
            io.AddMousePosEvent(pointer.x * imageExtent.width, pointer.y * imageExtent.height);
        else
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, pointer.focused && pointer.left);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, pointer.focused && pointer.right);
        io.AddMouseButtonEvent(ImGuiMouseButton_Middle, pointer.focused && pointer.middle);

        if (blockInput)
        {
            BlockResult result = blockInputX11(window, &pointer);
            io.AddMouseWheelEvent(result.wheelX, result.wheelY);
            pointerLeakTime  = result.pointerLeaks ? pointerLeakTime + io.DeltaTime : 0.0f;
            keyboardLeakTime = result.keyboardLeaks ? keyboardLeakTime + io.DeltaTime : 0.0f;
        }
    }

    void Overlay::buildWindow(EffectState& effectState)
    {
        if (appearing)
            ImGui::SetNextWindowFocus();
        appearing = false;

        float margin = ImGui::GetFontSize();
        ImGui::SetNextWindowPos(ImVec2(margin, margin), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(imageExtent.width * 0.9f, imageExtent.height * 0.9f));

        ImGui::Begin("vkBasalt", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse);

        bool active = effectState.isActive();
        if (ImGui::Checkbox("Effects active", &active))
            effectState.setActive(active);

        ImGui::Separator();

        ImGui::BeginDisabled(!effectState.isActive());
        for (size_t i = 0; i < effectState.count(); i++)
        {
            // the same effect can be used more than once
            ImGui::PushID(int(i));
            bool enabled = effectState.isEnabled(i);
            if (ImGui::Checkbox(effectState.getName(i).c_str(), &enabled))
                effectState.setEnabled(i, enabled);
            ImGui::PopID();
        }
        ImGui::EndDisabled();

        // not for the moment until a key is released
        bool pointerLeaks  = pointerLeakTime > 1.0f;
        bool keyboardLeaks = keyboardLeakTime > 1.0f;
        if (pointerLeaks || keyboardLeaks)
        {
            const char* device = !keyboardLeaks ? "mouse" : !pointerLeaks ? "keyboard" : "mouse and keyboard";
            ImGui::TextDisabled("The game still receives the %s input", device);
        }

        ImGui::End();
    }

    VkCommandBuffer Overlay::draw(uint32_t imageIndex, EffectState& effectState, VkFence& fence)
    {
        ImGui::SetCurrentContext(pContext);
        updateInput();
        ImGui::NewFrame();
        buildWindow(effectState);
        ImGui::Render();
        return pRenderer->render(imageIndex, ImGui::GetDrawData(), fence);
    }
} // namespace vkBasalt
