# Account page: how it reaches RPCN servers

`docs/website/account.html` creates RPCN accounts on the official RPCN server. A web page cannot open a plain TCP connection, so
the bytes go through a small relay:

```
browser: rpcn_client.cpp (WebAssembly) == TLS ==> relay.cpp (WebSocket to TCP) == the same TLS ==> RPCN server
```

- **`rpcn_client.cpp`** checks the fields, derives the password as RPCS3 does, and speaks TLS and RPCN's protocol. The
  website's deployment builds it (`.github/workflows/deploy.yml`).
- **`relay.cpp`** passes encrypted bytes on. It cannot read names, passwords or email addresses, and logs nothing about
  visitors. It serves this website only, reaches public IPv4 addresses and ports from 1024 up, passes TLS only, and
  limits each visitor to 12 connections in ten minutes, 45 seconds and 64 KB each way.
- As in RPCS3 and the launcher, the RPCN server's certificate is self-signed and not checked. Whoever runs the relay
  could therefore pose as the RPCN server: run it on a machine you trust.

## Running the relay for free, without a server

[Render](https://render.com) runs small programs for free and gives them an address with a certificate. The files for it
are `render.yaml` (in the repository's root, where Render looks) and `Dockerfile` in this folder.

1. Open <https://render.com/deploy?repo=https://github.com/UC-Reloaded/UCMR>, sign in and confirm. Render builds the
   relay from the main branch and shows its address, `https://ucmr-relay….onrender.com`. Opened in a browser, it answers
   "UCMR relay: running".
2. On GitHub, open Settings, Secrets and variables, Actions, Variables, and add `RPCN_RELAY` with that address, but with
   `wss://` instead of `https://`. Then run the workflow "Deploy to GitHub Pages". The address never goes into the
   repository. Without the variable, the page sends visitors to the launcher's own sign-up.

A free relay sleeps after 15 minutes without visitors and needs about a minute to wake up. The page wakes it as soon as it
is opened and waits for it. A change of `relay.cpp` goes there with "Manual Deploy" on Render.

## Running it on a server of your own

`bash docs/website/web/build.sh relay` (needs clang) builds `docs/website/web/build/ucmr-relay`. Start it with the system as
`ucmr-relay --visitor-header X-Forwarded-For`, and put a web server with a certificate in front, because browsers accept
only encrypted WebSockets on an `https` page. With [Caddy](https://caddyserver.com), the whole `Caddyfile` is:

```
relay.example.com {
    reverse_proxy 127.0.0.1:8031
}
```

`RPCN_RELAY` is then `wss://relay.example.com`.

## Test

`bash docs/website/web/build.sh test` (needs OpenSSL) goes the whole way with a small RPCN server of its own, and checks the relay's
limits. No real server is used. To try the page by hand, `docs/website/web/build/account_test --serve 18042` runs that server, and
`ucmr-relay --allow-private --origin http://localhost:<port>` lets a local copy of the page reach it.
