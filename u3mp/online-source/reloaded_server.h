// reloaded_server.h - the servers this project plays on. The community server is Reloaded's, the only one: its address is
// the DNS that answers the games' names, and the launcher offers no other. The RPCN accounts are on the official RPCN
// server, so a player's existing account works. The launcher and the online libraries take both from here;
// the Uncharted 3 helper cannot include this file and names the address itself (u3mp/helper-source/u3_lan_profiles.cpp
// rp_server_dns): change both together.
#pragma once
#define RELOADED_NAME "Reloaded"
#define RELOADED_SERVER_IP "51.255.40.74"
#define OFFICIAL_RPCN_HOST "np.rpcs3.net"
#define OFFICIAL_RPCN_PORT 31313
