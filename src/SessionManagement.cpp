#include "SessionManagement.hpp"

#include <hyprland/src/desktop/rule/Engine.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/protocols/XDGShell.hpp>
#include <hyprland/src/workspace/HLWorkspace.hpp>

#include <glib.h>

// Step numbers in this file refer to "The life of a window" at the top of SessionManagement.hpp.

static std::filesystem::path stateFile() {
    const char* STATE = getenv("XDG_STATE_HOME");
    const char* HOME  = getenv("HOME");
    const auto  BASE  = STATE && *STATE ? std::filesystem::path{STATE} : std::filesystem::path{HOME ? HOME : "/tmp"} / ".local/state";
    return BASE / "hypr-xdg-session" / "sessions.tsv";
}

// The address of a workspace, never its display name: that one can be changed or shared.
static std::string workspaceAddress(const PHLWORKSPACE& workspace) {
    if (workspace->type() == Workspace::eWorkspaceType::SPECIAL)
        return workspace->addressableName();
    const auto ID = workspace->id();
    if (const auto NUMBERED = std::get_if<Workspace::SWorkspaceNumberedID>(&ID))
        return std::to_string(NUMBERED->value);
    return "name:" + workspace->addressableName();
}

static bool validUTF8(const char* s) {
    return g_utf8_validate(s, -1, nullptr);
}

CSessionManagerGlobal::CSessionManagerGlobal(CSessionManagement& owner) :
    IWaylandProtocol(&xdg_session_manager_v1_interface, 1, "XDGSessionManagement"), m_owner(owner) {}

// Called by libwayland when a client binds the global.
void CSessionManagerGlobal::bindManager(wl_client* client, void* data, uint32_t ver, uint32_t id) {
    m_owner.onBind(client, ver, id);
}

SToplevelSession::~SToplevelSession() {
    stopPlacing();
}

// Hyprland places windows through its window rules, so let it: a rule for just this window handles
// monitors, special workspaces and missing workspaces, and with "silent" it does not switch the visible
// workspace. The rule is registered last, so it wins from the rules of the user.
//
// Of all properties a rule can match, only the xdg tag can be set from here and picks out one window
// before it is open. So lend the window a unique tag, and give back its own in stopPlacing().
void SToplevelSession::place(const SPlace& where) {
    static uint64_t counter = 0;
    const auto      TAG     = std::format("hypr-xdg-session-{}", ++counter);

    appTag                  = toplevel->m_toplevelTag;
    toplevel->m_toplevelTag = TAG;

    auto windowRule = makeShared<Desktop::Rule::CWindowRule>(TAG);
    windowRule->registerMatch(Desktop::Rule::RULE_PROP_XDG_TAG, TAG);
    // Only matters when the workspace does not exist anymore: it is then created on this monitor. An
    // existing workspace, or one that is bound to a monitor, keeps its own.
    if (!where.monitor.empty())
        (void)windowRule->addEffect(Desktop::Rule::WINDOW_RULE_EFFECT_MONITOR, where.monitor + " silent");
    (void)windowRule->addEffect(Desktop::Rule::WINDOW_RULE_EFFECT_WORKSPACE, where.workspace + " silent");

    rule = windowRule;
    Desktop::Rule::ruleEngine()->registerRule(SP<Desktop::Rule::IRule>{rule});
}

// Step 9, or earlier when the window is not going to open. Safe to call when there is no rule.
void SToplevelSession::stopPlacing() {
    if (!rule)
        return;
    Desktop::Rule::ruleEngine()->unregisterRule(rule);
    if (toplevel && toplevel->m_toplevelTag == rule->name())
        toplevel->m_toplevelTag = appTag;
    rule.reset();
}

// Offer the global, and follow the events that tell where windows are: one opened, or one moved to another
// workspace. Giving a workspace another number sends neither, so that is only noticed at the next move.
void CSessionManagement::start() {
    m_store.load(stateFile());
    m_running = true;
    m_globals.push_back(makeUnique<CSessionManagerGlobal>(*this));

    auto& events = Event::bus()->m_events.window;
    m_listeners.push_back(events.open.listen([this](PHLWINDOW window) { onWindowOpen(window); }));
    m_listeners.push_back(events.moveToWorkspace.listen([this](PHLWINDOW window, PHLWORKSPACE workspace) { record(window, workspace); }));

    // After a reload clients still have their windows, which may have moved in the meantime.
    for (const auto& t : m_toplevels) {
        if (live(*t))
            track(*t);
    }
}

// Clients keep their objects when the plugin is unloaded. If those were destroyed here, the next request
// on one of them would be a protocol error, and Firefox would lose all its windows. So only stop acting
// on them. Their callbacks have to stay valid too, so the library stays in memory (see the Makefile),
// and start() picks up the same objects if the plugin is loaded again.
void CSessionManagement::stop() {
    save();
    m_running = false;
    m_listeners.clear();
    for (const auto& t : m_toplevels)
        t->stopPlacing();
    m_globals.back()->removeGlobal();
}

// The pattern for all three kinds of objects below: keep the resource in a list, and drop it both when the
// client destroys it and when the client disconnects.
void CSessionManagement::onBind(wl_client* client, uint32_t version, uint32_t id) {
    const auto MANAGER = m_managers.emplace_back(makeShared<CXdgSessionManagerV1>(client, version, id));
    if (!MANAGER->resource()) {
        wl_client_post_no_memory(client);
        m_managers.pop_back();
        return;
    }

    const auto DROP = [this](CXdgSessionManagerV1* r) { std::erase_if(m_managers, [r](const auto& m) { return m.get() == r; }); };
    MANAGER->setDestroy(DROP);
    MANAGER->setOnDestroy(DROP);
    MANAGER->setGetSession([this](CXdgSessionManagerV1* r, uint32_t id, xdgSessionManagerV1Reason reason, const char* sessionID) { onGetSession(r, id, reason, sessionID); });
}

// Steps 1 and 5: a client asks for a new session, or for one from an earlier run.
void CSessionManagement::onGetSession(CXdgSessionManagerV1* manager, uint32_t id, uint32_t reason, const char* sessionID) {
    if (reason < XDG_SESSION_MANAGER_V1_REASON_LAUNCH || reason > XDG_SESSION_MANAGER_V1_REASON_SESSION_RESTORE) {
        manager->error(XDG_SESSION_MANAGER_V1_ERROR_INVALID_REASON, "invalid reason");
        return;
    }
    if (sessionID && !validUTF8(sessionID)) {
        manager->error(XDG_SESSION_MANAGER_V1_ERROR_INVALID_SESSION_ID, "session id is not valid UTF-8");
        return;
    }

    // An unknown id is not an error: the client gets a new session, as if it had not passed one.
    const bool KNOWN = sessionID && m_store.hasSession(sessionID);
    if (KNOWN) {
        // The last client to ask gets the session, for example when an app is started again while its
        // previous process has not disconnected yet.
        for (const auto& other : m_sessions) {
            if (other->inert || other->id != sessionID)
                continue;
            if (other->resource->client() == manager->client()) {
                manager->error(XDG_SESSION_MANAGER_V1_ERROR_IN_USE, "session is already in use");
                return;
            }
            other->inert = true;
            other->resource->sendReplaced();
        }
    }

    // Callbacks hold a weak pointer: the object owns them, so a strong one would keep it alive forever.
    const auto SESSION = m_sessions.emplace_back(makeShared<SSession>());
    SESSION->id        = KNOWN ? sessionID : m_store.createSession();
    SESSION->resource  = makeShared<CXdgSessionV1>(manager->client(), manager->version(), id);
    if (!SESSION->resource->resource()) {
        manager->noMemory();
        m_sessions.pop_back();
        return;
    }

    const WP<SSession> WEAK = SESSION;
    const auto         DROP = [this](CXdgSessionV1* r) { std::erase_if(m_sessions, [r](const auto& s) { return s->resource.get() == r; }); };
    SESSION->resource->setDestroy(DROP);
    SESSION->resource->setOnDestroy(DROP);
    SESSION->resource->setRemove([this, WEAK, DROP](CXdgSessionV1* r) {
        if (!WEAK->inert) {
            m_store.removeSession(WEAK->id);
            saveSoon();
        }
        DROP(r);
    });
    SESSION->resource->setAddToplevel(
        [this, WEAK](CXdgSessionV1* r, uint32_t id, wl_resource* toplevel, const char* name) { onAddToplevel(WEAK.lock(), id, toplevel, name, false); });
    SESSION->resource->setRestoreToplevel(
        [this, WEAK](CXdgSessionV1* r, uint32_t id, wl_resource* toplevel, const char* name) { onAddToplevel(WEAK.lock(), id, toplevel, name, true); });
    SESSION->resource->setRemoveToplevel([this, WEAK](CXdgSessionV1* r, const char* name) { onRemoveToplevel(WEAK.lock(), name); });

    if (KNOWN)
        SESSION->resource->sendRestored();
    else {
        SESSION->resource->sendCreated(SESSION->id.c_str());
        saveSoon();
    }
}

// Steps 2 and 6: a client names one of its windows. First the errors that the specification prescribes,
// then create the object, then either prepare the place of the window or start remembering it.
void CSessionManagement::onAddToplevel(SP<SSession> session, uint32_t id, wl_resource* toplevelResource, const std::string& name, bool restore) {
    const auto TOPLEVEL = CXDGToplevelResource::fromResource(toplevelResource);
    const auto KEY      = CStore::Key{session->id, name};

    // add_toplevel and restore_toplevel differ in two ways. Adding needs a name that is new to the session,
    // while restoring an unknown name is fine and does the same as adding it. And restoring has to happen
    // before the first commit, or the window would already have been placed.
    if (!session->inert) {
        if (!validUTF8(name.c_str())) {
            session->resource->error(XDG_SESSION_V1_ERROR_INVALID_NAME, "toplevel name is not valid UTF-8");
            return;
        }
        if (std::ranges::any_of(m_toplevels, [&](const auto& t) { return live(*t) && t->toplevel == TOPLEVEL; })) {
            session->resource->error(XDG_SESSION_V1_ERROR_ALREADY_ADDED, "toplevel was already added to a session");
            return;
        }
        const bool GRANTED = std::ranges::any_of(m_toplevels, [&](const auto& t) { return live(*t) && t->session == session && t->name == name; });
        if (GRANTED || (!restore && m_store.has(KEY))) {
            session->resource->error(XDG_SESSION_V1_ERROR_NAME_IN_USE, "toplevel name is already in use");
            return;
        }
        if (restore && TOPLEVEL && TOPLEVEL->m_owner && !TOPLEVEL->m_owner->m_initialCommit) {
            session->resource->error(XDG_SESSION_V1_ERROR_ALREADY_MAPPED, "toplevel was already mapped");
            return;
        }
    }

    const auto T = m_toplevels.emplace_back(makeShared<SToplevelSession>());
    T->session   = session;
    T->toplevel  = TOPLEVEL;
    T->name      = name;
    T->resource  = makeShared<CXdgToplevelSessionV1>(session->resource->client(), session->resource->version(), id);
    if (!T->resource->resource()) {
        session->resource->noMemory();
        m_toplevels.pop_back();
        return;
    }

    const auto DROP = [this](CXdgToplevelSessionV1* r) { std::erase_if(m_toplevels, [r](const auto& t) { return t->resource.get() == r; }); };
    T->resource->setDestroy(DROP);
    T->resource->setOnDestroy(DROP);
    T->resource->setRename([this, t = T.get()](CXdgToplevelSessionV1* r, const char* name) { onRename(t, name); });

    // The client has to get its object in any case, but an inert one does nothing.
    if (!live(*T) || !m_running)
        return;

    if (const auto PLACE = m_store.place(KEY); restore && PLACE) {
        T->place(*PLACE);
        saveSoon(); // marks it as used, also if it never moves again
        // Step 7. This signal fires on every commit, and the event must be sent once.
        T->initialCommit = TOPLEVEL->m_owner->m_events.commit.listen([t = T.get()] {
            if (std::exchange(t->restoredSent, true))
                return;
            t->resource->sendRestored();
        });
        return;
    }

    track(*T);
}

// The client says that a window will not come back, so forget it. The only way to lose a place besides
// expiring and removing the whole session. The window itself stays open, and its object becomes inert.
void CSessionManagement::onRemoveToplevel(SP<SSession> session, const std::string& name) {
    if (session->inert)
        return;
    for (const auto& t : m_toplevels) {
        if (t->session != session || t->name != name)
            continue;
        t->stopPlacing();
        t->session.reset();
    }
    m_store.remove({session->id, name});
    saveSoon();
}

// The place moves along to the new name. xdg_toplevel_session_v1 has no errors of its own, so these are
// sent on the session, where the protocol defines them.
void CSessionManagement::onRename(SToplevelSession* toplevelSession, const std::string& name) {
    if (!live(*toplevelSession))
        return;
    const auto SESSION = toplevelSession->session.lock();
    if (!validUTF8(name.c_str())) {
        SESSION->resource->error(XDG_SESSION_V1_ERROR_INVALID_NAME, "toplevel name is not valid UTF-8");
        return;
    }
    if (m_store.has({SESSION->id, name})) {
        SESSION->resource->error(XDG_SESSION_V1_ERROR_NAME_IN_USE, "toplevel name is already in use");
        return;
    }
    m_store.rename({SESSION->id, toplevelSession->name}, name);
    toplevelSession->name = name;
    saveSoon();
}

// Step 2. The window can be in any state: not open yet, in which case onWindowOpen() records its place,
// or open for a while, in which case no event is coming and it has to be recorded now.
void CSessionManagement::track(const SToplevelSession& toplevelSession) {
    m_store.add({toplevelSession.session->id, toplevelSession.name});
    saveSoon();
    if (const auto WINDOW = toplevelSession.toplevel->m_window.lock(); WINDOW && WINDOW->mapped())
        record(WINDOW, WINDOW->m_workspace);
}

bool CSessionManagement::live(const SToplevelSession& toplevelSession) {
    return toplevelSession.toplevel && toplevelSession.session && !toplevelSession.session->inert;
}

// Step 3. Called for every window of every app, so most calls find no match and do nothing. The monitor is
// stored too, for a workspace that no longer exists in the next run.
void CSessionManagement::record(PHLWINDOW window, PHLWORKSPACE workspace) {
    if (!workspace)
        return;
    for (const auto& t : m_toplevels) {
        if (!live(*t) || t->toplevel->m_window != window)
            continue;
        const auto MONITOR = workspace->m_monitor.lock();
        if (m_store.setPlace({t->session->id, t->name}, {.workspace = workspaceAddress(workspace), .monitor = MONITOR ? MONITOR->m_name : ""}))
            saveSoon();
    }
}

// The rule has done its work. Record the outcome as well: the window may have ended up elsewhere, for
// example because its workspace could not be created.
void CSessionManagement::onWindowOpen(PHLWINDOW window) {
    for (const auto& t : m_toplevels) {
        if (t->toplevel && t->toplevel->m_window == window)
            t->stopPlacing();
    }
    record(window, window->m_workspace);
}

// Write on every change instead of on exit, so a crash of the compositor loses nothing. Several windows
// often change at once, so wait for the end of this event loop iteration and write the file once.
void CSessionManagement::saveSoon() {
    if (!m_running || std::exchange(m_savePending, true))
        return;
    const auto DISPLAY = wl_global_get_display(m_globals.back()->getGlobal());
    wl_event_loop_add_idle(
        wl_display_get_event_loop(DISPLAY),
        [](void* data) {
            const auto SELF = static_cast<CSessionManagement*>(data);
            if (SELF->m_savePending)
                SELF->save();
        },
        this);
}

// Also marks all windows that are in use, so that a window that never moves does not expire.
void CSessionManagement::save() {
    m_savePending = false;
    if (!m_running)
        return;
    std::set<CStore::Key> inUse;
    for (const auto& t : m_toplevels) {
        if (live(*t))
            inUse.emplace(t->session->id, t->name);
    }
    if (!m_store.save(inUse))
        LOG(Log::ERR, "[hypr-xdg-session] could not write {}", stateFile().string());
}
