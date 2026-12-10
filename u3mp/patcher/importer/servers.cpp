// importer/servers.cpp: the server sets of a multiplayer data folder (servers.hpp says the layout).
#include "servers.hpp"

#include <algorithm>
#include <chrono>
#include <map>
#include <set>

namespace u3imp::servers {

namespace {

bool is_file(const fs::path &p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

fs::path set_dir(const fs::path &data, const std::string &id) { return folder(data, id) / "out"; }

// a file written beside its place and renamed over it (a reader sees the old file or the new one, never half of one)
void replace_file(const fs::path &dst, const Bytes &b) {
    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    const fs::path tmp = P(S(dst) + ".srv-tmp");
    write_bytes(tmp, b);
    fs::rename(tmp, dst);
}

Value entry_value(const Entry &e) {
    Value v = obj({{"path", str(e.rel)}, {"present", Value::boolean(e.present)}});
    if (e.present) {
        v.set("size", num((long long)e.size));
        v.set("sha256", str(e.sha256));
    }
    return v;
}

void save(const fs::path &dir, const Set &s) {
    Value files = Value::object();
    files.kind = Value::Array;
    for (const Entry &e : s.files) files.items.push_back(entry_value(e));
    const Value v = obj({{"id", str(s.id)}, {"recipe", str(s.recipe)}, {"data", str(s.data)}, {"files", files}, {"records", s.records}});
    write_text(dir / "set.json.tmp", dump_indent1(v));
    fs::rename(dir / "set.json.tmp", dir / "set.json");
}

// a copy of root/rel into the set folder: its entry
Entry copy_in(const fs::path &dir, const fs::path &root, const std::string &rel) {
    Entry e;
    e.rel = rel;
    const fs::path src = root / P(rel);
    if (!is_file(src)) return e;
    const Bytes b = read_bytes(src);
    e.present = true;
    e.size = b.size();
    e.sha256 = sha256_hex(b);
    replace_file(dir / "files" / P(rel), b);
    return e;
}

}  // namespace

std::string id_of(const std::string &dns) {
    const std::string d = strip(dns);
    return d.empty() ? "local" : "s" + sha256_hex(d).substr(0, 10);
}

fs::path folder(const fs::path &data, const std::string &id) { return data / "servers" / P(id); }

bool Set::has(const std::string &rel) const {
    return std::any_of(files.begin(), files.end(), [&](const Entry &e) { return e.rel == rel; });
}

std::optional<Set> load(const fs::path &data, const std::string &id) {
    const auto v = try_json(set_dir(data, id) / "set.json");
    if (!v || !v->is_object()) return std::nullopt;
    auto text = [&](const Value &x, const char *k) {
        const Value *f = x.get(k);
        return f && f->kind == Value::String ? f->s : std::string();
    };
    Set s;
    s.id = text(*v, "id");
    s.recipe = text(*v, "recipe");
    s.data = text(*v, "data");
    if (const Value *r = v->get("records")) s.records = *r;
    if (const Value *f = v->get("files"))
        for (const Value &x : f->items) {
            Entry e;
            e.rel = text(x, "path");
            e.present = x.get("present") && x.get("present")->truthy();
            e.sha256 = text(x, "sha256");
            if (const Value *z = x.get("size")) e.size = uint64_t(z->i);
            s.files.push_back(e);
        }
    return s;
}

Set capture(const fs::path &data, const std::string &id, const fs::path &root, const std::vector<std::string> &rels, const std::string &recipe,
            const std::string &data_digest, const Value &records) {
    const fs::path dir = set_dir(data, id), fresh = P(S(dir) + ".new"), old = P(S(dir) + ".old");
    if (fs::exists(fresh)) rmtree(fresh);
    fs::create_directories(fresh);
    Set s;
    s.id = id;
    s.recipe = recipe;
    s.data = data_digest;
    s.records = records;
    // every file another server's set holds too (absent here when the import has no such file): all sets name the same
    // files, so putting any of them in place replaces every file the others changed
    std::vector<std::string> all = rels;
    std::error_code ec;
    for (const auto &e : fs::directory_iterator(data / "servers", ec)) {
        std::error_code e2;
        if (!e.is_directory(e2) || S(e.path().filename()) == id) continue;
        if (const auto other = load(data, S(e.path().filename())))
            for (const Entry &f : other->files) all.push_back(f.rel);
    }
    std::sort(all.begin(), all.end());
    all.erase(std::unique(all.begin(), all.end()), all.end());
    for (const std::string &rel : all) s.files.push_back(copy_in(fresh, root, rel));
    save(fresh, s);
    if (fs::exists(old)) rmtree(old);
    if (fs::exists(dir)) fs::rename(dir, old);
    fs::rename(fresh, dir);
    if (fs::exists(old)) rmtree_retry(old);
    return s;
}

bool extend(const fs::path &data, const std::string &id, const fs::path &root, const std::vector<std::string> &rels,
            const std::vector<std::string> &absent) {
    std::optional<Set> s = load(data, id);
    if (!s) return false;
    const fs::path dir = set_dir(data, id);
    for (const std::string &rel : rels)
        if (!s->has(rel)) s->files.push_back(copy_in(dir, root, rel));
    for (const std::string &rel : absent)
        if (!s->has(rel)) {
            Entry e;
            e.rel = rel;
            s->files.push_back(e);
        }
    save(dir, *s);
    return true;
}

void drop(const fs::path &data, const std::string &id) {
    const fs::path dir = set_dir(data, id);
    std::error_code ec;
    fs::remove(dir / "set.json", ec);   // first: the set is gone even when its files cannot all be deleted now
    if (fs::exists(dir)) rmtree_retry(dir);
}

void put_files(const fs::path &data, const Set &s, const fs::path &root) {
    const fs::path dir = set_dir(data, s.id);
    for (const Entry &e : s.files) {
        const fs::path dst = root / P(e.rel);
        if (!e.present) {
            std::error_code ec;
            fs::remove(dst, ec);
            continue;
        }
        const Bytes b = read_bytes(dir / "files" / P(e.rel));
        if (b.size() != e.size || sha256_hex(b) != e.sha256) throw u3::Stop("the server set " + s.id + " is damaged: " + e.rel);
        // unchanged files stay as they are (their times too: the recipe's hash cache keeps them)
        if (is_file(dst) && sha256_cached(dst) == e.sha256) continue;
        replace_file(dst, b);
        sha256_remember(dst, e.sha256);
    }
}

Active active(const fs::path &data) {
    Active a;
    if (const auto v = try_json(data / "servers" / "active.json"); v && v->is_object()) {
        if (const Value *x = v->get("id"); x && x->kind == Value::String) a.id = x->s;
        if (const Value *x = v->get("state"); x && x->kind == Value::String) a.state = x->s;
    }
    return a;
}

std::string import_id(const fs::path &data) {
    const std::string id = active(data).id;
    return id.empty() ? id_of("") : id;
}

void set_active(const fs::path &data, const std::string &id, const std::string &state) {
    const fs::path dir = data / "servers";
    fs::create_directories(dir);
    write_text(dir / "active.json.tmp", dumps(obj({{"id", str(id)}, {"state", str(state)}})) + "\n");
    fs::rename(dir / "active.json.tmp", dir / "active.json");
}

void activate(const fs::path &data, const fs::path &root, const Set &s, const std::function<void(const Value &)> &put_records) {
    const auto t0 = std::chrono::steady_clock::now();
    auto secs = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    set_active(data, s.id, "switching");
    put_files(data, s, root);
    log(fmt("timing: server set files %.1f s", secs()));
    put_records(s.records);
    log(fmt("timing: server set records %.1f s", secs()));
    set_active(data, s.id, "active");
    log("server set " + s.id + " is in place (" + std::to_string(s.files.size()) + " files)");
}

Build build_begin(const fs::path &data, const fs::path &root, const fs::path &scan, const std::string &id, const std::vector<std::string> &part) {
    Build b;
    const Active act = active(data);
    if (act.state == "active" && act.id != id && load(data, act.id)) {
        extend(data, act.id, root, part);
        b.prev = act.id;
    }
    std::error_code ec;
    for (auto e = fs::recursive_directory_iterator(scan, ec); !ec && e != fs::recursive_directory_iterator(); e.increment(ec)) {
        std::error_code e2;
        if (!e->is_regular_file(e2)) continue;
        std::string r = S(e->path().lexically_relative(root));
        std::replace(r.begin(), r.end(), '\\', '/');
        b.before.insert(r);
    }
    set_active(data, id, "switching");
    return b;
}

Set build_end(const fs::path &data, const fs::path &root, const std::string &id, const Build &b, std::vector<std::string> files,
              const std::string &recipe, const std::string &data_digest, const Value &records) {
    const std::optional<Set> prev = b.prev.empty() ? std::nullopt : load(data, b.prev);
    if (prev)
        for (const Entry &e : prev->files) files.push_back(e.rel);
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    const Set made = capture(data, id, root, files, recipe, data_digest, records);
    set_active(data, id, "active");
    log(fmt("server set %s kept: %zu files", id.c_str(), made.files.size()));
    if (prev) {
        std::vector<std::string> absent;
        bool lost = false;
        for (const Entry &e : made.files)
            if (!prev->has(e.rel)) {
                if (b.before.count(e.rel)) lost = true;
                else absent.push_back(e.rel);
            }
        if (lost) {
            log("server set " + prev->id + " is dropped: a file it needs changed before it was kept (it is made again when used)");
            drop(data, prev->id);
        } else if (!absent.empty())
            extend(data, prev->id, root, {}, absent);
    }
    return made;
}

std::vector<std::string> changed(const std::optional<Set> &before, const Set &now) {
    std::map<std::string, std::string> was;
    if (before)
        for (const Entry &e : before->files) was[e.rel] = e.present ? e.sha256 : "-";
    std::vector<std::string> r;
    for (const Entry &e : now.files) {
        const auto it = was.find(e.rel);
        if (it == was.end() || it->second != (e.present ? e.sha256 : "-")) r.push_back(e.rel);
        if (it != was.end()) was.erase(it);
    }
    for (const auto &[rel, sha] : was) r.push_back(rel);   // only in the old set: gone now
    return r;
}

}  // namespace u3imp::servers
