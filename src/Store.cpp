#include "Store.hpp"

#include <charconv>
#include <chrono>
#include <format>
#include <fstream>
#include <random>
#include <vector>

// One record per line, fields separated by tabs:
//   session  <last used>  <session id>
//   toplevel <last used>  <session id>  <toplevel name>  <workspace>  <monitor>
// Names come from clients and may contain anything, so tabs, newlines and backslashes are escaped.

// Clients do not reliably tell which windows are gone for good. The protocol has remove_toplevel for it,
// but Firefox does not send it. So records that were not used for a long time expire, when loading.
static constexpr int64_t EXPIRE_AFTER_SECONDS = 90LL * 24 * 60 * 60;

static int64_t now() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

static std::string escape(const std::string& s) {
    std::string out;
    for (const char c : s) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\t': out += "\\t"; break;
            case '\n': out += "\\n"; break;
            default: out += c;
        }
    }
    return out;
}

// The reverse of escape(), for a whole line. An escaped tab does not split a field.
static std::vector<std::string> splitRecord(const std::string& line) {
    std::vector<std::string> fields(1);
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '\t')
            fields.emplace_back();
        else if (line[i] == '\\' && i + 1 < line.size()) {
            const char next = line[++i];
            fields.back() += next == 't' ? '\t' : next == 'n' ? '\n' : next;
        } else
            fields.back() += line[i];
    }
    return fields;
}

void CStore::load(const std::filesystem::path& file) {
    m_file = file;
    m_sessions.clear();

    const int64_t OLDEST = now() - EXPIRE_AFTER_SECONDS;
    // Skip what does not parse. A damaged file costs at most some places, never the compositor.
    std::ifstream in(file);
    std::string   line;
    while (std::getline(in, line)) {
        const auto FIELDS   = splitRecord(line);
        int64_t    lastUsed = 0;
        if (FIELDS.size() < 3 || FIELDS[2].empty() || std::from_chars(FIELDS[1].data(), FIELDS[1].data() + FIELDS[1].size(), lastUsed).ec != std::errc{} || lastUsed < OLDEST)
            continue;

        if (FIELDS[0] == "session" && FIELDS.size() == 3)
            m_sessions[FIELDS[2]].lastUsed = lastUsed;
        else if (FIELDS[0] == "toplevel" && FIELDS.size() == 6) {
            auto& session    = m_sessions[FIELDS[2]];
            session.lastUsed = std::max(session.lastUsed, lastUsed);
            session.toplevels[FIELDS[3]] = {.place = {.workspace = FIELDS[4], .monitor = FIELDS[5]}, .lastUsed = lastUsed};
        }
    }
}

bool CStore::save(const std::set<Key>& inUse) {
    for (const auto& [session, name] : inUse) {
        if (const auto S = m_sessions.find(session); S != m_sessions.end()) {
            S->second.lastUsed = now();
            if (const auto T = S->second.toplevels.find(name); T != S->second.toplevels.end())
                T->second.lastUsed = now();
        }
    }

    // Write next to the file and rename, so a crash never leaves half a file behind.
    std::error_code ec;
    std::filesystem::create_directories(m_file.parent_path(), ec);
    auto temporary = m_file;
    temporary += ".new";
    {
        std::ofstream out(temporary, std::ios::trunc);
        for (const auto& [id, session] : m_sessions) {
            out << std::format("session\t{}\t{}\n", session.lastUsed, escape(id));
            for (const auto& [name, entry] : session.toplevels)
                out << std::format("toplevel\t{}\t{}\t{}\t{}\t{}\n", entry.lastUsed, escape(id), escape(name), escape(entry.place.workspace), escape(entry.place.monitor));
        }
        out.close();
        if (!out)
            return false;
    }
    std::filesystem::rename(temporary, m_file, ec);
    return !ec;
}

bool CStore::hasSession(const std::string& session) const {
    return m_sessions.contains(session);
}

// The id has to be hard to guess: whoever knows it can take over the session.
std::string CStore::createSession() {
    std::random_device random;
    std::string        id;
    for (int i = 0; i < 4; ++i)
        id += std::format("{:08x}", random());
    m_sessions[id].lastUsed = now();
    return id;
}

void CStore::removeSession(const std::string& session) {
    m_sessions.erase(session);
}

bool CStore::has(const Key& key) const {
    const auto S = m_sessions.find(key.first);
    return S != m_sessions.end() && S->second.toplevels.contains(key.second);
}

// A window that was named but never opened is known, but has no place yet.
std::optional<SPlace> CStore::place(const Key& key) const {
    if (!has(key))
        return std::nullopt;
    const auto& PLACE = m_sessions.at(key.first).toplevels.at(key.second).place;
    return PLACE.workspace.empty() ? std::nullopt : std::optional{PLACE};
}

void CStore::add(const Key& key) {
    m_sessions[key.first].toplevels[key.second].lastUsed = now();
}

bool CStore::setPlace(const Key& key, const SPlace& place) {
    auto& current = m_sessions[key.first].toplevels[key.second].place;
    if (current == place)
        return false;
    current = place;
    return true;
}

void CStore::remove(const Key& key) {
    if (const auto S = m_sessions.find(key.first); S != m_sessions.end())
        S->second.toplevels.erase(key.second);
}

// Moves the record itself, so place and last use stay as they are.
void CStore::rename(const Key& key, const std::string& name) {
    auto node = m_sessions[key.first].toplevels.extract(key.second);
    if (!node)
        return;
    node.key() = name;
    m_sessions[key.first].toplevels.insert(std::move(node));
}
