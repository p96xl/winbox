// Winbox's windows: the question which sandbox to use, and the manager with every sandbox, its programs and its settings.
#include "core.hpp"
#include <algorithm>
#include <gtk/gtk.h>
#include <iostream>
#include <memory>
#include <mutex>
#include <random>
#include <regex>
#include <set>

using W = GtkWidget *;
using Do = std::function<void()>;

// ---- helpers

static void on(gpointer w, const char *signal, Do f) {
    g_signal_connect_data(w, signal, G_CALLBACK(+[](gpointer d) { Do run = *(Do *)d; run(); }), new Do(std::move(f)), [](gpointer d, GClosure *) { delete (Do *)d; }, G_CONNECT_SWAPPED);
}
static void later(Do f) {       // from any thread
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, [](gpointer d) -> gboolean { (*(Do *)d)(); return G_SOURCE_REMOVE; }, new Do(std::move(f)), [](gpointer d) { delete (Do *)d; });
}
static void style(W w, const char *name) { gtk_style_context_add_class(gtk_widget_get_style_context(w), name); }
static W label(const string &text, bool dim = false, int wrap_at = 0) {
    W l = gtk_label_new(text.c_str());
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    if (dim) style(l, "dim-label");
    if (wrap_at) { gtk_label_set_line_wrap(GTK_LABEL(l), TRUE); gtk_label_set_line_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR); gtk_label_set_max_width_chars(GTK_LABEL(l), wrap_at); }
    return l;
}
static void set_text(W l, const string &s) { gtk_label_set_text(GTK_LABEL(l), s.c_str()); }
static void set_title(W l, const string &s) { char *m = g_markup_printf_escaped("<big><b>%s</b></big>", s.c_str()); gtk_label_set_markup(GTK_LABEL(l), m); g_free(m); }
static W title(const string &s) { W l = label(""); set_title(l, s); return l; }
static W button(const string &text, Do f, const char *cls = nullptr) { W b = gtk_button_new_with_label(text.c_str()); if (cls) style(b, cls); on(b, "clicked", std::move(f)); return b; }
static W stack_of(bool down, int gap, std::initializer_list<W> all) {
    W b = gtk_box_new(down ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, gap);
    for (W w : all) gtk_box_pack_start(GTK_BOX(b), w, FALSE, FALSE, 0);
    return b;
}
static void margin(W w, int m) { gtk_container_set_border_width(GTK_CONTAINER(w), m); }
static W centered(std::initializer_list<W> all) {
    W v = stack_of(true, 14, all);
    gtk_widget_set_valign(v, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(v, GTK_ALIGN_CENTER);
    margin(v, 30);
    return v;
}
static W scrolled(W inner) {
    W s = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(s), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(s), inner);
    return s;
}
static string picked(W combo) { const char *id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(combo)); return id ? id : ""; }
static void pick(W combo, const string &id) { gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), id.c_str()); }
static void add_choice(W combo, const string &id, const string &text) { gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), id.c_str(), text.c_str()); }
template <size_t N> static W choices(const Choice (&from)[N]) {
    W c = gtk_combo_box_text_new();
    for (auto &x : from) add_choice(c, x.key, x.label);
    pick(c, from[0].key);
    return c;
}
static W files_hint(W files, int width) {       // says what the choice in "files" means
    W hint = label(FILES[0].hint, true, width);
    on(files, "changed", [=] { for (auto &x : FILES) if (picked(files) == x.key) set_text(hint, x.hint); });
    return hint;
}
static vector<W> children(W w) {
    GList *l = gtk_container_get_children(GTK_CONTAINER(w));
    vector<W> out;
    for (GList *i = l; i; i = i->next) out.push_back(W(i->data));
    g_list_free(l);
    return out;
}
static W icon(const string &name, int size) {
    if (name[0] == '/')
        if (GdkPixbuf *p = gdk_pixbuf_new_from_file_at_size(name.c_str(), size, size, nullptr)) { W i = gtk_image_new_from_pixbuf(p); g_object_unref(p); return i; }
    W i = gtk_image_new_from_icon_name(name[0] == '/' ? "application-x-executable" : name.c_str(), GTK_ICON_SIZE_DIALOG);
    gtk_image_set_pixel_size(GTK_IMAGE(i), size);
    return i;
}
static bool ticked(W b) { return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)); }
static string utf8(const string &s) { char *c = g_utf8_make_valid(s.data(), s.size()); string out = c; g_free(c); return out; }

static void show_error(W parent, const string &text, const string &detail = "") {
    W d = gtk_message_dialog_new(parent ? GTK_WINDOW(parent) : nullptr, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", text.c_str());
    gtk_window_set_title(GTK_WINDOW(d), "Winbox");
    if (!detail.empty()) gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", utf8(detail).c_str());
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
}

// ---- which sandbox should run this program?

struct Dialog : std::enable_shared_from_this<Dialog> {
    string path;
    bool open = true;
    W win, pages, fresh, name, old, which, temp, net, files, folder, status, go;
    vector<W> only_new;

    static std::shared_ptr<Dialog> show(const string &path, W parent = nullptr, const string &suggest = "", Do closed = {}) {
        auto d = std::shared_ptr<Dialog>(new Dialog);
        d->build(path, parent, suggest);
        on(d->win, "destroy", [d, closed] { d->open = false; if (closed) closed(); });
        return d;
    }

    void build(const string &p, W parent, const string &suggest) {
        path = p;
        win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
        gtk_window_set_title(GTK_WINDOW(win), "Run in a sandbox");
        gtk_window_set_resizable(GTK_WINDOW(win), FALSE);
        gtk_window_set_icon_name(GTK_WINDOW(win), "application-x-executable");
        margin(win, 18);
        if (parent) { gtk_window_set_transient_for(GTK_WINDOW(win), GTK_WINDOW(parent)); gtk_window_set_modal(GTK_WINDOW(win), TRUE); }
        gtk_window_set_position(GTK_WINDOW(win), parent ? GTK_WIN_POS_CENTER_ON_PARENT : GTK_WIN_POS_CENTER);

        W file = title(fs::path(path).filename());
        gtk_label_set_ellipsize(GTK_LABEL(file), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(file), 44);
        fresh = gtk_radio_button_new_with_mnemonic(nullptr, "_New sandbox");
        old = gtk_radio_button_new_with_mnemonic_from_widget(GTK_RADIO_BUTTON(fresh), "_Existing sandbox");
        temp = gtk_radio_button_new_with_mnemonic_from_widget(GTK_RADIO_BUTTON(fresh), "_Throwaway (deleted when closed)");
        name = gtk_entry_new();
        gtk_entry_set_text(GTK_ENTRY(name), suggest_name(path).c_str());
        gtk_entry_set_activates_default(GTK_ENTRY(name), TRUE);
        which = gtk_combo_box_text_new();
        bool any = false;
        for (auto &b : all_boxes()) if (!b.config()["temporary"]) { add_choice(which, b.name, b.name); any = true; }
        gtk_combo_box_set_active(GTK_COMBO_BOX(which), 0);
        if (!suggest.empty()) pick(which, suggest);
        W g = gtk_grid_new();
        gtk_grid_set_column_spacing(GTK_GRID(g), 12);
        gtk_grid_set_row_spacing(GTK_GRID(g), 8);
        gtk_grid_attach(GTK_GRID(g), fresh, 0, 0, 1, 1);
        gtk_grid_attach(GTK_GRID(g), name, 1, 0, 1, 1);
        if (any) { gtk_grid_attach(GTK_GRID(g), old, 0, 1, 1, 1); gtk_grid_attach(GTK_GRID(g), which, 1, 1, 1, 1); }
        gtk_grid_attach(GTK_GRID(g), temp, 0, 2, 2, 1);

        net = choices(NETWORKS);
        files = choices(FILES);
        W hint = files_hint(files, 44), rows[2];
        GtkSizeGroup *same = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);
        for (int i : {0, 1}) {
            W l = label(i ? "My files" : "Network");
            gtk_size_group_add_widget(same, l);
            rows[i] = stack_of(false, 12, {l});
            gtk_box_pack_start(GTK_BOX(rows[i]), i ? files : net, TRUE, TRUE, 0);
        }
        g_object_unref(same);
        only_new = {rows[0], rows[1], hint};        // an existing box keeps its settings
        std::error_code bad;
        fs::path real = fs::canonical(path, bad), root = program_folder(bad ? fs::path(path) : real);
        long long size = folder_size(root);
        gchar *much = size < 0 ? g_strdup("a lot of files") : g_format_size(size);
        folder = gtk_check_button_new_with_label(("Also copy the files that come with it (" + string(much) + ")").c_str());
        g_free(much);
        gtk_widget_set_tooltip_text(folder, ("Copies everything in " + root.string() + " into the sandbox").c_str());
        const bool needs = needs_folder(bad ? fs::path(path) : real);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(folder), needs);

        go = button("Run", [this] { run(); }, "suggested-action");
        gtk_widget_set_can_default(go, TRUE);
        W buttons = stack_of(false, 8, {button("Cancel", [this] { gtk_widget_destroy(win); }), go});
        gtk_widget_set_halign(buttons, GTK_ALIGN_END);
        W form = stack_of(true, 10, {file, g, rows[0], rows[1], hint, folder});
        if (needs) gtk_box_pack_start(GTK_BOX(form), label("It looks like it needs the rest of \"" + root.filename().string() + "\".", true), FALSE, FALSE, 0);
        const string special = engine::for_program(bad ? path : real.string());
        if (!special.empty()) gtk_box_pack_start(GTK_BOX(form), label("This is an Adobe program. Winbox runs it with LinDobe, which is made for those, and gets it by itself the first time (up to 260 MB). Give it a new sandbox.", true, 44), FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(form), buttons, FALSE, FALSE, 0);

        W spin = gtk_spinner_new();
        gtk_widget_set_size_request(spin, -1, 36);
        gtk_spinner_start(GTK_SPINNER(spin));
        status = gtk_label_new("Starting the sandbox...");
        pages = gtk_stack_new();
        gtk_stack_add_named(GTK_STACK(pages), form, "form");
        gtk_stack_add_named(GTK_STACK(pages), centered({spin, status}), "wait");
        gtk_container_add(GTK_CONTAINER(win), pages);
        gtk_window_set_default(GTK_WINDOW(win), go);
        for (W r : {fresh, old, temp}) on(r, "toggled", [this] { refresh(); });
        gtk_widget_show_all(win);
        if (any && !suggest.empty() && picked(which) == suggest && (special.empty() || !Box(suggest).used() || Box(suggest).config()["proton"].text == special)) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(old), TRUE);
        refresh();
        gtk_widget_grab_focus(go);
    }

    void refresh() {
        gtk_widget_set_sensitive(name, ticked(fresh));
        gtk_widget_set_sensitive(which, ticked(old));
        for (W w : only_new) gtk_widget_set_sensitive(w, !ticked(old));
    }

    void run() {
        bool make = !ticked(old), whole = ticked(folder), throwaway = ticked(temp);
        Json settings = Map{{"network", picked(net)}, {"files", picked(files)}, {"temporary", throwaway}};
        std::optional<Box> box;
        try {
            char id[20];
            snprintf(id, sizeof id, "temp-%08x", unsigned(std::random_device()()));
            box.emplace(throwaway ? id : make ? strip(gtk_entry_get_text(GTK_ENTRY(name))) : picked(which));
            if (make && box->exists()) throw Error("A sandbox called '" + box->name + "' already exists.");
        } catch (const Error &e) { return error(e.what()); }
        if (make) set_text(status, "Setting up a new sandbox. This takes a moment...");
        gtk_stack_set_visible_child_name(GTK_STACK(pages), "wait");
        std::thread([self = shared_from_this(), b = *box, make, whole, throwaway, settings]() mutable {
            bool made = false;
            try {
                if (make || !b.used()) {
                    const Json more = engine::settings_for(self->path, [self](const string &s) { later([self, s] { if (self->open) set_text(self->status, s); }); });
                    if (make) { for (auto &[k, v] : more.map) settings.set(k, v); b.create(settings); made = true; }
                    else b.configure(more);
                }
                b.launch(b.add_program(self->path, whole));
                later([self] { if (self->open) gtk_widget_destroy(self->win); });
            } catch (const std::exception &e) {
                if (made && throwaway) try { b.remove(); } catch (const std::exception &) {}
                later([self, text = string(e.what())] { if (self->open) self->error(text); });
            }
        }).detach();
    }

    void error(const string &text) {
        gtk_stack_set_visible_child_name(GTK_STACK(pages), "form");
        show_error(win, "That didn't work", text);
    }
};

// ---- the manager

// What to show for a line that "winbox setup" writes. Nobody should need to know what the parts are called. Empty: nothing new.
static string progress(const string &line) {
    static const std::pair<const char *, const char *> steps[] = {
        {"Getting umu", "Getting ready..."}, {"Getting pasta", "Getting ready..."},
        {".sha512sum", ""}, {"Downloading GE-Proton", "Downloading, part 1 of 2..."}, {"Extracting", "Unpacking..."},
        {"Downloading steamrt", "Downloading, part 2 of 2..."}, {"SHA256 is OK", "Unpacking..."}, {"Trying again", "Part of the download was damaged. Trying again..."}, {"Ready", "Almost done..."}};
    for (auto &[part, text] : steps) if (line.find(part) != string::npos) return text;
    return "";
}

struct Manager {
    W win, pages, add_btn, new_btn, setup_text, setup_btn, setup_bar, list, heading, sub, stop_btn, undo_item, note, note_text, tabs, causes, add_parts, details, copy_btn, save_btn, apps, net, files, wine, sound, web, linger;
    std::optional<Box> box;                 // the one shown
    string report_text, details_text;
    Args lacking;                           // parts the program shown under Problems needs
    string waiting;                         // program to open once Winbox is set up
    string state;                           // what the window shows now, to change it only when needed
    bool filling = false, assume_yes = false;       // assume_yes: for the test
    std::set<string> busy;
    vector<string> rows;

    explicit Manager(GtkApplication *app) {
        win = gtk_application_window_new(app);
        gtk_window_set_default_size(GTK_WINDOW(win), 860, 560);
        gtk_window_set_icon_name(GTK_WINDOW(win), "application-x-executable");
        W bar = gtk_header_bar_new();
        gtk_header_bar_set_title(GTK_HEADER_BAR(bar), "Winbox");
        gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(bar), TRUE);
        gtk_window_set_titlebar(GTK_WINDOW(win), bar);
        add_btn = button("Run a program...", [this] { pick_file(); }, "suggested-action");
        gtk_widget_set_tooltip_text(add_btn, "Pick a Windows program or installer (.exe, .msi, .bat)");
        new_btn = button("New sandbox", [this] { new_box(); });
        gtk_header_bar_pack_start(GTK_HEADER_BAR(bar), add_btn);
        gtk_header_bar_pack_start(GTK_HEADER_BAR(bar), new_btn);
        pages = gtk_stack_new();
        gtk_container_add(GTK_CONTAINER(win), pages);
        gtk_stack_add_named(GTK_STACK(pages), setup_page(), "setup");
        gtk_stack_add_named(GTK_STACK(pages), empty_page(), "empty");
        gtk_stack_add_named(GTK_STACK(pages), main_page(), "main");
        // Dropping a program anywhere on the window works like double-clicking it.
        gtk_drag_dest_set(win, GTK_DEST_DEFAULT_ALL, nullptr, 0, GDK_ACTION_COPY);
        gtk_drag_dest_add_uri_targets(win);
        auto dropped = +[](W, GdkDragContext *, int, int, GtkSelectionData *data, guint, guint, gpointer me) {
            char **uris = gtk_selection_data_get_uris(data), *p = uris && uris[0] ? g_filename_from_uri(uris[0], nullptr, nullptr) : nullptr;
            string path = p ? p : "";
            g_free(p);
            g_strfreev(uris);
            // Not before the drag is over: a dialog would hold it up.
            later([me, path] { if (is_program(path)) ((Manager *)me)->open_program(path); else show_error(((Manager *)me)->win, "Winbox runs .exe, .msi, .bat and .cmd files."); });
        };
        g_signal_connect(win, "drag-data-received", G_CALLBACK(dropped), this);
        gtk_widget_show_all(win);
        refresh();
        guint timer = g_timeout_add_seconds(2, [](gpointer me) -> gboolean { ((Manager *)me)->refresh(); ((Manager *)me)->follow_problems(); return G_SOURCE_CONTINUE; }, this);
        on(win, "destroy", [timer] { g_source_remove(timer); });
    }

    W setup_page() {
        setup_text = gtk_label_new("Winbox needs to download the parts that run Windows programs.\nAbout 1 GB, one time only.");
        gtk_label_set_justify(GTK_LABEL(setup_text), GTK_JUSTIFY_CENTER);
        gtk_label_set_line_wrap(GTK_LABEL(setup_text), TRUE);
        gtk_label_set_max_width_chars(GTK_LABEL(setup_text), 60);
        setup_btn = button("Download and set up", [this] { run_setup(); }, "suggested-action");
        gtk_widget_set_halign(setup_btn, GTK_ALIGN_CENTER);
        setup_bar = gtk_progress_bar_new();
        gtk_widget_set_no_show_all(setup_bar, TRUE);
        return centered({title("One more step"), setup_text, setup_btn, setup_bar});
    }

    W empty_page() {
        W b = button("Run a program...", [this] { pick_file(); }), t = title("Drop a Windows program here");
        gtk_widget_set_halign(b, GTK_ALIGN_CENTER);
        gtk_widget_set_halign(t, GTK_ALIGN_CENTER);
        W l = gtk_label_new("Or double-click any .exe or .msi file in your file manager.\nEach program runs in a sandbox with its own C: drive, away from your files.");
        gtk_label_set_justify(GTK_LABEL(l), GTK_JUSTIFY_CENTER);
        return centered({icon("application-x-executable", 64), t, l, b});
    }

    W main_page() {
        list = gtk_list_box_new();
        style(list, "sidebar");
        on(list, "row-selected", [this] {
            if (auto *r = gtk_list_box_get_selected_row(GTK_LIST_BOX(list))) if (size_t i = gtk_list_box_row_get_index(r); !filling_list && i < rows.size()) show(Box(rows[i]));
        });
        W side = scrolled(list), paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_widget_set_size_request(side, 210, -1);
        gtk_paned_pack1(GTK_PANED(paned), side, FALSE, FALSE);

        heading = label("");
        sub = label("", true);
        stop_btn = button("Close all programs", [this] { stop(); });
        W folder = button("Shared folder", [this] { open_folder(); }), drive = button("C: drive", [this] { open_drive(); }), menu = menu_button();
        gtk_widget_set_tooltip_text(drive, "Look at the Windows folders in this sandbox: Program Files, users...");
        gtk_widget_set_tooltip_text(folder, "This sandbox's own folder in your home folder. Programs see it as drive W:");
        W top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_box_pack_start(GTK_BOX(top), stack_of(true, 2, {heading, sub}), TRUE, TRUE, 0);
        for (W w : {menu, drive, folder, stop_btn}) { gtk_widget_set_valign(w, GTK_ALIGN_CENTER); gtk_box_pack_end(GTK_BOX(top), w, FALSE, FALSE, 0); }

        note = gtk_info_bar_new();
        gtk_widget_set_no_show_all(note, TRUE);
        note_text = label("", false, 80);
        gtk_widget_show(note_text);
        gtk_container_add(GTK_CONTAINER(gtk_info_bar_get_content_area(GTK_INFO_BAR(note))), note_text);

        apps = gtk_flow_box_new();
        gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(apps), GTK_SELECTION_NONE);
        gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(apps), 6);
        gtk_widget_set_valign(apps, GTK_ALIGN_START);
        tabs = gtk_stack_new();
        W sw = gtk_stack_switcher_new();
        gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(sw), GTK_STACK(tabs));
        gtk_widget_set_halign(sw, GTK_ALIGN_START);
        gtk_stack_add_titled(GTK_STACK(tabs), scrolled(apps), "apps", "Programs");
        gtk_stack_add_titled(GTK_STACK(tabs), settings_page(), "settings", "Settings");
        gtk_stack_add_titled(GTK_STACK(tabs), problems_page(), "problems", "Problems");
        on(tabs, "notify::visible-child", [this] { if (at_problems()) find_problems(); });
        W v = stack_of(true, 12, {top, note, sw});
        margin(v, 18);
        gtk_box_pack_start(GTK_BOX(v), tabs, TRUE, TRUE, 0);
        gtk_paned_pack2(GTK_PANED(paned), v, TRUE, FALSE);
        return paned;
    }

    W settings_page() {
        W g = gtk_grid_new();
        gtk_grid_set_column_spacing(GTK_GRID(g), 18);
        gtk_grid_set_row_spacing(GTK_GRID(g), 12);
        gtk_widget_set_margin_top(g, 6);
        net = choices(NETWORKS);
        gtk_widget_set_hexpand(net, TRUE);
        files = choices(FILES);
        wine = gtk_combo_box_text_new();
        for (W *s : {&sound, &web, &linger}) { *s = gtk_switch_new(); gtk_widget_set_halign(*s, GTK_ALIGN_START); }
        auto hint = [](const char *t) { return label(t, true, 38); };
        struct { const char *name; W w, hint; } all[] = {
            {"Network", net, hint("What programs in this sandbox may reach")},
            {"My files", files, files_hint(files, 38)},
            {"Sound and microphone", sound, hint("Programs that can play sound can also use the microphone")},
            {"Open web pages in your browser", web, hint("Winbox asks before it opens anything")},
            {"Keep running in the background", linger, hint("Otherwise it closes about a minute after its last window")},
            {"Runs with", wine, hint("Change this only if a program doesn't work")}};
        int i = 0;
        for (auto &r : all) {
            gtk_widget_set_valign(r.w, GTK_ALIGN_CENTER);
            gtk_grid_attach(GTK_GRID(g), stack_of(true, 1, {label(r.name), r.hint}), 0, i, 1, 1);
            gtk_grid_attach(GTK_GRID(g), r.w, 1, i++, 1, 1);
        }
        for (auto [w, key] : {std::pair{net, "network"}, {files, "files"}, {wine, "proton"}}) on(w, "changed", [=, this] { if (string s = picked(w); !s.empty()) save(key, s); });
        auto is_on = [](W w) { return bool(gtk_switch_get_active(GTK_SWITCH(w))); };
        on(sound, "notify::active", [=, this] { save("sound", is_on(sound)); });
        on(linger, "notify::active", [=, this] { save("linger", is_on(linger)); });
        on(web, "notify::active", [=, this] { save("browser", is_on(web) ? "ask" : "off"); });
        return scrolled(g);
    }

    W menu_button() {
        W m = gtk_menu_new();
        auto item = [&](const char *text, Do f) { W i = gtk_menu_item_new_with_label(text); on(i, "activate", std::move(f)); gtk_menu_shell_append(GTK_MENU_SHELL(m), i); return i; };
        auto line = [&] { gtk_menu_shell_append(GTK_MENU_SHELL(m), gtk_separator_menu_item_new()); };
        for (auto [text, cmd] : {std::pair{"Remove programs", "uninstaller"}, {"Control Panel", "control"}, {"Task Manager", "taskmgr"}, {"Registry Editor", "regedit"}, {"Wine settings", "winecfg"}})
            item(text, [=, this] { launch("", cmd); });
        line();
        W more = gtk_menu_new(), i = gtk_menu_item_new_with_label("Add a part some programs need");
        for (string part : {"vc2022", "vc2013", "vc2012", "vc2010", "dotnet10", "dotnet8", "dotnet6"}) {
            W p = gtk_menu_item_new_with_label(parts::title(part).c_str());
            on(p, "activate", [=, this] { add_part({part}); });
            gtk_menu_shell_append(GTK_MENU_SHELL(more), p);
        }
        gtk_menu_item_set_submenu(GTK_MENU_ITEM(i), more);
        gtk_menu_shell_append(GTK_MENU_SHELL(m), i);
        line();
        item("Save a copy to go back to", [this] { snapshot(); });
        undo_item = item("Go back to the saved copy...", [this] { undo(); });
        line();
        item("Delete this sandbox...", [this] { remove(); });
        gtk_widget_show_all(m);
        W b = gtk_menu_button_new();
        gtk_menu_button_set_popup(GTK_MENU_BUTTON(b), m);
        gtk_widget_set_tooltip_text(b, "Tools, saved copies and delete");
        return b;
    }

    // ---- keeping the window up to date

    bool filling_list = false;

    static string last_copy(const Box &b) {
        string last;
        for (auto &s : b.snapshots()) if (string n = s.filename(); n.find("-before-undo") == string::npos) last = n;
        return last;
    }
    const char *page() { return gtk_stack_get_visible_child_name(GTK_STACK(pages)); }
    void turn_to(const char *p) { gtk_stack_set_visible_child_name(GTK_STACK(pages), p); }

    void refresh() {
        bool ok = ready();
        gtk_widget_set_sensitive(add_btn, ok);
        gtk_widget_set_sensitive(new_btn, ok);
        if (!ok) return turn_to("setup");
        vector<std::pair<string, bool>> all;
        string now;
        for (auto &b : all_boxes()) try {
            bool run = b.running();
            now += b.name + (run ? "+" : "-") + (busy.count(b.name) ? "*" : "") + last_copy(b) + b.config().dump() + b.apps().dump() + "\n";
            all.emplace_back(b.name, run);
        } catch (const std::exception &) {}     // being deleted right now
        if (now == state && !(all.empty() && string(page()) != "empty")) return;
        state = now;
        if (all.empty()) { box.reset(); return turn_to("empty"); }
        filling_list = true;
        for (W r : children(list)) gtk_widget_destroy(r);
        rows.clear();
        int want = 0;
        for (auto &[name, run] : all) {
            W n = label(name), h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
            gtk_label_set_ellipsize(GTK_LABEL(n), PANGO_ELLIPSIZE_END);
            margin(h, 10);
            gtk_box_pack_start(GTK_BOX(h), n, TRUE, TRUE, 0);
            if (run) gtk_box_pack_end(GTK_BOX(h), label("running", true), FALSE, FALSE, 0);
            gtk_container_add(GTK_CONTAINER(list), h);
            if (box && box->name == name) want = rows.size();
            rows.push_back(name);
        }
        gtk_widget_show_all(list);
        turn_to("main");
        gtk_list_box_select_row(GTK_LIST_BOX(list), gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), want));
        filling_list = false;
        show(Box(rows[want]));      // not left to the signal: the list may have selected this row by itself already
    }

    bool at_problems() { const char *n = gtk_stack_get_visible_child_name(GTK_STACK(tabs)); return n && n == string("problems"); }
    bool showing(const Box &b) const { return box && box->name == b.name; }

    void show(const Box &b) try {
        Json c = b.config(), programs = b.apps();
        bool run = b.running(), changed = !showing(b);
        box.emplace(b);
        filling = true;
        set_title(heading, b.name);
        if (changed) { set_text(sub, ""); gtk_widget_hide(note); count_size(b); if (at_problems()) find_problems(); }
        if (busy.count(b.name)) tell("Working...");
        gtk_widget_set_visible(stop_btn, run);
        gtk_widget_set_sensitive(undo_item, !last_copy(b).empty());
        pick(net, c["network"].text);
        pick(files, c["files"].text);
        gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(wine));
        Args versions = runners();
        if (string p = c["proton"].text; !p.empty() && std::find(versions.begin(), versions.end(), p) == versions.end()) versions.push_back(p);
        for (auto &v : versions) add_choice(wine, v, v);
        pick(wine, c["proton"].text);
        gtk_switch_set_active(GTK_SWITCH(sound), bool(c["sound"]));
        gtk_switch_set_active(GTK_SWITCH(web), c["browser"].text != "off");
        gtk_switch_set_active(GTK_SWITCH(linger), bool(c["linger"]));
        for (W w : children(apps)) gtk_widget_destroy(w);
        std::sort(programs.map.begin(), programs.map.end(), [](auto &x, auto &y) { return lower(x.second["name"].text) < lower(y.second["name"].text); });
        for (auto &[key, a] : programs.map) {
            string name = a["name"].text, target = a["target"].text;
            W l = gtk_label_new(name.c_str());
            gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
            gtk_label_set_max_width_chars(GTK_LABEL(l), 14);
            gtk_label_set_lines(GTK_LABEL(l), 2);
            gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
            gtk_label_set_justify(GTK_LABEL(l), GTK_JUSTIFY_CENTER);
            W v = stack_of(true, 6, {icon(a["icon"].text, 48), l}), btn = gtk_button_new();
            gtk_widget_set_size_request(v, 110, -1);
            gtk_button_set_relief(GTK_BUTTON(btn), GTK_RELIEF_NONE);
            gtk_container_add(GTK_CONTAINER(btn), v);
            gtk_widget_set_tooltip_text(btn, ("Open " + name).c_str());
            on(btn, "clicked", [=, this] { launch(name, target); });
            gtk_container_add(GTK_CONTAINER(apps), btn);
        }
        if (programs.map.empty()) gtk_container_add(GTK_CONTAINER(apps), label("No programs yet. Drop an installer or a program on this window.", true));
        gtk_widget_show_all(apps);
        filling = false;
    } catch (const std::exception &) { filling = false; }       // being deleted right now

    void count_size(const Box &b) {
        std::thread([this, b] {
            string text;
            try {
                double kb = atof(run({"du", "-sk", b.dir}).text.c_str());
                char s[40];
                if (kb > 1048576) snprintf(s, sizeof s, "Uses %.1f GB", kb / 1048576); else snprintf(s, sizeof s, "Uses %d MB", std::max(1, int(kb / 1024)));
                text = s;
            } catch (const std::exception &) {}
            later([this, b, text] { if (showing(b)) set_text(sub, text); });
        }).detach();
    }

    void tell(const string &text, bool bad = false) {
        gtk_info_bar_set_message_type(GTK_INFO_BAR(note), bad ? GTK_MESSAGE_WARNING : GTK_MESSAGE_INFO);
        set_text(note_text, utf8(text));
        gtk_widget_show(note);
    }

    // ---- doing things

    // Run work off the main loop; show start, then done or the error.
    void background(const string &start, Do work, const string &done = "") {
        Box b = *box;
        tell(start);
        busy.insert(b.name);
        std::thread([=, this] {
            string text = done;
            bool bad = false;
            try { work(); } catch (const std::exception &e) { text = e.what(); bad = true; }
            later([=, this] {
                busy.erase(b.name);
                state.clear();
                refresh();
                if (!showing(b)) return;
                if (text.empty()) gtk_widget_hide(note); else tell(text, bad);
                count_size(b);
            });
        }).detach();
    }

    void launch(const string &name, const string &target) { Box b = *box; background(name.empty() ? "Opening..." : "Opening " + name + "...", [=] { b.launch(target); }); }

    void save(const string &key, const Json &value) {
        if (filling || !box) return;
        try {
            box->configure(Map{{key, value}});
            state.clear();
            tell(box->running() ? "Saved. Takes effect the next time this sandbox starts." : "Saved.");
        } catch (const std::exception &e) { tell(e.what(), true); }
    }

    bool ask(const string &text, const string &detail, const char *yes) {
        if (assume_yes) return true;
        W d = gtk_message_dialog_new(GTK_WINDOW(win), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", text.c_str());
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", detail.c_str());
        gtk_dialog_add_button(GTK_DIALOG(d), "Cancel", GTK_RESPONSE_CANCEL);
        style(gtk_dialog_add_button(GTK_DIALOG(d), yes, GTK_RESPONSE_OK), "destructive-action");
        gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL);
        bool ok = gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK;
        gtk_widget_destroy(d);
        return ok;
    }

    void stop() { Box b = *box; if (ask("Close everything in " + b.name + "?", "Anything not saved in its programs is lost.", "Close all")) background("Closing...", [=] { b.stop(); }); }
    void snapshot() { Box b = *box; background("Saving a copy. Big sandboxes take a while...", [=] { b.snapshot(); }, "Saved a copy."); }
    void undo() {
        Box b = *box;
        string w = last_copy(b);
        if (w.size() < 13) return;
        w = w.substr(0, 4) + "-" + w.substr(4, 2) + "-" + w.substr(6, 2) + " " + w.substr(9, 2) + ":" + w.substr(11, 2);
        if (ask("Take " + b.name + " back to " + w + "?", "Programs and settings added since then go away. Files in the shared folder stay.", "Go back")) background("Going back...", [=] { b.undo(); }, "Back to " + w + ".");
    }
    void remove() {
        Box b = *box;
        if (ask("Delete " + b.name + "?", "Its programs, their settings and its saved copies are deleted for good.\nFiles in " + b.shared.string() + " are kept.", "Delete"))
            background("Deleting...", [=] { b.stop(); b.remove(); });
    }
    void add_part(const Args &which) {
        if (which.empty()) return;
        Box b = *box;
        string names;
        for (auto &p : which) names += (names.empty() ? "" : " and ") + parts::title(p);
        gtk_widget_hide(add_parts);
        looked_at.clear();
        background("Adding " + names + ". This can take a few minutes...", [=] { for (auto &p : which) parts::add(b, p); }, names + (which.size() > 1 ? " are" : " is") + " in this sandbox now. Open your program again.");
    }
    void open_drive() {
        auto c = menu::host_path(*box, "C:\\");
        if (!c || !there(*c)) return tell("This sandbox gets its C: drive when the first program runs in it.");
        open_in_files(*c);
    }
    void open_folder() try { fs::create_directories(box->shared); open_in_files(box->shared); } catch (const std::exception &e) { tell(e.what(), true); }
    void open_in_files(const fs::path &dir) try {
        Start o;
        o.own_session = true;
        std::thread([pid = start({"xdg-open", dir}, o)] { finish(pid); }).detach();
    } catch (const std::exception &e) { tell(e.what(), true); }

    // The page keeps itself up to date while it is open.
    string looked_at;           // box, whether it ran, and its log as they were at the last look
    bool looking = false;
    double look_again = 0;
    double stay_at_end = 0;

    static string log_state(const Box &b) {
        std::error_code e, f;
        auto size = fs::file_size(b.log, e);
        auto t = fs::last_write_time(b.log, f);
        return b.name + (b.running() ? "+" : "-") + (e ? "" : std::to_string(size)) + "/" + (f ? "" : std::to_string(t.time_since_epoch().count()));
    }

    void follow_problems() {
        if (!box || !at_problems() || looking || now() < look_again || string(page()) != "main") return;
        // Programs write logs of their own too, so while they run look at those even if ours hasn't changed.
        if (box->running() || log_state(*box) != looked_at) find_problems(false);
    }

    // Change only the lines that are different, so that the place one is reading and any marked text stay. At the end, stay at the end.
    void show_details(const string &want) {
        if (want == details_text) return;
        GtkTextBuffer *t = gtk_text_view_get_buffer(GTK_TEXT_VIEW(details));
        GtkAdjustment *v = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(details));
        const double at = gtk_adjustment_get_value(v);
        const bool end = at > 0 && at + gtk_adjustment_get_page_size(v) >= gtk_adjustment_get_upper(v) - 4;
        auto change = [t](const string &old, const string &want, size_t skip) {      // skip: characters before old
            size_t a = 0, z = 0, most = std::min(old.size(), want.size());
            while (a < most && old[a] == want[a]) a++;
            a = a ? old.rfind('\n', a - 1) + 1 : 0;       // whole lines; npos + 1 is 0
            while (z < most - a && old[old.size() - 1 - z] == want[want.size() - 1 - z]) z++;
            while (z && z < old.size() && old[old.size() - z - 1] != '\n') z--;
            GtkTextIter i, j;
            gtk_text_buffer_get_iter_at_offset(t, &i, skip + g_utf8_strlen(old.c_str(), a));
            gtk_text_buffer_get_iter_at_offset(t, &j, skip + g_utf8_strlen(old.c_str(), old.size() - z));
            gtk_text_buffer_delete(t, &i, &j);
            gtk_text_buffer_insert(t, &i, want.data() + a, want.size() - z - a);
        };
        // The overview and the log below it both grow; what is between the new lines must not be touched.
        auto log_at = [](const string &s) { return std::min(s.find("TECHNICAL LOG\n"), s.size()); };
        const size_t x = log_at(details_text), y = log_at(want);
        change(details_text.substr(x), want.substr(y), g_utf8_strlen(details_text.c_str(), x));
        change(details_text.substr(0, x), want.substr(0, y), 0);
        details_text = want;
        if (!end) return;
        // The height of new lines is known only a little later; go along until then.
        stay_at_end = now() + 1;
        gtk_adjustment_set_value(v, gtk_adjustment_get_upper(v));
    }

    // Reading the logs may take a second, so not in the main loop.
    void find_problems(bool say = true) {
        if (!box) return;
        Box b = *box;
        if (say) set_text(causes, "Looking...");
        looking = true;
        looked_at = log_state(b);
        std::thread([=, this] {
            const double began = now();
            Report r;
            string all;
            try { r = report(b); all = r.text(b); } catch (const std::exception &e) { r.causes = {e.what()}; }
            const double took = now() - began;
            later([=, this] {
                looking = false;
                look_again = now() + 10 * took;       // big logs: less often, so that this never takes much of the processor
                if (!showing(b)) { look_again = 0; looked_at.clear(); return; }
                string s;
                for (auto c : r.causes) {
                    if (size_t i = c.find(": see Problems in the Winbox window."); i != string::npos) c = c.substr(0, i) + ".";      // we are there
                    s += (s.empty() ? "" : "\n\n") + (r.causes.size() > 1 ? "\u2022 " : string()) + c;
                }
                if (s.empty()) s = !r.ran ? "Nothing has run in this sandbox yet." : "Winbox found no known problem since this sandbox last started. If a program did fail, the details below may say why.";
                if (utf8(s) != gtk_label_get_text(GTK_LABEL(causes))) set_text(causes, utf8(s));
                report_text = utf8(all);
                lacking = r.parts;
                string names;
                for (auto &p : lacking) names += (names.empty() ? "" : " and ") + parts::title(p);
                for (size_t i; (i = names.find("Microsoft ")) != string::npos; ) names.erase(i, 10);
                gtk_button_set_label(GTK_BUTTON(add_parts), ("Add " + names).c_str());
                gtk_label_set_ellipsize(GTK_LABEL(gtk_bin_get_child(GTK_BIN(add_parts))), PANGO_ELLIPSIZE_END);     // must not make the window wider
                gtk_widget_set_tooltip_text(add_parts, ("Add " + names).c_str());
                gtk_widget_set_visible(add_parts, !lacking.empty() && !busy.count(b.name));
                show_details(utf8(r.details));
                for (W w : {copy_btn, save_btn}) gtk_widget_set_sensitive(w, r.ran);
            });
        }).detach();
    }

    W problems_page() {
        causes = label("", false, 80);
        gtk_label_set_selectable(GTK_LABEL(causes), TRUE);
        details = gtk_text_view_new();
        gtk_text_view_set_editable(GTK_TEXT_VIEW(details), FALSE);
        gtk_text_view_set_monospace(GTK_TEXT_VIEW(details), TRUE);
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(details), GTK_WRAP_WORD_CHAR);       // or a long line makes the window wider
        for (auto f : {gtk_text_view_set_left_margin, gtk_text_view_set_top_margin}) f(GTK_TEXT_VIEW(details), 8);
        W frame = gtk_frame_new(nullptr);
        W pane = scrolled(details);
        // Without this the text asks for the width it has right now, and the window can only be made smaller in tiny steps.
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(pane), GTK_POLICY_EXTERNAL, GTK_POLICY_AUTOMATIC);
        gtk_container_add(GTK_CONTAINER(frame), pane);
        GtkAdjustment *bar = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(details));
        g_signal_connect_data(bar, "changed", G_CALLBACK(+[](GtkAdjustment *v, gpointer me) { if (now() < ((Manager *)me)->stay_at_end) gtk_adjustment_set_value(v, gtk_adjustment_get_upper(v)); }), this, nullptr, GConnectFlags(0));
        copy_btn = button("Copy report", [this] { gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), report_text.c_str(), -1); tell("Copied. Look it over before you share it: logs can hold file names."); });
        save_btn = button("Save report...", [this] { save_report(); });
        add_parts = button("Add", [this] { add_part(lacking); }, "suggested-action");
        gtk_widget_set_no_show_all(add_parts, TRUE);
        W row = stack_of(false, 8, {add_parts, copy_btn, save_btn});
        W v = stack_of(true, 12, {causes, row});
        gtk_box_pack_start(GTK_BOX(v), frame, TRUE, TRUE, 0);
        gtk_widget_set_margin_top(v, 6);
        return v;
    }

    void save_report() {
        W d = gtk_file_chooser_dialog_new("Save report", GTK_WINDOW(win), GTK_FILE_CHOOSER_ACTION_SAVE, "Cancel", GTK_RESPONSE_CANCEL, "Save", GTK_RESPONSE_ACCEPT, nullptr);
        gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(d), TRUE);
        gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(d), ("winbox-" + box->name + ".txt").c_str());
        if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
            gchar *f = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d));
            try { write_file(f, report_text); tell("Saved. Look it over before you share it: logs can hold file names."); } catch (const std::exception &e) { tell(e.what(), true); }
            g_free(f);
        }
        gtk_widget_destroy(d);
    }

    void new_box() {
        W d = gtk_dialog_new(), g = gtk_grid_new(), name = gtk_entry_new(), n = choices(NETWORKS), f = choices(FILES), hint = files_hint(f, 40), problem = label("", false, 40);
        gtk_window_set_title(GTK_WINDOW(d), "New sandbox");
        gtk_window_set_transient_for(GTK_WINDOW(d), GTK_WINDOW(win));
        gtk_window_set_modal(GTK_WINDOW(d), TRUE);
        gtk_window_set_resizable(GTK_WINDOW(d), FALSE);
        gtk_dialog_add_button(GTK_DIALOG(d), "Cancel", GTK_RESPONSE_CANCEL);
        style(gtk_dialog_add_button(GTK_DIALOG(d), "Create", GTK_RESPONSE_OK), "suggested-action");
        gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK);
        gtk_entry_set_activates_default(GTK_ENTRY(name), TRUE);
        gtk_entry_set_placeholder_text(GTK_ENTRY(name), "for example: office");
        gtk_grid_set_column_spacing(GTK_GRID(g), 12);
        gtk_grid_set_row_spacing(GTK_GRID(g), 10);
        margin(g, 16);
        int i = 0;
        for (auto [t, w] : {std::pair{"Name", name}, {"Network", n}, {"My files", f}}) { gtk_grid_attach(GTK_GRID(g), label(t), 0, i, 1, 1); gtk_grid_attach(GTK_GRID(g), w, 1, i++, 1, 1); }
        gtk_grid_attach(GTK_GRID(g), hint, 0, 3, 2, 1);
        gtk_grid_attach(GTK_GRID(g), problem, 0, 4, 2, 1);
        gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(d))), g);
        gtk_widget_show_all(d);
        while (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK) try {
            Box b(std::regex_replace(lower(strip(gtk_entry_get_text(GTK_ENTRY(name)))), std::regex("\\s+"), "-"));
            b.create(Map{{"network", picked(n)}, {"files", picked(f)}});
            box.emplace(b);
            state.clear();
            refresh();
            break;
        } catch (const std::exception &e) { set_text(problem, e.what()); }
        gtk_widget_destroy(d);
    }

    void pick_file() {
        W d = gtk_file_chooser_dialog_new("Pick a Windows program", GTK_WINDOW(win), GTK_FILE_CHOOSER_ACTION_OPEN, "Cancel", GTK_RESPONSE_CANCEL, "Open", GTK_RESPONSE_OK, nullptr);
        GtkFileFilter *f = gtk_file_filter_new();
        gtk_file_filter_set_name(f, "Windows programs");
        for (auto p : {"*.[eE][xX][eE]", "*.[mM][sS][iI]", "*.[bB][aA][tT]", "*.[cC][mM][dD]"}) gtk_file_filter_add_pattern(f, p);
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(d), f);
        if (const char *dl = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD)) gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(d), dl);
        string path;
        if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK) if (char *p = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d))) { path = p; g_free(p); }
        gtk_widget_destroy(d);
        if (!path.empty()) open_program(path);
    }

    std::shared_ptr<Dialog> open_program(const string &path) { return Dialog::show(path, win, box ? box->name : ""); }

    void run_setup() {
        gtk_widget_set_sensitive(setup_btn, FALSE);
        gtk_widget_show(setup_bar);
        guint pulse = g_timeout_add(150, [](gpointer b) -> gboolean { gtk_progress_bar_pulse(GTK_PROGRESS_BAR(b)); return G_SOURCE_CONTINUE; }, setup_bar);
        std::thread([this, pulse] {
            Args lines;
            int code = 1;
            try {
                int out[2];
                if (pipe2(out, O_CLOEXEC)) throw Error("Too many open files");
                Start o;
                o.out = o.err = out[1];
                pid_t pid = start({ROOT / "winbox", "setup"}, o);
                close(out[1]);
                FILE *f = fdopen(out[0], "r");
                for (char b[4096]; fgets(b, sizeof b, f); )
                    if (string s = utf8(strip(b)); !s.empty()) { lines.push_back(s); if (string t = progress(s); !t.empty()) later([this, t] { set_text(setup_text, t); }); }
                fclose(f);
                code = finish(pid);
            } catch (const std::exception &e) { lines.push_back(e.what()); }
            string last;
            for (size_t i = lines.size() > 4 ? lines.size() - 4 : 0; i < lines.size(); i++) last += "\n" + lines[i];
            later([=, this] {
                g_source_remove(pulse);
                gtk_widget_hide(setup_bar);
                gtk_widget_set_sensitive(setup_btn, TRUE);
                if (code) { gtk_button_set_label(GTK_BUTTON(setup_btn), "Try again"); set_text(setup_text, "Setting up didn't work:" + last); }
                state.clear();
                refresh();
                if (!code && ready() && !waiting.empty()) open_program(std::exchange(waiting, ""));
            });
        }).detach();
    }
};

#ifndef WINBOX_TEST
int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    string cmd = argc > 1 ? argv[1] : "manager", what = argc > 2 ? argv[2] : "";
    static string waiting;
    // A program opened before Winbox is set up: do that first, then go on with the program.
    if (cmd == "open" && !ready()) { cmd = "manager"; waiting = fs::absolute(what); }
    if (cmd == "manager") {
        GtkApplication *app = gtk_application_new("io.github.p96xl.Winbox", G_APPLICATION_DEFAULT_FLAGS);
        on(app, "activate", [app] {
            GtkWindow *w = gtk_application_get_active_window(app);
            if (!w) { auto m = new Manager(app); m->waiting = waiting; w = GTK_WINDOW(m->win); }
            gtk_window_present(w);
        });
        return g_application_run(G_APPLICATION(app), 0, nullptr);
    }
    gtk_init(nullptr, nullptr);
    if (cmd == "error") { show_error(nullptr, "That didn't work", what); return 1; }
    Dialog::show(fs::absolute(what), nullptr, "", [] { gtk_main_quit(); });
    gtk_main();
    return 0;
}
#endif
