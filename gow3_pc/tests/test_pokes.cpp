// GOW3_POKE parser (src/pokes.cpp): the entry forms the launcher writes, one-byte and 32-bit values. The cheat
// password check of the live switches (switch_allowed) and the key it uses (launcher-qt/native/cheat_lock.h).
#include "pokes.h"
#include "../../launcher-qt/native/cheat_lock.h"

#include <cassert>
#include <cstdio>
#include <string>

int main() {
    using pokes::parse;
    assert(parse(nullptr).empty());
    assert(parse("").empty());

    // the cheats' form: an offset, value 1
    auto a = parse("17faa91");
    assert(a.size() == 1 && !a[0].deref && a[0].offset == 0x17faa91 && a[0].value == 1 && a[0].width == 1);

    // a pointer and an offset past it, an explicit byte value
    auto b = parse("*16e3078+1b9=0,1247cfd=0");
    assert(b.size() == 2);
    assert(b[0].deref && b[0].offset == 0x16e3078 && b[0].add == 0x1b9 && b[0].value == 0 && b[0].width == 1);
    assert(!b[1].deref && b[1].offset == 0x1247cfd && b[1].value == 0 && b[1].width == 1);
    auto c = parse("*16e2f80+a7");
    assert(c.size() == 1 && c[0].deref && c[0].add == 0xa7 && c[0].value == 1 && c[0].width == 1);

    // eight hex digits: a 32-bit word (here the bits of 0.5f)
    auto d = parse("17baf64,17b4ab4=3f000000,ff=1");
    assert(d.size() == 3);
    assert(d[0].offset == 0x17baf64 && d[0].value == 1 && d[0].width == 1);
    assert(d[1].offset == 0x17b4ab4 && d[1].value == 0x3f000000u && d[1].width == 4);
    assert(d[2].offset == 0xff && d[2].value == 1 && d[2].width == 1);
    auto e = parse("10=ff,20=3e4ccccd");
    assert(e[0].value == 0xff && e[0].width == 1 && e[1].value == 0x3e4ccccdu && e[1].width == 4);
    assert(!e[0].has_off && !e[1].has_off);

    // a live switch's value for off: the flags' 0, a float's 1.0
    auto f = parse("aa5ff8=1/0,*16e2f80+a7=1/0,17b4ab4=3fe00000/3f800000");
    assert(f.size() == 3 && f[0].value == 1 && f[0].has_off && f[0].off == 0 && f[0].width == 1);
    assert(f[1].deref && f[1].add == 0xa7 && f[1].has_off && f[1].off == 0);
    assert(f[2].width == 4 && f[2].value == 0x3fe00000u && f[2].has_off && f[2].off == 0x3f800000u);

    // PBKDF2-HMAC-SHA256 against RFC 7914's test vectors (password "password", salt "salt")
    uint8_t k[32];
    const uint8_t salt[] = {'s', 'a', 'l', 't'};
    cheat_lock::pbkdf2("password", salt, sizeof salt, 1, k);
    assert(cheat_lock::hex(k, 32) == "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b");
    cheat_lock::pbkdf2("password", salt, sizeof salt, 2, k);
    assert(cheat_lock::hex(k, 32) == "ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43");
    cheat_lock::pbkdf2("password", salt, sizeof salt, 4096, k);
    assert(cheat_lock::hex(k, 32) == "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a");

    // a key is valid only for its own verifier; malformed keys never are
    const std::string key = cheat_lock::hex(k, 32), verifier = cheat_lock::verifier_of(key);
    assert(verifier.size() == 64 && cheat_lock::key_valid(key, verifier.c_str()));
    std::string other = key;
    other[0] = other[0] == '0' ? '1' : '0';
    assert(!cheat_lock::key_valid(other, verifier.c_str()));
    assert(!cheat_lock::key_valid("", verifier.c_str()) && !cheat_lock::key_valid(key.substr(1), verifier.c_str()));
    assert(!cheat_lock::key_valid(std::string(64, 'g'), verifier.c_str()));
    assert(!cheat_lock::key_valid(key));   // not the cheat password's key
    assert(cheat_lock::key_of("not the password").size() == 64 && !cheat_lock::key_valid(cheat_lock::key_of("not the password")));

    // the live switches: cheats and game speeds need the cheat password's key only in a game with multiplayer
    const std::string file = "no_camera_shake=1\ncheat_invincible=1\ngame_speed_0.5=1\ncheat_key=" + key + "\nend\n";
    using pokes::switch_allowed;
    assert(switch_allowed("no_camera_shake", file, true) && switch_allowed("no_camera_shake", file, false));
    assert(switch_allowed("cheat_invincible", file, false) && switch_allowed("game_speed_0.5", file, false));
    assert(!switch_allowed("cheat_invincible", file, true) && !switch_allowed("game_speed_0.5", file, true));
    assert(!switch_allowed("cheat_debug", "cheat_debug=1\nend\n", true));

    std::puts("pokes-test: ok");
    return 0;
}
