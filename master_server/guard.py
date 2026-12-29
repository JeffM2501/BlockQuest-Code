"""What keeps strangers from flooding the sign-in, and from finishing one for somebody else (README.md, Signing In)."""

from __future__ import annotations

import base64
import hashlib
import ipaddress
import threading
import time
from collections.abc import Callable

from fastapi import HTTPException, Request


def user_code(login_code: str) -> str:
    """The short code both the game and the browser page show, so that a player sees they belong together."""
    text = base64.b32encode(hashlib.sha256(b"bq-user-code:" + login_code.encode()).digest()).decode()
    return f"{text[:4]}-{text[4:8]}"


def address_key(host: str) -> str:
    """One key for one customer: an IPv4 address, or the /64 network of an IPv6 one."""
    try:
        address = ipaddress.ip_address(host)
    except ValueError:
        return host
    if address.version == 6:
        if address.ipv4_mapped:
            return str(address.ipv4_mapped)
        return str(ipaddress.ip_network((address, 64), strict=False))
    return str(address)


class RateLimit:
    """At most `limit` requests from one address in `window` seconds. In memory: the service is one process."""

    def __init__(self, limit: int, window: float = 60.0, max_keys: int = 20_000, clock: Callable[[], float] = time.monotonic) -> None:
        self.limit, self.window, self.max_keys, self.clock = limit, window, max_keys, clock
        self._seen: dict[str, tuple[float, int]] = {}  # when this address's window began, requests in it
        self._lock = threading.Lock()

    def allow(self, key: str) -> bool:
        now = self.clock()
        with self._lock:
            began, count = self._seen.get(key, (now, 0))
            if now - began >= self.window:
                began, count = now, 0
            if key not in self._seen and len(self._seen) >= self.max_keys:
                self._seen = {k: v for k, v in self._seen.items() if now - v[0] < self.window}
                if len(self._seen) >= self.max_keys:
                    return False
            self._seen[key] = (began, count + 1)
            return count < self.limit

    def __call__(self, request: Request) -> None:
        """As a FastAPI dependency. Behind Caddy, uvicorn has put the player's own address in request.client."""
        if not self.allow(address_key(request.client.host if request.client else "")):
            raise HTTPException(status_code=429, detail="Too many requests: wait a minute", headers={"Retry-After": "60"})
