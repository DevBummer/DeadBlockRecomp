// deadblock - ReXGlue Recompiled Project (Recomp Launcher & Standalone Ready)

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>
#include <rex/app/title_app.h>
#include <rex/apu/audio_system.h>
#include <rex/chrono.h>
#include <rex/filesystem/file_system.h>
#include <rex/filesystem/file_system_factory.h>
#include <rex/filesystem/stfs.h>
#include <rex/gpu/graphics_system.h>
#include <rex/hid/input_system.h>
#include <rex/input_keys.h>
#include <rex/kernel/guest_memory.h>
#include <rex/memory/endian.h>
#include <rex/settings_registry.h>
#include <rex/ui/ui_system.h>
#include <rex/xam/achievement_manager.h>
#include <rex/xam/content_manager.h>

#include "deadblock_bg.h"
#include "generated/default/deadblock_init.h"
#include "netplay.h"

namespace {

constexpr rex::u32 kDeadBlockTitleId = 0x58410B48;

std::filesystem::path GetExecutableDir() {
#if REX_PLATFORM_WIN32
  wchar_t exe_buf[MAX_PATH] = {};
  if (GetModuleFileNameW(nullptr, exe_buf, MAX_PATH) > 0) {
    return std::filesystem::path(exe_buf).parent_path();
  }
#endif
  return std::filesystem::current_path();
}

std::filesystem::path GetConfigPath() {
  return GetExecutableDir() / "deadblock.toml";
}

void AppendNetplayLog(const std::string &line) {
  std::ofstream f(GetExecutableDir() / "netplay_debug.log", std::ios::app);
  if (f) {
    f << line << "\n";
  }
}

#if REX_PLATFORM_WIN32
LONG WINAPI DeadBlockCrashHandler(EXCEPTION_POINTERS *ep) {
  std::ofstream f(GetExecutableDir() / "netplay_debug.log", std::ios::app);
  if (f && ep && ep->ExceptionRecord) {
    HMODULE mod = nullptr;
    char mod_name[MAX_PATH] = "unknown";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(
                               ep->ExceptionRecord->ExceptionAddress),
                           &mod)) {
      GetModuleFileNameA(mod, mod_name, MAX_PATH);
    }
    const uintptr_t addr =
        reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
    const uintptr_t base = reinterpret_cast<uintptr_t>(mod);
    char buf[512];
    std::snprintf(buf, sizeof(buf),
                  "CRASH: code=0x%08lX addr=0x%llX module=%s offset=0x%llX",
                  ep->ExceptionRecord->ExceptionCode,
                  static_cast<unsigned long long>(addr), mod_name,
                  static_cast<unsigned long long>(addr - base));
    f << buf << "\n";
    f.flush();
  }
  return EXCEPTION_CONTINUE_SEARCH;
}
#endif

std::filesystem::path GetAssetsDir() { return GetExecutableDir() / "assets"; }

std::filesystem::path GetDlcDir() { return GetExecutableDir() / "dlc"; }

bool HasInstalledGame(const std::filesystem::path &exe_dir) {
  std::error_code ec;
  return std::filesystem::exists(exe_dir / "assets" / "default.xex", ec);
}

std::optional<std::filesystem::path>
FindGameAssetsRoot(const std::filesystem::path &exe_dir) {
  const std::filesystem::path candidates[] = {
      exe_dir / "assets",
      exe_dir / "game",
      std::filesystem::current_path() / "assets",
      exe_dir.parent_path().parent_path().parent_path() / "assets",
  };
  for (const auto &candidate : candidates) {
    std::error_code ec;
    if (!candidate.empty() &&
        std::filesystem::exists(candidate / "default.xex", ec)) {
      return candidate;
    }
  }
  return std::nullopt;
}

struct PrepareResult {
  bool ok = false;
  bool wrong_input = false;
  std::string input_id = "game";
  std::string message;
};

PrepareResult PrepareGameFiles(const std::filesystem::path &source_path,
                               const std::filesystem::path &assets_dest,
                               const std::filesystem::path &dlc_dest,
                               bool emit_progress) {
  auto progress = [&](double frac, const char *msg) {
    if (emit_progress) {
      std::cout << "progress " << frac << " " << msg << std::endl;
    }
  };

  std::error_code ec;
  if (source_path.empty() || !std::filesystem::exists(source_path, ec)) {
    return {false, true, "game",
            "Selected game file or folder does not exist."};
  }

  auto *fs_factory = REX_INTERFACE(rex::filesystem::IFileSystemFactory);
  if (!fs_factory) {
    return {false, false, "game",
            "Filesystem factory module is not initialized."};
  }

  progress(0.10, "Inspecting Xbox 360 Dead Block files...");

  if (std::filesystem::is_directory(source_path, ec) &&
      std::filesystem::exists(source_path / "default.xex", ec)) {
    progress(0.30, "Copying extracted game files...");
    std::filesystem::create_directories(assets_dest, ec);
    std::filesystem::copy(source_path, assets_dest,
                          std::filesystem::copy_options::recursive |
                              std::filesystem::copy_options::overwrite_existing,
                          ec);
    if (ec) {
      return {false, false, "game",
              "Failed to copy extracted game folder: " + ec.message()};
    }
    if (!std::filesystem::exists(assets_dest / "default.xex", ec)) {
      return {false, true, "game", "default.xex was not found after copying."};
    }
    progress(0.85, "Game files ready.");
    return {true, false, "game", "Game files copied successfully."};
  }

  std::filesystem::path game_container_path;
  std::filesystem::path auto_dlc_path;

  if (std::filesystem::is_directory(source_path, ec)) {
    for (const auto &entry :
         std::filesystem::recursive_directory_iterator(source_path, ec)) {
      if (!entry.is_regular_file(ec)) {
        continue;
      }
      auto hdr = fs_factory->ReadPackageHeader(entry.path());
      if (!hdr) {
        continue;
      }
      const rex::u32 tid = hdr->metadata.execution_info.title_id;
      const auto ctype = hdr->metadata.content_type;
      if (tid == kDeadBlockTitleId) {
        if (ctype == rex::kernel::XContentType::kMarketplaceContent) {
          auto_dlc_path = entry.path();
        } else {
          game_container_path = entry.path();
        }
      }
    }
    if (game_container_path.empty()) {
      return {false, true, "game",
              "Could not find Dead Block (Title ID 58410B48) XBLA package or "
              "default.xex in that folder."};
    }
  } else {
    game_container_path = source_path;
  }

  progress(0.25, "Opening Xbox 360 container...");
  auto container_res = fs_factory->OpenContainer(game_container_path);
  if (!container_res || !(*container_res)) {
    return {false, true, "game",
            "File is not a valid Xbox 360 STFS/XBLA container or disc image."};
  }
  auto &container = *(*container_res);
  if (const auto *hdr = container.GetHeader()) {
    const rex::u32 tid = hdr->metadata.execution_info.title_id;
    if (tid != 0 && tid != kDeadBlockTitleId) {
      return {false, true, "game",
              "Wrong Xbox 360 game (expected Dead Block Title ID 58410B48)."};
    }
  }
  if (!container.Find("default.xex")) {
    return {false, true, "game",
            "Selected container does not contain default.xex (make sure you "
            "picked the base game, not the DLC)."};
  }

  progress(0.45, "Extracting Dead Block game assets...");
  std::filesystem::create_directories(assets_dest, ec);
  auto extract_res = container.Extract(assets_dest);
  if (!extract_res) {
    return {false, false, "game",
            "Failed to extract container into assets folder."};
  }

  if (!auto_dlc_path.empty()) {
    progress(0.85, "Installing detected More Dead to Block DLC...");
    std::filesystem::create_directories(dlc_dest, ec);
    std::filesystem::copy_file(
        auto_dlc_path, dlc_dest / auto_dlc_path.filename(),
        std::filesystem::copy_options::overwrite_existing, ec);
  }

  progress(0.90, "Game files extracted.");
  return {true, false, "game", "Dead Block game files extracted successfully."};
}

PrepareResult PrepareDlcFile(const std::filesystem::path &dlc_source,
                             const std::filesystem::path &dlc_dest) {
  std::error_code ec;
  if (dlc_source.empty() || !std::filesystem::exists(dlc_source, ec)) {
    return {false, true, "dlc1", "Selected DLC file does not exist."};
  }
  auto *fs_factory = REX_INTERFACE(rex::filesystem::IFileSystemFactory);
  if (!fs_factory) {
    return {false, false, "dlc1",
            "Filesystem factory module is not initialized."};
  }
  auto hdr = fs_factory->ReadPackageHeader(dlc_source);
  if (!hdr) {
    return {false, true, "dlc1",
            "Selected DLC file is not a valid Xbox 360 STFS package."};
  }
  const rex::u32 tid = hdr->metadata.execution_info.title_id;
  if (tid != kDeadBlockTitleId) {
    return {false, true, "dlc1",
            "DLC package does not belong to Dead Block (expected Title ID "
            "58410B48)."};
  }
  std::filesystem::create_directories(dlc_dest, ec);
  std::filesystem::copy_file(dlc_source, dlc_dest / dlc_source.filename(),
                             std::filesystem::copy_options::overwrite_existing,
                             ec);
  if (ec) {
    return {false, false, "dlc1",
            "Failed to copy DLC package: " + ec.message()};
  }
  return {true, false, "dlc1", "DLC installed successfully."};
}

// ---- SHARED CHEAT TRAINER STATE ----
struct FrozenCheatEntry {
  rex::u32 address = 0;
  bool is_float = false;
  rex::i32 int_val = 999;
  float float_val = 100.0f;
  bool active = true;
  char label[32] = "Value";
};

struct CheatTrainerState {
  std::vector<rex::u32> scan_results;
  std::vector<FrozenCheatEntry> frozen;
  bool scan_is_float = false;
  int scan_int_input = 0;
  float scan_float_input = 100.0f;
  int set_int_input = 999;
  float set_float_input = 100.0f;
  std::string status;

  static rex::u32 FloatToBits(float v) {
    rex::u32 bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return bits;
  }

  static float BitsToFloat(rex::u32 bits) {
    float v = 0.0f;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
  }

  void ApplyFrozen(rex::app::TitleApp &app) {
    if (frozen.empty()) {
      return;
    }
    auto &rt = app.GetTitleRuntime();
    if (!rt.IsRunning()) {
      return;
    }
    auto &mem = rt.GetGuestMemory();
    for (const auto &entry : frozen) {
      if (!entry.active) {
        continue;
      }
      const rex::u32 raw = entry.is_float
                               ? FloatToBits(entry.float_val)
                               : static_cast<rex::u32>(entry.int_val);
      rex::be_u32 be_val(raw);
      (void)mem.Store<rex::be_u32>(entry.address, be_val);
    }
  }

  void NewScan(rex::app::TitleApp &app) {
    scan_results.clear();
    auto &rt = app.GetTitleRuntime();
    if (!rt.IsRunning()) {
      status = "Start gameplay first before scanning memory.";
      return;
    }
    auto &mem = rt.GetGuestMemory();
    constexpr rex::u32 kPageSize = 0x10000; // 64 KiB
    const rex::u32 target_u32 = static_cast<rex::u32>(scan_int_input);
    constexpr size_t kMaxResults = 250000;

    // Scan Xbox 360 virtual title heap + physical memory mirror ranges safely.
    const std::pair<rex::u32, rex::u32> ranges[] = {
        {0x00010000u, 0x40000000u},
        {0xA0000000u, 0xC0000000u},
    };
    for (const auto &[start, end] : ranges) {
      for (rex::u32 page = start;
           page < end && scan_results.size() < kMaxResults; page += kPageSize) {
        auto span_res = mem.GetReadOnlySpan(page, kPageSize);
        if (!span_res) {
          continue;
        }
        const auto bytes = *span_res;
        for (rex::u32 off = 0; off + 4 <= kPageSize; off += 4) {
          rex::be_u32 be_val;
          std::memcpy(&be_val, bytes.data() + off, 4);
          const rex::u32 val = static_cast<rex::u32>(be_val);
          bool match = false;
          if (scan_is_float) {
            const float f = BitsToFloat(val);
            match = std::isfinite(f) && std::abs(f - scan_float_input) < 0.01f;
          } else {
            match = (val == target_u32);
          }
          if (match) {
            scan_results.push_back(page + off);
            if (scan_results.size() >= kMaxResults) {
              break;
            }
          }
        }
      }
    }
    status = "Found " + std::to_string(scan_results.size()) + " matches.";
  }

  void NextScan(rex::app::TitleApp &app) {
    if (scan_results.empty()) {
      NewScan(app);
      return;
    }
    auto &rt = app.GetTitleRuntime();
    if (!rt.IsRunning()) {
      status = "Game is not running.";
      return;
    }
    auto &mem = rt.GetGuestMemory();
    const rex::u32 target_u32 = static_cast<rex::u32>(scan_int_input);
    std::vector<rex::u32> filtered;
    filtered.reserve(scan_results.size());
    for (rex::u32 addr : scan_results) {
      auto loaded = mem.Load<rex::be_u32>(addr);
      if (!loaded) {
        continue;
      }
      const rex::u32 val = static_cast<rex::u32>(*loaded);
      bool match = false;
      if (scan_is_float) {
        const float f = BitsToFloat(val);
        match = std::isfinite(f) && std::abs(f - scan_float_input) < 0.01f;
      } else {
        match = (val == target_u32);
      }
      if (match) {
        filtered.push_back(addr);
      }
    }
    scan_results = std::move(filtered);
    status = "Narrowed to " + std::to_string(scan_results.size()) + " matches.";
  }

  void WriteValue(rex::app::TitleApp &app, rex::u32 addr) {
    auto &rt = app.GetTitleRuntime();
    if (!rt.IsRunning())
      return;
    const rex::u32 raw = scan_is_float ? FloatToBits(set_float_input)
                                       : static_cast<rex::u32>(set_int_input);
    (void)rt.GetGuestMemory().Store<rex::be_u32>(addr, rex::be_u32(raw));
  }
};

CheatTrainerState g_cheats;
rex::app::TitleApp *g_app = nullptr;
bool g_open_cheats_tab = false;
bool g_open_online_tab = false;

// ---- FIRST-RUN STANDALONE SETUP LAUNCHER UI ----
class FirstRunSetupDialog final : public rex::ui::DialogBase {
public:
  FirstRunSetupDialog(rex::ui::IUISystem &ui, rex::app::TitleApp &app,
                      bool &ready_to_launch)
      : ui_(ui), app_(app), ready_to_launch_(ready_to_launch) {}

  ~FirstRunSetupDialog() override { DestroyBackgroundTexture(); }

  bool WantsExclusiveInput() const override { return true; }

  void OnClose() override { DestroyBackgroundTexture(); }

  bool Draw(ImGuiIO &io) override {
    EnsureBackgroundTexture();

    // Draw full-screen Dead Block logo/cover art background
    if (bg_tex_) {
      auto *bg = ImGui::GetBackgroundDrawList();
      const float sw = io.DisplaySize.x;
      const float sh = io.DisplaySize.y;
      const float img_aspect = static_cast<float>(kDeadBlockBgWidth) /
                               static_cast<float>(kDeadBlockBgHeight);
      const float scr_aspect = (sh > 0.0f) ? (sw / sh) : img_aspect;

      ImVec2 p0(0.0f, 0.0f);
      ImVec2 p1(sw, sh);
      ImVec2 uv0(0.0f, 0.0f);
      ImVec2 uv1(1.0f, 1.0f);
      if (scr_aspect > img_aspect) {
        const float crop = (1.0f - img_aspect / scr_aspect) * 0.5f;
        uv0.y = crop * 0.35f;
        uv1.y = 1.0f - crop * 1.65f;
      } else if (scr_aspect < img_aspect) {
        const float crop = (1.0f - scr_aspect / img_aspect) * 0.5f;
        uv0.x = crop;
        uv1.x = 1.0f - crop;
      }
      bg->AddImage(bg_tex_->GetTexRef(), p0, p1, uv0, uv1);
    }

    // Position the setup card cleanly below the DEAD BLOCK logo
    const float card_w = std::min(820.0f, io.DisplaySize.x * 0.86f);
    const float card_h = std::min(460.0f, io.DisplaySize.y * 0.54f);
    ImGui::SetNextWindowSize(ImVec2(card_w, card_h), ImGuiCond_Always);
    ImGui::SetNextWindowPos(
        ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.68f),
        ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowBgAlpha(0.88f);

    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize;
    if (ImGui::Begin("Dead Block PC — First-Time Setup", nullptr, kFlags)) {
      ImGui::TextWrapped("Dead Block PC does not include copyrighted game "
                         "files. Select your own Xbox 360 copy of Dead Block "
                         "(Title ID 58410B48) to extract and play natively.");
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();

      ImGui::Text("1. Base Game (Required):");
      ImGui::TextDisabled(
          "   Accepts Xbox 360 XBLA STFS file (000D0000) or extracted folder.");
      ImGui::Spacing();
      if (ImGui::Button("Select Xbox 360 Game File (STFS)",
                        ImVec2(360.0f, 44.0f))) {
        rex::ui::FileDialogConfig cfg;
        cfg.mode = rex::ui::FileDialogConfig::Mode::kOpenFile;
        cfg.title =
            "Select Dead Block Xbox 360 XBLA Package (58410B48/000D0000)";
        if (auto res = ui_.ShowFileDialog(cfg); res && !res->empty()) {
          auto prep =
              PrepareGameFiles((*res)[0], GetAssetsDir(), GetDlcDir(), false);
          status_ = prep.message;
          status_error_ = !prep.ok;
          game_installed_ = HasInstalledGame(GetExecutableDir());
        }
      }
      ImGui::SameLine();
      if (ImGui::Button("Select Game Folder", ImVec2(260.0f, 44.0f))) {
        rex::ui::FileDialogConfig cfg;
        cfg.mode = rex::ui::FileDialogConfig::Mode::kOpenFolder;
        cfg.title = "Select Dead Block Folder (58410B48 or extracted "
                    "default.xex folder)";
        if (auto res = ui_.ShowFileDialog(cfg); res && !res->empty()) {
          auto prep =
              PrepareGameFiles((*res)[0], GetAssetsDir(), GetDlcDir(), false);
          status_ = prep.message;
          status_error_ = !prep.ok;
          game_installed_ = HasInstalledGame(GetExecutableDir());
        }
      }

      ImGui::Spacing();
      ImGui::Spacing();
      ImGui::Text("2. More Dead to Block Map Pack DLC (Optional):");
      ImGui::Spacing();
      if (ImGui::Button("Add DLC Package (00000002)", ImVec2(360.0f, 42.0f))) {
        rex::ui::FileDialogConfig cfg;
        cfg.mode = rex::ui::FileDialogConfig::Mode::kOpenFile;
        cfg.title = "Select More Dead to Block DLC Package (58410B48/00000002)";
        if (auto res = ui_.ShowFileDialog(cfg); res && !res->empty()) {
          auto prep = PrepareDlcFile((*res)[0], GetDlcDir());
          status_ = prep.message;
          status_error_ = !prep.ok;
        }
      }

      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();

      if (!status_.empty()) {
        const ImVec4 color = status_error_ ? ImVec4(1.0f, 0.35f, 0.35f, 1.0f)
                                           : ImVec4(0.4f, 0.95f, 0.5f, 1.0f);
        ImGui::TextColored(color, "%s", status_.c_str());
        ImGui::Spacing();
      }

      ImGui::BeginDisabled(!game_installed_);
      if (ImGui::Button("Launch Dead Block PC", ImVec2(280.0f, 46.0f))) {
        ready_to_launch_ = true;
        ImGui::EndDisabled();
        ImGui::End();
        return false;
      }
      ImGui::EndDisabled();

      ImGui::SameLine();
      if (ImGui::Button("Exit", ImVec2(140.0f, 46.0f))) {
        app_.RequestShutdown();
        ImGui::End();
        return false;
      }
    }
    ImGui::End();
    return true;
  }

private:
  void EnsureBackgroundTexture() {
    if (bg_tex_)
      return;
    bg_tex_ = IM_NEW(ImTextureData)();
    bg_tex_->Create(ImTextureFormat_RGBA32, kDeadBlockBgWidth,
                    kDeadBlockBgHeight);
    bg_tex_->UseColors = true;
    auto *dst = bg_tex_->Pixels;
    const size_t pixel_count = static_cast<size_t>(kDeadBlockBgWidth) *
                               static_cast<size_t>(kDeadBlockBgHeight);
    for (size_t i = 0; i < pixel_count; ++i) {
      dst[i * 4 + 0] = kDeadBlockBgRgb[i * 3 + 0];
      dst[i * 4 + 1] = kDeadBlockBgRgb[i * 3 + 1];
      dst[i * 4 + 2] = kDeadBlockBgRgb[i * 3 + 2];
      dst[i * 4 + 3] = 255;
    }
    ImGui::RegisterUserTexture(bg_tex_);
  }

  void DestroyBackgroundTexture() {
    if (!bg_tex_)
      return;
    ImGui::UnregisterUserTexture(bg_tex_);
    IM_DELETE(bg_tex_);
    bg_tex_ = nullptr;
  }

  rex::ui::IUISystem &ui_;
  rex::app::TitleApp &app_;
  bool &ready_to_launch_;
  ImTextureData *bg_tex_ = nullptr;
  bool game_installed_ = false;
  bool status_error_ = false;
  std::string status_;
};

// ---- BACKGROUND CHEAT FREEZE & NETPLAY TICKER (ALWAYS ACTIVE) ----
class CheatFreezeTicker final : public rex::ui::DialogBase {
public:
  explicit CheatFreezeTicker(rex::app::TitleApp &app) : app_(app) {}

  ~CheatFreezeTicker() override { DestroyStreamTexture(); }

  bool Draw(ImGuiIO &io) override {
    g_cheats.ApplyFrozen(app_);

    auto &net = deadblock::NetplayManager::Instance();
    if (net.GetRole() == deadblock::NetplayRole::kGuest) {
      if (auto *hid = REX_INPUT()) {
        if (auto reading = hid->GetState(0)) {
          net.PumpGuestInput(reading->state);
        }
      }
      deadblock::DecodedVideoFrame frame;
      if (net.CopyLatestVideoFrame(frame, last_frame_seq_)) {
        UpdateStreamTexture(frame);
      }
      if (stream_tex_) {
        ImGui::GetBackgroundDrawList()->AddImage(
            stream_tex_->GetTexRef(), ImVec2(0.0f, 0.0f),
            ImVec2(io.DisplaySize.x, io.DisplaySize.y));
      }
    } else if (stream_tex_) {
      DestroyStreamTexture();
    }
    return true;
  }

private:
  void UpdateStreamTexture(const deadblock::DecodedVideoFrame &frame) {
    if (frame.width <= 0 || frame.height <= 0 ||
        frame.rgba.size() <
            static_cast<size_t>(frame.width) * frame.height * 4) {
      return;
    }
    const size_t byte_count =
        static_cast<size_t>(frame.width) * frame.height * 4;
    if (!stream_tex_ || stream_tex_->Width != frame.width ||
        stream_tex_->Height != frame.height) {
      DestroyStreamTexture();
      stream_tex_ = IM_NEW(ImTextureData)();
      stream_tex_->Create(ImTextureFormat_RGBA32, frame.width, frame.height);
      stream_tex_->UseColors = true;
      std::memcpy(stream_tex_->Pixels, frame.rgba.data(), byte_count);
      ImGui::RegisterUserTexture(stream_tex_);
    } else if (stream_tex_->Status == ImTextureStatus_OK) {
      std::memcpy(stream_tex_->Pixels, frame.rgba.data(), byte_count);
      stream_tex_->UpdateRect =
          ImTextureRect{0, 0, static_cast<unsigned short>(frame.width),
                        static_cast<unsigned short>(frame.height)};
      stream_tex_->SetStatus(ImTextureStatus_WantUpdates);
    } else if (stream_tex_->Status == ImTextureStatus_WantCreate) {
      std::memcpy(stream_tex_->Pixels, frame.rgba.data(), byte_count);
    }
  }

  void DestroyStreamTexture() {
    if (!stream_tex_)
      return;
    ImGui::UnregisterUserTexture(stream_tex_);
    IM_DELETE(stream_tex_);
    stream_tex_ = nullptr;
    last_frame_seq_ = 0;
  }

  rex::app::TitleApp &app_;
  ImTextureData *stream_tex_ = nullptr;
  uint64_t last_frame_seq_ = 0;
};

// ---- LIVE FPS HUD OVERLAY (F2) ----
class FpsOverlay final : public rex::ui::DialogBase {
public:
  bool Draw(ImGuiIO &) override {
    auto *gpu = REX_GRAPHICS();
    if (!gpu) {
      return true;
    }
    const auto stats = gpu->GetFrameStats();
    const double speed = rex::Clock::GetGuestTimeScalar();
    ImGui::SetNextWindowPos(ImVec2(12.0f, 12.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.65f);
    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("##DeadBlockFPS", nullptr, kFlags)) {
      const auto net_role = deadblock::NetplayManager::Instance().GetRole();
      const char *net_tag = "";
      if (net_role == deadblock::NetplayRole::kHost)
        net_tag = "  |  ONLINE HOST";
      else if (net_role == deadblock::NetplayRole::kGuest)
        net_tag = "  |  ONLINE GUEST";
      if (std::abs(speed - 1.0) > 0.02) {
        ImGui::Text(
            "%.1f FPS (%.1f ms)  |  %.2fx%s  |  F1:Menu F3:Cheats F4:Online",
            stats.fps, stats.frame_time_ms, speed, net_tag);
      } else {
        ImGui::Text("%.1f FPS (%.1f ms)%s  |  F1:Menu F3:Cheats F4:Online",
                    stats.fps, stats.frame_time_ms, net_tag);
      }
    }
    ImGui::End();
    return true;
  }
};

// ---- IN-GAME PC SETTINGS & CHEAT MENU (F1 / F3) ----
class SettingsMenuDialog final : public rex::ui::DialogBase {
public:
  SettingsMenuDialog(rex::ui::IUISystem &ui, rex::app::TitleApp &app)
      : ui_(ui), app_(app) {}

  bool WantsExclusiveInput() const override { return true; }

  void OnShow() override { status_msg_.clear(); }

  bool Draw(ImGuiIO &io) override {
    bool open = true;
    ImGui::SetNextWindowSize(ImVec2(580.0f, 500.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(
        ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
        ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

    if (ImGui::Begin("Dead Block PC — Settings & Cheats  [F1]", &open,
                     ImGuiWindowFlags_NoCollapse)) {
      auto &reg = REX_SETTINGS();
      auto *gpu = REX_GRAPHICS();
      auto *apu = REX_AUDIO();

      if (ImGui::BeginTabBar("SettingsTabs")) {
        // ---- GRAPHICS TAB ----
        if (ImGui::BeginTabItem("Graphics")) {
          if (gpu) {
            auto &gs = gpu->GetSettings();
            const auto stats = gpu->GetFrameStats();
            ImGui::TextDisabled("Backend: %s   |   Current: %.1f FPS (%.1f ms)",
                                gpu->GetDriverName().c_str(), stats.fps,
                                stats.frame_time_ms);
            ImGui::Separator();

            // Quick presets
            ImGui::Text("Quick Presets:");
            ImGui::SameLine();
            auto apply_preset = [&](const char *scale, const char *fps,
                                    const char *label) {
              (void)reg.SetText("gpu.resolution_scale_x", scale);
              (void)reg.SetText("gpu.resolution_scale_y", scale);
              (void)reg.SetText("gpu.frame_limit", fps);
              (void)reg.SetText("gpu.vsync", "false");
              (void)reg.SetText("gpu.vblank_rate", "120.0");
              (void)reg.SetText("gpu.anisotropic_override", "5");
              status_msg_ = std::string("Applied preset: ") + label;
            };
            if (ImGui::Button("720p 60 FPS"))
              apply_preset("1", "60.0", "720p 60 FPS");
            ImGui::SameLine();
            if (ImGui::Button("1440p 60 FPS*"))
              apply_preset("2", "60.0", "1440p 60 FPS");
            ImGui::SameLine();
            if (ImGui::Button("4K 60 FPS*"))
              apply_preset("3", "60.0", "4K 60 FPS");
            ImGui::Spacing();

            // Target FPS
            constexpr double kFpsValues[] = {30.0, 60.0, 120.0, 144.0, 0.0};
            constexpr const char *kFpsLabels[] = {
                "30 FPS", "60 FPS (Native)", "120 FPS", "144 FPS", "Unlimited"};
            const double cur_limit = gs.frame_limit.Get();
            int fps_idx = 4;
            for (int i = 0; i < 5; ++i) {
              if (std::abs(cur_limit - kFpsValues[i]) < 0.5) {
                fps_idx = i;
                break;
              }
            }
            if (ImGui::Combo("Target Frame Rate", &fps_idx, kFpsLabels, 5)) {
              (void)reg.SetText("gpu.frame_limit",
                                std::to_string(kFpsValues[fps_idx]));
            }

            // VSync
            bool vsync = gs.vsync.Get();
            if (ImGui::Checkbox("VSync", &vsync)) {
              (void)reg.SetText("gpu.vsync", vsync ? "true" : "false");
            }
            ImGui::SameLine();
            ImGui::TextDisabled("(Keep Off or set VBlank 120 Hz for 60 FPS)");

            // Guest VBlank Rate
            constexpr double kVblankValues[] = {0.0, 120.0, 240.0};
            constexpr const char *kVblankLabels[] = {
                "Auto (60 Hz)", "120 Hz (60 FPS w/ VSync)", "240 Hz"};
            const double cur_vb = gs.vblank_rate.Get();
            int vb_idx = 0;
            for (int i = 0; i < 3; ++i) {
              if (std::abs(cur_vb - kVblankValues[i]) < 0.5) {
                vb_idx = i;
                break;
              }
            }
            if (ImGui::Combo("Guest VBlank Rate", &vb_idx, kVblankLabels, 3)) {
              (void)reg.SetText("gpu.vblank_rate",
                                std::to_string(kVblankValues[vb_idx]));
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            // Internal Resolution Scale (requires restart)
            constexpr int kScaleValues[] = {1, 2, 3};
            constexpr const char *kScaleLabels[] = {
                "1x (720p Native)", "2x (1440p)", "3x (4K / 2160p)"};
            const int cur_scale = gs.resolution_scale_x.Get();
            int scale_idx = 0;
            for (int i = 0; i < 3; ++i) {
              if (cur_scale == kScaleValues[i]) {
                scale_idx = i;
                break;
              }
            }
            if (ImGui::Combo("Internal Resolution Scale*", &scale_idx,
                             kScaleLabels, 3)) {
              const auto val = std::to_string(kScaleValues[scale_idx]);
              (void)reg.SetText("gpu.resolution_scale_x", val);
              (void)reg.SetText("gpu.resolution_scale_y", val);
            }

            // Anisotropic Filtering
            constexpr const char *kAnisoLabels[] = {
                "Game Default", "Off", "1x", "2x", "4x", "8x", "16x"};
            int aniso_idx = gs.anisotropic_override.Get() + 1;
            if (aniso_idx < 0)
              aniso_idx = 0;
            if (aniso_idx > 6)
              aniso_idx = 6;
            if (ImGui::Combo("Anisotropic Filtering", &aniso_idx, kAnisoLabels,
                             7)) {
              (void)reg.SetText("gpu.anisotropic_override",
                                std::to_string(aniso_idx - 1));
            }
          }
          ImGui::EndTabItem();
        }

        // ---- DISPLAY TAB ----
        if (ImGui::BeginTabItem("Display")) {
          auto &us = ui_.GetSettings();

          bool fullscreen = us.fullscreen.Get();
          if (ImGui::Checkbox("Fullscreen", &fullscreen)) {
            (void)reg.SetText("ui.fullscreen", fullscreen ? "true" : "false");
          }

          bool exclusive = us.fullscreen_exclusive.Get();
          if (ImGui::Checkbox("Exclusive Fullscreen", &exclusive)) {
            (void)reg.SetText("ui.fullscreen_exclusive",
                              exclusive ? "true" : "false");
          }

          constexpr const char *kAspects[] = {
              "stretch", "16:9", "16:10", "21:9", "32:9", "4:3", "5:4", "3:2"};
          const std::string cur_aspect = us.aspect_ratio.Get();
          int aspect_idx = 0;
          for (int i = 0; i < 8; ++i) {
            if (cur_aspect == kAspects[i]) {
              aspect_idx = i;
              break;
            }
          }
          if (ImGui::Combo("Aspect Ratio", &aspect_idx, kAspects, 8)) {
            (void)reg.SetText("ui.aspect_ratio", kAspects[aspect_idx]);
          }

          ImGui::Spacing();
          ImGui::Text("Windowed Resolution Presets:");
          auto set_win_size = [&](int w, int h) {
            (void)reg.SetText("ui.fullscreen", "false");
            (void)reg.SetText("ui.window_width", std::to_string(w));
            (void)reg.SetText("ui.window_height", std::to_string(h));
            ui_.ApplyWindowSize();
          };
          if (ImGui::Button("1280x720"))
            set_win_size(1280, 720);
          ImGui::SameLine();
          if (ImGui::Button("1920x1080"))
            set_win_size(1920, 1080);
          ImGui::SameLine();
          if (ImGui::Button("2560x1440"))
            set_win_size(2560, 1440);
          ImGui::SameLine();
          if (ImGui::Button("3840x2160"))
            set_win_size(3840, 2160);

          ImGui::Spacing();
          float cursor_timeout = static_cast<float>(us.cursor_timeout.Get());
          if (ImGui::SliderFloat("Auto-Hide Cursor (sec)", &cursor_timeout,
                                 0.0f, 10.0f,
                                 cursor_timeout < 0.05f ? "Never" : "%.1f s")) {
            (void)reg.SetText("ui.cursor_timeout",
                              std::to_string(cursor_timeout));
          }

          ImGui::EndTabItem();
        }

        // ---- AUDIO TAB ----
        if (ImGui::BeginTabItem("Audio")) {
          if (apu) {
            auto &as = apu->GetSettings();

            float volume_pct = static_cast<float>(as.gain.Get() * 100.0);
            if (ImGui::SliderFloat("Master Volume", &volume_pct, 0.0f, 200.0f,
                                   "%.0f%%")) {
              (void)reg.SetText("apu.gain", std::to_string(volume_pct / 100.0));
            }

            bool mute = as.mute.Get();
            if (ImGui::Checkbox("Mute Audio", &mute)) {
              (void)reg.SetText("apu.mute", mute ? "true" : "false");
            }

            bool mute_unfocused = as.mute_unfocused.Get();
            if (ImGui::Checkbox("Mute When Window Unfocused",
                                &mute_unfocused)) {
              (void)reg.SetText("apu.mute_unfocused",
                                mute_unfocused ? "true" : "false");
            }
          }
          ImGui::EndTabItem();
        }

        // ---- CHEATS TAB (F3 shortcut) ----
        ImGuiTabItemFlags cheat_flags = g_open_cheats_tab
                                            ? ImGuiTabItemFlags_SetSelected
                                            : ImGuiTabItemFlags_None;
        if (ImGui::BeginTabItem("Cheats [F3]", nullptr, cheat_flags)) {
          g_open_cheats_tab = false;

          // 1. Game Speed / Time Scale
          ImGui::Text("Game Speed (Slow-Mo / Turbo):");
          float speed = static_cast<float>(rex::Clock::GetGuestTimeScalar());
          if (ImGui::SliderFloat("##SpeedSlider", &speed, 0.25f, 3.0f,
                                 "%.2fx")) {
            rex::Clock::SetGuestTimeScalar(static_cast<double>(speed));
          }
          if (ImGui::Button("0.5x Slow-Mo"))
            rex::Clock::SetGuestTimeScalar(0.5);
          ImGui::SameLine();
          if (ImGui::Button("1.0x Normal"))
            rex::Clock::SetGuestTimeScalar(1.0);
          ImGui::SameLine();
          if (ImGui::Button("1.5x Fast"))
            rex::Clock::SetGuestTimeScalar(1.5);
          ImGui::SameLine();
          if (ImGui::Button("2.0x Turbo"))
            rex::Clock::SetGuestTimeScalar(2.0);

          ImGui::Spacing();
          ImGui::Separator();
          ImGui::Spacing();

          // 2. Achievements Unlocker
          auto &rt = app_.GetTitleRuntime();
          if (rt.IsRunning()) {
            auto &am = rt.GetAchievementManager();
            const auto list = am.ListAchievements();
            size_t unlocked_count = 0;
            for (const auto &a : list) {
              if (am.IsUnlocked(a.id))
                ++unlocked_count;
            }
            ImGui::Text("Achievements: %zu / %zu Unlocked", unlocked_count,
                        list.size());
            ImGui::SameLine();
            if (ImGui::Button("Unlock All Achievements")) {
              for (const auto &a : list) {
                if (!am.IsUnlocked(a.id)) {
                  (void)am.UnlockAchievement(
                      a.id, rex::xam::AchievementNotification::kShow);
                }
              }
              am.SaveUnlockState();
              status_msg_ = "Unlocked all Dead Block achievements!";
            }
          }

          ImGui::Spacing();
          ImGui::Separator();
          ImGui::Spacing();

          // 3. Built-in Live Resource / Health Memory Trainer
          ImGui::Text(
              "Resource & Health Trainer (Wood / Stone / Metal / Health):");
          ImGui::TextDisabled("1) Enter current value -> New Scan. 2) "
                              "Spend/gain 1 -> Next Scan. 3) Set or Freeze.");

          int type_idx = g_cheats.scan_is_float ? 1 : 0;
          if (ImGui::RadioButton("Integer (Wood/Stone/Metal)", type_idx == 0)) {
            g_cheats.scan_is_float = false;
            g_cheats.scan_results.clear();
          }
          ImGui::SameLine();
          if (ImGui::RadioButton("Float (Health/Timer)", type_idx == 1)) {
            g_cheats.scan_is_float = true;
            g_cheats.scan_results.clear();
          }

          ImGui::SetNextItemWidth(140.0f);
          if (g_cheats.scan_is_float) {
            ImGui::InputFloat("Scan Value", &g_cheats.scan_float_input, 1.0f,
                              10.0f, "%.1f");
          } else {
            ImGui::InputInt("Scan Value", &g_cheats.scan_int_input);
          }
          ImGui::SameLine();
          if (ImGui::Button("New Scan"))
            g_cheats.NewScan(app_);
          ImGui::SameLine();
          if (ImGui::Button("Next Scan"))
            g_cheats.NextScan(app_);
          ImGui::SameLine();
          if (ImGui::Button("Clear")) {
            g_cheats.scan_results.clear();
            g_cheats.status.clear();
          }

          if (!g_cheats.status.empty()) {
            ImGui::TextColored(ImVec4(0.6f, 0.9f, 1.0f, 1.0f), "%s",
                               g_cheats.status.c_str());
          }

          ImGui::SetNextItemWidth(140.0f);
          if (g_cheats.scan_is_float) {
            ImGui::InputFloat("Set To", &g_cheats.set_float_input, 10.0f,
                              100.0f, "%.1f");
          } else {
            ImGui::InputInt("Set To", &g_cheats.set_int_input);
          }
          ImGui::SameLine();
          ImGui::BeginDisabled(g_cheats.scan_results.empty() ||
                               g_cheats.scan_results.size() > 64);
          if (ImGui::Button("Set All Matches")) {
            for (rex::u32 addr : g_cheats.scan_results) {
              g_cheats.WriteValue(app_, addr);
            }
            g_cheats.status = "Updated " +
                              std::to_string(g_cheats.scan_results.size()) +
                              " addresses.";
          }
          ImGui::EndDisabled();

          // Show top 8 matches when narrowed down
          if (!g_cheats.scan_results.empty() &&
              g_cheats.scan_results.size() <= 32) {
            ImGui::BeginChild("ScanMatches", ImVec2(0.0f, 100.0f), true);
            const size_t shown =
                std::min<size_t>(g_cheats.scan_results.size(), 16);
            for (size_t i = 0; i < shown; ++i) {
              const rex::u32 addr = g_cheats.scan_results[i];
              ImGui::PushID(static_cast<int>(i));
              ImGui::Text("0x%08X", addr);
              ImGui::SameLine();
              if (ImGui::SmallButton("Set")) {
                g_cheats.WriteValue(app_, addr);
              }
              ImGui::SameLine();
              if (ImGui::SmallButton("Freeze")) {
                FrozenCheatEntry entry;
                entry.address = addr;
                entry.is_float = g_cheats.scan_is_float;
                entry.int_val = g_cheats.set_int_input;
                entry.float_val = g_cheats.set_float_input;
                entry.active = true;
                std::snprintf(entry.label, sizeof(entry.label), "0x%08X", addr);
                g_cheats.frozen.push_back(entry);
              }
              ImGui::PopID();
            }
            ImGui::EndChild();
          }

          // Active frozen values list
          if (!g_cheats.frozen.empty()) {
            ImGui::Text("Frozen Values (%zu):", g_cheats.frozen.size());
            for (size_t i = 0; i < g_cheats.frozen.size();) {
              auto &f = g_cheats.frozen[i];
              ImGui::PushID(1000 + static_cast<int>(i));
              ImGui::Checkbox(f.label, &f.active);
              ImGui::SameLine();
              if (f.is_float) {
                ImGui::Text("= %.1f", f.float_val);
              } else {
                ImGui::Text("= %d", f.int_val);
              }
              ImGui::SameLine();
              if (ImGui::SmallButton("Remove")) {
                g_cheats.frozen.erase(g_cheats.frozen.begin() +
                                      static_cast<ptrdiff_t>(i));
                ImGui::PopID();
                continue;
              }
              ImGui::PopID();
              ++i;
            }
          }

          ImGui::EndTabItem();
        }

        // ---- ONLINE CO-OP TAB (F4 shortcut) ----
        ImGuiTabItemFlags online_flags = g_open_online_tab
                                             ? ImGuiTabItemFlags_SetSelected
                                             : ImGuiTabItemFlags_None;
        if (ImGui::BeginTabItem("Online Co-Op [F4]", nullptr, online_flags)) {
          g_open_online_tab = false;
          auto &net = deadblock::NetplayManager::Instance();
          const auto role = net.GetRole();

          ImGui::TextWrapped(
              "Play 2-4 player Online Co-Op worldwide! Connected by default to "
              "the official Global Relay Server (or switch to Local LAN).");
          if (ImGui::SmallButton("Use Global Server")) {
            std::snprintf(server_host_, sizeof(server_host_), "%s",
                          "zephyr.proxy.rlwy.net");
            server_port_ = 30631;
          }
          ImGui::SameLine();
          if (ImGui::SmallButton("Use Local LAN Server")) {
            std::snprintf(server_host_, sizeof(server_host_), "%s",
                          "127.0.0.1");
            server_port_ = 27048;
          }
          ImGui::Spacing();

          ImGui::SetNextItemWidth(220.0f);
          ImGui::InputText("Server IP / Host", server_host_,
                           sizeof(server_host_));
          ImGui::SameLine();
          ImGui::SetNextItemWidth(90.0f);
          ImGui::InputInt("Port", &server_port_, 0);
          if (server_port_ < 1)
            server_port_ = 1;
          if (server_port_ > 65535)
            server_port_ = 65535;

          ImGui::SetNextItemWidth(220.0f);
          ImGui::InputText("Player Name", player_name_, sizeof(player_name_));
          ImGui::Spacing();
          ImGui::Separator();
          ImGui::Spacing();

          if (role == deadblock::NetplayRole::kOffline) {
            if (ImGui::Button("Host Online Room", ImVec2(200.0f, 38.0f))) {
              net.HostRoom(server_host_, static_cast<uint16_t>(server_port_),
                           player_name_);
            }
            ImGui::SameLine();
            if (ImGui::Button("Refresh Public Rooms", ImVec2(210.0f, 38.0f))) {
              net.RefreshRooms(server_host_,
                               static_cast<uint16_t>(server_port_));
            }

            ImGui::Spacing();
            ImGui::SetNextItemWidth(160.0f);
            ImGui::InputText("Room Code", join_code_, sizeof(join_code_),
                             ImGuiInputTextFlags_CharsUppercase);
            ImGui::SameLine();
            if (ImGui::Button("Join Room", ImVec2(130.0f, 0.0f))) {
              AppendNetplayLog(std::string("UI: Join Room clicked host=") +
                               server_host_ + " port=" +
                               std::to_string(server_port_) + " code=" +
                               join_code_);
              net.JoinRoom(server_host_, static_cast<uint16_t>(server_port_),
                           join_code_, player_name_);
            }

            const auto rooms = net.GetPublicRooms();
            if (!rooms.empty()) {
              ImGui::Spacing();
              ImGui::Text("Active Public Rooms (%zu):", rooms.size());
              ImGui::BeginChild("RoomList", ImVec2(0.0f, 110.0f), true);
              for (size_t i = 0; i < rooms.size(); ++i) {
                const auto &rm = rooms[i];
                ImGui::PushID(2000 + static_cast<int>(i));
                ImGui::Text("[%s]  %s  (%u/4 players)", rm.code.c_str(),
                            rm.host_name.c_str(),
                            static_cast<unsigned>(rm.players));
                ImGui::SameLine();
                if (ImGui::SmallButton("Join")) {
                  AppendNetplayLog(std::string("UI: Public Room Join clicked code=") +
                                   rm.code);
                  net.JoinRoom(server_host_,
                               static_cast<uint16_t>(server_port_), rm.code,
                               player_name_);
                }
                ImGui::PopID();
              }
              ImGui::EndChild();
            }
          } else {
            const std::string code = net.GetRoomCode();
            if (role == deadblock::NetplayRole::kHost) {
              ImGui::TextColored(ImVec4(0.4f, 0.95f, 0.5f, 1.0f),
                                 "HOSTING ROOM:  %s", code.c_str());
              ImGui::SameLine();
              if (ImGui::SmallButton("Copy Code")) {
                ImGui::SetClipboardText(code.c_str());
                status_msg_ = "Copied room code " + code + " to clipboard!";
              }
              ImGui::Spacing();
              ImGui::Text("Connected Players (go to Multiplayer -> Co-Op "
                          "in-game):");
              ImGui::BulletText("Player 1: %s (Host)", player_name_);
              for (int slot = 1; slot <= 3; ++slot) {
                auto rs = net.GetRemoteSlot(slot);
                if (rs.connected) {
                  ImGui::BulletText("Player %d: %s (Virtual Pad Active)",
                                    slot + 1, rs.name.c_str());
                } else {
                  ImGui::TextDisabled("  - Player %d: Waiting...", slot + 1);
                }
              }
            } else if (role == deadblock::NetplayRole::kGuest) {
              ImGui::TextColored(ImVec4(0.4f, 0.85f, 1.0f, 1.0f),
                                 "CONNECTED TO ROOM %s AS PLAYER %u",
                                 code.c_str(),
                                 static_cast<unsigned>(net.GetMySlot() + 1));
              ImGui::TextWrapped(
                  "Close this menu (F1) to view the Host's game stream and "
                  "play with your controller!");
            } else {
              ImGui::Text("Connecting...");
            }

            ImGui::Spacing();
            if (ImGui::Button("Disconnect", ImVec2(160.0f, 36.0f))) {
              net.Disconnect();
            }
          }

          const std::string net_status = net.GetStatus();
          if (!net_status.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(0.7f, 0.9f, 1.0f, 1.0f), "Status: %s",
                               net_status.c_str());
          }
          ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
      }

      // ---- FOOTER ----
      ImGui::Spacing();
      ImGui::Separator();
      const auto pending = reg.GetRestartPending();
      if (!pending.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.25f, 1.0f),
                           "* Restart required for resolution scale changes "
                           "to take effect.");
      }

      if (ImGui::Button("Save Settings")) {
        auto res = reg.Save(GetConfigPath());
        status_msg_ = res ? "Settings saved to deadblock.toml"
                          : "Failed to save settings";
      }
      ImGui::SameLine();
      if (ImGui::Button("Toggle FPS HUD [F2]")) {
        ui_.ToggleOverlay("db_fps");
      }
      ImGui::SameLine();
      if (ImGui::Button("Restart Game")) {
        (void)reg.Save(GetConfigPath());
        app_.RequestRestart();
      }
      ImGui::SameLine();
      if (ImGui::Button("Close [F1]")) {
        open = false;
      }

      if (!status_msg_.empty()) {
        ImGui::TextColored(ImVec4(0.4f, 0.95f, 0.5f, 1.0f), "%s",
                           status_msg_.c_str());
      }
    }
    ImGui::End();
    return open;
  }

private:
  rex::ui::IUISystem &ui_;
  rex::app::TitleApp &app_;
  std::string status_msg_;
  char server_host_[128] = "zephyr.proxy.rlwy.net";
  int server_port_ = 30631;
  char player_name_[32] = "Player";
  char join_code_[16] = "";
};

// ---- F4 SHORTCUT OVERLAY (OPENS SETTINGS DIRECTLY TO ONLINE CO-OP TAB) ----
class OnlineShortcutOverlay final : public rex::ui::DialogBase {
public:
  explicit OnlineShortcutOverlay(rex::ui::IUISystem &ui) : ui_(ui) {}

  bool OnToggle() override {
    g_open_online_tab = true;
    ui_.ShowOverlay("db_settings", true);
    return true;
  }

  bool Draw(ImGuiIO &) override { return false; }

private:
  rex::ui::IUISystem &ui_;
};

// ---- F3 SHORTCUT OVERLAY (OPENS SETTINGS DIRECTLY TO CHEATS TAB) ----
class CheatsShortcutOverlay final : public rex::ui::DialogBase {
public:
  explicit CheatsShortcutOverlay(rex::ui::IUISystem &ui) : ui_(ui) {}

  bool OnToggle() override {
    g_open_cheats_tab = true;
    ui_.ShowOverlay("db_settings", true);
    return true;
  }

  bool Draw(ImGuiIO &) override { return false; }

private:
  rex::ui::IUISystem &ui_;
};

} // namespace

class DeadblockApp : public rex::app::TitleApp {
public:
  DeadblockApp() : TitleApp("deadblock", GetRecompiledModule()) {
    g_app = this;
  }

  bool NeedsSetup() const {
    if (GetCommandLine().Has("game_data_root") ||
        GetCommandLine().Has("title.game_root")) {
      return false;
    }
    return !FindGameAssetsRoot(GetExecutableDir()).has_value();
  }

  void BeginFirstRunSetup(bool &ready_to_launch) {
    if (auto *ui = FindUI()) {
      ui->ShowOverlay("db_fps", false);
      ui->AddDialog(
          std::make_unique<FirstRunSetupDialog>(*ui, *this, ready_to_launch));
    }
  }

  void OnSetupComplete() {
    (void)REX_SETTINGS().SetText("title.game_root", GetAssetsDir().string());
    if (auto *ui = FindUI()) {
      ui->ShowOverlay("db_fps", true);
    }
  }

protected:
  std::span<const rex::CLIAction> GetActions() const override {
    static constexpr rex::CLIAction kActions[] = {
        {"prepare-game", "Extract and validate Xbox 360 Dead Block game files",
         true},
    };
    return kActions;
  }

  rex::Result<rex::i32> OnToolAction(const rex::CLIActionHit &hit) override {
    if (hit.action.name == "prepare-game") {
      const auto &cli = GetCommandLine();
      if (!hit.option.value || hit.option.value->empty()) {
        std::cout << "wrong-input game No game file or folder was provided."
                  << std::endl;
        return 1;
      }
      const std::filesystem::path game_src(*hit.option.value);
      auto res = PrepareGameFiles(game_src, GetAssetsDir(), GetDlcDir(), true);
      if (!res.ok) {
        if (res.wrong_input) {
          std::cout << "wrong-input " << res.input_id << " " << res.message
                    << std::endl;
        } else {
          std::cout << res.message << std::endl;
        }
        return 1;
      }
      if (auto dlc_opt = cli.Get("prepare-dlc"); dlc_opt && !dlc_opt->empty()) {
        std::cout << "progress 0.92 Installing More Dead to Block DLC..."
                  << std::endl;
        auto dlc_res =
            PrepareDlcFile(std::filesystem::path(*dlc_opt), GetDlcDir());
        if (!dlc_res.ok) {
          if (dlc_res.wrong_input) {
            std::cout << "wrong-input " << dlc_res.input_id << " "
                      << dlc_res.message << std::endl;
          } else {
            std::cout << dlc_res.message << std::endl;
          }
          return 1;
        }
      }
      std::cout << "progress 1.0 Dead Block PC is ready to play!" << std::endl;
      return 0;
    }
    return 1;
  }

  void OnRegisterModules(std::vector<rex::IModule *> &modules) override {
    modules.push_back(deadblock::GetNetplayDriverModule());
  }

  rex::Result<void> OnConfigure(rex::SettingsRegistry &settings) override {
    (void)settings.SetText(rex::SettingLayer::kTitle, "kernel.license_mask",
                           "4294967295");
    (void)settings.SetText(rex::SettingLayer::kTitle, "hid.drivers",
                           "sdl3,netplay");
    (void)settings.SetText(rex::SettingLayer::kTitle, "gpu.vsync", "false");
    (void)settings.SetText(rex::SettingLayer::kTitle, "gpu.frame_limit",
                           "60.0");
    (void)settings.SetText(rex::SettingLayer::kTitle, "gpu.vblank_rate",
                           "120.0");
    (void)settings.SetText(rex::SettingLayer::kTitle,
                           "gpu.anisotropic_override", "5");
    (void)settings.SetText(rex::SettingLayer::kTitle, "ui.title",
                           "Dead Block PC");
    // Unbind ReXGlue's built-in F3 debug & F4 raw settings overlays so F3/F4
    // open our menus.
    (void)settings.SetText(rex::SettingLayer::kTitle, "ui.bind.debug", "");
    (void)settings.SetText(rex::SettingLayer::kTitle, "ui.bind.settings", "");
    return rex::Ok();
  }

  rex::Result<void> OnInit() override {
    static const rex::ui::OverlayConfig kOverlays[] = {
        {
            "db_settings",
            rex::KeyChord{rex::VirtualKey::kF1, rex::KeyModifiers::kNone},
            [](rex::ui::IUISystem &ui) -> std::unique_ptr<rex::ui::IDialog> {
              return std::make_unique<SettingsMenuDialog>(ui, *g_app);
            },
        },
        {
            "db_fps",
            rex::KeyChord{rex::VirtualKey::kF2, rex::KeyModifiers::kNone},
            [](rex::ui::IUISystem &) -> std::unique_ptr<rex::ui::IDialog> {
              return std::make_unique<FpsOverlay>();
            },
        },
        {
            "db_cheats",
            rex::KeyChord{rex::VirtualKey::kF3, rex::KeyModifiers::kNone},
            [](rex::ui::IUISystem &ui) -> std::unique_ptr<rex::ui::IDialog> {
              return std::make_unique<CheatsShortcutOverlay>(ui);
            },
        },
        {
            "db_online",
            rex::KeyChord{rex::VirtualKey::kF4, rex::KeyModifiers::kNone},
            [](rex::ui::IUISystem &ui) -> std::unique_ptr<rex::ui::IDialog> {
              return std::make_unique<OnlineShortcutOverlay>(ui);
            },
        },
    };
    if (auto *ui = FindUI()) {
      if (auto nw = ui->GetNativeWindow()) {
        deadblock::NetplayManager::Instance().SetGameWindowHandle(nw->window);
      }
      // Auto-start the built-in Online Co-Op relay server on port 27048.
      deadblock::NetplayManager::Instance().EnsureLocalServerRunning(27048);
      // Load a larger, crisp Windows UI font for Setup, Settings, Cheats & HUD
      auto &fonts = ui->GetFonts();
      auto &style = ui->GetImGuiStyle();
      style.WindowRounding = 8.0f;
      style.FrameRounding = 5.0f;
      style.WindowPadding = ImVec2(18.0f, 14.0f);
      style.FramePadding = ImVec2(10.0f, 6.0f);
      style.ItemSpacing = ImVec2(10.0f, 8.0f);
      std::error_code ec;
      if (std::filesystem::exists("C:/Windows/Fonts/segoeui.ttf", ec)) {
        if (ImFont *f = fonts.AddFontFromFileTTF("C:/Windows/Fonts/segoeui.ttf",
                                                 21.0f)) {
          ui->GetImGuiIO().FontDefault = f;
        }
      } else {
        style.FontScaleMain = 1.45f;
      }

      auto add_res = ui->AddOverlays(kOverlays);
      if (!add_res) {
        std::cerr << "AddOverlays failed" << std::endl;
      }
      ui->AddDialog(std::make_unique<CheatFreezeTicker>(*this));
      ui->ShowOverlay("db_fps", true);
    }
    return rex::Ok();
  }

  void OnShutdown() override {
    auto &net = deadblock::NetplayManager::Instance();
    net.Disconnect();
    net.StopLocalServer();
  }

  void OnTitleExit(rex::kernel::TitleExitReason) override { RequestShutdown(); }

  rex::Result<void> OnTitleLaunch(rex::kernel::TitleRuntime &title) override {
    const auto exe_dir = GetExecutableDir();
    const auto dlc_dir = exe_dir / "dlc";
    std::error_code ec;
    if (std::filesystem::is_directory(dlc_dir, ec)) {
      auto &cm = title.GetContentManager();
      auto &fs = title.GetFileSystem();
      const auto installed = cm.ListInstalledPackages();
      size_t dlc_index = 0;
      for (const auto &entry :
           std::filesystem::directory_iterator(dlc_dir, ec)) {
        if (!entry.is_regular_file(ec)) {
          continue;
        }
        auto info = cm.InspectPackage(entry.path());
        if (!info) {
          continue;
        }
        bool already_installed = false;
        for (const auto &pkg : installed) {
          if (pkg.info.content_id == info->content_id) {
            already_installed = true;
            break;
          }
        }
        if (!already_installed) {
          rex::xam::InstallOptions opts;
          opts.require_running_title = true;
          opts.extract = true;
          (void)cm.InstallContent(entry.path(), opts);
        }

        const std::string dev_path =
            "\\Device\\DLC" + std::to_string(dlc_index) + "\\";
        const std::string link_name = "DLC" + std::to_string(dlc_index) + ":";
        rex::filesystem::MountEntry mount;
        mount.path = dev_path;
        mount.type = rex::filesystem::ProviderType::kSTFS;
        mount.source = entry.path();
        mount.flags = rex::filesystem::MountFlags::kSTFS;
        if (fs.Mount(mount)) {
          (void)fs.Link(link_name, dev_path);
        }
        ++dlc_index;
      }
    }
    return rex::Ok();
  }
};

static int DeadblockMain(DeadblockApp &app, const rex::CLIArgList &args) {
#if REX_PLATFORM_WIN32
  SetUnhandledExceptionFilter(DeadBlockCrashHandler);
#endif
  std::vector<std::string> all(args.GetAll().begin(), args.GetAll().end());
  const auto exe_dir = GetExecutableDir();

  if (!args.Has("prepare-game") && !args.Has("game_data_root") &&
      !args.Has("title.game_root")) {
    if (auto found = FindGameAssetsRoot(exe_dir)) {
      all.push_back("--game_data_root=" + found->string());
    }
  }

  if (!args.Has("user_data_root")) {
    all.push_back("--user_data_root=" + (exe_dir / "userdata").string());
  }

  auto effective_args = rex::CLIArgList::Parse(all);
  if (app.Init(effective_args)) {
    if (!app.FindToolAction()) {
      if (app.NeedsSetup()) {
        bool ready = false;
        app.BeginFirstRunSetup(ready);
        while (!ready && app.RunFrame()) {
        }
        if (ready) {
          app.OnSetupComplete();
          if (app.LaunchTitle()) {
            app.Run();
          }
        }
      } else if (app.LaunchTitle()) {
        app.Run();
      }
    }
  }
  return app.Shutdown();
}

REX_TITLE_APP_MAIN(DeadblockApp, DeadblockMain)
