/* Network: what is connected, joining Wi-Fi, and addresses set by hand. */
#include "preferences.h"
#include "netman.h"

namespace prefs {
static const std::map<Str, Str> KIND = { { "wifi", "Wi-Fi" }, { "ethernet", "Ethernet" }, { "gsm", "Mobile" }, { "wireguard", "WireGuard VPN" }, { "tun", "VPN" }, { "bridge", "Bridge" }, { "bluetooth", "Bluetooth" } };
static Str kind(const Str &k) { auto i = KIND.find(k); return i == KIND.end() ? k : i->second; }
static bool ipv4(const Str &s) { auto a = own(g_inet_address_new_from_string(s.c_str())); return a.p && g_inet_address_get_family(a) == G_SOCKET_FAMILY_IPV4; }
static bool ipv4_net(const Str &s)
{
    Parts p = partition(s, "/");
    if (!ipv4(p.a)) return false;
    auto n = to_int(p.b);
    return (n && *n >= 0 && *n <= 32) || ipv4(p.b);
}

struct Network : Pane {
    Vec<Strs> devs;                                 // device, type, state, connection
    Strs cur;
    Str uuid;
    guint timer = 0;
    bool own_change = false;
    GtkWidget *pick, *tabs, *switcher, *info, *lamp, *toggle, *radio, *wtree, *method, *apply_ip, *wifi_page;
    Ref<GtkListStore> nets, vpns;
    std::map<Str, GtkWidget *> f;

    void build() override
    {
        if (!netman::have()) {
            add(label("These settings need the package network-manager. Until then your addresses are:", "", { .wrap = true }));
            Strs l;
            for (auto &x : lines_of(asked({ "ip", "-brief", "address" }))) l.push_back(strip(x));
            add(label(l.empty() ? "none" : join("\n", l), "aqua-small", { .select = true }));
            return;
        }
        pick = gtk_combo_box_text_new(); on(pick, "changed", [this] { chosen(); });
        add(hbox({ nullptr, label("Configure:"), pick, nullptr }));
        tabs = mk(GTK_TYPE_STACK, { { "vhomogeneous", false } });
        switcher = mk(GTK_TYPE_STACK_SWITCHER, { { "stack", tabs }, { "halign", GTK_ALIGN_CENTER } });
        add(switcher); add(tabs, true);
        auto page = [this](GtkWidget *x, const char *name, const char *title) { gtk_stack_add_titled(GTK_STACK(tabs), x, name, title); };
        page(status_tab(), "status", "Status"); page(wifi_page = wifi_tab(), "wifi", "Wi-Fi"); page(ip_tab(), "ip", "TCP/IP"); page(vpn_tab(), "vpn", "VPN");
        Kids k{ label("Computer name:"), strong(host_name()), button("Change…", [this] { rename(); }), nullptr };
        if (!which("nm-connection-editor").empty()) k.push_back(button("Edit Connections…", [] { spawn({ "nm-connection-editor" }); }));
        add(hbox(k));
        load();
        timer = after_s(6, [this] { load(); return true; });
    }
    void closed() override { ::stop(timer); }
    void load()
    {
        netman::devices([me = Keep<Network>(this)](Vec<Strs> rows) {
            if (me->gone) return;
            Vec<Strs> fresh;
            for (auto &r : rows) if (r[2] != "unmanaged") fresh.push_back(r);
            if (fresh == me->devs) { me->details(); return; }
            Str keep = combo_id(me->pick), first;
            me->devs = fresh; combo_clear(me->pick);
            for (auto &d : fresh) {
                combo_add(me->pick, d[0], kind(d[1]) + " (" + d[0] + ")");
                if (first.empty() && d[2].starts_with("connected") && (d[1] == "wifi" || d[1] == "ethernet")) first = d[0];
            }
            if (!set_id(me->pick, keep.empty() ? first : keep)) gtk_combo_box_set_active(GTK_COMBO_BOX(me->pick), 0);
        });
    }
    void chosen()
    {
        Str id = combo_id(pick);
        cur.clear();
        for (auto &d : devs) if (d[0] == id) { cur = d; break; }
        if (cur.empty()) return;
        gtk_widget_set_visible(wifi_page, cur[1] == "wifi");
        gtk_stack_set_visible_child_name(GTK_STACK(tabs), "status"); details(); load_ip();
        if (cur[1] == "wifi") scan(false);
    }

    /* --- status */
    GtkWidget *status_tab()
    {
        info = label("", "", { .wrap = true, .select = true, .max = 64 }); gtk_widget_set_can_focus(info, false);
        lamp = gtk_drawing_area_new(); size(lamp, 16, 16); gtk_widget_set_valign(lamp, GTK_ALIGN_START); gtk_widget_set_margin_top(lamp, 2);
        on(lamp, "draw", [this](GtkWidget *, cairo_t *cr) { draw_lamp(cr); });
        toggle = button("Disconnect", [this] { flip(); });
        GtkWidget *v = vbox({ hbox({ lamp, X(info) }, { .spacing = 10 }), hbox({ nullptr, toggle }) }, { .spacing = 10, .margin = 8 }); size(v, 500, 190);
        return v;
    }
    void draw_lamp(cairo_t *cr)
    {
        Str st = cur.empty() ? "" : cur[2];
        cairo_arc(cr, 8, 8, 5.5, 0, 7);
        rgb(cr, st.starts_with("connected") ? RGB{ .25, .75, .25 } : st.starts_with("connecting") ? RGB{ .95, .75, .15 } : RGB{ .85, .25, .2 });
        cairo_fill_preserve(cr); cairo_set_source_rgba(cr, 0, 0, 0, .45); cairo_set_line_width(cr, 1); cairo_stroke(cr);
    }
    void details()
    {
        if (cur.empty()) { set_label(info, "There is no network device."); return; }
        for (auto &d : devs) if (d[0] == cur[0]) { cur = d; break; }
        Str dev = cur[0], k = cur[1], st = cur[2], con = cur[3];
        gtk_widget_queue_draw(lamp);
        bool on = st.starts_with("connected");
        gtk_button_set_label(GTK_BUTTON(toggle), on ? "Disconnect" : "Connect"); sensitive(toggle, (k == "wifi" || k == "ethernet") && st != "unavailable");
        run_async({ "nmcli", "-t", "-f", "GENERAL,IP4,IP6", "dev", "show", dev }, [me = Keep<Network>(this), dev, k, st, con, on](int, Str out, Str) {
            if (me->gone || me->cur.empty() || me->cur[0] != dev) return;
            static const Re index("\\[\\d+\\]");
            std::map<Str, Strs> f;
            for (auto &l : lines_of(out)) {
                if (!has(l, ":")) continue;
                Strs p = netman::split_terse(l);
                f[index.sub(p[0], "")].push_back(join(":", Strs(p.begin() + 1, p.end())));
            }
            Str what = st == "unavailable" ? "off, or no cable is plugged in" : st == "disconnected" ? "not connected" : st;
            Vec<std::pair<Str, Str>> rows = { { "", kind(k) + " is " + what + "." } };
            if (on) {
                Strs dns = f["IP4.DNS"], v6;
                dns.insert(dns.end(), f["IP6.DNS"].begin(), f["IP6.DNS"].end());
                for (auto &a : f["IP6.ADDRESS"]) if (!a.starts_with("fe80")) v6.push_back(a);
                for (auto &r : Vec<std::pair<Str, Str>>{ { "Connection", con }, { "Address", join(", ", f["IP4.ADDRESS"]) }, { "Router", join(", ", f["IP4.GATEWAY"]) }, { "Name servers", join(", ", dns) }, { "IPv6 address", join("\n", v6) } }) rows.push_back(r);
            }
            rows.emplace_back("Hardware address", join(", ", f["GENERAL.HWADDR"]));
            Strs text;
            for (auto &[a, b] : rows) if (!b.empty() && b != "--") text.push_back((a.empty() ? "" : a + ":  ") + b);
            set_label(me->info, join("\n", text));
        });
    }
    netman::Ran after_change()
    {
        return [me = Keep<Network>(this)](int st, Str out, Str err) {
            if (me->gone) return;
            if (st) alert(me->win, "That did not work.", cut(strip(err.empty() ? out : err), 0, 300));
            me->load();
        };
    }
    void flip() { if (!cur.empty()) netman::change({ "--wait", "20", "dev", cur[2].starts_with("connected") ? "disconnect" : "connect", cur[0] }, after_change()); }

    /* --- Wi-Fi */
    GtkWidget *wifi_tab()
    {
        radio = gtk_check_button_new_with_label("Wi-Fi is on");
        on(radio, "toggled", [this] {
            if (own_change) return;
            netman::change({ "radio", "wifi", active(radio) ? "on" : "off" }, [me = Keep<Network>(this)](int, Str, Str) { after(1500, [me] { if (!me->gone) me->scan(true); }); });
        });
        nets = own(gtk_list_store_new(4, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING));         // in use, name, bars, security
        wtree = tree(nets);
        for (auto [c, width] : { std::pair{ 0, 26 }, { 1, 260 }, { 2, 60 }, { 3, 100 } }) {
            GtkTreeViewColumn *col = column(wtree, "", c, { { "ellipsize", PANGO_ELLIPSIZE_END } });
            gtk_tree_view_column_set_sizing(col, GTK_TREE_VIEW_COLUMN_FIXED); gtk_tree_view_column_set_fixed_width(col, width); gtk_tree_view_column_set_expand(col, c == 1);
        }
        on(wtree, "row-activated", [this] { join_network(); });
        GtkWidget *s = framed(wtree, 480, 160);
        return vbox({ radio, X(s), hbox({ button("Rescan", [this] { scan(true); }), button("Forget", [this] { forget(); }), nullptr, button("Join", [this] { join_network(); }) }) }, { .spacing = 8, .margin = 8 });
    }
    void scan(bool fresh)
    {
        netman::radio([me = Keep<Network>(this)](bool on) { if (me->gone) return; me->own_change = true; set_active(me->radio, on); me->own_change = false; });
        netman::networks([me = Keep<Network>(this)](Vec<netman::Net> rows) {
            if (me->gone) return;
            gtk_list_store_clear(me->nets);
            for (auto &n : rows)
                gtk_list_store_insert_with_values(me->nets, nullptr, -1, 0, n.used ? "✓" : "", 1, n.name.c_str(), 2, netman::bars(n.signal).c_str(), 3, n.security == "--" ? "" : n.security.c_str(), -1);
        }, fresh);
    }
    std::optional<std::pair<Str, Str>> ssid()
    {
        GtkTreeIter i;
        if (!selected(wtree, &i)) return std::nullopt;
        auto *m = GTK_TREE_MODEL(nets.p);
        return std::pair{ cell_text(m, &i, 1), cell_text(m, &i, 3) };
    }
    void join_network()
    {
        auto n = ssid();
        if (!n) return;
        netman::join(win->w, n->first, n->second, [me = Keep<Network>(this), name = n->first](Str problem) {
            if (me->gone) return;
            if (!problem.empty()) alert(me->win, "“" + name + "” could not be joined.", problem);
            me->load(); me->scan(false);
        });
    }
    void forget()
    {
        auto n = ssid();
        if (!n) return;
        alert(win, "Do you want to forget the network “" + n->first + "”?", "You will need its password to join again.", { .buttons = { "Cancel", "Forget" } },
              [me = Keep<Network>(this), name = n->first](Str b) { if (b == "Forget") netman::change({ "connection", "delete", "id", name }, me->after_change()); });
    }

    /* --- addresses */
    GtkWidget *ip_tab()
    {
        method = combo({ { "auto", "Using DHCP" }, { "manual", "Manually" }, { "disabled", "Off" } });
        for (auto *k : { "addresses", "gateway", "dns" }) f[k] = mk(GTK_TYPE_ENTRY, { { "width-chars", 26 } });
        GtkWidget *g = mk(GTK_TYPE_GRID, { { "column-spacing", 10 }, { "row-spacing", 8 }, { "halign", GTK_ALIGN_CENTER } });
        gtk_grid_attach(GTK_GRID(g), label("Configure IPv4:", "", { .x = 1 }), 0, 0, 1, 1); gtk_grid_attach(GTK_GRID(g), method, 1, 0, 1, 1);
        int n = 1;
        for (auto &[k, t] : { std::pair{ "addresses", "Address:" }, { "gateway", "Router:" }, { "dns", "Name servers:" } }) { gtk_grid_attach(GTK_GRID(g), label(t, "", { .x = 1 }), 0, n, 1, 1); gtk_grid_attach(GTK_GRID(g), f[k], 1, n++, 1, 1); }
        gtk_grid_attach(GTK_GRID(g), note("Write the address with its network size, such as 192.168.1.20/24. Separate name servers with commas.", 46), 1, 4, 1, 1);
        on(method, "changed", [this] { sense(); }); apply_ip = button("Apply Now", [this] { set_ip(); });
        return vbox({ g, hbox({ nullptr, apply_ip }) }, { .spacing = 10, .margin = 8 });
    }
    void sense()
    {
        Str m = combo_id(method);
        for (auto *k : { "addresses", "gateway" }) sensitive(f[k], m == "manual");
        sensitive(f["dns"], m != "disabled"); gtk_entry_set_placeholder_text(GTK_ENTRY(f["dns"]), m == "auto" ? "Automatic" : "");
    }
    void load_ip()
    {
        Str con = cur.empty() ? "" : cur[3];
        sensitive(apply_ip, !con.empty() && con != "--");
        if (con.empty() || con == "--") { set_id(method, "auto"); for (auto &[k, e] : f) set_entry(e, ""); sense(); return; }
        run_async({ "nmcli", "-t", "-f", "connection.uuid,ipv4.method,ipv4.addresses,ipv4.gateway,ipv4.dns", "connection", "show", "id", con }, [me = Keep<Network>(this)](int, Str out, Str) {
            if (me->gone) return;
            std::map<Str, Str> got;
            for (auto &p : netman::rows(out, 2)) got[p[0]] = join(":", Strs(p.begin() + 1, p.end()));
            me->uuid = got["connection.uuid"];
            if (!set_id(me->method, got["ipv4.method"])) set_id(me->method, "auto");
            for (auto &[k, e] : me->f) { Str v = got["ipv4." + k]; set_entry(e, v == "--" ? "" : v); }
            me->sense();
        });
    }
    void set_ip()
    {
        Str m = combo_id(method), addresses, gateway, dns;
        addresses = swap_all(entry_text(f["addresses"]), " ", ""); gateway = swap_all(entry_text(f["gateway"]), " ", ""); dns = swap_all(entry_text(f["dns"]), " ", "");
        Str wrong;
        if (m == "manual") {
            if (!has(addresses, "/")) wrong = "The address needs its network size, such as /24.";
            else {
                for (auto &x : split(addresses, ",")) if (!ipv4_net(x) && wrong.empty()) wrong = repr(x) + " is not an IPv4 address";
                if (wrong.empty() && !gateway.empty() && !ipv4(gateway)) wrong = repr(gateway) + " is not an IPv4 address";
            }
        }
        if (m != "disabled") for (auto &x : split(dns, ",")) if (!x.empty() && !ipv4(x) && wrong.empty()) wrong = repr(x) + " is not an IPv4 address";
        if (!wrong.empty()) { alert(win, "Please check the addresses.", wrong); return; }
        if (uuid.empty()) return;
        Strs a = { "connection", "modify", "uuid", uuid, "ipv4.method", m, "ipv4.addresses", m == "manual" ? addresses : "", "ipv4.gateway", m == "manual" ? gateway : "", "ipv4.dns", m != "disabled" ? dns : "", "ipv4.ignore-auto-dns", !dns.empty() && m == "auto" ? "yes" : "no" };
        netman::change(a, [me = Keep<Network>(this), id = uuid](int st, Str o, Str e) {
            if (me->gone) return;
            if (st) me->after_change()(st, o, e);
            else netman::change({ "--wait", "30", "connection", "up", "uuid", id }, me->after_change());
        });
    }

    /* --- VPN */
    GtkWidget *vpn_tab()
    {
        vpns = own(gtk_list_store_new(3, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING));
        GtkWidget *t = tree(vpns);
        for (int c : { 0, 1 }) column(t, "", c, { { "xpad", 6 } });
        GtkWidget *s = framed(t, 480, 150);
        auto up_down = [this, t] {
            GtkTreeIter i;
            if (!selected(t, &i)) return;
            auto *m = GTK_TREE_MODEL(vpns.p);
            netman::change({ "--wait", "30", "connection", cell_text(m, &i, 0).empty() ? "up" : "down", "uuid", cell_text(m, &i, 2) }, both());
        };
        auto bring = [this] {
            file_dialog(win, { .save = false, .title = "", .folder = "", .name = "", .folders = false, .filters = { { "VPN settings", { "*.ovpn", "*.conf" } } } },
                        [me = Keep<Network>(this)](Str p) { netman::change({ "connection", "import", "type", p.ends_with(".conf") ? "wireguard" : "openvpn", "file", p }, me->both()); });
        };
        load_vpn();
        return vbox({ X(s), hbox({ button("Import…", bring), nullptr, button("Connect or Disconnect", up_down) }) }, { .spacing = 8, .margin = 8 });
    }
    netman::Ran both()
    {
        return [me = Keep<Network>(this)](int st, Str o, Str e) { me->after_change()(st, o, e); if (!me->gone) me->load_vpn(); };
    }
    void load_vpn()
    {
        run_async({ "nmcli", "-t", "-f", "NAME,UUID,TYPE,ACTIVE", "connection", "show" }, [me = Keep<Network>(this)](int, Str out, Str) {
            if (me->gone) return;
            gtk_list_store_clear(me->vpns);
            for (auto &p : netman::rows(out, 4)) if (p[2] == "vpn" || p[2] == "wireguard") gtk_list_store_insert_with_values(me->vpns, nullptr, -1, 0, p[3] == "yes" ? "✓" : "", 1, p[0].c_str(), 2, p[1].c_str(), -1);
        });
    }
    void rename()
    {
        ask_text(win, "Name of this computer on the network:", { .value = host_name(), .ok = "Change", .secret = false, .detail = "Letters, digits and hyphens." }, [me = Keep<Network>(this)](Str typed) {
            Str t = name_typed(typed);
            if (!t.empty() && t != host_name()) system({ "hostnamectl", "set-hostname", t }, [me](int st, Str, Str e) { if (st && !me->gone) alert(me->win, "The name could not be changed.", e); });
        });
    }
};

Infos network_panes() { return { { "network", "Network", "pref-network", "wifi wireless ethernet vpn ip address proxy", make<Network> } }; }
}
