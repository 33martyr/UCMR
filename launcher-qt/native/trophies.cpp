// trophies.cpp - TROPHIES: the three games' trophies, what this player earned, the pictures and the reset (trophies.h).
#include "trophies.h"

#include "port.h"

#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <system_error>
#include <vector>

namespace trophies {
namespace {

namespace fs = std::filesystem;
using json::Value;

enum Grade { PLATINUM, GOLD, SILVER, BRONZE };
const char *const GRADES[] = {"platinum", "gold", "silver", "bronze"};

struct Trophy {
    int list, id;
    const char *name, *text;
    Grade grade;
};

// The public trophy lists (the same names as docs/recomp-achievements.json, RecompLauncher's list), in the PS4 lists'
// order; trophy 0 of each list is its platinum.
const Trophy TROPHIES[] = {
    {1, 0, "Platinum", "Earn every other Uncharted: Drake's Fortune trophy", PLATINUM},
    {2, 0, "Platinum", "Earn every other Uncharted 2: Among Thieves trophy", PLATINUM},
    {3, 0, "Platinum", "Earn every other Uncharted 3: Drake's Deception trophy", PLATINUM},
    {1, 1, "Charted! - Easy", "Finish the Game on Easy Without Changing the Difficulty", BRONZE},
    {1, 2, "Charted! - Normal", "Finish the Game on Normal Without Changing the Difficulty", BRONZE},
    {1, 3, "Charted! - Hard", "Finish the Game on Hard Without Changing the Difficulty", SILVER},
    {1, 4, "Charted! - Crushing", "Finish the Game on Crushing Without Changing the Difficulty", GOLD},
    {1, 5, "First Treasure", "Find 1 Treasure", BRONZE},
    {1, 6, "Novice Fortune Hunter", "Find 10 Treasures", BRONZE},
    {1, 7, "Intermediate Fortune Hunter", "Find 20 Treasures", BRONZE},
    {1, 8, "Proficient Fortune Hunter", "Find 30 Treasures", BRONZE},
    {1, 9, "Professional Fortune Hunter", "Find 40 Treasures", BRONZE},
    {1, 10, "Expert Fortune Hunter", "Find 50 Treasures", BRONZE},
    {1, 11, "Master Fortune Hunter", "Find 60 Treasures", BRONZE},
    {1, 12, "Relic Finder", "Find the Strange Relic", BRONZE},
    {1, 13, "Master Thief Collection", "Find all Treasures and the Strange Relic", GOLD},
    {1, 14, "20 Headshots", "Kill 20 Enemies with Headshots", BRONZE},
    {1, 15, "100 Headshots", "Kill 100 Enemies with Headshots", BRONZE},
    {1, 16, "250 Headshots", "Defeat 250 Enemies with Headshots", SILVER},
    {1, 17, "Headshot Expert", "Kill 5 Enemies in a Row with Headshots", SILVER},
    {1, 18, "Brutal Brawler", "Kill 5 Enemies with Brutal Combo", BRONZE},
    {1, 19, "Brutal Slugger", "Kill 20 Enemies with Brutal Combo", BRONZE},
    {1, 20, "Brutal Expert", "Kill 5 Enemies in a Row with Brutal Combo", SILVER},
    {1, 21, "Triple Dyno-Might!", "Kill 3 Enemies with 1 Explosion", BRONZE},
    {1, 22, "Dyno-Might Master", "Kill 3 Enemies with 1 Explosion 5 Times", SILVER},
    {1, 23, "Hangman", "Kill 20 Enemies with Gunfire While Hanging", BRONZE},
    {1, 24, "Grenade Hangman", "Kill 10 Enemies with Grenades While Hanging", BRONZE},
    {1, 25, "Run-and-Gunner", "Kill 20 Enemies by Shooting from the Hip (without aiming)", BRONZE},
    {1, 26, "Steel Fist", "Kill 5 Enemies with a Single Punch After Weakening Them with Gunfire", BRONZE},
    {1, 27, "Steel Fist Expert", "Kill 10 Enemies in a Row with a Single Punch After Weakening Them with Gunfire", BRONZE},
    {1, 28, "Master Ninja", "Kill 50 Enemies by Melee-Attacking from Behind", SILVER},
    {1, 29, "Survivor", "Kill 75 Enemies in a Row Without Dying", SILVER},
    {1, 30, "30 Kills: Mk-NDI", "Kill 30 Enemies with Mk-NDI Grenades", BRONZE},
    {1, 31, "20 Kills: Desert - 5", "Kill 20 Enemies with the Desert - 5", BRONZE},
    {1, 32, "20 Kills: Wes - 44", "Kill 20 Enemies with the Wes - 44", BRONZE},
    {1, 33, "30 Kills: Dragon Sniper", "Kill 30 Enemies with the Dragon Sniper", BRONZE},
    {1, 34, "50 Kills: 92FS-9mm", "Kill 50 Enemies with the 92FS - 9mm", BRONZE},
    {1, 35, "50 Kills: M4", "Kill 50 Enemies with the M4", BRONZE},
    {1, 36, "50 Kills: Micro-9mm", "Kill 50 Enemies with the Micro-9mm", BRONZE},
    {1, 37, "30 Kills: M79", "Kill 30 Enemies with the M79", BRONZE},
    {1, 38, "30 Kills: MP40", "Kill 30 Enemies with the MP40", BRONZE},
    {1, 39, "50 Kills: PM - 9mm", "Kill 50 Enemies with the PM - 9m", BRONZE},
    {1, 40, "50 Kills: Moss - 12", "Kill 50 Enemies with the Moss - 12", BRONZE},
    {1, 41, "50 Kills: AK-47", "Kill 50 Enemies with the AK-47", BRONZE},
    {1, 42, "Shoot Some B-Roll For Elena", "Explore Photo Mode", BRONZE},
    {1, 43, "These Walls Can't Stop Me", "Beat 'Chapter 5 - The Fortress' in less than 10 minutes", SILVER},
    {1, 44, "Up a Short Creek Without a Paddle", "Beat 'Chapter 12 - Heading Upriver' in less than 5 minutes", BRONZE},
    {1, 45, "A Speedy Reunion", "Beat 'Chapter 16 - The Treasure Vault' in less than 7 minutes", GOLD},
    {1, 46, "Charted! - Brutal", "Finish the Game on Brutal Without Changing the Difficulty", GOLD},
    {1, 47, "Supernatural Born Killers", "Defeat 5 Descendants With a Sniper Rifle", BRONZE},
    {1, 48, "Cosplay", "Kill an Enemy While Playing as an Alternate Character Costume Other Than Drake", BRONZE},
    {1, 49, "YOLO Fortunately", "Beat the Last Chapter Without Dying on Normal Difficulty or Harder", BRONZE},
    {1, 50, "The Fat and the Furious", "Complete a Continuous Speed Run as Doughnut Drake", BRONZE},
    {1, 51, "Follow the Leader", "Compare Statistics with Friends", BRONZE},
    {1, 52, "Need for Speed", "Achieve a Complete Speed Run Time of Less than 2 Hours and 30 minutes", BRONZE},
    {1, 53, "Cheater Cheater", "Activate a Tweak", BRONZE},
    {2, 1, "Charted! - Easy", "Finish the Game on Easy Without Changing the Difficulty", BRONZE},
    {2, 2, "Charted! - Normal", "Finish the Game on Normal Without Changing the Difficulty", BRONZE},
    {2, 3, "Charted! - Hard", "Finish the Game on Hard Without Changing the Difficulty", SILVER},
    {2, 4, "Charted! - Crushing", "Finish the Game on Crushing Without Changing the Difficulty", GOLD},
    {2, 5, "First Treasure", "Find 1 Treasure", BRONZE},
    {2, 6, "Novice Fortune Hunter", "Find 20 Treasures", BRONZE},
    {2, 7, "Intermediate Fortune Hunter", "Find 40 Treasures", BRONZE},
    {2, 8, "Proficient Fortune Hunter", "Find 60 Treasures", BRONZE},
    {2, 9, "Expert Fortune Hunter", "Find 80 treasures", BRONZE},
    {2, 10, "Master Fortune Hunter", "Find 100 Treasures", SILVER},
    {2, 11, "Relic Finder", "Find the Strange Relic", BRONZE},
    {2, 12, "Master Thief Collection", "Find all Treasures and the Strange Relic", GOLD},
    {2, 13, "20 Headshots", "Kill 20 Enemies with Headshots", BRONZE},
    {2, 14, "100 Headshots", "Kill 100 Enemies with Headshots", BRONZE},
    {2, 15, "250 Headshots", "Defeat 250 Enemies with Headshots", SILVER},
    {2, 16, "Headshot Expert", "Kill 5 Enemies in a Row with Headshots", SILVER},
    {2, 17, "Bare-knuckle Brawler", "Defeat 20 Enemies with Hand-to-Hand Combat", BRONZE},
    {2, 18, "Bare-knuckle Slugger", "Defeat 50 Enemies with Hand-to-Hand Combat", BRONZE},
    {2, 19, "Bare-knuckle Expert", "Defeat 10 Enemies in a row with Hand-to-Hand Combat", SILVER},
    {2, 20, "Dyno-Might Master", "Kill 5 Enemies with 1 Explosion", SILVER},
    {2, 21, "Hangman", "Kill 20 Enemies with Gunfire While Hanging", BRONZE},
    {2, 22, "Grenade Hangman", "Kill 10 Enemies with Grenades While Hanging", BRONZE},
    {2, 23, "Run-and-Gunner", "Kill 20 Enemies by Shooting from the Hip (without aiming)", BRONZE},
    {2, 24, "Steel Fist Master", "Kill 20 Enemies with a Single Punch After Weakening Them with Gunfire", SILVER},
    {2, 25, "Steel Fist Expert", "Kill 10 Enemies in a Row with a Single Punch After Weakening Them with Gunfire", BRONZE},
    {2, 26, "Master Ninja", "Kill 50 Enemies by Melee-Attacking from Behind", SILVER},
    {2, 27, "Survivor", "Kill 75 Enemies in a Row Without Dying", SILVER},
    {2, 28, "30 Kills: Mk-NDI", "Kill 30 Enemies with Mk-NDI Grenades", BRONZE},
    {2, 29, "30 Kills: Desert-5", "Kill 30 Enemies with the Desert-5", BRONZE},
    {2, 30, "30 Kills: Wes-44", "Kill 30 Enemies with the Wes-44", BRONZE},
    {2, 31, "50 Kills: Dragon Sniper", "Kill 50 Enemies with the Dragon Sniper", BRONZE},
    {2, 32, "50 Kills: 92FS-9mm", "Kill 50 Enemies with the 92FS-9mm", BRONZE},
    {2, 33, "50 Kills: M4", "Kill 50 Enemies with the M4", BRONZE},
    {2, 34, "50 Kills: Micro-9mm", "Kill 50 Enemies with the Micro-9mm", BRONZE},
    {2, 35, "30 Kills: Moss-12", "Kill 30 Enemies with the Moss-12", BRONZE},
    {2, 36, "30 Kills: RPG-7", "Kill 30 Enemies with the RPG-7", BRONZE},
    {2, 37, "50 Kills: SAS-12", "Kill 50 Enemies with the SAS-12", BRONZE},
    {2, 38, "20 Kills: Pistole", "Kill 20 Enemies with the Pistole", BRONZE},
    {2, 39, "50 Kills: M32-Hammer", "Kill 50 Enemies with the M32-Hammer", BRONZE},
    {2, 40, "50 Kills: FAL", "Kill 50 Enemies with the FAL", BRONZE},
    {2, 41, "New Paparazzi in Town", "Explore Photo Mode", BRONZE},
    {2, 42, "Staying Dry", "Beat 'Chapter 3 - Borneo' in less than 6 minutes 30 seconds", SILVER},
    {2, 43, "Quick Jaunt Through a Warzone", "Beat 'Chapter 5 - Urban Warfare' in less than 7 minutes 30 seconds", GOLD},
    {2, 44, "Bullet Train From Hell", "Beat 'Chapter 13 - Locomotion' in less than 7 minutes", BRONZE},
    {2, 45, "Charted! - Brutal", "Finish the Game on Brutal Without Changing the Difficulty", GOLD},
    {2, 46, "Supernatural Born Killers", "Defeat 5 Guardians With a Sniper Rifle", BRONZE},
    {2, 47, "Cosplay", "Kill an Enemy While Playing as an Alternate Character Costume Other Than Drake", BRONZE},
    {2, 48, "YOLO Among Thieves", "Beat the Last Chapter Without Dying on Normal Difficulty or Harder", BRONZE},
    {2, 49, "Too Fat Too Furious", "Complete a Continuous Speed Run as Doughnut Drake", BRONZE},
    {2, 50, "Take Me to Your Leader", "Compare Statistics with Friends", BRONZE},
    {2, 51, "Needer for Speeder", "Achieve a Complete Speed Run Time of Less than 3 Hours and 30 minutes", BRONZE},
    {2, 52, "Cheat Hard to Cheat Harder", "Activate a Tweak", BRONZE},
    {3, 1, "Charted! - Easy", "Finish the Game on Easy Without Changing the Difficulty", BRONZE},
    {3, 2, "Charted! - Normal", "Finish the Game on Normal Without Changing the Difficulty", BRONZE},
    {3, 3, "Charted! - Hard", "Finish the Game on Hard Without Changing the Difficulty", SILVER},
    {3, 4, "Charted! - Crushing", "Finish the Game on Crushing Without Changing the Difficulty", GOLD},
    {3, 5, "First Treasure", "Find 1 Treasure", BRONZE},
    {3, 6, "Apprentice Fortune Hunter", "Find 20 Treasures", BRONZE},
    {3, 7, "Skilled Fortune Hunter", "Find 40 Treasures", BRONZE},
    {3, 8, "Adept Fortune Hunter", "Find 60 Treasures", BRONZE},
    {3, 9, "Expert Fortune Hunter", "Find 80 Treasures", BRONZE},
    {3, 10, "Master Fortune Hunter", "Find 100 Treasures", SILVER},
    {3, 11, "Relic Finder", "Find the Strange Relic", BRONZE},
    {3, 12, "Master Thief Collection", "Find all Treasures and the Strange Relic", GOLD},
    {3, 13, "20 Headshots", "Kill 20 Enemies with Headshots", BRONZE},
    {3, 14, "100 Headshots", "Kill 100 Enemies with Headshots", BRONZE},
    {3, 15, "Headshot Expert", "Kill 5 Enemies in a Row with Headshots", BRONZE},
    {3, 16, "Bare-knuckle Brawler", "Defeat 20 Enemies with Hand-to-Hand Combat", BRONZE},
    {3, 17, "Bare-knuckle Slugger", "Defeat 50 Enemies with Hand-to-Hand Combat", BRONZE},
    {3, 18, "Dyno-Might Master", "Kill 4 Enemies with 1 Explosion", SILVER},
    {3, 19, "Hangman", "Kill 20 Enemies with Gunfire While Hanging", BRONZE},
    {3, 20, "Grenade Hangman", "Kill 10 Enemies with Grenades While Hanging", BRONZE},
    {3, 21, "Run-and-Gunner", "Kill 20 Enemies by Shooting from the Hip (without aiming)", BRONZE},
    {3, 22, "Combat Leapfrog", "Kill 10 Enemies in a Row, Alternating Hand-to-Hand Combat and Gunfire", BRONZE},
    {3, 23, "Master Ninja", "Kill 50 Enemies by Melee-Attacking from Behind", BRONZE},
    {3, 24, "Survivor", "Kill 75 Enemies in a Row Without Dying", SILVER},
    {3, 25, "Side Arm Master", "Defeat 30 Enemies in a Row with Your Side Arm", BRONZE},
    {3, 26, "Reload Master", "Defeat 50 Enemies in a Row Without Auto-Reloading", BRONZE},
    {3, 27, "Blindfire Marksman", "Defeat 20 Enemies by Blind-Firing While in Cover (without aiming)", BRONZE},
    {3, 28, "Throwback", "Defeat 10 Enemies with Thrown-Back Grenades", BRONZE},
    {3, 29, "Throwback Master", "Throw Back a Grenade and Defeat 2 Enemies at Once", BRONZE},
    {3, 30, "He's Gonna Need a Sturgeon", "Hit 3 Enemies with Fish in the Market", BRONZE},
    {3, 31, "Riot Rocker", "Kill 5 Riot Shield Enemies by Running Over Their Shield", BRONZE},
    {3, 32, "Land Shark", "Defeat 20 Enemies While Swimming", BRONZE},
    {3, 33, "Brute Beater", "Successfully Counter all of a Brute's Damage-Giving Attacks", BRONZE},
    {3, 34, "Marco Solo", "Play in the Swimming Pool on the Cruise Ship", BRONZE},
    {3, 35, "30 Kills: Mk-NDI", "Kill 30 Enemies with the Mk-NDI", BRONZE},
    {3, 36, "30 Kills: Dragon Sniper", "Kill 30 Enemies with the Dragon Sniper", BRONZE},
    {3, 37, "30 Kills: M9", "Kill 30 Enemies with the M9", BRONZE},
    {3, 38, "30 Kills: RPG-7", "Kill 30 Enemies with the RPG-7", BRONZE},
    {3, 39, "30 Kills: SAS-12", "Kill 30 Enemies with the SAS-12", BRONZE},
    {3, 40, "30 Kills: Arm Micro", "Kill 30 Enemies with the Arm Micro", BRONZE},
    {3, 41, "30 Kills: G-MAL", "Kill 30 Enemies with the G-MAL", BRONZE},
    {3, 42, "30 Kills: KAL-7", "Kill 30 Enemies with the KAL-7", BRONZE},
    {3, 43, "30 Kills: Mag 5", "Kill 30 Enemies with the Mag 5", BRONZE},
    {3, 44, "30 Kills: PAK-80", "Kill 30 Enemies with the PAK-80", BRONZE},
    {3, 45, "30 Kills: T-Bolt Sniper", "Kill 30 Enemies with the T-Bolt Sniper", BRONZE},
    {3, 46, "30 Kills: Tau Sniper", "Kill 30 Enemies with the Tau Sniper", BRONZE},
    {3, 47, "Photobomb", "Explore Photo Mode", BRONZE},
    {3, 48, "Outrun the Flames", "Beat 'Chapter 7 - Stay in the Light' in less than 9 minutes 30 seconds", GOLD},
    {3, 49, "Catch that Plane!", "Beat 'Chapter 16 - One Shot at This' in less than 12 minutes", SILVER},
    {3, 50, "My Horse is Faster", "Beat 'Chapter 20 - Caravan' in less than 15 minutes", BRONZE},
    {3, 51, "Charted! - Brutal", "Finish the Game on Brutal Without Changing the Difficulty", GOLD},
    {3, 52, "Supernatural Born Killers", "Defeat 5 Djinn With a Sniper Rifle", BRONZE},
    {3, 53, "Cosplay", "Kill an Enemy While Playing as an Alternate Character Costume Other Than Drake", BRONZE},
    {3, 54, "YOLO Deceptively", "Beat the Last Chapter Without Dying on Normal Difficulty or Harder", BRONZE},
    {3, 55, "The Fat and the Furious Yemen Drifter", "Complete a Continuous Speed Run as Doughnut Drake", BRONZE},
    {3, 56, "Leader of the Pack", "Compare Statistics with Friends", BRONZE},
    {3, 57, "Neediest for Speediest", "Achieve a Complete Speed Run Time of Less than 4 Hours and 15 Minutes", BRONZE},
    {3, 58, "Cheaters Gonna Cheat", "Activate a Tweak", BRONZE},
};

const char *const GAMES[] = {"", "Uncharted: Drake's Fortune", "Uncharted 2: Among Thieves", "Uncharted 3: Drake's Deception"};

std::string utf8(const fs::path &p) {
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

std::string list_file(int list) {
    char name[32];
    std::snprintf(name, sizeof(name), "trophy%02d", list);
    return name;
}

// the earned trophies of a list: id -> the time it was earned (seconds since 1970)
std::map<int, long long> earned(const fs::path &user, int list) {
    std::map<int, long long> got;
    std::ifstream in(user / "trophy" / (list_file(list) + ".txt"));
    int id = 0;
    long long when = 0;
    while (in >> id >> when)
        if (id >= 0 && id < 128 && !got.count(id)) got[id] = when;
    // the platinum (trophy 0) is the console's: it comes with the last of the list's other trophies
    if (!got.count(0)) {
        bool all = true;
        long long last = 0;
        for (const Trophy &t : TROPHIES)
            if (t.list == list && t.id) {
                const auto it = got.find(t.id);
                all = all && it != got.end();
                if (it != got.end() && it->second > last) last = it->second;
            }
        if (all) got[0] = last;
    }
    return got;
}

// the day a trophy was earned, in this PC's time zone ("18 Dec 2026")
std::string day(long long when) {
    const std::time_t t = (std::time_t)when;
    std::tm local{};
#ifdef _WIN32
    if (localtime_s(&local, &t) != 0) return "";
#else
    if (!localtime_r(&t, &local)) return "";
#endif
    char text[32];
    return std::strftime(text, sizeof(text), "%d %b %Y", &local) ? text : "";
}

uint32_t be32(const unsigned char *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint64_t be64(const unsigned char *p) { return uint64_t(be32(p)) << 32 | be32(p + 4); }

// Copies a trophy pack's pictures (its TROPnnn.PNG files) into folder, once: a pack (TRP) starts with a big-endian
// header (0xDCA24D00, version, size, the number of files at 16 and each entry's size at 20), and from 0x60 one entry
// per file: its name (32 bytes), its offset and its size. Each picture is written to a temporary name first.
void copy_pictures(const fs::path &pack, const fs::path &folder) {
    std::ifstream in(pack, std::ios::binary);
    unsigned char header[0x60];
    if (!in.read(reinterpret_cast<char *>(header), sizeof(header)) || be32(header) != 0xDCA24D00u) return;
    const uint32_t count = be32(header + 16), entry_size = be32(header + 20);
    if (count == 0 || count > 4096 || entry_size < 48 || entry_size > 256) return;
    struct File { std::string name; uint64_t offset, size; };
    std::vector<File> files;
    std::vector<unsigned char> entry(entry_size);
    for (uint32_t i = 0; i < count; ++i) {
        if (!in.read(reinterpret_cast<char *>(entry.data()), entry_size)) return;
        std::string name(reinterpret_cast<const char *>(entry.data()), 32);
        name.resize(name.find('\0') == std::string::npos ? name.size() : name.find('\0'));
        int id = 0;
        char tail[8] = {};
        if (name.size() == 11 && std::sscanf(name.c_str(), "TROP%3d.%3s", &id, tail) == 2 && std::string(tail) == "PNG")
            files.push_back({name, be64(entry.data() + 32), be64(entry.data() + 40)});
    }
    std::error_code ec;
    fs::create_directories(folder, ec);
    for (const File &f : files) {
        const fs::path dest = folder / f.name;
        if (fs::exists(dest, ec) || f.size == 0 || f.size > (16u << 20)) continue;
        std::vector<char> bytes(f.size);
        in.clear();
        if (!in.seekg((std::streamoff)f.offset) || !in.read(bytes.data(), (std::streamsize)bytes.size())) continue;
        const fs::path part = folder / (f.name + ".part");
        {
            std::ofstream out(part, std::ios::binary | std::ios::trunc);
            if (!out.write(bytes.data(), (std::streamsize)bytes.size())) continue;
        }
        fs::rename(part, dest, ec);
        if (ec) fs::remove(part, ec);
    }
}

}  // namespace

Value lists(const std::string &user_dir, const std::string &game_dir, const std::string &pictures_dir) {
    const fs::path user = port::path_utf8(user_dir), pictures = port::path_utf8(pictures_dir);
    Value out;
    out.kind = Value::Array;
    for (int list = 1; list <= 3; ++list) {
        const std::map<int, long long> got = earned(user, list);
        const fs::path folder = pictures / list_file(list);
        std::error_code ec;
        if (!game_dir.empty() && !fs::exists(folder / "TROP000.PNG", ec))
            copy_pictures(port::path_utf8(game_dir) / "sce_sys" / "trophy" / (list_file(list) + ".trp"), folder);
        Value trophies;
        trophies.kind = Value::Array;
        for (const Trophy &t : TROPHIES) {
            if (t.list != list) continue;
            char picture[16];
            std::snprintf(picture, sizeof(picture), "TROP%03d.PNG", t.id);
            const auto it = got.find(t.id);
            Value v = Value::object();
            v.set("id", Value::integer(t.id));
            v.set("name", Value::text(t.name));
            v.set("text", Value::text(t.text));
            v.set("grade", Value::text(GRADES[t.grade]));
            v.set("earned", Value::boolean(it != got.end()));
            v.set("date", Value::text(it != got.end() ? day(it->second) : ""));
            v.set("picture", Value::text(fs::exists(folder / picture, ec) ? utf8(folder / picture) : ""));
            trophies.items.push_back(std::move(v));
        }
        Value game = Value::object();
        game.set("list", Value::integer(list));
        game.set("game", Value::text(GAMES[list]));
        game.set("trophies", std::move(trophies));
        out.items.push_back(std::move(game));
    }
    return out;
}

bool reset(const std::string &user_dir, int list, std::string &error) {
    const fs::path user = port::path_utf8(user_dir), kept = user / "trophy-reset";
    const long long now = (long long)std::time(nullptr);
    for (int l = 1; l <= 3; ++l) {
        if (list && l != list) continue;
        const fs::path file = user / "trophy" / (list_file(l) + ".txt");
        std::error_code ec;
        if (!fs::exists(file, ec)) continue;
        fs::create_directories(kept, ec);
        fs::rename(file, kept / (list_file(l) + "-" + std::to_string(now) + ".txt"), ec);
        if (ec) {
            error = utf8(file) + ": " + ec.message();
            return false;
        }
    }
    return true;
}

}  // namespace trophies
