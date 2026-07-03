#!/usr/bin/env python3
"""Resync the jhs_ac state mirror to the AC's actual panel state.

Usage:
  python3 sync_state.py <power 0|1> <mode_idx 0=cool 1=dehum 2=fan> <fan_high 0|1> <setpoint 16-31>

Reads connection settings from environment (or a .env.local in the repo root):
  PROKLIMA_HOST  (default: proklima-ac.local)
  ESPHOME_API_ENCRYPTION_KEY
"""
import asyncio
import os
import sys
from pathlib import Path

import aioesphomeapi


def load_env_local():
    env_file = Path(__file__).resolve().parent.parent / ".env.local"
    if env_file.exists():
        for line in env_file.read_text().splitlines():
            if "=" in line and not line.lstrip().startswith("#"):
                k, _, v = line.partition("=")
                os.environ.setdefault(k.strip(), v.strip())


async def main():
    load_env_local()
    host = os.environ.get("PROKLIMA_HOST", "proklima-ac.local")
    key = os.environ.get("ESPHOME_API_ENCRYPTION_KEY")
    if not key:
        sys.exit("ESPHOME_API_ENCRYPTION_KEY not set (env or .env.local)")

    power, mode_idx, fan_high, setpoint = (int(a) for a in sys.argv[1:5])
    api = aioesphomeapi.APIClient(host, 6053, None, noise_psk=key)
    await api.connect(login=True)
    _, services = await api.list_entities_services()
    svc = next(s for s in services if s.name == "sync_state")
    api.execute_service(
        svc,
        {
            "power": bool(power),
            "mode_idx": mode_idx,
            "fan_high": bool(fan_high),
            "setpoint": setpoint,
        },
    )
    await asyncio.sleep(1)
    await api.disconnect()
    print(f"synced: power={power} mode_idx={mode_idx} fan_high={fan_high} setpoint={setpoint}")


asyncio.run(main())
