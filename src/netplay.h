// Dead Block Recompiled - Built-In Online Co-Op Netplay Client & Virtual Pads
// Created by DevBummer

#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <rex/driver_module.h>
#include <rex/hid/pad.h>
#include <rex/module.h>

namespace deadblock {

enum class NetplayRole : uint8_t {
  kOffline = 0,
  kConnecting,
  kHost,
  kGuest,
};

struct PublicRoomInfo {
  std::string code;
  uint8_t players = 1;
  std::string host_name;
};

struct RemoteSlotState {
  bool connected = false;
  std::string name;
  rex::hid::PadState pad{};
};

struct DecodedVideoFrame {
  int width = 0;
  int height = 0;
  uint64_t sequence = 0;
  std::vector<uint8_t> rgba;
};

class NetplayManager {
 public:
  static NetplayManager& Instance();

  void SetGameWindowHandle(void* hwnd);

  // Automatically starts a built-in Winsock2 relay server on 0.0.0.0:<port> (no Python needed).
  // Safe to call if another instance is already listening on the port.
  void EnsureLocalServerRunning(uint16_t port = 27048);
  void StopLocalServer();
  bool IsLocalServerRunning() const { return local_server_running_.load(); }

  bool HostRoom(const std::string& server_host, uint16_t port, const std::string& player_name);
  bool JoinRoom(const std::string& server_host, uint16_t port, const std::string& room_code,
                const std::string& player_name);
  void RefreshRooms(const std::string& server_host, uint16_t port);
  void Disconnect();

  // Called on the UI/frame loop to send local Player 1 pad state when in Guest mode.
  void PumpGuestInput(const rex::hid::PadState& local_pad);

  NetplayRole GetRole() const { return role_.load(); }
  uint8_t GetMySlot() const { return my_slot_.load(); }
  std::string GetRoomCode() const;
  std::string GetStatus() const;
  std::vector<PublicRoomInfo> GetPublicRooms() const;

  // Virtual pad accessors (slots 1..3 -> indices 0..2)
  uint64_t GetPadRevision() const { return pad_revision_.load(); }
  RemoteSlotState GetRemoteSlot(int slot_1_to_3) const;
  bool CopyLatestVideoFrame(DecodedVideoFrame& out, uint64_t& last_seq) const;

 private:
  NetplayManager();
  ~NetplayManager();

  void NetworkThreadLoop(uintptr_t sock_handle);
  void CaptureThreadLoop();
  bool SendPacket(uint8_t msg_type, const void* payload, size_t len);
  void SetStatus(std::string msg);

  std::atomic<NetplayRole> role_{NetplayRole::kOffline};
  std::atomic<uint8_t> my_slot_{0};
  std::atomic<bool> stop_flag_{false};
  std::atomic<uint64_t> pad_revision_{1};
  std::atomic<void*> game_hwnd_{nullptr};

  mutable std::mutex state_mutex_;
  std::string room_code_;
  std::string status_;
  RemoteSlotState remote_slots_[3];  // indices 0..2 correspond to Player 2..4 (slots 1..3)
  std::vector<PublicRoomInfo> public_rooms_;

  mutable std::mutex video_mutex_;
  DecodedVideoFrame latest_frame_;

  std::mutex send_mutex_;
  uintptr_t sock_ = static_cast<uintptr_t>(~0ULL);

  std::thread net_thread_;
  std::thread capture_thread_;
  uint64_t last_input_send_ms_ = 0;

  std::atomic<bool> local_server_running_{false};
  std::atomic<bool> local_server_stop_{false};
  uintptr_t local_listen_sock_ = static_cast<uintptr_t>(~0ULL);
  std::thread local_server_thread_;
};

// Compiled-in ReXGlue input driver module that exposes connected remote guests as Xbox 360 pads.
rex::IModule* GetNetplayDriverModule();

}  // namespace deadblock
