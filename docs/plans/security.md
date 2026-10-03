# MetaFS C++ — Security Plan

Security is a primary requirement of this implementation. This document lists
what must be secured, the threat model, and the chosen mechanisms, per
milestone.

## 1. Assets & threats

| Asset | Threat | Countermeasure |
|-------|--------|----------------|
| Content objects (files) | unauthorized read/write, tampering | content-addressed SHA-256 store; `hash` verified on `get` and `fsck`; OS permissions 0600 on store |
| Metadata (JSON in SQL) | unauthorized read/modify, SQL injection | parameterized queries everywhere (no string interpolation of user input), per-user authorization in `AccessService` |
| User credentials | offline brute-force, DB leak | PBKDF2-HMAC-SHA256, 16-byte random salt per user, ≥100 000 iterations; constant-time comparison |
| Sessions/tokens (network) | theft, replay, fixation | 32-byte CSPRNG tokens, server-side session store with expiry (`sessions` table), token only over the wire once |
| JWTs (web) | forgery, alg confusion, replay | HS256 only, `exp`/`iat`/`sub` claims, server-side secret via `crypto::randomBytes` persisted with 0600, no `alg: none` accepted, fixed-key compare |
| Network protocol | eavesdropping, MITM, DoS | optional TLS (OpenSSL) with peer verification; length-prefix framing with hard limits (max message 16 MiB) to prevent memory exhaustion; loopback default binding |
| Web server | SSRF/path traversal in content endpoints, auth bypass | uid-based content addressing (no user paths), strict route allowlist, auth required on all `/volume` routes except `/auth/login` |
| FUSE mount | privilege escalation via mode bits | authorization enforced in `AccessService` (upstream stored-but-not-enforced `mode` is *enforced* here), mount only if volume exists |
| SQL backend connections (PG/MariaDB) | credential leakage | DSN from env/config, never logged; prepared statements |
| S3 storage | credential leakage | credentials from env/config (`AWS_ACCESS_KEY_ID`, `AWS_SECRET_ACCESS_KEY`, or profile), never written to metadata |
| Logs / CLI output | secret leakage | secrets never logged; passwords read via `getpass`-style prompt (no echo) |
| Reverse geocoding (opt-in) | unwanted outbound traffic, coordinate leakage | offline cities500 dump by default; `METAFS_GEOCODER=nominatim` opts in to HTTPS reverse geocoding that sends only rounded coordinates, 2 s timeout, responses cached on disk (~1 km grid, one request per area), 1 req/s throttle per the Nominatim usage policy |

## 2. Authorization model (multi-user)

* **Local mode** (C++ library, CLI, FUSE against local adapters): the SQL and
  storage access dictates the user — the effective OS user (uid/gid) maps to a
  `User` row (auto-provisioned on first use). File access additionally follows
  the underlying storage permissions. `mode` (rwx------ style) plus `owner`
  metadata are enforced by `AccessService`.
* **Network mode**: users authenticate first (see §3), all `IAccessApi` calls
  carry a session token; the server resolves the token to an `AuthContext`
  (userId, isAdmin) and enforces:
  * volume access: owner or admin (plus volume-level grants later)
  * item access: UNIX-like `mode` bits with `owner` = creating user; group
    mapping deferred (documented)
* **Web mode**: JWT (HS256) carries `sub`; the web server re-authenticates to
  the network API with its own session per user; JWT `exp` short (1h),
  refresh via re-login.

## 3. Authentication interfaces (Clean Architecture)

`auth::Authenticator` port in the core:

```cpp
struct AuthResult { bool ok; int64_t userId; bool isAdmin; std::string username; };
class Authenticator {
public:
  virtual ~Authenticator() = default;
  virtual AuthResult verify(const std::string& username,
                             const std::string& secret) = 0;
  virtual std::string hashPassword(const std::string& secret,
                                   const std::string& salt) = 0;
};
```

Implementations (adapters):

1. **SqlAuthenticator** (M1/M4, implemented): users in SQL with PBKDF2.
2. **LdapAuthenticator** (future): binds to LDAP; same interface, so the
   `AccessService` and server are untouched.

Password hashing parameters (SqlAuthenticator): PBKDF2-HMAC-SHA256, 16-byte
salt, 100 000 iterations, 32-byte derived key, constant-time verify. All
primitive access via the `crypto::CryptoProvider` port so primitives can be
swapped (e.g. FIPS module).

## 4. Transport security

* Default binding: **loopback only** (`metafs-server`, `metafs-web`).
  Binding other interfaces requires explicit `--bind` + is documented as
  needing TLS.
* TLS option for the RPC protocol when built with OpenSSL (server-side cert,
  optional client certs). Web server: `--tls-cert/--tls-key` optional.
* Protocol hardening: 8-byte length prefix with 16 MiB cap; requests larger
  than that are dropped; malformed JSON answered with error, connection
  closed.

## 5. Input validation

* Volume names: `[a-z0-9_-]` (per upstream), reject others.
* uids: 64-char lowercase hex, verified by regex before SQL or storage use.
* JSON metadata: size cap per item (default 1 MiB, configurable), depth cap
  (100 levels, per upstream limits), key length cap 255.
* Query objects: only known MQL operators accepted; unknown `$operator` =
  error (prevents injection into backend-specific query builders).
* Paths in storage adapter: constructed from validated uid hash only — no
  user-controlled path segments reach `open()`.

## 6. Filesystem-level hardening

* Store directories created with 0700; content files written 0600.
* `fsck` (data/metadata/hash passes) is the integrity check per upstream —
  run `hash` pass to detect bit rot.
* The FUSE adapter never follows symlinks out of the store.

## 7. Operational notes

* Secrets (JWT key, SQL DSNs, S3 keys) come from environment or a 0600
  config; nothing secret is stored in metadata or logged.
* `metafs-server` drops to non-root if started as root (refuses to run as root
  unless `--allow-root` given).

## 8. Deferred (tracked for later milestones)

* ~~Group/ACL mapping in network mode; volume sharing grants table~~ —
  **shipped**: per-volume sharing grants (read / read-write) stored in a
  `volume_grants` table, enforced as an allowance beyond mode bits; only
  the volume owner or an admin grants. See `AccessService::hasGrant`.
* LDAP authenticator adapter.
* TLS client-certificate auth; mTLS between CLI/FUSE and server.
* Rate limiting / lockout on repeated failed logins (documented; needs a
  persistent failure counter table).
