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
    {   // causes in plain words
        Args p = problems("0154:err:module:import_dll Library MSVCP140.dll (which is needed by L\"C:\\\\a\\\\app.exe\") not found\n"
                          "0154:err:module:loader_init Importing dlls for L\"C:\\\\a\\\\app.exe\" failed, status c0000135\n");
        CHECK(p.size() == 1 && p[0].find("app.exe needs Microsoft Visual C++ 2015-2022, which isn't in this sandbox yet") == 0);
        p = problems("Unhandled exception: page fault on write access\nBacktrace:\n=>0 0x006ffffd58101b in badprog (+0x101b) (0x000000014ffef0)\n");
        CHECK(p.size() == 1 && p[0].find("badprog") != string::npos);
        CHECK(problems("winbox: @1 ended 67 a.msi\n").size() == 1 && problems("winbox: @1 ended 67 a.exe\nwinbox: @1 ended 0 a.msi\n").empty());
        // there every time, and optional parts that are missing: no reason to worry anyone
        CHECK(problems("00a4:err:ntoskrnl:ZwLoadDriver failed to create driver L\"\\\\Services\\\\winebth\": c0000142\n0154:err:module:import_dll Library x.dll (which is needed by L\"C:\\\\plugin.dll\") not found\n").empty());
    }
    {   // reports get shared
        string s = without_secrets("to some.one@example.com access_token=abcdefghijkl123 http://x/?code=Zx81234567&a=1 \"refresh_token\":\"qwertyuiop12\" eyJhbGciOiJIUzI1NiJ9.abc.def error code 1603 " + (USER_HOME / "x").string());
        for (auto bad : {"some.one", "abcdefghijkl", "Zx8123", "qwerty", "eyJ"}) CHECK(s.find(bad) == string::npos);
        CHECK(s.find("error code 1603") != string::npos && s.find("~/x") != string::npos);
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
    gtk_stack_set_visible_child_name(GTK_STACK(m.tabs), "problems");
    CHECK(wait(15, [&] { return m.report_text.find("notepad started") != string::npos; }));
    CHECK(gtk_label_get_text(GTK_LABEL(m.causes)) == string("Winbox found no known problem since this sandbox last started. If a program did fail, the details below may say why."));
    shot("problems");
    gtk_stack_set_visible_child_name(GTK_STACK(m.tabs), "apps");
    m.stop();
    CHECK(wait(30, idle("office")));
    CHECK(!Box("office").running() && !gtk_widget_get_visible(m.stop_btn));
    // the open page follows the log by itself, and leaves alone what is marked in it
    auto shown = [&] {
        GtkTextBuffer *t = gtk_text_view_get_buffer(GTK_TEXT_VIEW(m.details));
        GtkTextIter i, j;
        gtk_text_buffer_get_bounds(t, &i, &j);
        gchar *c = gtk_text_buffer_get_text(t, &i, &j, TRUE);
        string s = c; g_free(c);
        return s;
    };
    gtk_stack_set_visible_child_name(GTK_STACK(m.tabs), "problems");
    string lines;
    for (int i = 0; i < 80; i++) lines += "line " + std::to_string(i) + " \u00e4\n";
    write_file(Box("office").log, "winbox: @1798594000 started a.exe\n" + lines);
    CHECK(wait(15, [&] { return shown().find("line 79") != string::npos; }));
    {
        GtkTextBuffer *t = gtk_text_view_get_buffer(GTK_TEXT_VIEW(m.details));
        GtkAdjustment *v = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(m.details));
        GtkTextIter i, j;
        gtk_text_buffer_get_start_iter(t, &i);
        CHECK(gtk_text_iter_forward_search(&i, "line 40", GTK_TEXT_SEARCH_TEXT_ONLY, &i, &j, nullptr));
        gtk_text_buffer_select_range(t, &i, &j);
        wait(0.5);
        gtk_adjustment_set_value(v, 300);
        wait(0.5);
        write_file(Box("office").log, "winbox: @1798594000 started a.exe\n" + lines + "line 80\nwinbox: @1798594001 ended 0 a.exe\n");
        CHECK(wait(15, [&] { return shown().find("line 80") != string::npos; }));
        CHECK(shown() == m.details_text && shown().find("a.exe ended normally") != string::npos);
        wait(0.5);
        if (std::abs(gtk_adjustment_get_value(v) - 300) >= 60) std::cerr << "moved to " << gtk_adjustment_get_value(v) << std::endl, failed = true;
        CHECK(gtk_text_buffer_get_selection_bounds(t, &i, &j));
        gchar *c = gtk_text_buffer_get_text(t, &i, &j, TRUE);
        CHECK(c == string("line 40"));
        g_free(c);
        gtk_adjustment_set_value(v, gtk_adjustment_get_upper(v));
        wait(0.5);
        write_file(Box("office").log, "winbox: @1798594000 started a.exe\n" + lines + "line 80\nwinbox: @1798594001 ended 0 a.exe\n" + lines + "the end\n");
        CHECK(wait(15, [&] { return shown().find("the end") != string::npos; }));
        wait(1);
        if (gtk_adjustment_get_value(v) + gtk_adjustment_get_page_size(v) < gtk_adjustment_get_upper(v) - 30)
            std::cerr << "at " << gtk_adjustment_get_value(v) << " of " << gtk_adjustment_get_upper(v) << ", page " << gtk_adjustment_get_page_size(v) << std::endl, failed = true;
    }
    // a missing part of Microsoft's: offered with a button, which goes away once it is there
    CHECK(!gtk_widget_get_visible(m.add_parts));
    int wide, wide2, tall;
    gtk_window_get_size(GTK_WINDOW(m.win), &wide, &tall);
    write_file(Box("office").log, "winbox: @1798594000 started a.exe\nhttps://aka.ms/dotnet-core-applaunch?missing_runtime=true&arch=x64&apphost_version=8.0.15\nimport_dll Library MFC140U.dll (which is needed by L\"X:\\\\b.exe\") not found\nImporting dlls for L\"X:\\\\b.exe\" failed\n");
    CHECK(wait(15, [&] { return gtk_widget_get_visible(m.add_parts); }));
    CHECK(gtk_button_get_label(GTK_BUTTON(m.add_parts)) == string("Add .NET 8 and Visual C++ 2015-2022"));
    gtk_window_get_size(GTK_WINDOW(m.win), &wide2, &tall);
    CHECK(wide == wide2);
    shot("parts");
    const fs::path disk = Box("office").home / "prefix/pfx/drive_c";
    fs::create_directories(disk / "Program Files/dotnet/shared/Microsoft.WindowsDesktop.App/8.0.1");
    for (auto d : {"system32", "syswow64"}) { fs::create_directories(disk / "windows" / d); write_file(disk / "windows" / d / "mfc140.dll", ""); }
    write_file(Box("office").log, read_file(Box("office").log) + "x\n");
    CHECK(wait(15, [&] { return !gtk_widget_get_visible(m.add_parts); }));
    int before, after, high;
    gtk_window_get_size(GTK_WINDOW(m.win), &before, &high);
    write_file(Box("office").log, "winbox: @1798594000 started setup.exe\n" + string(3000, 'x') + "\n" + string(300, 'y') + " several words " + string(300, 'z') + "\n0154:err:module:import_dll Library needed.dll (which is needed by L\"X:\\\\setup.exe\") not found\n"
               "0154:err:module:loader_init Importing dlls for L\"X:\\\\setup.exe\" failed, status c0000135\nwinbox: @1798594001 ended 53 setup.exe\n");
    gtk_stack_set_visible_child_name(GTK_STACK(m.tabs), "problems");
    CHECK(wait(15, [&] { return string(gtk_label_get_text(GTK_LABEL(m.causes))).find("setup.exe could not start: the file needed.dll is missing") != string::npos; }));
    wait(0.5);
    gtk_window_get_size(GTK_WINDOW(m.win), &after, &high);
    CHECK(after == before);         // long lines must not make the window wider
    set_text(m.causes, "The program's own log says: " + string(400, 'w'));
    wait(0.5);
    gtk_window_get_size(GTK_WINDOW(m.win), &after, &high);
    CHECK(after == before);
    for (int w : {1200, 880, 1100, before}) {      // wider and narrower again, at once
        gtk_window_resize(GTK_WINDOW(m.win), w, high);
        wait(0.4);
        gtk_window_get_size(GTK_WINDOW(m.win), &after, &high);
        CHECK(after == w);
    }
    shot("problems2");
    gtk_stack_set_visible_child_name(GTK_STACK(m.tabs), "apps");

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
