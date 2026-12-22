"""Minimal, readable OAuth 2.0 helpers for Google, GitHub and Discord."""

from __future__ import annotations

from dataclasses import dataclass
from urllib.parse import urlencode

import httpx

from config import Settings


@dataclass(frozen=True)
class OAuthUser:
    provider: str
    provider_user_id: str
    display_name: str
    email: str | None = None


def build_authorize_url(provider: str, state: str, settings: Settings) -> str:
    callback_url = f"{settings.base_url}/auth/{provider}/callback"

    if provider == "google":
        params = {
            "client_id": settings.google_client_id,
            "redirect_uri": callback_url,
            "response_type": "code",
            "scope": "openid email profile",
            "state": state,
            "access_type": "online",
            "prompt": "select_account",
        }
        return f"https://accounts.google.com/o/oauth2/v2/auth?{urlencode(params)}"

    if provider == "github":
        params = {
            "client_id": settings.github_client_id,
            "redirect_uri": callback_url,
            "scope": "read:user user:email",
            "state": state,
        }
        return f"https://github.com/login/oauth/authorize?{urlencode(params)}"

    if provider == "discord":
        params = {
            "client_id": settings.discord_client_id,
            "redirect_uri": callback_url,
            "response_type": "code",
            "scope": "identify",
            "state": state,
        }
        return f"https://discord.com/oauth2/authorize?{urlencode(params)}"

    raise ValueError(f"Unsupported OAuth provider: {provider}")


async def exchange_code_for_user(provider: str, code: str, settings: Settings) -> OAuthUser:
    callback_url = f"{settings.base_url}/auth/{provider}/callback"

    async with httpx.AsyncClient(timeout=15.0) as client:
        if provider == "google":
            token_resp = await client.post(
                "https://oauth2.googleapis.com/token",
                data={
                    "client_id": settings.google_client_id,
                    "client_secret": settings.google_client_secret,
                    "code": code,
                    "grant_type": "authorization_code",
                    "redirect_uri": callback_url,
                },
            )
            token_resp.raise_for_status()
            access_token = token_resp.json()["access_token"]

            user_resp = await client.get(
                "https://openidconnect.googleapis.com/v1/userinfo",
                headers={"Authorization": f"Bearer {access_token}"},
            )
            user_resp.raise_for_status()
            data = user_resp.json()
            return OAuthUser(
                provider="google",
                provider_user_id=str(data["sub"]),
                display_name=str(data.get("name") or data.get("given_name") or "Player"),
                email=data.get("email"),
            )

        if provider == "github":
            token_resp = await client.post(
                "https://github.com/login/oauth/access_token",
                headers={"Accept": "application/json"},
                data={
                    "client_id": settings.github_client_id,
                    "client_secret": settings.github_client_secret,
                    "code": code,
                    "redirect_uri": callback_url,
                },
            )
            token_resp.raise_for_status()
            token_json = token_resp.json()
            access_token = token_json["access_token"]

            user_resp = await client.get(
                "https://api.github.com/user",
                headers={
                    "Authorization": f"Bearer {access_token}",
                    "Accept": "application/vnd.github+json",
                },
            )
            user_resp.raise_for_status()
            data = user_resp.json()
            return OAuthUser(
                provider="github",
                provider_user_id=str(data["id"]),
                display_name=str(data.get("login") or data.get("name") or "Player"),
                email=data.get("email"),
            )

        if provider == "discord":
            token_resp = await client.post(
                "https://discord.com/api/oauth2/token",
                data={
                    "client_id": settings.discord_client_id,
                    "client_secret": settings.discord_client_secret,
                    "grant_type": "authorization_code",
                    "code": code,
                    "redirect_uri": callback_url,
                },
            )
            token_resp.raise_for_status()
            access_token = token_resp.json()["access_token"]

            user_resp = await client.get(
                "https://discord.com/api/users/@me",
                headers={"Authorization": f"Bearer {access_token}"},
            )
            user_resp.raise_for_status()
            data = user_resp.json()
            return OAuthUser(
                provider="discord",
                provider_user_id=str(data["id"]),
                display_name=str(data.get("global_name") or data.get("username") or "Player"),
            )

    raise ValueError(f"Unsupported OAuth provider: {provider}")
