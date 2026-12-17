// u3_online.h - the account client (u3_online.cpp) as online_section.cpp uses it, inside u3_online.dll.
// One U3oClient per account server (host, port): its own session, account state and relay. All strings UTF-8.
// The functions are described at the top of u3_online.cpp (the u3o_* C ABI of the former u3_online.dll, now with the
// client as the first argument where it is per server).
#pragma once

#include <string>

struct U3oClient;

int u3o_abi(void);
void u3o_default_server(std::string &host, int &port);   // the default account server
U3oClient *u3o_client(const std::string &host, int port); // nothing runs until a sign-in; lives until the library is unloaded
std::string u3o_client_host(U3oClient *c);                // the client's server host name

int u3o_derive_password(const char *pw, char *out);       // out: 65 bytes
int u3o_connect(U3oClient *c, const char *user, const char *derived, const char *token);
void u3o_disconnect(U3oClient *c);
int u3o_add_friend(U3oClient *c, const char *name);
int u3o_remove_friend(U3oClient *c, const char *name);
int u3o_ask_ticket(U3oClient *c, const char *service);        // RPCN RequestTicket in the background (1: asked)
int u3o_ticket(U3oClient *c, unsigned char *out, int cap);   // the newest ticket RPCN gave: its size (0: none yet)
int u3o_check_dns(const char *dns);                        // one check for every client (Uncharted 3's game host)
int u3o_check_dns_for(const char *dns, const char *game_host, int game_port);   // the same for another game's host
// the name Uncharted 2 looks up through its Community DNS to reach the community server (its live-data host,
// fetch_data_u2.cpp) and the port it fetches from there (plain HTTP): the DNS check of Uncharted 2's box asks for these
const char *u2_live_host();
constexpr int U2_LIVE_PORT = 80;
extern const char *const U3O_DNS_UNREACHABLE;              // what the launcher shows when no Community DNS is set
int u3o_poll(U3oClient *c, char *out, int cap);            // the client's state (and the DNS check's) as JSON
void u3o_shutdown(U3oClient *c);                           // ends the client's session and relay, waits for its threads
int u3o_signout_wait(U3oClient *c, int timeout_ms);
int u3o_handoff_encode(const char *dns, const char *user, const char *derived, const char *token, char *out, int cap);
int u3o_create_account(U3oClient *c, const char *user, const char *pw, const char *confirm, const char *email, char *msg,
                       int cap);
int u3o_send_token(U3oClient *c, const char *user, const char *pw_or_derived, char *msg, int cap);
int u3o_take_login(U3oClient *c, char *out, int cap);
int u3o_relay_open(U3oClient *c, char *out, int cap, bool u2_only);   // u2_only: Uncharted 2's command filter
void u3o_relay_close(U3oClient *c);
int u3o_relay_state(U3oClient *c);                         // 0 off, 1 listening, 2 a game is linked
void u3o_relay_refuse(U3oClient *c);                       // every tick: links made while no session runs get "signed out"
void u3o_relay_reason(U3oClient *c, const std::string &why);   // why no session runs: the text of that "signed out" notice
void u3o_test_endpoints(const char *rpcn_host, int rpcn_port, const char *game_host, int game_port, int dns_port,
                        int heartbeat_s);
