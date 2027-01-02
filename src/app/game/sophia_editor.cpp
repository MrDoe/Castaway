// Options -> Chat: what she remembers (of this save) and her character (the
// system prompt her model is given), both to be changed by hand.
#include "app/app.hpp"
#include "app/game/game_runtime.hpp"

#include <algorithm>
#include <cstdio>
#include <imgui.h>
#include <vector>

namespace vf {
namespace app {

namespace {

// Broken into lines of at most `width` characters at its spaces: ImGui's text box
// wraps nothing, and her prompt is a few very long lines. (To the model a line
// break is as good as the space it stands for.)
std::string wrapped(const std::string& text, size_t width)
{
    std::string out = text;
    size_t start = 0, space = std::string::npos;
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i] == '\n') {
            start = i + 1;
            space = std::string::npos;
        } else if (out[i] == ' ') {
            space = i;
        }
        if (i - start >= width && space != std::string::npos) {
            out[space] = '\n';
            start = space + 1;
            space = std::string::npos;
        }
    }
    return out;
}

} // namespace

void App::sophiaPromptApply()
{
    GameRuntime& g = m_game;
    // (a scenery without a prompt has no talking Sophia: nothing of his switches one on)
    g.data.sophiaChat.system =
        g.settings.sophiaPrompt.empty() || g.sceneryPrompt.empty() ? g.sceneryPrompt : g.settings.sophiaPrompt;
}

void App::sophiaEditorDraw()
{
    GameRuntime& g = m_game;
    if (g.sceneryPrompt.empty())
        return;
    ImGui::Spacing();
    if (ImGui::CollapsingHeader("Her character (system prompt)")) {
        static std::vector<char> text(1 << 16);
        const size_t width = size_t(std::max(30.f, ImGui::GetContentRegionAvail().x / ImGui::CalcTextSize("n").x - 3.f));
        std::snprintf(text.data(), text.size(), "%s", wrapped(g.data.sophiaChat.system, width).c_str());
        if (ImGui::InputTextMultiline("##sophia-prompt", text.data(), text.size(),
                                      ImVec2(-1.f, 14.f * ImGui::GetTextLineHeight()))) {
            g.settings.sophiaPrompt = text.data();
            sophiaPromptApply();
        }
        if (ImGui::IsItemDeactivatedAfterEdit())
            vf::game::saveSettings(g.settingsFile, g.settings);
        if (!g.settings.sophiaPrompt.empty())
            ImGui::TextWrapped("This is your own version. Later changes to the original do not reach it.");
        ImGui::BeginDisabled(g.settings.sophiaPrompt.empty());
        if (ImGui::Button("Back to the original")) {
            g.settings.sophiaPrompt.clear();
            sophiaPromptApply();
            vf::game::saveSettings(g.settingsFile, g.settings);
            g.audio.play("click");
        }
        ImGui::EndDisabled();
    }
    if (ImGui::CollapsingHeader("What she remembers")) {
        if (!g.worldReady) {
            ImGui::TextWrapped("Her memories belong to a saved game: load one first.");
            return;
        }
        std::vector<vf::game::SophFact>& memory = g.state.sophiaMemory;
        bool changed = false;
        int gone = -1;
        if (memory.empty())
            ImGui::TextDisabled("Nothing yet.");
        for (size_t i = 0; i < memory.size(); ++i) {
            ImGui::PushID(int(i));
            ImGui::TextDisabled("%s", memory[i].kind.c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton("Forget"))
                gone = int(i);
            char line[1024];
            std::snprintf(line, sizeof(line), "%s", memory[i].text.c_str());
            ImGui::SetNextItemWidth(-1.f);
            if (ImGui::InputText("##fact", line, sizeof(line)))
                memory[i].text = line;
            changed = ImGui::IsItemDeactivatedAfterEdit() || changed;
            ImGui::PopID();
        }
        if (gone >= 0) {
            memory.erase(memory.begin() + gone);
            changed = true;
        }
        if (ImGui::Button("Add a memory"))
            memory.push_back({ "person", "" });
        if (changed) {
            std::erase_if(memory, [](const vf::game::SophFact& f) { return f.text.empty(); });
            {
                std::lock_guard<std::mutex> lk(g.mind.mtx);
                g.mind.factEmbeddings.clear(); // (worked out anew from the words)
            }
            gameSave();
        }
    }
}

} // namespace app
} // namespace vf
