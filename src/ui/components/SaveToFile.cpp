#include "SaveToFile.hpp"

#include "../common/Imw.hpp"
#include "ImGuiNotify.hpp"

#include <imgui_internal.h>
#include <misc/cpp/imgui_stdlib.h>

#include <cstdint>
#include <format>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

#ifndef __EMSCRIPTEN__
#include <filesystem>
#endif

namespace gr::od::components {

SaveToFile::SaveToFile(std::string what, std::string id) : _what(std::move(what)), _id(std::move(id)), _popupId(std::format("Save {} to file##{}", _what, _id)), _overwritePopupId(std::format("Overwrite file##{}Overwrite", _id)), _pathInputId(std::format("##{}Path", _id)) {}

void SaveToFile::open(std::string text, std::string fileName) {
#ifdef __EMSCRIPTEN__
    _saving     = Pending{.text = std::move(text), .path = std::format("download:/{}", fileName), .writer = {}};
    std::ignore = start(); // the browser asks where to put it: there is no popup
#else
    _saving        = Pending{.text = std::move(text), .path = std::move(fileName), .writer = {}};
    _openRequested = true;
#endif
}

bool SaveToFile::isOpen() const {
#ifdef __EMSCRIPTEN__
    return false;
#else
    return ImGui::IsPopupOpen(ImGui::GetID(_popupId.c_str()), ImGuiPopupFlags_AnyPopupLevel); // by ID: a string ID cannot be asked at any level
#endif
}

bool SaveToFile::start() {
    if (!_saving) {
        return false;
    }
    const std::vector<std::uint8_t> bytes(_saving->text.begin(), _saving->text.end());
    auto                            writer = gr::algorithm::fileio::writeAsync(_saving->path, bytes);
    if (!writer) {
        Notification::error(std::format("Cannot start write to '{}': {}", _saving->path, writer.error().message));
        return false;
    }
    _saving->writer = std::move(*writer);
    _saving->text.clear();
    return true;
}

void SaveToFile::poll() {
    if (!_saving || !_saving->writer || !_saving->writer->finished()) {
        return;
    }
    if (const auto result = _saving->writer->result(); !result) {
        Notification::error(std::format("Failed to write '{}': {}", _saving->path, result.error().message));
    } else {
        Notification::info(std::format("Saved {} to '{}'", _what, _saving->path));
    }
    _saving.reset();
}

void SaveToFile::draw() {
    poll();
#ifndef __EMSCRIPTEN__
    if (std::exchange(_openRequested, false)) {
        ImGui::OpenPopup(_popupId.c_str());
    }
    if (!_saving) {
        return;
    }

    ImGui::SetNextWindowSize({700.f, ImGui::GetFrameHeight() * 4.f}, ImGuiCond_Once);
    auto popup = imw::ModalPopup(_popupId.c_str(), nullptr, 0);
    if (!popup) {
        return;
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Path:");
    ImGui::SameLine();
    ImGui::InputText(_pathInputId.c_str(), &_saving->path);

    bool       closeSavePopup = false;
    const bool saveEnabled    = !_saving->path.empty();
    const bool saveBusy       = _saving->writer.has_value();

    ImGui::Separator();
    {
        imw::Disabled disabled(!saveEnabled || saveBusy);
        if ((ImGui::Button(std::format("Save###{}Confirm", _id).c_str()) || (saveEnabled && ImGui::IsKeyPressed(ImGuiKey_Enter))) && saveEnabled && !saveBusy) {
            std::error_code error;
            const bool      exists = std::filesystem::exists(_saving->path, error);
            if (error) {
                Notification::error(std::format("Cannot inspect '{}': {}", _saving->path, error.message()));
            } else if (exists) {
                ImGui::OpenPopup(_overwritePopupId.c_str());
            } else {
                closeSavePopup = start();
            }
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(std::format("Cancel###{}Cancel", _id).c_str()) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        _saving.reset();
        ImGui::CloseCurrentPopup();
        return;
    }

    ImGui::SetNextWindowSize(ImGui::GetWindowSize(), ImGuiCond_Always);
    if (auto overwritePopup = imw::ModalPopup(_overwritePopupId.c_str(), nullptr, 0)) {
        ImGui::TextWrapped("'%s' already exists. Overwrite it?", _saving->path.c_str());
        const bool acceptOverwrite = ImGui::Button(std::format("Overwrite###{}Overwrite", _id).c_str()) || (!ImGui::IsWindowAppearing() && ImGui::IsKeyPressed(ImGuiKey_Enter));
        if (acceptOverwrite && !_saving->writer.has_value()) {
            closeSavePopup = start();
            if (closeSavePopup) {
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button(std::format("Cancel###{}OverwriteCancel", _id).c_str()) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
    }

    if (closeSavePopup) {
        ImGui::CloseCurrentPopup();
    }
#endif
}

} // namespace gr::od::components
