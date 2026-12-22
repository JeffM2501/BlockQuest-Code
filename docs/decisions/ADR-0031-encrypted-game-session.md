# ADR-0031: An encrypted game session with Monocypher

**Status:** accepted (Stage 16 milestone 1, 2026-12-21)

**Context.**
- Stage 16 puts servers on the internet ([STAGE_16.md](../stages/STAGE_16.md)). Until now every
  packet went in the clear: the account key (ADR-0023), chat, mail and play. A Master Server
  session token (milestone 2) must not travel that way either.
- ENet has no encryption. TLS and DTLS need a large library on both platforms and don't fit ENet's
  own reliability over UDP.
- The project owner chose Monocypher over libsodium: one C file, CC0 or BSD, the same build on
  Windows and Linux.

**Decision.**
- **A key exchange before the hello.** The client sends `ClientKeyExchange` (its protocol version
  and a one-use X25519 key). The server answers `ServerKeyExchange`: its own one-use key, its
  identity key, and an EdDSA signature over a transcript of the version and all three keys.
  These, and a `ServerReject` sent before the exchange, are the only messages in the clear.
- **Session keys** come from BLAKE2b keyed with the X25519 shared secret over both one-use keys:
  one key for each direction. A new connection always gets new keys (forward secrecy), and the
  one-use secrets are wiped.
- **Every packet after the exchange is sealed** with XChaCha20-Poly1305: an 8-byte counter, a
  16-byte tag, then the message (24 bytes more). The nonce is the counter and the ENet channel,
  so a packet moved to another channel fails. Each channel keeps its own counter and a window of
  1024: a packet already seen, older than the window, or failing its tag is dropped, never acted
  on. ENet is unchanged underneath.
- **The server's identity** is a 32-byte seed in its data folder (`server_identity.key`, or
  `--identity-key`). A server without a data folder (`--no-save`) makes a new one each run.
- **The client decides whom to trust** (`ClientConnection::onCheckServerKey`):
  - a direct connection trusts a server's key the first time and remembers it in
    `cache/client/identity/known_servers.txt` (like SSH). A changed key is refused with
    `UntrustedServer` and a message saying how to accept it;
  - from milestone 5, a server listed by the Master Server is checked against the key it
    registered there;
  - tests and bots accept any key; the signature is still checked.
- **Older clients** still learn why: the version sits where `ClientHello` had it, so a plain v28
  hello gets `VersionMismatch`.

**Consequences.**
- Packets are 24 bytes larger. Sealing and opening cost microseconds on a server tick.
- A first connection to a direct server can be intercepted by someone already in the path (trust
  on first use). Servers listed by the Master Server don't have this gap.
- The server does not yet know who the client is: that is the token in milestone 2.
- Anyone on the path can still forge a plain `ServerReject` before the exchange. That is no worse
  than dropping packets.
- Losing `server_identity.key` makes every client refuse the server until players remove its
  line. Operators back it up with the world (the operator's guide comes in milestone 6).

**Alternatives.**
- **libsodium:** more widely used, but larger and harder to vendor on both platforms.
- **No encryption,** relying on short-lived tokens: chat and play readable on the wire, and a
  token replayable until it expires.
- **DTLS:** certificates and a large library, and its own record layer above ENet's.
