// SPDX-License-Identifier: MIT
// webkit-webapp-view.c -- Lightweight 10-foot WebKitGTK 6.0 TV kiosk runner
// for RustTV / HY320F mainline Linux.
//
// Features:
//   - Direct GTK4/Wayland fullscreen window with per-app Wayland app_id (tvwebapp-<id>)
//   - Same WebKit 2.54 + GStreamer 1.28 engine as WPE, with Allwinner Cedrus V4L2
//     stateless hardware video decode (v4l2slh264dec / v4l2slh265dec / v4l2slvp8dec)
//   - Isolated per-app persistent profile (~/.local/share/rusttv/webapps/<id>)
//   - Custom User-Agent (e.g. SmartTV UA for YouTube TV leanback UI)
//   - Native WebKit C++ spatial navigation (--spatial-nav)
//   - Built-in .flatpakref 1-click installer hook with floating GTK4 toast
//   - TV Back / Escape handling

#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <webkit/webkit.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *id;
    const char *title;
    const char *url;
    const char *user_agent;
    double zoom;
    gboolean spatial_nav;
    gboolean tv_back;
    gboolean prefer_h264;
    GtkWidget *win;
    gboolean presented;
    GtkWidget *toast;
    guint toast_timer;
    WebKitWebView *webview;
} AppState;

static const char *kPreferH264Js =
    "(function(){"
    "  function blocked(t){ return /vp0?9|vp8|av01|av1/i.test(String(t||'')); }"
    "  if (window.MediaSource && MediaSource.isTypeSupported) {"
    "    const orig = MediaSource.isTypeSupported.bind(MediaSource);"
    "    MediaSource.isTypeSupported = function(t){ return blocked(t) ? false : orig(t); };"
    "  }"
    "  const origCan = HTMLMediaElement.prototype.canPlayType;"
    "  HTMLMediaElement.prototype.canPlayType = function(t){ return blocked(t) ? '' : origCan.call(this, t); };"
    "})();";

static void present_once(AppState *st) {
    if (st->presented || !st->win) return;
    st->presented = TRUE;
    gtk_window_fullscreen(GTK_WINDOW(st->win));
    gtk_window_present(GTK_WINDOW(st->win));
}

static gboolean present_fallback_cb(gpointer data) {
    present_once((AppState *)data);
    return G_SOURCE_REMOVE;
}

static void on_load_changed(WebKitWebView *wv, WebKitLoadEvent ev, gpointer data) {
    (void)wv;
    if (ev == WEBKIT_LOAD_COMMITTED || ev == WEBKIT_LOAD_FINISHED)
        present_once((AppState *)data);
}

static gboolean hide_toast_cb(gpointer data) {
    AppState *st = (AppState *)data;
    if (st->toast)
        gtk_widget_set_visible(st->toast, FALSE);
    st->toast_timer = 0;
    return G_SOURCE_REMOVE;
}

static void show_toast(AppState *st, const char *msg, guint ms) {
    if (!st->toast) return;
    gtk_label_set_text(GTK_LABEL(st->toast), msg);
    gtk_widget_set_visible(st->toast, TRUE);
    if (st->toast_timer)
        g_source_remove(st->toast_timer);
    st->toast_timer = g_timeout_add(ms, hide_toast_cb, st);
}

typedef struct {
    AppState *st;
    char *path;
    char *label;
} InstallCtx;

static void on_flatpak_done(GObject *src, GAsyncResult *res, gpointer data) {
    InstallCtx *ctx = (InstallCtx *)data;
    GError *err = NULL;
    gboolean ok = g_subprocess_wait_check_finish(G_SUBPROCESS(src), res, &err);
    g_unlink(ctx->path);
    char buf[256];
    if (ok) {
        g_snprintf(buf, sizeof(buf), "Installed %s! Available on Home.", ctx->label);
    } else {
        g_snprintf(buf, sizeof(buf), "Install failed for %s: %s",
                   ctx->label, err ? err->message : "unknown error");
        g_clear_error(&err);
    }
    show_toast(ctx->st, buf, 6000);
    g_free(ctx->path);
    g_free(ctx->label);
    g_free(ctx);
}

static void on_download_finished(WebKitDownload *dl, gpointer data) {
    InstallCtx *ctx = (InstallCtx *)data;
    char buf[256];
    g_snprintf(buf, sizeof(buf), "Installing %s (Flatpak)...", ctx->label);
    show_toast(ctx->st, buf, 15000);

    GError *err = NULL;
    GSubprocess *proc = g_subprocess_new(
        G_SUBPROCESS_FLAGS_NONE, &err,
        "flatpak", "install", "--user", "-y", "--noninteractive", ctx->path, NULL);
    if (!proc) {
        g_snprintf(buf, sizeof(buf), "Failed to launch flatpak: %s",
                   err ? err->message : "unknown");
        show_toast(ctx->st, buf, 6000);
        g_clear_error(&err);
        g_free(ctx->path);
        g_free(ctx->label);
        g_free(ctx);
        return;
    }
    g_subprocess_wait_check_async(proc, NULL, on_flatpak_done, ctx);
    g_object_unref(proc);
    (void)dl;
}

static gboolean on_decide_destination(WebKitDownload *dl, const char *suggested, gpointer data) {
    AppState *st = (AppState *)data;
    if (!suggested || !g_str_has_suffix(suggested, ".flatpakref")) {
        webkit_download_cancel(dl);
        return FALSE;
    }
    char *dst = g_build_filename("/tmp", suggested, NULL);
    webkit_download_set_destination(dl, dst);
    webkit_download_set_allow_overwrite(dl, TRUE);

    char *label = g_strdup(suggested);
    char *dot = strrchr(label, '.');
    if (dot) *dot = '\0';

    char buf[256];
    g_snprintf(buf, sizeof(buf), "Downloading %s...", label);
    show_toast(st, buf, 5000);

    InstallCtx *ctx = g_new0(InstallCtx, 1);
    ctx->st = st;
    ctx->path = dst;
    ctx->label = label;
    g_signal_connect(dl, "finished", G_CALLBACK(on_download_finished), ctx);
    return TRUE;
}

static void on_download_started(WebKitNetworkSession *session, WebKitDownload *dl, gpointer data) {
    (void)session;
    g_signal_connect(dl, "decide-destination", G_CALLBACK(on_decide_destination), data);
}

static gboolean on_key_pressed(GtkEventControllerKey *ctrl, guint keyval,
                               guint keycode, GdkModifierType mods, gpointer data) {
    (void)ctrl; (void)keycode; (void)mods;
    AppState *st = (AppState *)data;
    if (keyval == GDK_KEY_Back) {
        if (!st->tv_back && st->webview && webkit_web_view_can_go_back(st->webview)) {
            webkit_web_view_go_back(st->webview);
            return TRUE;
        }
    }
    return FALSE;
}

static void on_activate(GtkApplication *app, gpointer data) {
    AppState *st = (AppState *)data;

    GtkWidget *win = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(win), st->title);
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css,
        "window { background-color: #000000; }"
        ".toast { background-color: rgba(15,23,42,0.92); color: #f8fafc; "
        "border: 2px solid #38bdf8; border-radius: 12px; padding: 14px 24px; "
        "font-size: 20px; font-weight: 700; margin-bottom: 36px; }");
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    const char *home = g_get_home_dir();
    char *data_dir = g_build_filename(home, ".local", "share", "rusttv", "webapps", st->id, "wk-data", NULL);
    char *cache_dir = g_build_filename(home, ".local", "share", "rusttv", "webapps", st->id, "wk-cache", NULL);
    g_mkdir_with_parents(data_dir, 0755);
    g_mkdir_with_parents(cache_dir, 0755);

    WebKitNetworkSession *session = webkit_network_session_new(data_dir, cache_dir);
    WebKitCookieManager *cm = webkit_network_session_get_cookie_manager(session);
    char *cookies = g_build_filename(data_dir, "cookies.sqlite", NULL);
    webkit_cookie_manager_set_persistent_storage(cm, cookies, WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
    g_signal_connect(session, "download-started", G_CALLBACK(on_download_started), st);
    g_free(cookies);
    g_free(data_dir);
    g_free(cache_dir);

    WebKitSettings *settings = webkit_settings_new();
    if (st->user_agent && *st->user_agent)
        webkit_settings_set_user_agent(settings, st->user_agent);
    webkit_settings_set_enable_spatial_navigation(settings, st->spatial_nav);
    webkit_settings_set_media_playback_requires_user_gesture(settings, FALSE);
    webkit_settings_set_enable_mediasource(settings, TRUE);
    webkit_settings_set_enable_media_capabilities(settings, TRUE);
    webkit_settings_set_enable_fullscreen(settings, TRUE);
    webkit_settings_set_enable_webgl(settings, TRUE);
    webkit_settings_set_hardware_acceleration_policy(
        settings, WEBKIT_HARDWARE_ACCELERATION_POLICY_ALWAYS);

    WebKitWebView *wv = WEBKIT_WEB_VIEW(g_object_new(
        WEBKIT_TYPE_WEB_VIEW,
        "network-session", session,
        "settings", settings,
        NULL));
    st->webview = wv;
    st->win = win;
    GdkRGBA black = {0.0f, 0.0f, 0.0f, 1.0f};
    webkit_web_view_set_background_color(wv, &black);
    webkit_web_view_set_zoom_level(wv, st->zoom);

    if (st->prefer_h264) {
        WebKitUserContentManager *ucm = webkit_web_view_get_user_content_manager(wv);
        WebKitUserScript *script = webkit_user_script_new(
            kPreferH264Js,
            WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START,
            NULL, NULL);
        webkit_user_content_manager_add_script(ucm, script);
        webkit_user_script_unref(script);
    }

    GtkWidget *overlay = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(overlay), GTK_WIDGET(wv));

    st->toast = gtk_label_new("");
    gtk_widget_add_css_class(st->toast, "toast");
    gtk_widget_set_halign(st->toast, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(st->toast, GTK_ALIGN_END);
    gtk_widget_set_visible(st->toast, FALSE);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), st->toast);

    GtkEventController *keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key_pressed), st);
    gtk_widget_add_controller(win, keys);

    gtk_window_set_child(GTK_WINDOW(win), overlay);
    // Keep RustTV's smooth opening animation visible until the page actually
    // commits its first response (or 6s fallback), instead of mapping a blank
    // surface immediately.
    g_signal_connect(wv, "load-changed", G_CALLBACK(on_load_changed), st);
    g_timeout_add(6000, present_fallback_cb, st);
    webkit_web_view_load_uri(wv, st->url);

    g_object_unref(settings);
    g_object_unref(session);
}

int main(int argc, char **argv) {
    AppState st = {
        .id = "default",
        .title = "Web App",
        .url = NULL,
        .user_agent = NULL,
        .zoom = 1.0,
        .spatial_nav = FALSE,
        .tv_back = FALSE,
    };

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--id") == 0 && i + 1 < argc) st.id = argv[++i];
        else if (strcmp(argv[i], "--title") == 0 && i + 1 < argc) st.title = argv[++i];
        else if (strcmp(argv[i], "--user-agent") == 0 && i + 1 < argc) st.user_agent = argv[++i];
        else if (strcmp(argv[i], "--zoom") == 0 && i + 1 < argc) st.zoom = atof(argv[++i]);
        else if (strcmp(argv[i], "--spatial-nav") == 0) st.spatial_nav = TRUE;
        else if (strcmp(argv[i], "--tv-back") == 0) st.tv_back = TRUE;
        else if (strcmp(argv[i], "--prefer-h264") == 0) st.prefer_h264 = TRUE;
        else if (argv[i][0] != '-') st.url = argv[i];
    }

    if (!st.url) {
        fprintf(stderr, "usage: webkit-webapp-view [--id ID] [--title TITLE] [--user-agent UA] [--zoom 1.0] [--spatial-nav] [--tv-back] <url>\n");
        return 1;
    }

    // GApplication ID must be a valid reverse-DNS name and must NOT contain "rusttv"
    char app_id[128];
    char clean_id[64];
    size_t j = 0;
    for (size_t i = 0; st.id[i] && j + 1 < sizeof(clean_id); i++) {
        char c = st.id[i];
        clean_id[j++] = (g_ascii_isalnum(c) || c == '_') ? c : '_';
    }
    clean_id[j] = '\0';
    g_snprintf(app_id, sizeof(app_id), "org.tvwebapp.%s", clean_id);

    GtkApplication *app = gtk_application_new(app_id, G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), &st);
    int status = g_application_run(G_APPLICATION(app), 0, NULL);
    g_object_unref(app);
    return status;
}
