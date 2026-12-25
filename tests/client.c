// A minimal Wayland client that runs one protocol scenario per process.
// Exits 0 if the compositor answered as the protocol prescribes, otherwise prints why and exits 1.

#define _GNU_SOURCE
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

#include "xdg-session-management-v1-client.h"
#include "xdg-shell-client.h"

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            printf("line %d: expected %s\n", __LINE__, #cond);                                                         \
            exit(1);                                                                                                   \
        }                                                                                                              \
    } while (0)

struct connection {
    struct wl_display*             display;
    struct wl_compositor*          compositor;
    struct wl_shm*                 shm;
    struct xdg_wm_base*            wm_base;
    struct xdg_session_manager_v1* manager;
};

struct session {
    struct xdg_session_v1* object;
    char                   id[256];
    bool                   created, restored, replaced;
};

struct window {
    struct wl_surface*              surface;
    struct xdg_surface*             xdg_surface;
    struct xdg_toplevel*            toplevel;
    struct xdg_toplevel_session_v1* session;
    bool                            configured, restored, restored_first;
};

static void on_ping(void* data, struct xdg_wm_base* wm_base, uint32_t serial) {
    xdg_wm_base_pong(wm_base, serial);
}
static const struct xdg_wm_base_listener wm_base_listener = {.ping = on_ping};

static void on_global(void* data, struct wl_registry* registry, uint32_t name, const char* interface, uint32_t version) {
    struct connection* c = data;
    if (!strcmp(interface, wl_compositor_interface.name))
        c->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 4);
    else if (!strcmp(interface, wl_shm_interface.name))
        c->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
    else if (!strcmp(interface, xdg_wm_base_interface.name)) {
        c->wm_base = wl_registry_bind(registry, name, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(c->wm_base, &wm_base_listener, NULL);
    } else if (!strcmp(interface, xdg_session_manager_v1_interface.name))
        c->manager = wl_registry_bind(registry, name, &xdg_session_manager_v1_interface, 1);
}
static void on_global_remove(void* data, struct wl_registry* registry, uint32_t name) {}
static const struct wl_registry_listener registry_listener = {.global = on_global, .global_remove = on_global_remove};

static struct connection connect_client(void) {
    struct connection c = {.display = wl_display_connect(NULL)};
    CHECK(c.display);
    wl_registry_add_listener(wl_display_get_registry(c.display), &registry_listener, &c);
    CHECK(wl_display_roundtrip(c.display) >= 0);
    CHECK(c.compositor && c.shm && c.wm_base && c.manager);
    return c;
}

static void on_created(void* data, struct xdg_session_v1* object, const char* id) {
    struct session* s = data;
    s->created        = true;
    snprintf(s->id, sizeof(s->id), "%s", id);
}
static void on_session_restored(void* data, struct xdg_session_v1* object) {
    ((struct session*)data)->restored = true;
}
static void on_replaced(void* data, struct xdg_session_v1* object) {
    ((struct session*)data)->replaced = true;
}
static const struct xdg_session_v1_listener session_listener = {.created = on_created, .restored = on_session_restored, .replaced = on_replaced};

static struct session* get_session(struct connection* c, const char* id) {
    struct session* s = calloc(1, sizeof(*s));
    s->object         = xdg_session_manager_v1_get_session(c->manager, id ? 3 : 1, id);
    xdg_session_v1_add_listener(s->object, &session_listener, s);
    return s;
}

static void on_xdg_surface_configure(void* data, struct xdg_surface* xdg_surface, uint32_t serial) {
    xdg_surface_ack_configure(xdg_surface, serial);
}
static const struct xdg_surface_listener xdg_surface_listener = {.configure = on_xdg_surface_configure};

static void on_toplevel_configure(void* data, struct xdg_toplevel* toplevel, int32_t width, int32_t height, struct wl_array* states) {
    struct window* w = data;
    if (!w->configured)
        w->restored_first = w->restored;
    w->configured = true;
}
static void on_close(void* data, struct xdg_toplevel* toplevel) {}
static const struct xdg_toplevel_listener toplevel_listener = {.configure = on_toplevel_configure, .close = on_close};

static void on_toplevel_restored(void* data, struct xdg_toplevel_session_v1* object) {
    ((struct window*)data)->restored = true;
}
static const struct xdg_toplevel_session_v1_listener toplevel_session_listener = {.restored = on_toplevel_restored};

static struct window* create_window(struct connection* c) {
    struct window* w = calloc(1, sizeof(*w));
    w->surface       = wl_compositor_create_surface(c->compositor);
    w->xdg_surface   = xdg_wm_base_get_xdg_surface(c->wm_base, w->surface);
    xdg_surface_add_listener(w->xdg_surface, &xdg_surface_listener, w);
    w->toplevel = xdg_surface_get_toplevel(w->xdg_surface);
    xdg_toplevel_add_listener(w->toplevel, &toplevel_listener, w);
    xdg_toplevel_set_app_id(w->toplevel, "session-client");
    return w;
}

static void add(struct session* s, struct window* w, const char* name) {
    w->session = xdg_session_v1_add_toplevel(s->object, w->toplevel, name);
    xdg_toplevel_session_v1_add_listener(w->session, &toplevel_session_listener, w);
}

static void restore(struct session* s, struct window* w, const char* name) {
    w->session = xdg_session_v1_restore_toplevel(s->object, w->toplevel, name);
    xdg_toplevel_session_v1_add_listener(w->session, &toplevel_session_listener, w);
}

static void show(struct connection* c, struct window* w) {
    wl_surface_commit(w->surface);
    while (!w->configured)
        CHECK(wl_display_dispatch(c->display) >= 0);

    const int SIZE = 64;
    const int fd   = memfd_create("buffer", MFD_CLOEXEC);
    CHECK(fd >= 0 && ftruncate(fd, SIZE * SIZE * 4) == 0);
    struct wl_shm_pool* pool = wl_shm_create_pool(c->shm, fd, SIZE * SIZE * 4);
    wl_surface_attach(w->surface, wl_shm_pool_create_buffer(pool, 0, SIZE, SIZE, SIZE * 4, WL_SHM_FORMAT_XRGB8888), 0, 0);
    wl_surface_commit(w->surface);
    CHECK(wl_display_roundtrip(c->display) >= 0);
}

static void destroy_window(struct window* w) {
    xdg_toplevel_session_v1_destroy(w->session);
    xdg_toplevel_destroy(w->toplevel);
    xdg_surface_destroy(w->xdg_surface);
    wl_surface_destroy(w->surface);
}

static void expect_ok(struct connection* c) {
    CHECK(wl_display_roundtrip(c->display) >= 0);
}

static void expect_error(struct connection* c, const struct wl_interface* interface, uint32_t code) {
    const struct wl_interface* got = NULL;
    CHECK(wl_display_roundtrip(c->display) < 0);
    CHECK(wl_display_get_error(c->display) == EPROTO);
    const uint32_t GOT_CODE = wl_display_get_protocol_error(c->display, &got, NULL);
    CHECK(got && !strcmp(got->name, interface->name));
    CHECK(GOT_CODE == code);
}

static void expect_session_error(struct connection* c, uint32_t code) {
    expect_error(c, &xdg_session_v1_interface, code);
}

static void expect_manager_error(struct connection* c, uint32_t code) {
    expect_error(c, &xdg_session_manager_v1_interface, code);
}

static void invalid_reason(void) {
    struct connection c = connect_client();
    xdg_session_manager_v1_get_session(c.manager, 9, NULL);
    expect_manager_error(&c, XDG_SESSION_MANAGER_V1_ERROR_INVALID_REASON);
}

static void invalid_session_id(void) {
    struct connection c = connect_client();
    get_session(&c, "\xff\xfe");
    expect_manager_error(&c, XDG_SESSION_MANAGER_V1_ERROR_INVALID_SESSION_ID);
}

static void unknown_session_id(void) {
    struct connection c = connect_client();
    struct session*   s = get_session(&c, "no such session");
    expect_ok(&c);
    CHECK(s->created && !s->restored && strcmp(s->id, "no such session"));
}

static void session_in_use(void) {
    struct connection c = connect_client();
    struct session*   s = get_session(&c, NULL);
    expect_ok(&c);
    get_session(&c, s->id);
    expect_manager_error(&c, XDG_SESSION_MANAGER_V1_ERROR_IN_USE);
}

static void session_replaced(void) {
    struct connection a = connect_client(), b = connect_client();
    struct session*   old = get_session(&a, NULL);
    struct window*    w   = create_window(&a);
    expect_ok(&a);
    add(old, w, "w");
    expect_ok(&a);

    struct session* new = get_session(&b, old->id);
    expect_ok(&b);
    CHECK(new->restored && !new->created);
    expect_ok(&a);
    CHECK(old->replaced);

    add(old, create_window(&a), "ignored");
    xdg_toplevel_session_v1_rename(w->session, "ignored too");
    xdg_session_v1_remove_toplevel(old->object, "w");
    xdg_session_v1_remove(old->object);
    expect_ok(&a);

    struct window* taken = create_window(&b);
    restore(new, taken, "w");
    expect_ok(&b);
}

static void name_in_use(void) {
    struct connection c = connect_client();
    struct session*   s = get_session(&c, NULL);
    add(s, create_window(&c), "a");
    expect_ok(&c);
    add(s, create_window(&c), "a");
    expect_session_error(&c, XDG_SESSION_V1_ERROR_NAME_IN_USE);
}

static void name_in_use_on_restore(void) {
    struct connection c = connect_client();
    struct session*   s = get_session(&c, NULL);
    add(s, create_window(&c), "a");
    expect_ok(&c);
    restore(s, create_window(&c), "a");
    expect_session_error(&c, XDG_SESSION_V1_ERROR_NAME_IN_USE);
}

static void already_added(void) {
    struct connection c = connect_client();
    struct session*   s = get_session(&c, NULL);
    struct window*    w = create_window(&c);
    add(s, w, "a");
    expect_ok(&c);
    add(s, w, "b");
    expect_session_error(&c, XDG_SESSION_V1_ERROR_ALREADY_ADDED);
}

static void already_mapped(void) {
    struct connection c = connect_client();
    struct session*   s = get_session(&c, NULL);
    struct window*    w = create_window(&c);
    show(&c, w);
    restore(s, w, "a");
    expect_session_error(&c, XDG_SESSION_V1_ERROR_ALREADY_MAPPED);
}

static void invalid_name(void) {
    struct connection c = connect_client();
    add(get_session(&c, NULL), create_window(&c), "\xff\xfe");
    expect_session_error(&c, XDG_SESSION_V1_ERROR_INVALID_NAME);
}

static void rename_window(void) {
    struct connection c = connect_client();
    struct session*   s = get_session(&c, NULL);
    struct window *   a = create_window(&c), *b = create_window(&c);
    add(s, a, "a");
    add(s, b, "b");
    xdg_toplevel_session_v1_rename(a->session, "c");
    add(s, create_window(&c), "a");
    expect_ok(&c);
    xdg_toplevel_session_v1_rename(a->session, "b");
    expect_session_error(&c, XDG_SESSION_V1_ERROR_NAME_IN_USE);
}

static void remove_window(void) {
    struct connection c = connect_client();
    struct session*   s = get_session(&c, NULL);
    struct window*    w = create_window(&c);
    add(s, w, "a");
    xdg_session_v1_remove_toplevel(s->object, "a");
    xdg_session_v1_remove_toplevel(s->object, "never existed");
    xdg_toplevel_session_v1_rename(w->session, "b");
    add(s, create_window(&c), "a");
    expect_ok(&c);
}

static void remove_session(void) {
    struct connection c = connect_client();
    struct session*   s = get_session(&c, NULL);
    struct window*    w = create_window(&c);
    add(s, w, "a");
    expect_ok(&c);
    xdg_session_v1_remove(s->object);
    xdg_toplevel_session_v1_rename(w->session, "b");
    struct session* again = get_session(&c, s->id);
    expect_ok(&c);
    CHECK(again->created && !again->restored);
}

static void destroy_in_any_order(void) {
    struct connection c = connect_client();
    struct session*   s = get_session(&c, NULL);
    struct window *   a = create_window(&c), *b = create_window(&c);
    add(s, a, "a");
    add(s, b, "b");
    show(&c, a);
    xdg_toplevel_destroy(b->toplevel);
    xdg_toplevel_session_v1_rename(b->session, "c");
    xdg_session_v1_destroy(s->object);
    xdg_toplevel_session_v1_rename(a->session, "d");
    xdg_session_manager_v1_destroy(c.manager);
    destroy_window(a);
    xdg_toplevel_session_v1_destroy(b->session);
    expect_ok(&c);
}

static void restored_before_configure(void) {
    const char*       NAME = "tab\there\nand \\ back\\tslash";
    struct connection a    = connect_client();
    struct session*   old  = get_session(&a, NULL);
    struct window*    w    = create_window(&a);
    restore(old, w, NAME);
    show(&a, w);
    CHECK(!w->restored);
    wl_display_disconnect(a.display);

    struct connection b = connect_client();
    struct session*   s = get_session(&b, old->id);
    struct window*    r = create_window(&b);
    restore(s, r, NAME);
    expect_ok(&b);
    CHECK(s->restored && !r->restored);
    show(&b, r);
    CHECK(r->restored && r->restored_first);
}

static const struct {
    const char* name;
    void (*run)(void);
} SCENARIOS[] = {
    {"invalid_reason", invalid_reason},
    {"invalid_session_id", invalid_session_id},
    {"unknown_session_id", unknown_session_id},
    {"session_in_use", session_in_use},
    {"session_replaced", session_replaced},
    {"name_in_use", name_in_use},
    {"name_in_use_on_restore", name_in_use_on_restore},
    {"already_added", already_added},
    {"already_mapped", already_mapped},
    {"invalid_name", invalid_name},
    {"rename_window", rename_window},
    {"remove_window", remove_window},
    {"remove_session", remove_session},
    {"destroy_in_any_order", destroy_in_any_order},
    {"restored_before_configure", restored_before_configure},
};

int main(int argc, char** argv) {
    for (size_t i = 0; i < sizeof(SCENARIOS) / sizeof(*SCENARIOS); ++i) {
        if (argc < 2)
            puts(SCENARIOS[i].name);
        else if (!strcmp(argv[1], SCENARIOS[i].name)) {
            SCENARIOS[i].run();
            return 0;
        }
    }
    return argc < 2 ? 0 : 2;
}
