#!/usr/bin/env python3
"""
Dead Block Recompiled - Online Co-Op Relay Server
Created by DevBummer

Zero-dependency Python 3.10+ asyncio TCP relay server for 2-4 player online co-op.
Supports room codes, public room listing, 60 Hz Xbox 360 gamepad relay, and video frame broadcast.

Usage:
    python deadblock_server.py --host 0.0.0.0 --port 27048
"""

import argparse
import asyncio
import random
import struct
import time
from dataclasses import dataclass, field
from typing import Dict, Optional

# Binary packet framing: [u32 big-endian payload_len][u8 msg_type][payload]
MSG_HOST_ROOM = 0x01
MSG_ROOM_CREATED = 0x02
MSG_JOIN_ROOM = 0x03
MSG_JOIN_OK = 0x04
MSG_PLAYER_JOINED = 0x05
MSG_PLAYER_LEFT = 0x06
MSG_PAD_STATE = 0x07
MSG_VIDEO_FRAME = 0x08
MSG_ROOM_CLOSED = 0x09
MSG_ERROR = 0x0A
MSG_LIST_ROOMS = 0x0B
MSG_ROOM_LIST = 0x0C
MSG_PING = 0x0D
MSG_PONG = 0x0E

MAX_PACKET_SIZE = 2 * 1024 * 1024  # 2 MiB safety cap
CODE_CHARS = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"


def pack_msg(msg_type: int, payload: bytes = b"") -> bytes:
    return struct.pack(">IB", len(payload) + 1, msg_type) + payload


@dataclass
class Client:
    reader: asyncio.StreamReader
    writer: asyncio.StreamWriter
    addr: str
    name: str = "Player"
    room_code: Optional[str] = None
    slot: int = 0  # 0 = Host, 1..3 = Guest Players 2..4
    send_lock: asyncio.Lock = field(default_factory=asyncio.Lock)

    async def send(self, msg_type: int, payload: bytes = b"") -> None:
        try:
            async with self.send_lock:
                self.writer.write(pack_msg(msg_type, payload))
                await self.writer.drain()
        except Exception:
            pass


@dataclass
class Room:
    code: str
    host: Client
    host_name: str
    created_at: float = field(default_factory=time.time)
    guests: Dict[int, Client] = field(default_factory=dict)  # slot (1..3) -> Client

    def player_count(self) -> int:
        return 1 + len(self.guests)

    def next_free_slot(self) -> Optional[int]:
        for s in (1, 2, 3):
            if s not in self.guests:
                return s
        return None


class DeadBlockRelayServer:
    def __init__(self) -> None:
        self.rooms: Dict[str, Room] = {}

    def generate_code(self) -> str:
        for _ in range(100):
            code = "".join(random.choice(CODE_CHARS) for _ in range(6))
            if code not in self.rooms:
                return code
        raise RuntimeError("No free room codes")

    async def handle_client(
        self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter
    ) -> None:
        peer = writer.get_extra_info("peername")
        addr = f"{peer[0]}:{peer[1]}" if peer else "unknown"
        client = Client(reader=reader, writer=writer, addr=addr)
        print(f"[+] Connected: {addr}")

        try:
            while True:
                header = await reader.readexactly(4)
                (pkt_len,) = struct.unpack(">I", header)
                if pkt_len < 1 or pkt_len > MAX_PACKET_SIZE:
                    break
                body = await reader.readexactly(pkt_len)
                msg_type = body[0]
                payload = body[1:]
                await self.dispatch(client, msg_type, payload)
        except (asyncio.IncompleteReadError, ConnectionResetError, BrokenPipeError):
            pass
        except Exception as exc:
            print(f"[!] Error from {addr}: {exc}")
        finally:
            await self.cleanup_client(client)
            try:
                writer.close()
                await writer.wait_closed()
            except Exception:
                pass
            print(f"[-] Disconnected: {addr}")

    async def dispatch(self, client: Client, msg_type: int, payload: bytes) -> None:
        if msg_type == MSG_PING:
            await client.send(MSG_PONG, payload)
            return

        if msg_type == MSG_LIST_ROOMS:
            # Format: [u16 count] { [6B code][u8 players][u8 name_len][name_utf8] }
            out = bytearray(struct.pack(">H", len(self.rooms)))
            for room in self.rooms.values():
                name_b = room.host_name.encode("utf-8", errors="ignore")[:32]
                out.extend(room.code.encode("ascii"))
                out.append(room.player_count())
                out.append(len(name_b))
                out.extend(name_b)
            await client.send(MSG_ROOM_LIST, bytes(out))
            return

        if msg_type == MSG_HOST_ROOM:
            await self.cleanup_client(client)
            name = payload.decode("utf-8", errors="ignore").strip()[:32] or "Host"
            code = self.generate_code()
            room = Room(code=code, host=client, host_name=name)
            self.rooms[code] = room
            client.name = name
            client.room_code = code
            client.slot = 0
            print(f"[ROOM] {name} hosted room {code}")
            await client.send(MSG_ROOM_CREATED, code.encode("ascii"))
            return

        if msg_type == MSG_JOIN_ROOM:
            await self.cleanup_client(client)
            if len(payload) < 6:
                await client.send(MSG_ERROR, b"Invalid room code.")
                return
            code = payload[:6].decode("ascii", errors="ignore").upper()
            name = payload[6:].decode("utf-8", errors="ignore").strip()[:32] or "Guest"
            room = self.rooms.get(code)
            if not room:
                await client.send(MSG_ERROR, f"Room '{code}' not found.".encode("utf-8"))
                return
            slot = room.next_free_slot()
            if slot is None:
                await client.send(MSG_ERROR, b"Room is full (4/4 players).")
                return
            room.guests[slot] = client
            client.name = name
            client.room_code = code
            client.slot = slot
            print(f"[ROOM] {name} joined room {code} as Player {slot + 1}")
            await client.send(MSG_JOIN_OK, bytes([slot]))
            name_b = name.encode("utf-8")
            await room.host.send(MSG_PLAYER_JOINED, bytes([slot, len(name_b)]) + name_b)
            return

        if msg_type == MSG_PAD_STATE:
            # Guest -> Host: [12-byte packed pad state]
            if not client.room_code or client.slot == 0:
                return
            room = self.rooms.get(client.room_code)
            if room and len(payload) == 12:
                await room.host.send(MSG_PAD_STATE, bytes([client.slot]) + payload)
            return

        if msg_type == MSG_VIDEO_FRAME:
            # Host -> All Guests: [u16 w][u16 h][jpeg bytes]
            if not client.room_code or client.slot != 0:
                return
            room = self.rooms.get(client.room_code)
            if room and room.guests:
                packet = pack_msg(MSG_VIDEO_FRAME, payload)
                for guest in list(room.guests.values()):
                    try:
                        # Drop frame for slow guest if buffer is backed up
                        if guest.writer.transport.get_write_buffer_size() < 256 * 1024:
                            guest.writer.write(packet)
                    except Exception:
                        pass
            return

    async def cleanup_client(self, client: Client) -> None:
        if not client.room_code:
            return
        code = client.room_code
        slot = client.slot
        client.room_code = None
        client.slot = 0
        room = self.rooms.get(code)
        if not room:
            return
        if slot == 0:
            # Host left -> close room and notify guests
            del self.rooms[code]
            print(f"[ROOM] Closed room {code}")
            for guest in list(room.guests.values()):
                guest.room_code = None
                await guest.send(MSG_ROOM_CLOSED)
        else:
            if room.guests.get(slot) is client:
                del room.guests[slot]
                print(f"[ROOM] Player {slot + 1} left room {code}")
                await room.host.send(MSG_PLAYER_LEFT, bytes([slot]))


async def main() -> None:
    parser = argparse.ArgumentParser(description="Dead Block Online Co-Op Relay Server")
    parser.add_argument("--host", default="0.0.0.0", help="Bind address (default: 0.0.0.0)")
    parser.add_argument("--port", type=int, default=27048, help="TCP port (default: 27048)")
    args = parser.parse_args()

    relay = DeadBlockRelayServer()
    server = await asyncio.start_server(relay.handle_client, args.host, args.port)
    print(f"Dead Block Online Co-Op Relay Server listening on {args.host}:{args.port}")
    async with server:
        await server.serve_forever()


if __name__ == "__main__":
    asyncio.run(main())
