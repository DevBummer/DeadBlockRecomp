# Dead Block Recompiled — Online Co-Op Relay Server

Zero-dependency Python 3.10+ relay server that powers 2–4 player Online Co-Op inside **Dead Block Recompiled**.

## Quick Start (Local / LAN / VPS)
```bash
python deadblock_server.py --host 0.0.0.0 --port 27048
```

## Docker Deployment (Fly.io / Railway / Render / VPS)
```bash
docker build -t deadblock-relay .
docker run -d -p 27048:27048 --name deadblock-relay deadblock-relay
```

## How It Works
- **Host** opens **`F4`** (Online Co-Op) in `deadblock.exe`, enters the server address (`127.0.0.1` for local or your server's IP/domain) and clicks **Host Room** to get a 6-character Room Code.
- **Guests** open **`F4`**, enter the server address + Room Code (or pick from Public Rooms), and click **Join Room**.
- Guests' Xbox 360 controller inputs stream at 60 Hz into the Host's virtual controllers (Player 2, 3, and 4) while the Host streams live gameplay video back to all guests.
