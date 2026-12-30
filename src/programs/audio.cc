/* Volume control: see audio.h. */
#include "audio.h"
#include "ui.h"

void Audio::start()
{
    ok = !which("pactl").empty();
    if (ok) { refresh(); subscribe(); }
}

void Audio::subscribe()
{
    Err e;
    sub = own(g_subprocess_new((GSubprocessFlags)(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE), &e, "pactl", "subscribe", nullptr));
    if (!sub.p) return;
    in = own(g_data_input_stream_new(g_subprocess_get_stdout_pipe(sub)));
    read_line();
}

void Audio::read_line()
{
    g_data_input_stream_read_line_async(in, G_PRIORITY_DEFAULT, nullptr, [](GObject *o, GAsyncResult *r, gpointer d) {
        Keep<Audio> me((Audio *)d);
        me->drop();                                                     // the reference the read held
        char *l = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(o), r, nullptr, nullptr);
        Str line = l ? l : "";
        bool ended = !l;
        g_free(l);
        if (me->closed) return;
        if (ended) {                                                    // the sound server restarted
            me->again = after_s(5, [me] { me->again = 0; me->subscribe(); me->refresh_soon(); });
            return;
        }
        if (has(line, "sink") || has(line, "server") || has(line, "source")) me->refresh_soon();
        me->read_line();
    }, this);
    hold();
}

void Audio::close()
{
    closed = true; heard = nullptr;
    ::stop(timer); ::stop(again);
    if (sub.p) g_subprocess_force_exit(sub);
}

void Audio::refresh_soon() { if (!timer && !closed) timer = after(50, [me = Keep<Audio>(this)] { me->timer = 0; me->refresh(); }); }

void Audio::refresh()
{
    run_async({ "pactl", "-f", "json", "info" }, [me = Keep<Audio>(this)](int, Str out, Str) {
        Json i;
        try { i = Json::parse(out); } catch (const Trouble &) { me->sinks.clear(); me->tell(); return; }
        me->standard_sink = i["default_sink_name"].text(); me->standard_source = i["default_source_name"].text();
        run_async({ "pactl", "-f", "json", "list", "sinks" }, [me](int, Str o, Str) { me->list(o, true); });
        run_async({ "pactl", "-f", "json", "list", "sources" }, [me](int, Str o, Str) { me->list(o, false); });
    });
}

void Audio::list(const Str &out, bool sink)
{
    Json items;
    try { items = Json::parse(out); } catch (const Trouble &) { return; }
    Vec<std::pair<Str, Str>> found;
    for (auto &s : items.list) {
        Str name = s["name"].text(), title = s["description"].text();
        if (!sink && name.ends_with(".monitor")) continue;
        found.emplace_back(name, title.empty() ? name : title);
        if (name == (sink ? standard_sink : standard_source)) {
            int pct = 0;
            for (auto &c : s["volume"].dict) pct = std::max(pct, atoi(c.second["value_percent"].text().c_str()));
            (sink ? volume : input_volume) = pct;
            (sink ? muted : input_muted) = s["mute"].truth();
        }
    }
    (sink ? sinks : sources) = found;
    tell();
}

void Audio::set(int pct, bool source)
{
    pct = std::clamp(pct, 0, 100);
    if (source) input_volume = pct;
    else { volume = pct; if (muted && pct) mute(false); }
    run_async({ "pactl", source ? "set-source-volume" : "set-sink-volume", source ? "@DEFAULT_SOURCE@" : "@DEFAULT_SINK@", fmt("%d%%", pct) });
    tell();
}

void Audio::mute(bool on, bool source)
{
    (source ? input_muted : muted) = on;
    run_async({ "pactl", source ? "set-source-mute" : "set-sink-mute", source ? "@DEFAULT_SOURCE@" : "@DEFAULT_SINK@", on ? "1" : "0" });
    tell();
}

void Audio::choose(const Str &name, bool source)
{
    run_async({ "pactl", source ? "set-default-source" : "set-default-sink", name }, [me = Keep<Audio>(this)](int, Str, Str) { if (!me->closed) me->refresh(); });
}
