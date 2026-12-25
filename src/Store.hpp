#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>

// Where a window was. Both are Hyprland rule values: "3", "name:mail", "special:music"; "DP-1".
struct SPlace {
    std::string workspace;
    std::string monitor;

    bool        operator==(const SPlace&) const = default;
};

// Remembers the place of every named toplevel of every session, in one text file. Knows nothing about
// Wayland or Hyprland, and does not write by itself: CSessionManagement decides when to save.
class CStore {
  public:
    using Key = std::pair<std::string, std::string>; // session id, toplevel name

    void                  load(const std::filesystem::path& file);
    bool                  save(const std::set<Key>& inUse); // toplevels in use now do not expire

    bool                  hasSession(const std::string& session) const;
    std::string           createSession();
    void                  removeSession(const std::string& session);

    bool                  has(const Key& key) const;
    std::optional<SPlace> place(const Key& key) const;
    void                  add(const Key& key);
    bool                  setPlace(const Key& key, const SPlace& place); // true if it changed
    void                  remove(const Key& key);
    void                  rename(const Key& key, const std::string& name);

  private:
    struct SEntry {
        SPlace  place;
        int64_t lastUsed = 0; // unix time
    };

    struct SSession {
        std::map<std::string, SEntry> toplevels;
        int64_t                       lastUsed = 0;
    };

    std::filesystem::path           m_file;
    std::map<std::string, SSession> m_sessions;
};
