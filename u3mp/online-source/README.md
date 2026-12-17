# Online code: the helper's RPCN part and the online libraries

The online part of the multiplayer:

- the Uncharted 3 helper's online code, which runs inside the game: the RPCN sign-in, ticket, friends, session
  manager, matchmaking and peer link (`u3mp/helper-source/`: `u3_lan_profiles.cpp` and `u3x_private.cpp`);
- the in-game RPCN settings page;
- the launcher's **RPCN Setup** section (Uncharted 3 and Uncharted 2 Multiplayer pages) and its account client, both in
  the online library `u3_online.dll` (`.so` / `.dylib`) that the launcher loads, and Uncharted 2's in-game link
  `u2_online.dll`, built from this folder.

Never add any of these to the repository: a server address; an account name, password, token or ticket; the player
settings file `u3-rpcn.cfg`; any game file. The code reads every server detail from the player's own settings at run
time. Nothing is built in.

## How the RPCN code works

All of it is in `u3mp/helper-source/u3_lan_profiles.cpp`. Each part is a section headed `/* ===== ... =====`, and the section names below are the names in those headings.

### 1. Settings: RPCN x005, with the page x037
- **The page.** In the front end, L2 opens the **RPCN** page. That page is a copy of `PAGE_OPTIONS` that an import step adds to `menu.bin` as page `0x52504e01`.
- **The rows:** DNS, Account, Password, Token, Connect and Status.
- **Text entry.** A row opens a one-field text box. On the PC this is a Windows box (x035), because the game's own text input cannot paste.
- **The settings file.** The values are saved as `key=value` lines in `u3-rpcn.cfg` in the helper's data folder:
  - on the PC, the runtime's `--user` folder (`/data`);
  - on the PS4, `/download0/u3mp`.
- **The keys:** `dns`, `id`, `pass`, `token`, plus the switches `session=frames` and `upnp=1`. (`login=raw`, the v7.39 sign-in, is ignored from v7.57 on and left out at the next save.)
- **Logging.** The password stays in memory and in that file. Nothing logs it or the ticket. From v7.57 each change of the sign-in state is one `U3MP online: ...` line in boot.log (the game's printf): state text and error numbers only, no address, account, password, token or ticket.
- **From the launcher (v7.59, lh01).** When the game is started by a launcher that has an RPCN login saved, the settings come from the launcher instead (see "The sign-in hand-off" below). They replace the file's `dns` (when the launcher has one), `id`, `pass` and `token` for that run and are never written: `rp_save`, the only writer of `u3-rpcn.cfg`, does nothing while they are in use, so the file keeps its own values. The L2 **RPCN** prompt is not drawn and L2, the page, its text boxes and its Connect row do nothing. boot.log says once where the settings came from (`sign-in settings from the launcher` / `from u3-rpcn.cfg` / `the launcher's sign-in settings could not be read`), without values.

### 2. Server address
Stock Uncharted 3 1.19 on RPCS3 reaches its online services through the hostname `u3.final.prod.s3.amazonaws.com`. The helper resolves that hostname through the DNS server the player entered, the way RPCS3 users point that name at a community server. So a server address never appears in the code.

### 3. Sign-in: RPCN x033
The helper speaks the RPCN protocol (github.com/RipleyTom/rpcn, protocol 34):

1. **TLS on TCP 31313.**
   - Each packet is `{u8 type, u16 cmd, u32 size including the header, u64 id}`, little endian.
   - The server sends a ServerInfo packet first.
2. **Login (cmd 0).** It sends the account, password and token as C strings. The reply gives:
   - the online name;
   - the avatar;
   - the user id;
   - the friends list.
3. **RequestTicket (cmd 28).** It sends the service id and `{u32 cookie size, cookie}`. The reply carries the ticket.

The TLS client is BearSSL on both the PC and the PS4 (`plat_tls.inc`): TLS 1.2, ECDHE P-256, AES-GCM or ChaCha20-Poly1305. RPCN's certificate is self-signed, so it is decoded but not validated, the same as in RPCS3.

### 4. Game login: native-login nl01
This repeats PS3 1.19's ticket-server step byte for byte. The PS4 game has none of that code.
- **The hello.** An 88-byte hello (`0x11`, then the account name) goes to the ticket server. The reply must start with `0x22`.
- **The ticket.** Next comes the RPCN ticket as `{u16 BE size, ticket}`.
- **The report server** gets the same hello, then `is-banned <online id>`.
- **Where the ports come from.** The table that holds the ports is `net18.bin`, which the PS3 game downloads. Without it, the helper uses 6300 for the ticket and report servers and 6303 for the session manager, as that table says.
- **Debug report.** The helper writes `u3-native-login.txt` with lengths and results only.

### 5. Session manager: session-mgr sm01 and session-wire sw01
- **The handshake.** PS3 1.19's session manager handshake runs on port 6303: ClientHello 301, ServerHello 302, ClientHello2 326, with the same hash key and mixing function as the PS3 code.
- **Keeping the link.** The socket then stays open the way PS3 keeps it:
  - the game thread polls it every frame without blocking;
  - it sends ping 325 every 30 s;
  - room messages are parsed as they arrive;
  - a lost link gets up to 5 reconnect tries, 10 s apart.

### 6. Online backend and matchmaking
These sections rebuild PS3 1.19's Naughty Dog "NetMatchmaking" client class, which the PS4 game no longer has.

| Section | What it does |
|---|---|
| b014 | the client class itself |
| sw03 | the matchmaking driver: Search 309, results, Join, Create, and the players list |
| b015 | peer addresses |
| b016 | lobby actions |
| b017 | the matchmaking vote |
| b018 | logout at match start |
| m002 | Community, Cinema and Leaderboards |
| m003 | spoofed Find Game for testing (`U3MP_MM_SPOOF`) |

### 7. Peer link: pl01
The direct player-to-player link is PS3 1.19's NP signaling, done RPCN's way, as RPCS3 does it.
- **The port.** It uses UDP 3658, or 3659 if 3658 is taken.
- **The packet header** is RPCS3's 3 bytes: `{u16 LE virtual port, u8 flags}`.
  - Virtual port 0 is the server or signaling.
  - Virtual port 3233 is game traffic.
- **Getting through NAT.** An address probe to the RPCN server, the signaling handshake and an optional UPnP mapping (`upnp=1`) open the NAT. Game packets then use the same socket.

### 8. Online profile and friends
- **op01** carries the online identity, which is the RPCN online name.
- **op01** also carries the server's profile record, and the online profile slot uses them.
- **a018** is PS3 1.19's friends module, fed by the friends list that RPCN sends at login.
- **New accounts (v7.60 so01).** A 404 for `profiles/<id>/profile.86` (no profile on the server yet) is asked again up to 3 times, 100 ms apart; then the record gets the game's defaults (PS3 `f_3626a8`) and Play Online continues, as on PS3 1.19. No answer or a bad record still shows the error dialog. boot.log says once: `no profile on the server yet (new account)`.

### 8a. Friends, presence, messages and invites: so01 (v7.60)
- **Notifications.** The RPCN thread (`pl_rc_idle`) keeps FriendQuery (5), FriendNew (6), FriendLost (7), FriendStatus (8), MessageReceived (10) and FriendPresenceChanged (11). The friend list and each friend's presence stay current; friend events and U3's messages go to rings the game thread drains. A small send queue lets the game thread have the RPCN thread send AddFriend (8), SendMessage (29) and SetPresence (51); the RPCN thread owns the socket.
- **Messages** use RPCS3's shape for `sceNpBasicSendMessage`: `MessageDetails{communicationId "NPWR01216_00", mainType GENERAL, subType 0, data}`, data = the PS3 bytes (u32 type, fields big-endian). They carry the invite poke (0x11d) and the party join messages (0x10b / 0x10c / 0x116), so our port and RPCS3 players understand each other. Only U3's id and mainType GENERAL are taken in. The inviter's 0x10c replies that the PS4 code left out are sent by the helper.
- **Presence** is `SetPresence` with PS3's 0x60-byte data (big-endian). A friend whose presence comes with U3's id is "in context" (state 1), which Join Party and accepting an invite need.
- **Invites** go to Naughty Dog's invite-server, the same multiplexed service as the ticket-server (net18 table +0x40, hello `invite-server`), with PS3's framed and encrypted lines `invite-send`, `invite-list`, `invite-delete` and the 0x30-byte invite blob, on a worker thread. When the invite-server cannot be reached, the blob travels inside the 0x11d message instead.
- **Add Friend** (players met) is RPCN's AddFriend: the other player sees a friend request; once both have added each other, RPCN makes them friends.
- **boot.log** (on change only): invites sent / received / listed and the invite-server state, messages sent / received, friend requests. Counts and states only, never an address, ticket or credential.

### 8b. Fixes from the first port + RPCS3 test: so02 (v7.61)
- **Net key.** PS3 1.19 puts a key in every invite blob and presence block and drops the ones that differ: it is made from the net version (a `net.bin` value) and a fixed offset, with another value for the beta / demo titles. The PS4 code never sets it (it stayed 0), so PS3 showed our port as "Campaign" and dropped our invites, and we did the same to PS3's. The helper now keeps the key in the PS4 net object, accepts both forms, and switches to the beta form when a U3 friend uses it.
- **Invite time.** PS3 stamps invites with the network time (`sceNpManagerGetNetworkTime`: microseconds since 0001-01-01) and drops rows a day or older. The helper used Unix time, which PS3 read as 63 years old; it now uses the same clock.
- **Own invites.** A row whose inviter is our own online id is dropped (it showed "You received an invite from" our own name and an empty Invites list).
- **boot.log lines** (`U3MP online:`, printed when they change; online ids and numbers only): each message in / out and every dropped one with the reason (unreadable, another game's id, not GENERAL, no data, queue full); RPCN refusals; each invite-list (rows, kept, dropped by own id / key / age, kept but not a friend, the first dropped row); each invite-send outcome; each friend's presence (in U3 or not, data size, key, activity, party, closed, mode, what the row shows) and the presence we send. The messages line reads `received N of M (dropped D)`, M being the MessageReceived notifications RPCN delivered.

### 9. Platform layer
`plat.h`, with `plat_pc.inc` and `plat_ps4.inc`, gives one interface for sockets, threads, files and memory. The same C file builds for the PC runtime and for a PS4 PKG.

## The launcher's RPCN Setup section

The section is all in the online library `u3_online.dll` (`u3_online_api.cpp` around `online_section.cpp`; no Python), loaded into the launcher's process (owner decision 2026-12-01: no separate program; from 0.10.71 until 0.10.182 the section was first `u3_online.dll`, then the program `uncharted_online.exe`). The launcher core has only a generic "online section" bridge: it loads `u3mp/patcher/online/u3_online.dll` when the file exists and passes it one JSON request at a time (`u3_online_call`, the reply freed with `u3_online_free`; the requests are at the top of `u3_online_api.cpp`: `hello`, `open`, `tick` every 200 ms, `page` for the Uncharted 3 or Uncharted 2 Multiplayer page, `act` for clicks and typed text on node ids `online:...` with the page's game, `handoff` for the game's environment before PLAY). The bridge names no protocol, server or account.

**Lifetime:** when the launcher's window closes it calls `u3_online_end`: a session whose relay has a game linked right now is kept, ticking until the game's link ends (the launcher's process stays, without a window), then every session ends. With nothing linked it returns at once. Only one instance works at a time per Windows user (the named mutex `Local\uncharted_online_instance_v1`): a newer launcher does not sign in (automatically or by CONNECT) until an older one, kept alive for a running game, has exited; meanwhile its Account line reads "Waiting for the running game's online session to end".

**Account servers:** each game has an **Account Server** box on its page (with a USE button; Enter works too). Empty means the default RPCN server; a typed server is a host name with an optional `:port` (1 to 65535, else RPCN's 31313). Games on the same server share one account: one sign-in, one friends list, one relay. A game on another server has its own account fields, saved login, friends and relay. The DNS check stays one for both (it is about Uncharted 3's game host).
- Uncharted 3 on another server: the helper signs in to its built-in default server only (`rc_host`, TCP 31313; `rp_handoff` carries no server), so it gets no `U3MP_HANDOFF` there. It plays online on that server through the launcher's relay while that account is signed in, otherwise LAN only (the page hint says so). While it runs without a relay, the default server's session is paused (the game may still sign in there with its own `u3-rpcn.cfg`).
- Uncharted 2 gets the relay of its own server's account (and that account's NpId and online name).

**What the section does:**
- Fields: DNS Server (IPv4), Account Server (empty: the default), RPCN Username, RPCN Password and RPCN Token (both masked), and Connect / Disconnect.
- Two status lines with a dot (green OK, red not OK, grey checking or not set):
  - **DNS**: the DNS server is asked for the game's online host name, as the helper's in-game check does; when it answers with an address, TCP 6300 there is tried as well (the address is never shown).
  - **Account**: signed in, with the online name and the friend count, or the helper's error text (wrong password, wrong token, already signed in elsewhere, and so on).
- Friends: the list from the login reply, kept current by the friend notifications; Add friend, Remove, Accept / Decline for requests received, Cancel for requests sent.
- At launcher start, when a login is saved and was connected last time, it signs in by itself. It stays signed in while the launcher is open and reconnects with backoff (5 s doubling to 300 s; at least 60 s after "already signed in elsewhere"; never after wrong login details).
- While Uncharted 3 runs from the launcher, the section signs out: RPCN refuses a second sign-in of the same account and the game signs in itself. It signs in again a few seconds after the game ends.
- From release 0.10.14 the game signs in with the launcher's saved login by itself (below): the in-game RPCN page is not needed.

**Settings:** `analysis/uncharted-user/u3-online.json`.
- In clear: the DNS address, the account name and whether to connect at start.
- The password only in RPCS3's derived form, and the token. Both are encrypted with Windows DPAPI (`CryptProtectData`, current user, no UI, the same entropy as before) as `dpapi:<base64>`.
- The top-level `user`, `password`, `token` and `connect` are the default server's account, so an older launcher still finds its login and an older file loads unchanged.
- `servers`: `{"u3": "host[:port]", "u2": "host[:port]"}`, a game's own server (missing = the default server; the key is left out while both are default).
- `accounts`: `{"host:port": {"user", "password", "token", "connect"}}`, the account of each other server, in the same forms.
- Nothing goes into `launcher.json`, and nothing is logged.

**The libraries** (this folder, C++17; BearSSL as its own C unit; built with MSYS2 CLANG64):

```
bash u3mp/online-source/build.sh --install
```

- `u3_online.dll` is linked statically: it imports only `KERNEL32`, `WS2_32`, `bcrypt`, `CRYPT32` and the Universal C Runtime (`api-ms-win-crt-*`, part of Windows 10 and 11). It exports only `u3_online_call`, `u3_online_free`, `u3_online_end` and `u3_online_fetch`. `--install` copies it (and `u2_online.dll`) to `u3mp/patcher/online/` and removes the programs of before there.
- `u2_online.dll` is Uncharted 2's in-game link (rooms, signaling, peer datagrams; imports `KERNEL32`, `WS2_32` and the Universal C Runtime). The game runtime (`gow3_pc/src/u2mp/online_link.cpp`) loads it (`UNCHARTED_U2MP_ONLINE_LIB`) and calls the functions of `u2_online_abi.h` (the only exports), one at a time; the header must stay identical to the runtime's copy. `build.sh --test` runs the relay sign-out test (both libraries in one process, the runtime's `online_link.cpp` loading the real `u2_online.dll`; no server) and the recent-players test.
- Linux (since 2026-11-27) and macOS: the same sources build `u3_online.so` / `u2_online.so` (`.dylib` on macOS) with `bash u3mp/online-source/build.sh` (`CC` / `CXX` pick the compiler; `--test` runs the tests above plus `test/online_port_test.cpp`). `online_port.h` gives them the Win32 / Winsock names they call (BSD sockets with Winsock error numbers, millisecond timeouts, files created `0600`, an instance lock file, own MD5 / SHA-1 / SHA-256 / HMAC; SIGPIPE is ignored in the host process); `tls_os.cpp` does the same for `tls_bearssl.cpp`. DPAPI is not there: the saved token stays as it is behind a marker, protected by the settings file's `0600` mode (owner decision 2026-11-25); a blob without the marker is refused, as DPAPI refuses one it did not make. The package jobs of every system build them from this folder (`build.sh --install`).
- TLS is the helper's own profile (TLS 1.2, ECDHE P-256, AES-GCM or ChaCha20-Poly1305), over the helper's BearSSL; the self-signed certificate is not validated, as in the helper and RPCS3.
- The account client's functions (`u3o_connect`, `u3o_disconnect`, `u3o_add_friend`, `u3o_remove_friend`, `u3o_check_dns`, `u3o_poll` returning the state as JSON, `u3o_derive_password`, `u3o_shutdown`, ...) are described at the top of `u3_online.cpp` and declared in `u3_online.h`; they take the client (one per account server) and are not exported. `u3o_test_endpoints` exists only for the local tests.
- The tests in `test/` (`build.sh --test`) need no server: a local fake account server and DNS, test accounts only.
- ABI 2 (release 0.10.14) adds `u3o_signout_wait(timeout_ms)` and `u3o_handoff_encode(...)`.
- ABI 5 (release 0.10.71) adds the section (`u3o_section_open / tick / page / act / handoff / close`, described at the top of `online_section.cpp`) and links `crypt32` (DPAPI, as `u3_online.py` used it: the saved logins stay readable both ways).

## The sign-in hand-off (release 0.10.14, helper v7.59)

1. The launcher's `play()` asks the online library for the game's environment (`{"op":"handoff"}`) and applies the reply's {"set", "unset"} to it (from 0.10.71: `u3o_section_handoff` of `u3_online.dll`, then the program `uncharted_online.exe` until 0.10.182; until 0.10.70: `handoff_env` of `u3_online.py`); it names no protocol, account or variable. Only Uncharted 3 on the default account server gets `U3MP_HANDOFF` (below).
2. `handoff_env` first closes the launcher's own RPCN session and waits (`u3o_signout_wait`, 4 s at most) until its Terminate is sent and the socket closed, because RPCN refuses a second sign-in of one account. The section stays paused while that game process runs (also when another game of the Collection was chosen), and signs in again after it ends.
3. With a saved login (account and password; DNS and token when saved), it sets `U3MP_HANDOFF` in the game's environment to `u3o_handoff_encode`'s value. Nothing saved: the variable is not set and the game uses `u3-rpcn.cfg` as before.
4. The value: `"1" HEX(key[16]) HEX(c[n])` (upper-case hex). `plain = dns \n account \n derived password \n token \n` followed by the FNV-1a 32 of those bytes (4 bytes, little endian); `c[i] = plain[i] ^ k[i]` with `s = FNV1A32(key)`, then per byte `s = s*1664525 + 1013904223`, `k[i] = (s >> 24) ^ key[i & 15]`. The key is 16 random bytes per launch (`BCryptGenRandom`). This only keeps the values from being readable as text; the key travels in the same value. The password is always RPCS3's derived form.
5. The helper (v7.59 `rp_handoff`, through `plat_handoff`: `GetEnvironmentVariableA` / `SetEnvironmentVariableA` from kernelbase's export table, ucrtbase's `_putenv_s`) reads it once at the first front-end tick, removes it from the process environment, checks format, checksum and fields, and signs in by itself. "Already signed in elsewhere" on that sign-in is tried again 3 times (3 s, 8 s, 13 s). The PS4 build has no environment (`plat_handoff` returns 0).
6. The value is never written to a file or logged, by the launcher or the game. The probe script and the game process hold it only in their environment; a restart of the runtime from the in-game settings starts without it (the helper removed it), so that run uses `u3-rpcn.cfg`.

Since `u3o_abi` 7 (live friends and sign-out) step 2 is the exception: both games always get their account's relay, signed in or not (an account meant to connect starts signing in at the hand-off, so `--play` works too). The launcher's session is never paused for a game; the hand-off value only gives the helper the account name it needs to start its RPCN part, and with a relay it never signs in by itself. Friend changes made in the launcher (add, accept, remove) and presence reach the game at once: RPCN sends them to the launcher's session as notifications (also the player's own changes, as post-reply notifications), and the relay forwards every notification. A sign-out in the launcher (Disconnect; another login or server) sends the linked game the relay's own notification `0x7f01` (empty body) before its link closes, and a link made while no session runs gets that notification as its only packet (`u3o_relay_refuse`, every tick) instead of waiting. `u2_online.exe` turns it into `U2O_EV_SIGNED_OUT` (the runtime takes Uncharted 2's network-error path); the Uncharted 3 helper (from the version after v7.238) stops online play the same way and links again by itself after the next sign-in. Only when the relay can't be opened does the old path (steps 2 and 5) remain. `test/relay_signout_test.cpp` (in `build.sh --test`) checks the relay without a session.
