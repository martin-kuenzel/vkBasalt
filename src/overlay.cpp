#include "overlay.hpp"

#include <algorithm>
#include <cfloat>
#include <string>
#include <utility>

#include "imgui.h"

#include "effect_catalog.hpp"
#include "keyboard_input.hpp"
#include "overlay_input_x11.hpp"

namespace vkBasalt
{
    namespace
    {
        void buildSetting(const EffectSetting& setting, Config& config)
        {
            // enter would open a text input otherwise, but there is no input of numbers
            constexpr ImGuiSliderFlags flags = ImGuiSliderFlags_NoInput;

            const char* label   = setting.label.c_str();
            double      value   = setting.getValue(config);
            bool        changed = false;

            ImGui::PushID(setting.name.c_str());
            switch (setting.type)
            {
                case EffectSetting::Type::Bool:
                {
                    bool checked = value != 0.0;
                    changed      = ImGui::Checkbox(label, &checked);
                    value        = checked;
                    break;
                }
                case EffectSetting::Type::Int:
                {
                    int number = int(value);
                    changed    = setting.hasRange() ? ImGui::SliderInt(label, &number, int(setting.min), int(setting.max), "%d", flags)
                                                    : ImGui::DragInt(label, &number, 0.1f, 0, 0, "%d", flags);
                    value      = number;
                    break;
                }
                case EffectSetting::Type::Float:
                {
                    float       number = float(value);
                    std::string format = "%." + std::to_string(setting.getPrecision()) + "f";
                    float       speed  = setting.step > 0.0 ? float(setting.step) : 0.01f;
                    changed = setting.hasRange() ? ImGui::SliderFloat(label, &number, float(setting.min), float(setting.max), format.c_str(), flags)
                                                 : ImGui::DragFloat(label, &number, speed, 0.0f, 0.0f, format.c_str(), flags);
                    value   = number;
                    break;
                }
                case EffectSetting::Type::Choice:
                {
                    bool        known   = value >= 0.0 && value < setting.items.size();
                    std::string preview = known ? setting.items[size_t(value)] : std::to_string(int(value));
                    if (ImGui::BeginCombo(label, preview.c_str()))
                    {
                        for (size_t i = 0; i < setting.items.size(); i++)
                        {
                            ImGui::PushID(int(i));
                            if (ImGui::Selectable(setting.items[i].c_str(), value == i))
                            {
                                value   = i;
                                changed = true;
                            }
                            if (value == i)
                                ImGui::SetItemDefaultFocus();
                            ImGui::PopID();
                        }
                        ImGui::EndCombo();
                    }
                    break;
                }
            }
            ImGui::PopID();

            if (!setting.tooltip.empty() && ImGui::BeginItemTooltip())
            {
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
                ImGui::TextUnformatted(setting.tooltip.c_str());
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }

            if (changed)
                setting.setValue(config, value);
        }

        void buildSettings(const std::vector<EffectSetting>& settings, Config& config)
        {
            // an effect could be called Settings as well
            if (settings.empty() || !ImGui::TreeNode("Settings##tree"))
                return;

            ImGui::PushItemWidth(ImGui::GetFontSize() * 12.0f);
            for (const EffectSetting& setting : settings)
            {
                buildSetting(setting, config);
            }
            ImGui::PopItemWidth();

            if (ImGui::SmallButton("Reset"))
            {
                for (const EffectSetting& setting : settings)
                {
                    config.resetOption(setting.name);
                }
            }
            ImGui::SetItemTooltip("Use the values of the config file again");
            ImGui::TreePop();
        }
        // ImGui would hide everything after ## in a label, but the names of effects come from files
        bool buildNameCheckbox(const std::string& name, bool& checked)
        {
            if (name.find("##") == std::string::npos)
                return ImGui::Checkbox(name.c_str(), &checked);

            bool changed = ImGui::Checkbox("##checkbox", &checked);
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
            ImGui::TextUnformatted(name.c_str());
            if (!ImGui::IsItemClicked())
                return changed;
            checked = !checked;
            return true;
        }

        // 0 if the name doesn't start with a letter
        char getFirstLetter(const std::string& name)
        {
            char c = name.empty() ? 0 : name[0];
            if (c >= 'a' && c <= 'z')
                c += 'A' - 'a';
            return c >= 'A' && c <= 'Z' ? c : 0;
        }
    } // namespace

    Overlay::Overlay(LogicalDevice*       pLogicalDevice,
                     VkFormat             viewFormat,
                     VkExtent2D           imageExtent,
                     std::vector<VkImage> images,
                     uint32_t             window,
                     bool                 blockInput) :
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

        try
        {
            pRenderer = std::make_unique<OverlayRenderer>(pLogicalDevice, viewFormat, imageExtent, images, io.Fonts);
        }
        catch (...)
        {
            // the destructor isn't called if the constructor fails
            ImGui::DestroyContext(pContext);
            throw;
        }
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
        appearing      = true;
        showSaveResult = false;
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

    void Overlay::buildEffect(size_t index, EffectState& effectState, const std::vector<EffectSetting>& settings, Config& config)
    {
        // the same effect can be used more than once
        ImGui::PushID(int(index));
        bool enabled = effectState.isEnabled(index);
        if (buildNameCheckbox(effectState.getName(index), enabled))
            effectState.setEnabled(index, enabled);

        const std::string& error = effectState.getError(index);
        if (!error.empty())
        {
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.4f, 1.0f));
            ImGui::TextWrapped("%s", error.c_str());
            ImGui::PopStyleColor();
            ImGui::PopTextWrapPos();
        }

        buildSettings(settings, config);
        ImGui::PopID();
    }

    // The effects that are not in the config: first the built-in ones, then the shaders
    void Overlay::buildExtraEffects(EffectState& effectState, const std::vector<std::vector<EffectSetting>>& effectSettings, Config& config)
    {
        size_t begin = effectState.getConfiguredCount();
        size_t end   = effectState.count();
        if (begin == end)
            return;

        size_t enabledCount = 0;
        size_t firstShader  = end;
        for (size_t i = end; i-- > begin;)
        {
            enabledCount += effectState.isEnabled(i);
            if (!isBuiltinEffect(effectState.getName(i)))
                firstShader = i;
        }

        ImGui::Separator();

        // the part after ### is the ID, so that it stays open when the count changes
        std::string label = "More effects (" + std::to_string(enabledCount) + " of " + std::to_string(end - begin) + " on)###extra effects";
        if (!ImGui::TreeNode(label.c_str()))
            return;

        for (size_t i = begin; i < firstShader; i++)
        {
            buildEffect(i, effectState, effectSettings[i], config);
        }

        if (firstShader != end)
            ImGui::SeparatorText("ReShade");

        // there is no text input for a search, but these buttons lead to the first shader with that letter
        if (end - firstShader > 20)
        {
            char lastLetter = 0;
            int  count      = 0;
            for (size_t i = firstShader; i < end; i++)
            {
                char letter = getFirstLetter(effectState.getName(i));
                if (letter == 0 || letter == lastLetter)
                    continue;
                if (count++ % 13 != 0)
                    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
                if (ImGui::SmallButton(std::string(1, letter).c_str()))
                    jumpLetter = letter;
                lastLetter = letter;
            }
        }

        for (size_t i = firstShader; i < end; i++)
        {
            if (jumpLetter && getFirstLetter(effectState.getName(i)) == jumpLetter)
            {
                ImGui::SetKeyboardFocusHere();
                ImGui::SetScrollHereY(0.0f);
                jumpLetter = 0;
            }
            buildEffect(i, effectState, effectSettings[i], config);
        }
        ImGui::TreePop();
    }

    void Overlay::buildSaveButton(EffectState& effectState, Config& config)
    {
        std::map<std::string, std::string> stateOptions = effectState.getChangedOptions();

        bool unsaved = !stateOptions.empty() || !config.getChangedOptions().empty();
        ImGui::BeginDisabled(!unsaved);
        if (ImGui::Button("Save"))
        {
            saveResult     = config.save(stateOptions);
            showSaveResult = true;
            unsaved        = !saveResult.error.empty();
            if (!unsaved)
                effectState.setSaved();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();

        // The result is outdated after the next change
        if (unsaved == saveResult.error.empty())
            showSaveResult = false;

        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
        if (!showSaveResult)
            ImGui::TextDisabled(unsaved ? "Unsaved changes" : "No unsaved changes");
        else if (saveResult.error.empty())
            ImGui::TextWrapped("Saved to %s", saveResult.fileName.c_str());
        else
            ImGui::TextWrapped("Could not save: %s", saveResult.error.c_str());

        std::string mixedName = effectState.getMixedName();
        if (!mixedName.empty())
            ImGui::TextWrapped("%s is used more than once, it can only be saved as off if all of them are off", mixedName.c_str());
        ImGui::PopTextWrapPos();
    }

    void Overlay::buildWindow(EffectState& effectState, const std::vector<std::vector<EffectSetting>>& effectSettings, Config& config)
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

        // only the effects scroll if there are too many of them
        float maxHeight = imageExtent.height * 0.9f - ImGui::GetCursorPosY() - footerHeight - ImGui::GetStyle().WindowPadding.y;
        ImGui::SetNextWindowSizeConstraints(ImVec2(footerWidth, 0.0f), ImVec2(FLT_MAX, std::max(maxHeight, ImGui::GetFrameHeight() * 3.0f)));
        ImGui::BeginChild("effects", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeX | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);

        ImGui::BeginDisabled(!effectState.isActive());
        for (size_t i = 0; i < effectState.getConfiguredCount(); i++)
        {
            buildEffect(i, effectState, effectSettings[i], config);
        }
        buildExtraEffects(effectState, effectSettings, config);
        ImGui::EndDisabled();
        // the bottom of the last line would be cut off
        ImGui::Dummy(ImVec2(0.0f, 1.0f));
        ImGui::EndChild();

        ImGui::BeginGroup();
        ImGui::Separator();
        buildSaveButton(effectState, config);

        // not for the moment until a key is released
        bool pointerLeaks  = pointerLeakTime > 1.0f;
        bool keyboardLeaks = keyboardLeakTime > 1.0f;
        if (pointerLeaks || keyboardLeaks)
        {
            const char* device = !keyboardLeaks ? "mouse" : !pointerLeaks ? "keyboard" : "mouse and keyboard";
            ImGui::TextDisabled("The game still receives the %s input", device);
        }

        ImGui::EndGroup();
        footerWidth  = ImGui::GetItemRectSize().x;
        footerHeight = ImGui::GetItemRectSize().y + ImGui::GetStyle().ItemSpacing.y;

        ImGui::End();
    }

    VkCommandBuffer Overlay::draw(
        uint32_t imageIndex, EffectState& effectState, const std::vector<std::vector<EffectSetting>>& effectSettings, Config& config, VkFence& fence)
    {
        ImGui::SetCurrentContext(pContext);
        updateInput();
        ImGui::NewFrame();
        buildWindow(effectState, effectSettings, config);
        ImGui::Render();
        return pRenderer->render(imageIndex, ImGui::GetDrawData(), fence);
    }
} // namespace vkBasalt
