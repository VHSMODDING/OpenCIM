// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/AssetExplorer.h"

#include "core/Log.h"
#include "core/Text.h"
#include "formats/GridMap.h"
#include "formats/Material.h"
#include "formats/ObjectMesh.h"

#include <SDL3/SDL_init.h>
#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <sstream>

namespace ocim {
namespace {

bool isText(const std::string& ext) {
    for (const char* e : {".script", ".scenario", ".campaign", ".strings", ".states", ".keys", ".fragment", ".vertex", ".shader", ".font"})
        if (ext == e) return true;
    return false;
}

std::string hexDump(const Bytes& data) {
    std::string out;
    const std::size_t n = std::min<std::size_t>(data.size(), 4096);
    char cell[16];
    for (std::size_t row = 0; row < n; row += 16) {
        std::snprintf(cell, sizeof cell, "%08zx  ", row);
        out += cell;
        std::string ascii;
        for (std::size_t i = row; i < row + 16; ++i) {
            if (i < n) {
                std::snprintf(cell, sizeof cell, "%02x ", data[i]);
                ascii += data[i] >= 32 && data[i] < 127 ? static_cast<char>(data[i]) : '.';
            } else {
                std::snprintf(cell, sizeof cell, "   ");
            }
            out += cell;
        }
        out += " " + ascii + "\n";
    }
    if (n < data.size()) out += "... (" + std::to_string(data.size()) + " bytes)\n";
    return out;
}

std::string describe(const std::string& ext, const Bytes& data) {
    std::ostringstream s;
    if (ext == ".object") {
        const ObjectMesh o = ObjectMesh::parse(data);
        s << o.mesh.vertices.size() << " vertices, " << o.mesh.indices.size() / 3 << " triangles\n";
        s << "Size: " << o.boundsMax.x - o.boundsMin.x << " x " << o.boundsMax.y - o.boundsMin.y << " x " << o.boundsMax.z - o.boundsMin.z << " m\n\nMaterials:\n";
        for (const auto& m : o.mesh.subMeshes) s << "  " << m.material << " (" << m.indexCount / 3 << " triangles)\n";
        if (!o.nodes.empty()) s << "\nNodes:\n";
        for (const auto& n : o.nodes) s << "  " << n.name << "\n";
    } else if (ext == ".material") {
        const Material m = Material::parse(data);
        s << "Name:         " << m.name << "\nDiffuse:      " << m.diffuse << "\nNormal:       " << m.normal << "\nSpecular:     " << m.specular
          << "\nIllumination: " << m.illumination << "\nOcclusion:    " << m.occlusion << "\n";
    } else if (ext == ".grid") {
        const GridMap m = GridMap::parse(data);
        s << m.width << " x " << m.depth << " cells, " << m.items.size() << " items, " << m.names.size() << " object names\n";
    }
    return s.str();
}

} // namespace

AssetExplorer::AssetExplorer(const Vfs& vfs, TextureCache& textures) : vfs_(vfs), textures_(textures) { refilter(); }
AssetExplorer::~AssetExplorer() { stopAudio(); }

void AssetExplorer::refilter() {
    shown_.clear();
    const std::string wanted = toLower(filter_);
    for (const auto& [key, file] : vfs_.files())
        if (key.find(wanted) != std::string::npos) shown_.push_back(&file);
}

void AssetExplorer::select(const Vfs::File& file) {
    selected_ = &file;
    text_.clear();
    monospace_ = false;
    const std::string ext = extension(file.path);
    if (ext == ".dds" || ext == ".bmp" || ext == ".wav") return;
    try {
        const Bytes data = vfs_.read(file);
        if (isText(ext)) {
            // The scripts use Latin-1; ImGui expects UTF-8.
            for (const std::uint8_t c : data) {
                if (c < 0x80) text_ += static_cast<char>(c);
                else {
                    text_ += static_cast<char>(0xC0 | c >> 6);
                    text_ += static_cast<char>(0x80 | (c & 0x3F));
                }
            }
        } else {
            text_ = describe(ext, data);
            if (text_.empty()) {
                text_ = hexDump(data);
                monospace_ = true;
            }
        }
    } catch (const std::exception& e) {
        text_ = std::string("This file could not be read: ") + e.what();
    }
}

void AssetExplorer::stopAudio() {
    if (audio_) SDL_DestroyAudioStream(audio_);
    audio_ = nullptr;
}

void AssetExplorer::playWave(const std::string& path) {
    stopAudio();
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        log::warning(std::string("audio is unavailable: ") + SDL_GetError());
        return;
    }
    const Bytes data = vfs_.read(path);
    SDL_AudioSpec spec;
    Uint8* samples = nullptr;
    Uint32 size = 0;
    if (!SDL_LoadWAV_IO(SDL_IOFromConstMem(data.data(), data.size()), true, &spec, &samples, &size)) {
        log::warning("cannot play " + path + ": " + SDL_GetError());
        return;
    }
    audio_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (audio_) {
        SDL_PutAudioStreamData(audio_, samples, static_cast<int>(size));
        SDL_FlushAudioStream(audio_);
        SDL_ResumeAudioStreamDevice(audio_);
    } else {
        log::warning(std::string("cannot open the audio device: ") + SDL_GetError());
    }
    SDL_free(samples);
}

void AssetExplorer::drawPreview(Request& request) {
    if (!selected_) {
        ImGui::TextDisabled("Select a file to preview it.");
        return;
    }
    const std::string& path = selected_->path;
    const std::string ext = extension(path);
    ImGui::TextWrapped("%s", path.c_str());
    ImGui::TextDisabled("%llu bytes, from %s", static_cast<unsigned long long>(selected_->size),
                        selected_->archive ? selected_->archive->path().filename().string().c_str() : "a loose file");
    if (ImGui::Button("Copy path")) ImGui::SetClipboardText(path.c_str());
    if (ext == ".object") {
        ImGui::SameLine();
        if (ImGui::Button("Show in 3D")) request.mesh = path;
    } else if (ext == ".grid") {
        ImGui::SameLine();
        if (ImGui::Button("Open city")) request.map = path;
    } else if (ext == ".wav") {
        ImGui::SameLine();
        if (ImGui::Button("Play")) playWave(path);
        ImGui::SameLine();
        if (ImGui::Button("Stop")) stopAudio();
    }
    ImGui::Separator();
    if (ext == ".dds" || ext == ".bmp") {
        const auto& t = textures_.get(path);
        ImGui::Text("%d x %d", t.width, t.height);
        const ImVec2 room = ImGui::GetContentRegionAvail();
        const float w = static_cast<float>(t.width), h = static_cast<float>(t.height);
        const float scale = std::min({room.x / w, room.y / h, 4.0f});
        if (scale > 0) ImGui::Image(static_cast<ImTextureID>(t.id), {w * scale, h * scale});
    } else if (!text_.empty()) {
        ImGui::InputTextMultiline("##content", text_.data(), text_.size() + 1, ImGui::GetContentRegionAvail(), ImGuiInputTextFlags_ReadOnly);
    }
}

AssetExplorer::Request AssetExplorer::draw(bool* open) {
    Request request;
    ImGui::SetNextWindowSize({900, 560}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Asset explorer", open)) {
        ImGui::SetNextItemWidth(300);
        if (ImGui::InputTextWithHint("##filter", "Filter, e.g. tram or .dds", filter_, sizeof filter_)) refilter();
        ImGui::SameLine();
        ImGui::TextDisabled("%zu files", shown_.size());
        if (ImGui::BeginChild("list", {ImGui::GetContentRegionAvail().x * 0.45f, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX)) {
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(shown_.size()));
            while (clipper.Step())
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    const Vfs::File& f = *shown_[static_cast<std::size_t>(i)];
                    if (ImGui::Selectable(f.path.c_str(), selected_ == &f)) select(f);
                }
        }
        ImGui::EndChild();
        ImGui::SameLine();
        if (ImGui::BeginChild("preview", {0, 0}, ImGuiChildFlags_Borders)) drawPreview(request);
        ImGui::EndChild();
    }
    ImGui::End();
    return request;
}

} // namespace ocim
