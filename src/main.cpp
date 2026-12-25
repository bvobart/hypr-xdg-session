#include "SessionManagement.hpp"

#include <hyprland/src/plugins/PluginAPI.hpp>

// Never destroyed: clients can hold on to its objects after the plugin is unloaded.
static CSessionManagement& sessionManagement() {
    static auto* instance = new CSessionManagement;
    return *instance;
}

APICALL EXPORT std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    if (std::string{__hyprland_api_get_hash()} != __hyprland_api_get_client_hash())
        throw std::runtime_error("[hypr-xdg-session] built for another version of Hyprland, run hyprpm update");

    sessionManagement().start();
    return {"hypr-xdg-session", "Puts windows back on their workspaces (xdg-session-management-v1)", "Bart van Oort", "0.1.0"};
}

APICALL EXPORT void PLUGIN_EXIT() {
    sessionManagement().stop();
}
