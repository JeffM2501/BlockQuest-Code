"""Configuration loaded from environment variables (and optional .env file)."""

from __future__ import annotations

import os
from dataclasses import dataclass

from dotenv import load_dotenv

load_dotenv()


def _env_bool(name: str, default: bool) -> bool:
    raw = os.getenv(name)
    if raw is None:
        return default
    return raw.strip().lower() in ("1", "true", "yes", "on")


@dataclass(frozen=True)
class Settings:
    base_url: str
    db_path: str
    session_ttl_days: int
    heartbeat_timeout_seconds: int
    default_max_characters: int
    allow_dev_login: bool
    google_client_id: str
    google_client_secret: str
    github_client_id: str
    github_client_secret: str
    discord_client_id: str = ""
    discord_client_secret: str = ""
    login_code_ttl_seconds: int = 300  # how long the client waits for a browser sign-in
    require_testing_key: bool = False  # only accounts with a testing key may play (manage_keys.py)

    @property
    def google_enabled(self) -> bool:
        return bool(self.google_client_id and self.google_client_secret)

    @property
    def github_enabled(self) -> bool:
        return bool(self.github_client_id and self.github_client_secret)

    @property
    def discord_enabled(self) -> bool:
        return bool(self.discord_client_id and self.discord_client_secret)

    def enabled_providers(self) -> list[str]:
        providers: list[str] = []
        if self.google_enabled:
            providers.append("google")
        if self.github_enabled:
            providers.append("github")
        if self.discord_enabled:
            providers.append("discord")
        if self.allow_dev_login:
            providers.append("dev")
        return providers


def load_settings() -> Settings:
    allow_dev_login = _env_bool("ALLOW_DEV_LOGIN", False)
    return Settings(
        base_url=os.getenv("BASE_URL", "http://127.0.0.1:8080").rstrip("/"),
        db_path=os.getenv("DB_PATH", "master.db"),
        session_ttl_days=max(1, int(os.getenv("SESSION_TTL_DAYS", "30"))),
        heartbeat_timeout_seconds=max(15, int(os.getenv("HEARTBEAT_TIMEOUT_SECONDS", "90"))),
        default_max_characters=max(1, int(os.getenv("DEFAULT_MAX_CHARACTERS", "4"))),
        allow_dev_login=allow_dev_login,
        google_client_id=os.getenv("GOOGLE_CLIENT_ID", "").strip(),
        google_client_secret=os.getenv("GOOGLE_CLIENT_SECRET", "").strip(),
        github_client_id=os.getenv("GITHUB_CLIENT_ID", "").strip(),
        github_client_secret=os.getenv("GITHUB_CLIENT_SECRET", "").strip(),
        discord_client_id=os.getenv("DISCORD_CLIENT_ID", "").strip(),
        discord_client_secret=os.getenv("DISCORD_CLIENT_SECRET", "").strip(),
        # A public server is closed until its owner says otherwise.
        require_testing_key=_env_bool("REQUIRE_TESTING_KEY", not allow_dev_login),
    )
