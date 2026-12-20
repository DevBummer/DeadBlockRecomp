// Dead Block Recompiled - Built-In Online Co-Op Netplay Client & Virtual Pads
// Created by DevBummer

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

#include "netplay.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <vector>

#include <rex/hid/input_driver.h>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "ole32.lib")

namespace deadblock {

namespace {

constexpr uint8_t kMsgHostRoom = 0x01;
constexpr uint8_t kMsgRoomCreated = 0x02;
constexpr uint8_t kMsgJoinRoom = 0x03;
constexpr uint8_t kMsgJoinOk = 0x04;
constexpr uint8_t kMsgPlayerJoined = 0x05;
constexpr uint8_t kMsgPlayerLeft = 0x06;
constexpr uint8_t kMsgPadState = 0x07;
constexpr uint8_t kMsgVideoFrame = 0x08;
constexpr uint8_t kMsgRoomClosed = 0x09;
constexpr uint8_t kMsgError = 0x0A;
constexpr uint8_t kMsgListRooms = 0x0B;
constexpr uint8_t kMsgRoomList = 0x0C;

constexpr uint32_t kMaxPacketSize = 2 * 1024 * 1024;
// 640x360 = exact 16:9 AND 640*4 = 2560 bytes/row (exact multiple of D3D12 256-byte pitch alignment!)
constexpr int kStreamWidth = 640;
constexpr int kStreamHeight = 360;

uint64_t NowMillis() {
  using namespace std::chrono;
  return static_cast<uint64_t>(
      duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void EnsureWinsockAndGdiplus() {
  static std::once_flag once;
  std::call_once(once, []() {
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartup(&token, &input, nullptr);
  });
}

bool SendAll(SOCKET s, const uint8_t* data, size_t len) {
  size_t sent = 0;
  while (sent < len) {
    int n = ::send(s, reinterpret_cast<const char*>(data + sent),
                   static_cast<int>(len - sent), 0);
    if (n <= 0) return false;
    sent += static_cast<size_t>(n);
  }
  return true;
}

bool RecvAll(SOCKET s, uint8_t* data, size_t len) {
  size_t got = 0;
  while (got < len) {
    int n = ::recv(s, reinterpret_cast<char*>(data + got),
                   static_cast<int>(len - got), 0);
    if (n <= 0) return false;
    got += static_cast<size_t>(n);
  }
  return true;
}

SOCKET ConnectTcp(const std::string& host, uint16_t port) {
  EnsureWinsockAndGdiplus();
  addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_protocol = IPPROTO_TCP;

  addrinfo* result = nullptr;
  const std::string port_str = std::to_string(port);
  if (getaddrinfo(host.c_str(), port_str.c_str(), &hints, &result) != 0 || !result) {
    return INVALID_SOCKET;
  }

  SOCKET sock = INVALID_SOCKET;
  for (addrinfo* rp = result; rp != nullptr; rp = rp->ai_next) {
    sock = ::socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
    if (sock == INVALID_SOCKET) continue;
    if (::connect(sock, rp->ai_addr, static_cast<int>(rp->ai_addrlen)) == 0) {
      int nodelay = 1;
      ::setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay),
                   sizeof(nodelay));
      break;
    }
    ::closesocket(sock);
    sock = INVALID_SOCKET;
  }
  freeaddrinfo(result);
  return sock;
}

bool GetJpegEncoderClsid(CLSID* out_clsid) {
  static bool cached = false;
  static CLSID cached_clsid{};
  if (cached) {
    *out_clsid = cached_clsid;
    return true;
  }
  UINT num = 0, size = 0;
  Gdiplus::GetImageEncodersSize(&num, &size);
  if (size == 0) return false;
  std::vector<uint8_t> buf(size);
  auto* encoders = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
  if (Gdiplus::GetImageEncoders(num, size, encoders) != Gdiplus::Ok) return false;
  for (UINT i = 0; i < num; ++i) {
    if (wcscmp(encoders[i].MimeType, L"image/jpeg") == 0) {
      cached_clsid = encoders[i].Clsid;
      cached = true;
      *out_clsid = cached_clsid;
      return true;
    }
  }
  return false;
}

bool CaptureWindowToJpeg(HWND hwnd, std::vector<uint8_t>& out_jpeg, int& out_w, int& out_h) {
  if (!hwnd || !IsWindow(hwnd) || IsIconic(hwnd)) return false;

  RECT rc{};
  if (!GetClientRect(hwnd, &rc)) return false;
  const int src_w = rc.right - rc.left;
  const int src_h = rc.bottom - rc.top;
  if (src_w <= 0 || src_h <= 0) return false;

  HDC hdc_win = GetDC(hwnd);
  if (!hdc_win) return false;

  HDC hdc_src = CreateCompatibleDC(hdc_win);
  HBITMAP hbm_src = CreateCompatibleBitmap(hdc_win, src_w, src_h);
  HGDIOBJ old_src = SelectObject(hdc_src, hbm_src);

  // PW_RENDERFULLCONTENT (2) captures D3D12 / swapchain content cleanly on Windows 10/11
  BOOL ok = PrintWindow(hwnd, hdc_src, 2);
  if (!ok) {
    ok = BitBlt(hdc_src, 0, 0, src_w, src_h, hdc_win, 0, 0, SRCCOPY);
  }

  out_w = kStreamWidth;
  out_h = kStreamHeight;
  HDC hdc_dst = CreateCompatibleDC(hdc_win);
  HBITMAP hbm_dst = CreateCompatibleBitmap(hdc_win, out_w, out_h);
  HGDIOBJ old_dst = SelectObject(hdc_dst, hbm_dst);
  SetStretchBltMode(hdc_dst, HALFTONE);
  StretchBlt(hdc_dst, 0, 0, out_w, out_h, hdc_src, 0, 0, src_w, src_h, SRCCOPY);

  bool encoded = false;
  CLSID jpeg_clsid{};
  if (ok && GetJpegEncoderClsid(&jpeg_clsid)) {
    Gdiplus::Bitmap bmp(hbm_dst, nullptr);
    IStream* mem_stream = nullptr;
    if (CreateStreamOnHGlobal(nullptr, TRUE, &mem_stream) == S_OK && mem_stream) {
      Gdiplus::EncoderParameters params{};
      params.Count = 1;
      ULONG quality = 65;
      params.Parameter[0].Guid = Gdiplus::EncoderQuality;
      params.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
      params.Parameter[0].NumberOfValues = 1;
      params.Parameter[0].Value = &quality;

      if (bmp.Save(mem_stream, &jpeg_clsid, &params) == Gdiplus::Ok) {
        HGLOBAL hglob = nullptr;
        if (GetHGlobalFromStream(mem_stream, &hglob) == S_OK && hglob) {
          const SIZE_T sz = GlobalSize(hglob);
          if (sz > 0 && sz < kMaxPacketSize - 16) {
            if (void* ptr = GlobalLock(hglob)) {
              out_jpeg.resize(sz);
              std::memcpy(out_jpeg.data(), ptr, sz);
              GlobalUnlock(hglob);
              encoded = true;
            }
          }
        }
      }
      mem_stream->Release();
    }
  }

  SelectObject(hdc_dst, old_dst);
  DeleteObject(hbm_dst);
  DeleteDC(hdc_dst);
  SelectObject(hdc_src, old_src);
  DeleteObject(hbm_src);
  DeleteDC(hdc_src);
  ReleaseDC(hwnd, hdc_win);
  return encoded;
}

bool DecodeJpegToRgba(const uint8_t* jpeg_data, size_t jpeg_size, int& out_w, int& out_h,
                      std::vector<uint8_t>& out_rgba) {
  if (!jpeg_data || jpeg_size < 4 || jpeg_data[0] != 0xFF || jpeg_data[1] != 0xD8) {
    return false;
  }
  HGLOBAL hglob = GlobalAlloc(GMEM_MOVEABLE, jpeg_size);
  if (!hglob) return false;
  if (void* dst = GlobalLock(hglob)) {
    std::memcpy(dst, jpeg_data, jpeg_size);
    GlobalUnlock(hglob);
  }
  IStream* stream = nullptr;
  if (CreateStreamOnHGlobal(hglob, TRUE, &stream) != S_OK || !stream) {
    GlobalFree(hglob);
    return false;
  }

  bool ok = false;
  std::unique_ptr<Gdiplus::Bitmap> bmp(Gdiplus::Bitmap::FromStream(stream));
  if (bmp && bmp->GetLastStatus() == Gdiplus::Ok) {
    out_w = static_cast<int>(bmp->GetWidth());
    out_h = static_cast<int>(bmp->GetHeight());
    if (out_w > 0 && out_h > 0 && out_w <= 1920 && out_h <= 1080) {
      Gdiplus::Rect rect(0, 0, out_w, out_h);
      Gdiplus::BitmapData bdata{};
      if (bmp->LockBits(&rect, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &bdata) ==
          Gdiplus::Ok) {
        out_rgba.resize(static_cast<size_t>(out_w) * static_cast<size_t>(out_h) * 4);
        const auto* src_base = static_cast<const uint8_t*>(bdata.Scan0);
        for (int y = 0; y < out_h; ++y) {
          const uint8_t* row = src_base + y * bdata.Stride;
          uint8_t* dst_row = out_rgba.data() + static_cast<size_t>(y) * out_w * 4;
          for (int x = 0; x < out_w; ++x) {
            // BGRA -> RGBA
            dst_row[x * 4 + 0] = row[x * 4 + 2];
            dst_row[x * 4 + 1] = row[x * 4 + 1];
            dst_row[x * 4 + 2] = row[x * 4 + 0];
            dst_row[x * 4 + 3] = 255;
          }
        }
        bmp->UnlockBits(&bdata);
        ok = true;
      }
    }
  }
  stream->Release();
  return ok;
}

void PackPadState(const rex::hid::PadState& p, uint8_t out[12]) {
  out[0] = static_cast<uint8_t>(p.buttons >> 8);
  out[1] = static_cast<uint8_t>(p.buttons & 0xFF);
  out[2] = p.left_trigger;
  out[3] = p.right_trigger;
  auto write_i16 = [](int16_t v, uint8_t* dst) {
    uint16_t u = static_cast<uint16_t>(v);
    dst[0] = static_cast<uint8_t>(u >> 8);
    dst[1] = static_cast<uint8_t>(u & 0xFF);
  };
  write_i16(p.thumb_lx, out + 4);
  write_i16(p.thumb_ly, out + 6);
  write_i16(p.thumb_rx, out + 8);
  write_i16(p.thumb_ry, out + 10);
}

rex::hid::PadState UnpackPadState(const uint8_t in[12]) {
  rex::hid::PadState p{};
  p.buttons = static_cast<uint16_t>((uint16_t(in[0]) << 8) | in[1]);
  p.left_trigger = in[2];
  p.right_trigger = in[3];
  auto read_i16 = [](const uint8_t* src) -> int16_t {
    return static_cast<int16_t>((uint16_t(src[0]) << 8) | src[1]);
  };
  p.thumb_lx = read_i16(in + 4);
  p.thumb_ly = read_i16(in + 6);
  p.thumb_rx = read_i16(in + 8);
  p.thumb_ry = read_i16(in + 10);
  return p;
}

// ---- REXGLUE VIRTUAL INPUT DRIVER FOR REMOTE PLAYERS 2, 3, 4 ----
class NetplayInputDriver final : public rex::hid::IInputDriver {
 public:
  std::string_view GetName() const override { return "netplay"; }

  rex::Result<void> Initialize(rex::IDriverContext&) override { return rex::Ok(); }

  void Shutdown() override {}

  rex::u64 GetDeviceRevision() const override {
    return NetplayManager::Instance().GetPadRevision();
  }

  void EnumerateDevices(std::vector<rex::hid::PadDevice>& out) override {
    out.clear();
    auto& mgr = NetplayManager::Instance();
    if (mgr.GetRole() != NetplayRole::kHost) return;
    for (int slot = 1; slot <= 3; ++slot) {
      auto rs = mgr.GetRemoteSlot(slot);
      if (!rs.connected) continue;
      rex::hid::PadDevice dev;
      dev.id = rex::hid::PadDeviceID{static_cast<rex::u64>(slot)};
      dev.name = "Online Player " + std::to_string(slot + 1) + " (" + rs.name + ")";
      dev.info.type = rex::hid::PadType::kX360;
      dev.identity.serial = "DEADBLOCK_NETPLAY_" + std::to_string(slot);
      out.push_back(std::move(dev));
    }
  }

  rex::Result<rex::hid::PadState> GetDeviceState(rex::hid::PadDeviceID id) override {
    const int slot = static_cast<int>(id.value);
    if (slot < 1 || slot > 3) {
      return rex::Err<rex::hid::PadState>(rex::ErrorCategory::kNotFound, "invalid slot");
    }
    auto rs = NetplayManager::Instance().GetRemoteSlot(slot);
    if (!rs.connected) {
      return rex::Err<rex::hid::PadState>(rex::ErrorCategory::kNotFound, "disconnected");
    }
    return rs.pad;
  }

  rex::Result<rex::hid::PadCapabilities> GetDeviceCapabilities(rex::hid::PadDeviceID id) override {
    const int slot = static_cast<int>(id.value);
    if (slot < 1 || slot > 3) {
      return rex::Err<rex::hid::PadCapabilities>(rex::ErrorCategory::kNotFound, "invalid slot");
    }
    rex::hid::PadCapabilities caps{};
    caps.subtype = 0x01;
    caps.supported.buttons = 0xFFFF;
    caps.supported.left_trigger = 0xFF;
    caps.supported.right_trigger = 0xFF;
    caps.supported.thumb_lx = 32767;
    caps.supported.thumb_ly = 32767;
    caps.supported.thumb_rx = 32767;
    caps.supported.thumb_ry = 32767;
    return caps;
  }

  rex::Result<void> SetDeviceVibration(rex::hid::PadDeviceID,
                                       const rex::hid::PadVibration&) override {
    return rex::Ok();
  }
};

class NetplayDriverModule final : public rex::Module, public rex::IDriverModule {
 public:
  REX_MODULE_NAME("rexhid-netplay")
  REX_SERVES(rex::IDriverModule)

  std::span<const rex::DriverRegistration> GetDrivers() const override {
    static constexpr rex::DriverRegistration kDrivers[] = {
        {
            rex::DriverType::kInput,
            "netplay",
            rex::GraphicsFamily::kNone,
            []() -> std::unique_ptr<rex::IDriver> {
              return std::make_unique<NetplayInputDriver>();
            },
        },
    };
    return kDrivers;
  }
};

// ---- EMBEDDED BUILT-IN RELAY SERVER (AUTO-STARTED ON LAUNCH) ----
struct EmbeddedClient {
  SOCKET sock = INVALID_SOCKET;
  std::mutex send_mtx;
  std::string name = "Player";
  std::string room_code;
  int slot = 0;  // 0 = Host, 1..3 = Guest
};

struct EmbeddedRoom {
  std::string code;
  std::shared_ptr<EmbeddedClient> host;
  std::string host_name;
  std::shared_ptr<EmbeddedClient> guests[3];  // slots 1..3
};

struct EmbeddedServerState {
  std::mutex mtx;
  std::map<std::string, EmbeddedRoom> rooms;

  static void SendFrame(const std::shared_ptr<EmbeddedClient>& c, uint8_t type,
                        const uint8_t* payload, size_t len) {
    if (!c || c->sock == INVALID_SOCKET) return;
    std::lock_guard<std::mutex> lock(c->send_mtx);
    const uint32_t pkt_len = static_cast<uint32_t>(len + 1);
    uint8_t hdr[5] = {
        static_cast<uint8_t>((pkt_len >> 24) & 0xFF),
        static_cast<uint8_t>((pkt_len >> 16) & 0xFF),
        static_cast<uint8_t>((pkt_len >> 8) & 0xFF),
        static_cast<uint8_t>(pkt_len & 0xFF),
        type,
    };
    if (!SendAll(c->sock, hdr, 5)) return;
    if (len > 0) (void)SendAll(c->sock, payload, len);
  }

  std::string GenerateCode() {
    static constexpr char kChars[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    static thread_local std::mt19937 rng(
        static_cast<uint32_t>(NowMillis() ^ reinterpret_cast<uintptr_t>(this)));
    std::uniform_int_distribution<size_t> dist(0, sizeof(kChars) - 2);
    for (int attempt = 0; attempt < 100; ++attempt) {
      std::string code(6, 'A');
      for (int i = 0; i < 6; ++i) code[i] = kChars[dist(rng)];
      if (rooms.find(code) == rooms.end()) return code;
    }
    return "DB0001";
  }

  void CleanupClient(const std::shared_ptr<EmbeddedClient>& c) {
    std::vector<std::shared_ptr<EmbeddedClient>> notify_closed;
    std::shared_ptr<EmbeddedClient> notify_host;
    int left_slot = 0;
    {
      std::lock_guard<std::mutex> lock(mtx);
      if (c->room_code.empty()) return;
      auto it = rooms.find(c->room_code);
      const int slot = c->slot;
      c->room_code.clear();
      c->slot = 0;
      if (it == rooms.end()) return;
      if (slot == 0) {
        for (auto& g : it->second.guests) {
          if (g) {
            g->room_code.clear();
            notify_closed.push_back(g);
          }
        }
        rooms.erase(it);
      } else if (slot >= 1 && slot <= 3) {
        if (it->second.guests[slot - 1] == c) {
          it->second.guests[slot - 1].reset();
          notify_host = it->second.host;
          left_slot = slot;
        }
      }
    }
    for (auto& g : notify_closed) {
      SendFrame(g, kMsgRoomClosed, nullptr, 0);
    }
    if (notify_host && left_slot >= 1) {
      uint8_t s = static_cast<uint8_t>(left_slot);
      SendFrame(notify_host, kMsgPlayerLeft, &s, 1);
    }
  }

  void HandleClient(std::shared_ptr<EmbeddedClient> c) {
    while (true) {
      uint8_t hdr[4]{};
      if (!RecvAll(c->sock, hdr, 4)) break;
      const uint32_t pkt_len = (uint32_t(hdr[0]) << 24) | (uint32_t(hdr[1]) << 16) |
                               (uint32_t(hdr[2]) << 8) | hdr[3];
      if (pkt_len < 1 || pkt_len > kMaxPacketSize) break;
      std::vector<uint8_t> body(pkt_len);
      if (!RecvAll(c->sock, body.data(), pkt_len)) break;

      const uint8_t type = body[0];
      const uint8_t* payload = body.data() + 1;
      const size_t plen = pkt_len - 1;

      if (type == kMsgListRooms) {
        std::vector<uint8_t> out;
        {
          std::lock_guard<std::mutex> lock(mtx);
          const uint16_t count = static_cast<uint16_t>(rooms.size());
          out.push_back(static_cast<uint8_t>(count >> 8));
          out.push_back(static_cast<uint8_t>(count & 0xFF));
          for (const auto& [code, rm] : rooms) {
            uint8_t players = 1;
            for (const auto& g : rm.guests) {
              if (g) ++players;
            }
            out.insert(out.end(), code.begin(), code.end());
            out.push_back(players);
            const size_t nlen = std::min<size_t>(rm.host_name.size(), 32);
            out.push_back(static_cast<uint8_t>(nlen));
            out.insert(out.end(), rm.host_name.begin(), rm.host_name.begin() + nlen);
          }
        }
        SendFrame(c, kMsgRoomList, out.data(), out.size());
      } else if (type == kMsgHostRoom) {
        CleanupClient(c);
        std::string name(reinterpret_cast<const char*>(payload), std::min<size_t>(plen, 32));
        if (name.empty()) name = "Host";
        std::string code;
        {
          std::lock_guard<std::mutex> lock(mtx);
          code = GenerateCode();
          EmbeddedRoom rm;
          rm.code = code;
          rm.host = c;
          rm.host_name = name;
          rooms[code] = std::move(rm);
          c->name = name;
          c->room_code = code;
          c->slot = 0;
        }
        SendFrame(c, kMsgRoomCreated, reinterpret_cast<const uint8_t*>(code.data()), 6);
      } else if (type == kMsgJoinRoom) {
        CleanupClient(c);
        if (plen < 6) {
          const char* err = "Invalid room code.";
          SendFrame(c, kMsgError, reinterpret_cast<const uint8_t*>(err), std::strlen(err));
          continue;
        }
        std::string code(reinterpret_cast<const char*>(payload), 6);
        for (char& ch : code) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        std::string name(reinterpret_cast<const char*>(payload + 6),
                         std::min<size_t>(plen - 6, 32));
        if (name.empty()) name = "Guest";

        std::shared_ptr<EmbeddedClient> host_to_notify;
        int assigned_slot = -1;
        std::string err_msg;
        {
          std::lock_guard<std::mutex> lock(mtx);
          auto it = rooms.find(code);
          if (it == rooms.end()) {
            err_msg = "Room '" + code + "' not found.";
          } else {
            for (int i = 0; i < 3; ++i) {
              if (!it->second.guests[i]) {
                it->second.guests[i] = c;
                assigned_slot = i + 1;
                c->name = name;
                c->room_code = code;
                c->slot = assigned_slot;
                host_to_notify = it->second.host;
                break;
              }
            }
            if (assigned_slot < 0) err_msg = "Room is full (4/4 players).";
          }
        }
        if (assigned_slot < 0) {
          SendFrame(c, kMsgError, reinterpret_cast<const uint8_t*>(err_msg.data()), err_msg.size());
        } else {
          uint8_t s = static_cast<uint8_t>(assigned_slot);
          SendFrame(c, kMsgJoinOk, &s, 1);
          if (host_to_notify) {
            std::vector<uint8_t> join_pkt;
            join_pkt.push_back(s);
            join_pkt.push_back(static_cast<uint8_t>(name.size()));
            join_pkt.insert(join_pkt.end(), name.begin(), name.end());
            SendFrame(host_to_notify, kMsgPlayerJoined, join_pkt.data(), join_pkt.size());
          }
        }
      } else if (type == kMsgPadState && plen == 12) {
        std::shared_ptr<EmbeddedClient> target_host;
        int slot = 0;
        {
          std::lock_guard<std::mutex> lock(mtx);
          if (!c->room_code.empty() && c->slot >= 1 && c->slot <= 3) {
            if (auto it = rooms.find(c->room_code); it != rooms.end()) {
              target_host = it->second.host;
              slot = c->slot;
            }
          }
        }
        if (target_host) {
          uint8_t buf[13];
          buf[0] = static_cast<uint8_t>(slot);
          std::memcpy(buf + 1, payload, 12);
          SendFrame(target_host, kMsgPadState, buf, 13);
        }
      } else if (type == kMsgVideoFrame) {
        std::vector<std::shared_ptr<EmbeddedClient>> targets;
        {
          std::lock_guard<std::mutex> lock(mtx);
          if (!c->room_code.empty() && c->slot == 0) {
            if (auto it = rooms.find(c->room_code); it != rooms.end()) {
              for (const auto& g : it->second.guests) {
                if (g) targets.push_back(g);
              }
            }
          }
        }
        for (const auto& g : targets) {
          SendFrame(g, kMsgVideoFrame, payload, plen);
        }
      }
    }
    CleanupClient(c);
    ::closesocket(c->sock);
    c->sock = INVALID_SOCKET;
  }
};

}  // namespace

rex::IModule* GetNetplayDriverModule() {
  static NetplayDriverModule mod;
  return &mod;
}

NetplayManager& NetplayManager::Instance() {
  static NetplayManager inst;
  return inst;
}

NetplayManager::NetplayManager() { EnsureWinsockAndGdiplus(); }

NetplayManager::~NetplayManager() {
  Disconnect();
  StopLocalServer();
}

void NetplayManager::EnsureLocalServerRunning(uint16_t port) {
  if (local_server_running_.load()) return;
  EnsureWinsockAndGdiplus();

  SOCKET listen_sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (listen_sock == INVALID_SOCKET) return;

  int reuse = 1;
  ::setsockopt(listen_sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse),
               sizeof(reuse));

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = INADDR_ANY;
  addr.sin_port = htons(port);

  if (::bind(listen_sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
      ::listen(listen_sock, SOMAXCONN) != 0) {
    // Port already in use (e.g. another instance or external server is already running)
    ::closesocket(listen_sock);
    return;
  }

  local_server_stop_.store(false);
  local_listen_sock_ = static_cast<uintptr_t>(listen_sock);
  local_server_running_.store(true);

  local_server_thread_ = std::thread([this, listen_sock]() {
    auto state = std::make_shared<EmbeddedServerState>();
    while (!local_server_stop_.load()) {
      SOCKET client_sock = ::accept(listen_sock, nullptr, nullptr);
      if (client_sock == INVALID_SOCKET) break;
      int nodelay = 1;
      ::setsockopt(client_sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay),
                   sizeof(nodelay));
      auto client = std::make_shared<EmbeddedClient>();
      client->sock = client_sock;
      std::thread([state, client]() { state->HandleClient(client); }).detach();
    }
    local_server_running_.store(false);
  });
}

void NetplayManager::StopLocalServer() {
  local_server_stop_.store(true);
  SOCKET ls = static_cast<SOCKET>(local_listen_sock_);
  if (ls != INVALID_SOCKET) {
    ::closesocket(ls);
    local_listen_sock_ = static_cast<uintptr_t>(INVALID_SOCKET);
  }
  if (local_server_thread_.joinable()) {
    local_server_thread_.join();
  }
  local_server_running_.store(false);
}

void NetplayManager::SetGameWindowHandle(void* hwnd) { game_hwnd_.store(hwnd); }

void NetplayManager::SetStatus(std::string msg) {
  std::lock_guard<std::mutex> lock(state_mutex_);
  status_ = std::move(msg);
}

std::string NetplayManager::GetRoomCode() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  return room_code_;
}

std::string NetplayManager::GetStatus() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  return status_;
}

std::vector<PublicRoomInfo> NetplayManager::GetPublicRooms() const {
  std::lock_guard<std::mutex> lock(state_mutex_);
  return public_rooms_;
}

RemoteSlotState NetplayManager::GetRemoteSlot(int slot_1_to_3) const {
  if (slot_1_to_3 < 1 || slot_1_to_3 > 3) return {};
  std::lock_guard<std::mutex> lock(state_mutex_);
  return remote_slots_[slot_1_to_3 - 1];
}

bool NetplayManager::CopyLatestVideoFrame(DecodedVideoFrame& out, uint64_t& last_seq) const {
  std::lock_guard<std::mutex> lock(video_mutex_);
  if (latest_frame_.sequence == 0 || latest_frame_.sequence == last_seq) {
    return false;
  }
  out = latest_frame_;
  last_seq = latest_frame_.sequence;
  return true;
}

bool NetplayManager::SendPacket(uint8_t msg_type, const void* payload, size_t len) {
  std::lock_guard<std::mutex> lock(send_mutex_);
  SOCKET s = static_cast<SOCKET>(sock_);
  if (s == INVALID_SOCKET) return false;
  const uint32_t pkt_len = static_cast<uint32_t>(len + 1);
  uint8_t hdr[5] = {
      static_cast<uint8_t>((pkt_len >> 24) & 0xFF),
      static_cast<uint8_t>((pkt_len >> 16) & 0xFF),
      static_cast<uint8_t>((pkt_len >> 8) & 0xFF),
      static_cast<uint8_t>(pkt_len & 0xFF),
      msg_type,
  };
  if (!SendAll(s, hdr, 5)) return false;
  if (len > 0 && !SendAll(s, static_cast<const uint8_t*>(payload), len)) return false;
  return true;
}

void NetplayManager::Disconnect() {
  stop_flag_.store(true);
  {
    std::lock_guard<std::mutex> lock(send_mutex_);
    SOCKET s = static_cast<SOCKET>(sock_);
    if (s != INVALID_SOCKET) {
      ::shutdown(s, SD_BOTH);
      ::closesocket(s);
      sock_ = static_cast<uintptr_t>(INVALID_SOCKET);
    }
  }
  if (net_thread_.joinable()) net_thread_.join();
  if (capture_thread_.joinable()) capture_thread_.join();

  role_.store(NetplayRole::kOffline);
  my_slot_.store(0);
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    room_code_.clear();
    for (auto& slot : remote_slots_) {
      slot = {};
    }
  }
  pad_revision_.fetch_add(1);
}

bool NetplayManager::HostRoom(const std::string& server_host, uint16_t port,
                              const std::string& player_name) {
  Disconnect();
  stop_flag_.store(false);
  role_.store(NetplayRole::kConnecting);
  SetStatus("Connecting to relay server...");

  SOCKET s = ConnectTcp(server_host, port);
  if (s == INVALID_SOCKET) {
    role_.store(NetplayRole::kOffline);
    SetStatus("Could not connect to " + server_host + ":" + std::to_string(port));
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(send_mutex_);
    sock_ = static_cast<uintptr_t>(s);
  }
  const std::string name = player_name.empty() ? "Host" : player_name;
  if (!SendPacket(kMsgHostRoom, name.data(), name.size())) {
    Disconnect();
    SetStatus("Failed to send Host Room request.");
    return false;
  }
  net_thread_ = std::thread(&NetplayManager::NetworkThreadLoop, this, static_cast<uintptr_t>(s));
  capture_thread_ = std::thread(&NetplayManager::CaptureThreadLoop, this);
  return true;
}

bool NetplayManager::JoinRoom(const std::string& server_host, uint16_t port,
                              const std::string& room_code, const std::string& player_name) {
  Disconnect();
  std::string code;
  for (char c : room_code) {
    if (std::isalnum(static_cast<unsigned char>(c))) {
      code.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    }
  }
  if (code.size() != 6) {
    SetStatus("Room code must be 6 letters/numbers.");
    return false;
  }
  stop_flag_.store(false);
  role_.store(NetplayRole::kConnecting);
  SetStatus("Joining room " + code + "...");
  {
    std::lock_guard<std::mutex> lock(state_mutex_);
    room_code_ = code;
  }

  // Connect on the network thread so the UI/D3D12 thread never stalls or times out.
  const std::string name = player_name.empty() ? "Guest" : player_name;
  net_thread_ = std::thread([this, server_host, port, code, name]() {
    SOCKET s = ConnectTcp(server_host, port);
    if (s == INVALID_SOCKET || stop_flag_.load()) {
      if (s != INVALID_SOCKET) ::closesocket(s);
      role_.store(NetplayRole::kOffline);
      SetStatus("Could not connect to " + server_host + ":" + std::to_string(port));
      return;
    }
    {
      std::lock_guard<std::mutex> lock(send_mutex_);
      sock_ = static_cast<uintptr_t>(s);
    }
    const std::string payload = code + name;
    if (!SendPacket(kMsgJoinRoom, payload.data(), payload.size())) {
      ::closesocket(s);
      role_.store(NetplayRole::kOffline);
      SetStatus("Failed to send Join Room request.");
      return;
    }
    NetworkThreadLoop(static_cast<uintptr_t>(s));
  });
  return true;
}

void NetplayManager::RefreshRooms(const std::string& server_host, uint16_t port) {
  std::thread([this, server_host, port]() {
    SOCKET s = ConnectTcp(server_host, port);
    if (s == INVALID_SOCKET) {
      SetStatus("Could not reach server " + server_host + ":" + std::to_string(port));
      return;
    }
    uint8_t req[5] = {0, 0, 0, 1, kMsgListRooms};
    if (SendAll(s, req, 5)) {
      uint8_t hdr[4]{};
      if (RecvAll(s, hdr, 4)) {
        uint32_t len = (uint32_t(hdr[0]) << 24) | (uint32_t(hdr[1]) << 16) |
                       (uint32_t(hdr[2]) << 8) | hdr[3];
        if (len >= 3 && len < 65536) {
          std::vector<uint8_t> body(len);
          if (RecvAll(s, body.data(), len) && body[0] == kMsgRoomList) {
            const uint16_t count = static_cast<uint16_t>((uint16_t(body[1]) << 8) | body[2]);
            size_t pos = 3;
            std::vector<PublicRoomInfo> rooms;
            for (uint16_t i = 0; i < count && pos + 8 <= len; ++i) {
              PublicRoomInfo info;
              info.code.assign(reinterpret_cast<const char*>(body.data() + pos), 6);
              pos += 6;
              info.players = body[pos++];
              const uint8_t nlen = body[pos++];
              if (pos + nlen > len) break;
              info.host_name.assign(reinterpret_cast<const char*>(body.data() + pos), nlen);
              pos += nlen;
              rooms.push_back(std::move(info));
            }
            {
              std::lock_guard<std::mutex> lock(state_mutex_);
              public_rooms_ = std::move(rooms);
            }
            SetStatus("Found " + std::to_string(count) + " active room(s).");
          }
        }
      }
    }
    ::closesocket(s);
  }).detach();
}

void NetplayManager::PumpGuestInput(const rex::hid::PadState& local_pad) {
  if (role_.load() != NetplayRole::kGuest) return;
  const uint64_t now = NowMillis();
  if (now - last_input_send_ms_ < 16) return;  // ~60 Hz
  last_input_send_ms_ = now;
  uint8_t packed[12]{};
  PackPadState(local_pad, packed);
  (void)SendPacket(kMsgPadState, packed, sizeof(packed));
}

void NetplayManager::NetworkThreadLoop(uintptr_t sock_handle) {
  const HRESULT hr_com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  SOCKET s = static_cast<SOCKET>(sock_handle);
  while (!stop_flag_.load()) {
    uint8_t hdr[4]{};
    if (!RecvAll(s, hdr, 4)) break;
    const uint32_t pkt_len = (uint32_t(hdr[0]) << 24) | (uint32_t(hdr[1]) << 16) |
                             (uint32_t(hdr[2]) << 8) | hdr[3];
    if (pkt_len < 1 || pkt_len > kMaxPacketSize) break;
    std::vector<uint8_t> body(pkt_len);
    if (!RecvAll(s, body.data(), pkt_len)) break;

    const uint8_t type = body[0];
    const uint8_t* payload = body.data() + 1;
    const size_t plen = pkt_len - 1;

    if (type == kMsgRoomCreated && plen == 6) {
      std::string code(reinterpret_cast<const char*>(payload), 6);
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        room_code_ = code;
        status_ = "Hosting room " + code + " â€” share this code with friends!";
      }
      role_.store(NetplayRole::kHost);
      my_slot_.store(0);
    } else if (type == kMsgJoinOk && plen >= 1) {
      my_slot_.store(payload[0]);
      role_.store(NetplayRole::kGuest);
      SetStatus("Connected as Player " + std::to_string(payload[0] + 1) + "!");
    } else if (type == kMsgPlayerJoined && plen >= 2) {
      const int slot = payload[0];
      const size_t nlen = std::min<size_t>(payload[1], plen - 2);
      if (slot >= 1 && slot <= 3) {
        std::string gname(reinterpret_cast<const char*>(payload + 2), nlen);
        {
          std::lock_guard<std::mutex> lock(state_mutex_);
          remote_slots_[slot - 1].connected = true;
          remote_slots_[slot - 1].name = gname;
          remote_slots_[slot - 1].pad = {};
          status_ = gname + " joined as Player " + std::to_string(slot + 1) + "!";
        }
        pad_revision_.fetch_add(1);
      }
    } else if (type == kMsgPlayerLeft && plen >= 1) {
      const int slot = payload[0];
      if (slot >= 1 && slot <= 3) {
        {
          std::lock_guard<std::mutex> lock(state_mutex_);
          remote_slots_[slot - 1] = {};
          status_ = "Player " + std::to_string(slot + 1) + " disconnected.";
        }
        pad_revision_.fetch_add(1);
      }
    } else if (type == kMsgPadState && plen == 13) {
      const int slot = payload[0];
      if (slot >= 1 && slot <= 3) {
        auto pad = UnpackPadState(payload + 1);
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (remote_slots_[slot - 1].connected) {
          remote_slots_[slot - 1].pad = pad;
        }
      }
    } else if (type == kMsgVideoFrame && plen > 4) {
      int w = 0, h = 0;
      std::vector<uint8_t> rgba;
      if (DecodeJpegToRgba(payload + 4, plen - 4, w, h, rgba)) {
        std::lock_guard<std::mutex> lock(video_mutex_);
        latest_frame_.width = w;
        latest_frame_.height = h;
        latest_frame_.rgba = std::move(rgba);
        latest_frame_.sequence++;
      }
    } else if (type == kMsgRoomClosed) {
      SetStatus("Host closed the room.");
      break;
    } else if (type == kMsgError) {
      SetStatus(std::string(reinterpret_cast<const char*>(payload), plen));
      break;
    }
  }

  if (!stop_flag_.load()) {
    role_.store(NetplayRole::kOffline);
    std::lock_guard<std::mutex> lock(state_mutex_);
    for (auto& slot : remote_slots_) slot = {};
    pad_revision_.fetch_add(1);
  }
  if (SUCCEEDED(hr_com)) {
    CoUninitialize();
  }
}

void NetplayManager::CaptureThreadLoop() {
  const HRESULT hr_com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  std::vector<uint8_t> jpeg;
  std::vector<uint8_t> packet_buf;
  while (!stop_flag_.load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(33));  // ~30 FPS stream
    if (role_.load() != NetplayRole::kHost) continue;

    bool any_guest = false;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      for (const auto& rs : remote_slots_) {
        if (rs.connected) {
          any_guest = true;
          break;
        }
      }
    }
    if (!any_guest) continue;

    HWND hwnd = static_cast<HWND>(game_hwnd_.load());
    int w = 0, h = 0;
    if (CaptureWindowToJpeg(hwnd, jpeg, w, h)) {
      packet_buf.resize(4 + jpeg.size());
      packet_buf[0] = static_cast<uint8_t>((w >> 8) & 0xFF);
      packet_buf[1] = static_cast<uint8_t>(w & 0xFF);
      packet_buf[2] = static_cast<uint8_t>((h >> 8) & 0xFF);
      packet_buf[3] = static_cast<uint8_t>(h & 0xFF);
      std::memcpy(packet_buf.data() + 4, jpeg.data(), jpeg.size());
      (void)SendPacket(kMsgVideoFrame, packet_buf.data(), packet_buf.size());
    }
  }
  if (SUCCEEDED(hr_com)) {
    CoUninitialize();
  }
}

}  // namespace deadblock
