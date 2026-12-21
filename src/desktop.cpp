#include "desktop_app.hpp"
#include <gio/gio.h>
// Stable GTK 3 / WebKitGTK 4.1 C entry points. All opaque objects remain
// owned by the toolkit. No embedding of a Python or Node interpreter.
extern "C" {
gboolean gtk_init_check(int *, char ***);
void gtk_main();
void gtk_main_quit();
void *gtk_window_new(int);
void *gtk_file_chooser_native_new(const char *, void *, int, const char *, const char *);
int gtk_native_dialog_run(void *);
char *gtk_file_chooser_get_filename(void *);
void *gtk_message_dialog_new(void *, int, int, int, const char *, ...);
void gtk_message_dialog_format_secondary_text(void *, const char *, ...);
void *gtk_dialog_add_button(void *, const char *, int);
void gtk_dialog_set_default_response(void *, int);
int gtk_dialog_run(void *);
void gtk_widget_realize(void *);
void gtk_window_set_title(void *, const char *);
gboolean gtk_window_set_icon_from_file(void *, const char *, GError **);
void gtk_window_set_icon_name(void *, const char *);
void gtk_window_set_default_size(void *, int, int);
void gtk_widget_set_size_request(void *, int, int);
void gtk_container_add(void *, void *);
void gtk_widget_show_all(void *);
void gtk_widget_destroy(void *);
void *webkit_web_context_new_ephemeral();
void *webkit_web_view_new_with_context(void *);
void *webkit_web_view_get_user_content_manager(void *);
gboolean webkit_user_content_manager_register_script_message_handler_with_reply(void *, const char *,
                                                                                const char *);
void *webkit_script_message_reply_ref(void *);
void webkit_script_message_reply_unref(void *);
void webkit_script_message_reply_return_value(void *, void *);
void webkit_script_message_reply_return_error_message(void *, const char *);
void webkit_web_view_load_uri(void *, const char *);
void *webkit_navigation_policy_decision_get_navigation_action(void *);
void *webkit_navigation_action_get_request(void *);
const char *webkit_uri_request_get_uri(void *);
void webkit_policy_decision_ignore(void *);
char *jsc_value_to_string(void *);
void *jsc_value_get_context(void *);
void *jsc_value_new_string(void *, const char *);
}
namespace sl {
void DesktopApp::showFolder(const fs::path &exported) {
    auto folder = g_filename_to_uri(exported.c_str(), nullptr, nullptr);
    if (!folder)
        throw runtime_error("Cannot open report folder.");
    g_app_info_launch_default_for_uri_async(folder, nullptr, nullptr, nullptr, nullptr);
    g_free(folder);
}

namespace {
// Bridge requests are serialized on a worker. Calls into GTK and JavaScriptCore
// remain on the main thread, including destruction of the reply objects.
struct Bridge {
    DesktopApp app;
    string uri;
    void *parent = nullptr;
    bool smokeOK = false;
    deque<double> crashes;
    string fatal;
    struct Call {
        string request, response, error;
        fs::path selected;
        void *context, *reply;
        ~Call() {
            g_object_unref(context);
            webkit_script_message_reply_unref(reply);
        }
    };
    std::mutex mutex;
    std::condition_variable cv;
    deque<std::unique_ptr<Call>> incoming;
    bool closed = false;
    std::jthread thread;
    Bridge(const fs::path &root, fs::path home, fs::path initial, Options opts, bool smoke)
        : app(root, home, initial, opts, smoke), thread([this] { loop(); }) {}
    ~Bridge() {
        {
            std::lock_guard lock(mutex);
            closed = true;
            cv.notify_all();
        }
        thread.join();
    }
    void loop() {
        for (;;) {
            std::unique_ptr<Call> c;
            {
                std::unique_lock lock(mutex);
                cv.wait(lock, [&] { return closed || !incoming.empty(); });
                if (closed)
                    return;
                c = std::move(incoming.front());
                incoming.pop_front();
            }
            try {
                auto message = Json::parse(c->request);
                auto key = getstr(message, "key");
                c->response = dump(app.action(key, message.at("args"), c->selected));
            } catch (std::exception &e) {
                c->error = e.what();
            }
            g_idle_add_full(G_PRIORITY_DEFAULT, deliver, c.release(),
                            [](gpointer item) { delete static_cast<Call *>(item); });
        }
    }
    static gboolean deliver(gpointer data) {
        auto c = static_cast<Call *>(data);
        if (!c->error.empty())
            webkit_script_message_reply_return_error_message(c->reply, c->error.c_str());
        else {
            auto value = jsc_value_new_string(c->context, c->response.c_str());
            webkit_script_message_reply_return_value(c->reply, value);
            g_object_unref(value);
        }
        return G_SOURCE_REMOVE;
    }
    static gboolean message(void *, void *value, void *reply, gpointer data) {
        auto self = static_cast<Bridge *>(data);
        auto raw = jsc_value_to_string(value);
        string json = raw ? raw : "";
        g_free(raw);
        if (self->app.smoke && (json == "pass" || json == "fail")) {
            self->smokeOK = json == "pass";
            gtk_main_quit();
            return true;
        }
        fs::path selected;
        if (json.size() <= 16384) {
            auto msg = Json::parse(json, nullptr, false);
            if (msg.is_object() && getstr(msg, "key") == "file") {
                // Selection originates from the native picker, never from JavaScript.
                void *picker = gtk_file_chooser_native_new("Choose local audio or video", self->parent, 0,
                                                           "Open", "Cancel");
                if (gtk_native_dialog_run(picker) == -3) {
                    auto path = gtk_file_chooser_get_filename(picker);
                    if (path) {
                        selected = path;
                        g_free(path);
                    }
                }
                g_object_unref(picker);
            }
        }
        std::lock_guard lock(self->mutex);
        if (self->closed || self->incoming.size() >= 32 || json.size() > 16384) {
            webkit_script_message_reply_return_error_message(reply, "Invalid request.");
            return true;
        }
        auto c = std::make_unique<Call>();
        c->request = std::move(json);
        c->selected = std::move(selected);
        c->context = g_object_ref(jsc_value_get_context(value));
        c->reply = webkit_script_message_reply_ref(reply);
        self->incoming.push_back(std::move(c));
        self->cv.notify_all();
        return true;
    }
    // The session lives in this process. Losing the page must not lose it.
    static void restore(void *view, int, gpointer data) {
        auto self = static_cast<Bridge *>(data);
        const double at = now();
        self->crashes.push_back(at);
        while (self->crashes.front() < at - 60)
            self->crashes.pop_front();
        if (self->app.smoke || self->crashes.size() >= 3) {
            self->fatal = "The window keeps failing to load. Restart Lie2Me, or reinstall it if this continues.";
            gtk_main_quit();
        } else
            webkit_web_view_load_uri(view, self->uri.c_str());
    }
    static gboolean close(void *window, void *, gpointer data) {
        if (static_cast<Bridge *>(data)->app.unsaved) {
            constexpr int modal = 1, warning = 1, noButtons = 0, leave = -5, stay = -6;
            auto dialog = gtk_message_dialog_new(window, modal, warning, noButtons, "Close without exporting?");
            gtk_message_dialog_format_secondary_text(
                dialog, "This session has not been exported. Closing Lie2Me discards its results.");
            gtk_dialog_add_button(dialog, "Keep open", stay);
            gtk_dialog_add_button(dialog, "Close", leave);
            gtk_dialog_set_default_response(dialog, stay);
            const int answer = gtk_dialog_run(dialog);
            gtk_widget_destroy(dialog);
            if (answer != leave)
                return true;
        }
        gtk_main_quit();
        return true;
    }
    static gboolean decide(void *, void *decision, int type, gpointer data) {
        if (type == 0) {
            auto action = webkit_navigation_policy_decision_get_navigation_action(decision);
            const auto uri = webkit_uri_request_get_uri(webkit_navigation_action_get_request(action));
            if (uri && static_cast<Bridge *>(data)->uri == uri)
                return false;
        } else if (type != 1)
            return false;
        webkit_policy_decision_ignore(decision);
        return true;
    }
};
} // namespace
void desktopError(const string &message) {
    if (!gtk_init_check(nullptr, nullptr))
        return;
    constexpr int error = 3, closeButton = 2;
    auto dialog = gtk_message_dialog_new(nullptr, 0, error, closeButton, "%s", "Lie2Me couldn’t open");
    gtk_message_dialog_format_secondary_text(dialog, "%s", message.c_str());
    gtk_window_set_title(dialog, appName);
    gtk_dialog_run(dialog);
    gtk_widget_destroy(dialog);
}
int desktop(const fs::path &root, const fs::path &home, const fs::path &initial, Options opts, bool smoke) {
    g_set_prgname("lie2me");
    g_set_application_name(appName);
    if (!gtk_init_check(nullptr, nullptr))
        throw runtime_error("No GTK display. Use --analyze for headless analysis.");
    if (!initial.empty() && !fs::is_regular_file(initial))
        throw runtime_error("Choose a local recording.");
    Bridge bridge(root, home, initial, opts, smoke);
    auto path = fs::canonical(root / "ui" / "index.html");
    auto uri = g_filename_to_uri(path.c_str(), nullptr, nullptr);
    if (!uri)
        throw runtime_error("Unable to open local desktop assets.");
    bridge.uri = uri;
    g_free(uri);
    auto window = gtk_window_new(0);
    bridge.parent = window;
    gtk_window_set_title(window, appName);
    const auto icon = root / "ui" / "lie2me.svg";
    if (!gtk_window_set_icon_from_file(window, icon.c_str(), nullptr)) {
        if (smoke) {
            gtk_widget_destroy(window);
            throw runtime_error("Cannot load the Lie2Me window icon.");
        }
        gtk_window_set_icon_name(window, "lie2me");
    }
    gtk_window_set_default_size(window, 1280, 800);
    gtk_widget_set_size_request(window, 840, 580);
    auto ctx = webkit_web_context_new_ephemeral();
    auto view = webkit_web_view_new_with_context(ctx);
    g_object_unref(ctx);
    auto manager = webkit_web_view_get_user_content_manager(view);
    g_signal_connect(manager, "script-message-with-reply-received::lie2me", G_CALLBACK(Bridge::message),
                     &bridge);
    if (!webkit_user_content_manager_register_script_message_handler_with_reply(manager, "lie2me", nullptr))
        throw runtime_error("Desktop bridge unavailable.");
    g_signal_connect(view, "decide-policy", G_CALLBACK(Bridge::decide), &bridge);
    g_signal_connect(view, "web-process-terminated", G_CALLBACK(Bridge::restore), &bridge);
    g_signal_connect(window, "delete-event", G_CALLBACK(Bridge::close), &bridge);
    gtk_container_add(window, view);
    if (smoke) {
        // Realize a native window but never show it on the user's desktop.
        gtk_widget_realize(window);
        gtk_widget_show_all(view);
    } else
        gtk_widget_show_all(window);
    webkit_web_view_load_uri(view, bridge.uri.c_str());
    if (smoke)
        g_timeout_add_seconds(
            60,
            [](gpointer) -> gboolean {
                gtk_main_quit();
                return false;
            },
            nullptr);
    gtk_main();
    gtk_widget_destroy(window);
    if (smoke) {
        std::cerr << (bridge.smokeOK ? "Native desktop smoke passed." : "Desktop smoke failed.") << "\n";
        return bridge.smokeOK ? 0 : 1;
    }
    if (!bridge.fatal.empty())
        throw runtime_error(bridge.fatal);
    return 0;
}
} // namespace sl
