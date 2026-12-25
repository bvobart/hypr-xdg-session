#pragma once

/*
    xdg-session-management-v1 for Hyprland: how it works
    ====================================================

    The protocol splits the work. The app gives its session and every window in it a name, and
    keeps those names. The compositor remembers what it likes about each name. Here that is one
    thing: the workspace, with its monitor.

        xdg_session_manager_v1    the global; hands out sessions
        xdg_session_v1            SSession          one app, identified by an id we make up
        xdg_toplevel_session_v1   SToplevelSession  one window, identified by a name the app makes up
        CStore                                      (session id, window name) -> place, kept in a file


    The life of a window
    --------------------

    First run of the app:

      1. get_session(NULL)            A new id is sent back with the created event; the app saves it.
      2. add_toplevel(window, name)   track() stores where the window is now. This can come long after
                                      the window was opened: Firefox names a new window the next time
                                      it saves its session, and by then it may have been moved.
      3. The window moves             record() updates the place.
      4. The app quits or crashes     Nothing happens. We cannot tell whether a window is gone for good
                                      or comes back in the next run, so places are never dropped when a
                                      window closes. They expire when they are not used (CStore).

    Next run:

      5. get_session(id)              Known, so the restored event is sent.
      6. restore_toplevel(window, name)
                                      Comes before the first commit of the window, and that is what makes
                                      it work: the place is known before anything is decided about the
                                      window. SToplevelSession::place() prepares a window rule.
      7. First commit of the window   The restored event of the window is sent. It has to arrive before
                                      the first configure; Hyprland sends that one later, from the event
                                      loop, so sending it from the commit signal is early enough.
      8. The window maps              Hyprland applies the rule and opens the window in its place. Nothing
                                      is moved afterwards, so nothing flickers and no workspace is switched.
      9. The window is open           The rule is removed again, and record() takes over.


    Things that are easy to get wrong
    ---------------------------------

    - Protocol errors disconnect the app, and with it all its windows. The checks in onAddToplevel()
      follow the specification exactly for that reason: also a name that is only stored, and not used by
      a window now, is taken for add_toplevel, while it is what restore_toplevel is meant for.
    - Objects become inert, for example when another client takes over the session, and the app may keep
      using them. Requests on inert objects must be accepted and ignored. live() is that check.
    - The app may destroy the session, the window and the toplevel session in any order. Everything that
      points from one to another is a weak pointer.
    - Workspaces have a display name that the user can change, and two can have the same one. Store the
      number, or the address of a named or special workspace.
    - Firefox only looks for the global when it starts, and forgets its names if there is none. So the
      global has to exist before the first app starts, which for a plugin is not a given.


    What can be simpler inside Hyprland
    -----------------------------------

    Some of this is only here because it is a plugin:

    - Placing the window. A plugin cannot tell CWindow::mapWindow() where a window belongs, so it goes
      through a window rule, and lends the window an xdg tag to make that rule match only this window.
      mapWindow() already takes a workspace from an initial workspace token (requestedWorkspaceTarget);
      a restored place could simply be another source for it. That also is the spot to decide whether a
      remembered place or a window rule of the user wins. Here the remembered place wins.
      It would close a small gap too: reloading the config clears all rules, so a reload exactly between
      steps 6 and 8 now makes the window open on the active workspace.
    - The first size. CWindow::commitWindow() predicts it for the active workspace, as it does not know
      better yet, so a restored window is resized once when it maps. With the place at hand, the
      prediction could use the right workspace.
    - stop(), and everything about m_running: the global of a compositor never goes away.

    And some is left out that fits the protocol just as well: floating position and size, fullscreen,
    the column and width in the scrolling layout, and the reason in get_session. That tells a normal
    launch from a restored session, so a compositor may choose to restore less for the first.
*/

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

// One xdg_session_v1. Exists as long as the client keeps the object; what is remembered lives on in CStore.
struct SSession {
    SP<CXdgSessionV1> resource;
    std::string       id;
    bool              inert = false; // replaced by another client
};

// One xdg_toplevel_session_v1: the link between a window and its name in a session.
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

    // Start remembering a window, which may have been open for a while.
    void           track(const SToplevelSession& toplevelSession);
    // Remember where a window is, if an app has named it.
    void           record(PHLWINDOW window, PHLWORKSPACE workspace);
    void           onWindowOpen(PHLWINDOW window);
    void           saveSoon();
    void           save();

    // Whether the window still exists and its session is still ours to use. If not, it is inert.
    static bool    live(const SToplevelSession& toplevelSession);

    CStore         m_store;
    bool           m_running     = false;
    bool           m_savePending = false;

    // Withdrawn globals stay, a client may still be binding them.
    std::vector<UP<CSessionManagerGlobal>> m_globals;
    std::vector<SP<CXdgSessionManagerV1>>  m_managers;
    std::vector<SP<SSession>>              m_sessions;
    std::vector<SP<SToplevelSession>>      m_toplevels;
    std::vector<CHyprSignalListener>       m_listeners;

    friend class CSessionManagerGlobal;
};
