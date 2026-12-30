// Drives the Winbox window. Use an invisible display. SHOTS=folder saves pictures of it.
#define WINBOX_TEST
#include "../src/gui.cpp"

#define CHECK(x) do { if (!(x)) { std::cerr << "FAILED, line " << __LINE__ << ": " #x << std::endl; failed = true; } } while (0)
static bool failed = false;

static bool wait(const Do &, double) = delete;
static bool wait(double secs, std::function<bool()> until = [] { return false; }) {
    for (double end = now() + secs; now() < end && !until(); pause_ms(20)) while (gtk_events_pending()) gtk_main_iteration();
    return until();
}
static void shot(const string &name) {
    string dir = env_or("SHOTS");
    if (dir.empty()) return;
    wait(0.6);
    GdkWindow *r = gdk_get_default_root_window();
    GdkPixbuf *p = gdk_pixbuf_get_from_window(r, 0, 0, gdk_window_get_width(r), gdk_window_get_height(r));
    gdk_pixbuf_save(p, (dir + "/" + name + ".png").c_str(), "png", nullptr, nullptr);
    g_object_unref(p);
}
static string content(const Box &b) { return read_file(b.home / "mark"); }
static W find(W in, GType type) {
    if (G_TYPE_CHECK_INSTANCE_TYPE(in, type)) return in;
    if (GTK_IS_CONTAINER(in)) for (W c : children(in)) if (W f = find(c, type)) return f;
    return nullptr;
}

static void test(Manager &m) {
    CHECK(progress("INFO: Downloading GE-Proton11-20-x86_64.tar.gz...") == "Downloading, part 1 of 2...");
    CHECK(progress("CRITICAL: steamrt4 validation failed").empty() && progress("INFO: Downloading GE-Proton11-20-x86_64.sha512sum...").empty());
    {   // which programs need the files around them
        char t[] = "/var/tmp/winbox-test-XXXXXX";
        CHECK(mkdtemp(t));
        fs::path d = t;
        for (auto f : {"disc/setup.exe", "disc/data/x", "disc/AUTORUN.INF", "disc/bin/setup.exe", "plain/setup.exe", "plain/readme.txt", "tool/tool.exe", "tool/photos/x", "dirs/setup.exe", "dirs/files/x"}) {
            fs::create_directories((d / f).parent_path());
            write_file(d / f, "x");
        }
        CHECK(needs_folder(d / "disc/setup.exe") && program_folder(d / "disc/bin/setup.exe") == d / "disc");
        CHECK(!needs_folder(d / "plain/setup.exe") && needs_folder(d / "dirs/setup.exe"));
        CHECK(!needs_folder(d / "tool/tool.exe"));          // photos next to a program are none of its business
        CHECK(is_common_folder(USER_HOME) && is_common_folder("/") && !is_common_folder(d));
        CHECK(folder_size(d / "disc") == 4);
        fs::remove_all(d);
    }
    auto idle = [&](const char *box) { return [&m, box] { return !m.busy.count(box); }; };
    wait(1);
    CHECK(m.page() == string("empty"));
    shot("empty");
    for (auto n : {"office", "drawing"}) Box(n).create();
    m.refresh();
    CHECK(m.page() == string("main"));
    CHECK((m.rows == Args{"drawing", "office"}));
    CHECK(m.box && m.box->name == "drawing");

    pick(m.net, "off");         // settings are saved to the box shown, and only to it
    gtk_switch_set_active(GTK_SWITCH(m.sound), FALSE);
    gtk_switch_set_active(GTK_SWITCH(m.web), FALSE);
    pick(m.files, "folders");
    wait(0.5);
    Json c = Box("drawing").config();
    CHECK(c["network"].text == "off" && !c["sound"] && c["browser"].text == "off" && c["files"].text == "folders");
    gtk_list_box_select_row(GTK_LIST_BOX(m.list), gtk_list_box_get_row_at_index(GTK_LIST_BOX(m.list), 1));
    wait(0.5);
    CHECK(m.box->name == "office");
    CHECK(picked(m.net) == "internet" && picked(m.files) == "shared" && gtk_switch_get_active(GTK_SWITCH(m.sound)));
    CHECK(Box("office").config()["network"].text == "internet" && Box("drawing").config()["network"].text == "off");
    wait(3);
    CHECK(m.box->name == "office");         // refreshing does not jump to another one

    m.launch("Notepad", "notepad");
    CHECK(wait(60, [&] { return Box("office").running() && !m.busy.count("office"); }));
    wait(6);
    m.refresh();
    CHECK(gtk_widget_get_visible(m.stop_btn));
    shot("running");
    m.stop();
    CHECK(wait(30, idle("office")));
    CHECK(!Box("office").running() && !gtk_widget_get_visible(m.stop_btn));

    write_file(Box("office").home / "mark", "before");
    m.snapshot();
    CHECK(wait(30, idle("office")));
    write_file(Box("office").home / "mark", "after");
    m.undo();
    CHECK(wait(30, idle("office")));
    CHECK(content(Box("office")) == "before");
    m.remove();
    CHECK(wait(30, idle("office")));
    CHECK(!Box("office").exists() && m.rows == Args{"drawing"});

    // The New sandbox window: a bad name is explained, a good one makes the box and shows it.
    int step = 0;
    guint timer = g_timeout_add(400, [](gpointer d) -> gboolean {
        int &n = *(int *)d;
        GList *all = gtk_window_list_toplevels();
        for (GList *i = all; i; i = i->next) if (GTK_IS_DIALOG(i->data) && gtk_window_get_title(GTK_WINDOW(i->data)) == string("New sandbox") && n < 2) {
            gtk_entry_set_text(GTK_ENTRY(find(W(i->data), GTK_TYPE_ENTRY)), n++ ? "My Tools" : "b@d");
            shot(n == 1 ? "new" : "new-again");
            gtk_dialog_response(GTK_DIALOG(i->data), GTK_RESPONSE_OK);
            break;
        }
        g_list_free(all);
        return G_SOURCE_CONTINUE;
    }, &step);
    gtk_button_clicked(GTK_BUTTON(m.new_btn));
    g_source_remove(timer);
    CHECK(step == 2 && Box("my-tools").exists() && m.box->name == "my-tools");

    string exe = DATA.parent_path() / "My App 1.2.exe";
    write_file(exe, "MZ");
    auto d = m.open_program(exe);
    wait(1);
    CHECK(ticked(d->old) && picked(d->which) == "my-tools");       // suggests the sandbox being looked at
    CHECK(gtk_entry_get_text(GTK_ENTRY(d->name)) == string("my-app"));
    shot("dialog");
    gtk_widget_destroy(d->win);
    wait(0.5);
    CHECK(!d->open && m.page() == string("main"));      // closing it leaves the manager open
}

int main(int, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    if (env_or("WINBOX_MENU").empty()) {        // start over in a pretend home
        string t = "/tmp/winbox-test-XXXXXX", real = env_or("HOME") + "/.local/share/winbox/";
        if (!mkdtemp(t.data())) return 1;
        fs::create_directories(t + "/data");
        for (string n : {"runtime", "tools", "runners"}) if (there(real + n)) fs::create_symlink(real + n, t + "/data/" + n);
        int code = finish(start({argv[0]}, {.env = {{"WINBOX_DATA", t + "/data"}, {"WINBOX_SHARED", t + "/shared"}, {"WINBOX_MENU", t + "/menu"}}}));
        fs::remove_all(t);
        std::cerr << (code ? "FAILED" : "OK") << std::endl;
        return code;
    }
    gtk_init(nullptr, nullptr);
    GtkApplication *app = gtk_application_new("io.github.p96xl.WinboxTest", G_APPLICATION_NON_UNIQUE);
    g_application_register(G_APPLICATION(app), nullptr, nullptr);
    Manager m(app);
    m.assume_yes = true;
    try { test(m); } catch (const std::exception &e) { std::cerr << "FAILED: " << e.what() << std::endl; failed = true; }
    for (auto &b : all_boxes()) b.stop();
    gtk_widget_destroy(m.win);
    return failed;
}
