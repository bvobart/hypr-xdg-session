#pragma once

#include "Store.hpp"
#include "xdg-session-management-v1.hpp"

#include <hyprland/src/desktop/DesktopTypes.hpp>
#include <hyprland/src/desktop/rule/windowRule/WindowRule.hpp>
#include <hyprland/src/helpers/memory/Memory.hpp>
#include <hyprland/src/helpers/signal/Signal.hpp>
#include <hyprland/src/protocols/WaylandProtocol.hpp>

#include <vector>

class CXDGToplevelResource;
class CSessionManagement;

class CSessionManagerGlobal : public IWaylandProtocol {
  public:
    CSessionManagerGlobal(CSessionManagement& owner);

    void bindManager(wl_client* client, void* data, uint32_t ver, uint32_t id) override;

  private:
    CSessionManagement& m_owner;
};

struct SSession {
    SP<CXdgSessionV1> resource;
    std::string       id;
    bool              inert = false; // replaced by another client
};

struct SToplevelSession {
    ~SToplevelSession();

    // The rule that places the window. It exists from the restore request until the window is open.
    void                         place(const SPlace& where);
    void                         stopPlacing();

    SP<CXdgToplevelSessionV1>    resource;
    WP<SSession>                 session; // expired or inert: this object is inert too
    WP<CXDGToplevelResource>     toplevel;
    std::string                  name;

    SP<Desktop::Rule::IRule>     rule;
    std::optional<std::string>   appTag; // the tag the app set itself, while ours is in its place
    CHyprSignalListener          initialCommit;
    bool                         restoredSent = false;
};

// Implements xdg-session-management-v1: remembers the workspace of every window that an app names,
// and puts the window back there when the app shows it again under the same name.
class CSessionManagement {
  public:
    void start();
    void stop();

  private:
    void           onBind(wl_client* client, uint32_t version, uint32_t id);
    void           onGetSession(CXdgSessionManagerV1* manager, uint32_t id, uint32_t reason, const char* sessionID);
    void           onAddToplevel(SP<SSession> session, uint32_t id, wl_resource* toplevel, const std::string& name, bool restore);
    void           onRemoveToplevel(SP<SSession> session, const std::string& name);
    void           onRename(SToplevelSession* toplevelSession, const std::string& name);

    void           track(const SToplevelSession& toplevelSession);
    void           record(PHLWINDOW window, PHLWORKSPACE workspace);
    void           onWindowOpen(PHLWINDOW window);
    void           saveSoon();
    void           save();

    static bool    live(const SToplevelSession& toplevelSession);

    CStore         m_store;
    bool           m_running     = false;
    bool           m_savePending = false;

    std::vector<UP<CSessionManagerGlobal>> m_globals; // withdrawn ones stay, a client may still be binding them
    std::vector<SP<CXdgSessionManagerV1>>  m_managers;
    std::vector<SP<SSession>>              m_sessions;
    std::vector<SP<SToplevelSession>>      m_toplevels;
    std::vector<CHyprSignalListener>       m_listeners;

    friend class CSessionManagerGlobal;
};
