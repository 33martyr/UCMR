// reloaded_server.h - the one community server this project plays on: Reloaded's. Its address answers the games' names
// (DNS), runs the RPCN accounts (TLS, RELOADED_RPCN_PORT) and the game servers. The launcher, the online libraries and
// the PS3 layer take it from here; the launcher and the online libraries offer no other server. The files that cannot
// include this header name the address themselves; change them together with it: the Uncharted 3 helper
// (u3mp/helper-source/u3_lan_profiles.cpp rc_host) and the website's account page (docs/website/account.js).
#pragma once
#define RELOADED_NAME "Reloaded"
#define RELOADED_SERVER_IP "51.255.40.74"
#define RELOADED_RPCN_PORT 31313
