// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the machine's small libraries, as the host stands in for them. See
// spike3_hle_libs.h

#include "spike3_hle_libs.h"

#include <cstring>
#include <map>
#include <set>

namespace {

// libnl's errno answers: no network, no netlink family
constexpr int32_t NL_ENOENT = -2, NL_ECONNREFUSED = -111;
// curl's CURLcode
constexpr int32_t CURLE_OK = 0, CURLE_COULDNT_CONNECT = 7;

} // anonymous namespace

struct spike3_small_libs::impl
{
	using call = spike3_hle::call;

	struct loop { bool quit = false; };
	struct thread { uint64_t func = 0, data = 0, result = 0; uint32_t tid = 0; bool done = false, started = false; };

	std::map<uint64_t, loop> loops;        // guest loop object -> its state
	std::map<uint64_t, thread> threads;    // guest GThread object -> its state
	std::set<std::string> noted;
	std::function<void (const std::string &)> log_fn;
	std::vector<std::pair<std::string, spike3_hle::handler>> glib, gpiod, gst, nl, nl_genl, curl;

	void log(const std::string &line) const { if (log_fn) log_fn(line); }
	void note(const std::string &line)
	{
		if (noted.insert(line).second) log("hle: " + line);
	}
	// the gpiod line's offset, stored in its guest object
	static unsigned line_of(call &c)
	{
		uint32_t v = 0;
		if (c.x(0)) c.mem().get(c.x(0), v);
		return v;
	}

	// A guest thread for g_thread_new: the game's own pthread_create of glibc, running the stub of
	// __spike3_thread_start (a function of the libglib stand-in the game never calls itself); then is
	// told whether it started
	void start_thread(call &c, uint64_t obj, std::function<void (call &, bool)> then)
	{
		uint64_t create = 0;
		for (const char *path : { "/usr/lib/libc.so.6", "/lib/libc.so.6", "/usr/lib64/libc.so.6", "/lib64/libc.so.6", "/usr/lib/aarch64-linux-gnu/libc.so.6" }) {
			create = c.hle().guest_function(path, "pthread_create");
			if (create) break;
		}
		const uint64_t entry = c.hle().address_of("__spike3_thread_start");
		if (!create || !entry) {
			note("glib: g_thread_new has no pthread_create to start a thread with; the thread is not run");
			threads[obj].done = true;
			then(c, false);
			return;
		}
		const uint64_t handle = c.hle().alloc(64, 8);
		c.call_guest(create, { handle, 0, entry, obj }, [this, obj, then](call &c) {
			const bool ok = c.result() == 0;
			if (!ok) {
				log("hle: glib: the program's pthread_create refused the thread (" + std::to_string(int64_t(c.result())) + ")");
				threads[obj].done = true;
			}
			then(c, ok);
		});
	}
};

spike3_small_libs::spike3_small_libs() : m_impl(std::make_unique<impl>()) {}
spike3_small_libs::~spike3_small_libs() = default;

void spike3_small_libs::start(std::function<void (const std::string &)> log)
{
	impl &s = *m_impl;
	using call = spike3_hle::call;
	s.log_fn = std::move(log);
	s.loops.clear();
	s.threads.clear();
	s.noted.clear();

	// ---- GLib: threads and the main loop
	s.glib = {
		{ "g_thread_new", [&s](call &c) {
			// (const gchar *name, GThreadFunc func, gpointer data) -> GThread *
			const uint64_t obj = c.hle().alloc(32, 8);
			impl::thread t;
			t.func = c.x(1); t.data = c.x(2);
			s.threads[obj] = t;
			s.start_thread(c, obj, [obj](call &c, bool ok) { c.ret(ok ? obj : 0); });
		} },
		{ "__spike3_thread_start", [&s](call &c) {
			// the thread's start routine: x0 is the GThread object (g_thread_new's)
			const uint64_t obj = c.x(0);
			auto it = s.threads.find(obj);
			if (it == s.threads.end()) { c.ret(0); return; }
			it->second.tid = c.tid();
			it->second.started = true;
			const uint64_t fn = it->second.func, data = it->second.data;
			c.call_guest(fn, { data }, [&s, obj](call &c) {
				auto it = s.threads.find(obj);
				if (it != s.threads.end() && !it->second.done) { it->second.result = c.result(); it->second.done = true; }
				c.ret(c.result());
			});
		} },
		{ "g_thread_exit", [&s](call &c) {
			// the calling thread ends with retval
			for (auto &t : s.threads)
				if (t.second.started && t.second.tid == c.tid() && !t.second.done) { t.second.result = c.x(0); t.second.done = true; }
			c.ret(0);
		} },
		{ "g_thread_join", [&s](call &c) {
			// waits (in emulated time) for the thread's function to return, then gives its value
			auto it = s.threads.find(c.x(0));
			if (it == s.threads.end()) { c.ret(0); return; }
			if (!it->second.done) { c.wait_until(c.now_ns() + 1000000, true); return; }
			c.ret(it->second.result);
		} },
		{ "g_main_loop_new", [&s](call &c) {
			// (GMainContext *context, gboolean is_running) -> GMainLoop *
			const uint64_t obj = c.hle().alloc(16, 8);
			s.loops[obj] = impl::loop();
			c.ret(obj);
		} },
		{ "g_main_loop_run", [&s](call &c) {
			// nothing feeds the loop here: it waits for its quit in emulated time
			auto it = s.loops.find(c.x(0));
			if (it == s.loops.end() || it->second.quit) { c.ret(0); return; }
			c.wait_until(c.now_ns() + 10000000, true);
		} },
		{ "g_main_loop_quit", [&s](call &c) {
			auto it = s.loops.find(c.x(0));
			if (it != s.loops.end()) it->second.quit = true;
			c.ret(0);
		} },
		{ "g_main_loop_unref", [&s](call &c) { s.loops.erase(c.x(0)); c.ret(0); } },
	};

	// ---- gpiod: the amplifier's enable lines (gpiochip1 lines 3 and 7): accepted, the outputs set as asked
	s.gpiod = {
		{ "gpiod_chip_open_by_name", [&s](call &c) {
			// (const char *name) -> struct gpiod_chip *
			s.note("gpiod_chip_open_by_name(\"" + c.str(0) + "\") - the outputs are accepted");
			c.ret(c.hle().alloc(64, 16));
		} },
		{ "gpiod_chip_close", [](call &c) { c.ret(0); } },
		{ "gpiod_chip_get_line", [&s](call &c) {
			// (struct gpiod_chip *chip, unsigned int offset) -> struct gpiod_line *
			if (!c.x(0)) { c.ret(0); return; }
			s.note("gpiod_chip_get_line(gpiochip1, " + std::to_string(c.x(1)) + ")");
			const uint64_t line = c.hle().alloc(32, 8);
			c.mem().put<uint32_t>(line, uint32_t(c.x(1)));
			c.ret(line);
		} },
		{ "gpiod_line_request_output", [&s](call &c) {
			// (struct gpiod_line *line, const char *consumer, int default_val)
			s.note("gpiod line " + std::to_string(impl::line_of(c)) + " requested output: " + c.str(1) + ", default " + std::to_string(int(int32_t(c.x(2)))) + (c.x(2) ? " high" : " low"));
			c.ret(0);
		} },
		{ "gpiod_line_request_input_flags", [&s](call &c) {
			// (struct gpiod_line *line, const char *consumer, int flags)
			s.note("gpiod line " + std::to_string(impl::line_of(c)) + " requested input: " + c.str(1) + " flags " + std::to_string(c.x(2)));
			c.ret(0);
		} },
		{ "gpiod_line_set_value", [&s](call &c) {
			s.note("gpiod line " + std::to_string(impl::line_of(c)) + (c.x(1) ? " high" : " low"));
			c.ret(0);
		} },
		{ "gpiod_line_get_value", [](call &c) { c.ret(0); } },
		{ "gpiod_line_release", [](call &c) { c.ret(0); } },
	};

	// ---- GStreamer's two calls: initialise (success) and shut down
	s.gst = {
		{ "gst_init_check", [](call &c) {
			// (int *argc, char ***argv, GError **error) -> gboolean
			c.ret(1);
		} },
		{ "gst_deinit", [](call &c) { c.ret(0); } },
	};

	// ---- libnl and libnl-genl: netlink to the Wi-Fi; there is no network (and no socket to act on)
	s.nl = {
		{ "nl_socket_alloc", [](call &c) { c.ret(c.hle().alloc(64, 16)); } },
		{ "nl_socket_free", [](call &c) { c.ret(0); } },
		{ "nl_close", [](call &c) { c.ret(0); } },
		{ "nl_cb_alloc", [](call &c) { c.ret(c.hle().alloc(32, 16)); } },
		{ "nl_cb_put", [](call &c) { c.ret(0); } },
		{ "nl_socket_modify_cb", [](call &c) { c.ret(0); } },
		{ "nl_socket_set_buffer_size", [](call &c) { c.ret(0); } },
		{ "nl_socket_add_membership", [](call &c) { c.ret(NL_ECONNREFUSED); } },
		{ "nl_send_auto", [](call &c) { c.ret(NL_ECONNREFUSED); } },
		{ "nl_wait_for_ack", [](call &c) { c.ret(NL_ECONNREFUSED); } },
		{ "nl_recvmsgs_default", [](call &c) { c.ret(NL_ECONNREFUSED); } },
		{ "nlmsg_alloc", [](call &c) { c.ret(c.hle().alloc(64, 16)); } },
		{ "nlmsg_free", [](call &c) { c.ret(0); } },
		{ "nlmsg_hdr", [](call &c) { c.ret(c.x(0)); } },
		{ "nlmsg_data", [](call &c) { c.ret(c.x(0) ? c.x(0) + 16 : 0); } },
		{ "nla_put_u32", [](call &c) { c.ret(0); } },
		{ "nla_parse", [](call &c) { c.ret(0); } },
		{ "nla_parse_nested", [](call &c) { c.ret(0); } },
		{ "nla_data", [](call &c) { c.ret(c.x(0) ? c.x(0) + 4 : 0); } },
		{ "nla_len", [](call &c) {
			uint16_t n = 0;
			if (c.x(0)) c.mem().get(c.x(0), n);
			c.ret(n > 4 ? uint64_t(n - 4) : 0);
		} },
		{ "nla_get_u8", [](call &c) { uint8_t v = 0; if (c.x(0)) c.mem().get(c.x(0) + 4, v); c.ret(v); } },
		{ "nla_get_u16", [](call &c) { uint16_t v = 0; if (c.x(0)) c.mem().get(c.x(0) + 4, v); c.ret(v); } },
		{ "nla_get_u32", [](call &c) { uint32_t v = 0; if (c.x(0)) c.mem().get(c.x(0) + 4, v); c.ret(v); } },
	};
	s.nl_genl = {
		{ "genl_connect", [&s](call &c) { s.note("netlink (generic netlink): refused, no network"); c.ret(NL_ECONNREFUSED); } },
		{ "genl_ctrl_resolve", [](call &c) { c.ret(NL_ENOENT); } },
		{ "genl_ctrl_resolve_grp", [](call &c) { c.ret(NL_ENOENT); } },
		{ "genlmsg_put", [](call &c) { c.ret(c.x(0) ? c.x(0) + 16 + 4 : 0); } },
		{ "genlmsg_attrdata", [](call &c) { c.ret(c.x(0) ? c.x(0) + c.x(1) : 0); } },
		{ "genlmsg_attrlen", [](call &c) { c.ret(0); } },
	};

	// ---- curl: Insider Connected is disabled (no network): easy_init fails as it does on a
	// machine without libcurl, so the game never starts a request at all. Any call that still
	// reaches perform fails immediately with CURLE_COULDNT_CONNECT.
	s.curl = {
		{ "curl_easy_init", [&s](call &c) {
			s.note("curl: no network - Insider Connected disabled (curl_easy_init failed)");
			c.ret(0);
		} },
		{ "curl_easy_cleanup", [](call &c) { c.ret(0); } },
		{ "curl_easy_setopt", [](call &c) { c.ret(CURLE_OK); } },
		{ "curl_easy_perform", [](call &c) { c.ret(CURLE_COULDNT_CONNECT); } },
		{ "curl_easy_reset", [](call &c) { c.ret(0); } },
		{ "curl_global_init", [](call &c) { c.ret(CURLE_OK); } },
		{ "curl_global_cleanup", [](call &c) { c.ret(0); } },
		{ "curl_slist_append", [](call &c) {
			// a node holding the string's guest pointer; the list is only ever read by curl
			const uint64_t node = c.hle().alloc(16, 8);
			c.mem().put<uint64_t>(node, c.x(0));
			c.mem().put<uint64_t>(node + 8, c.x(1));
			c.ret(node);
		} },
		{ "curl_slist_free_all", [](call &c) { c.ret(0); } },
	};
}

std::vector<spike3_hle::stand_in> spike3_small_libs::libraries()
{
	impl &s = *m_impl;
	std::vector<spike3_hle::stand_in> out;
	auto add = [&out](const char *soname, std::vector<std::pair<std::string, spike3_hle::handler>> &fns) {
		spike3_hle::stand_in lib;
		lib.soname = soname;
		lib.path = std::string("/usr/lib64/") + soname;
		for (auto &f : fns) lib.functions.push_back({ f.first, f.second });
		out.push_back(std::move(lib));
	};
	// the symbol version the game asks for (its .gnu.version_r)
	auto versioned = [&out](const char *version) {
		for (auto &f : out.back().functions) out.back().versions[f.first] = version;
	};
	add("libglib-2.0.so.0", s.glib);
	add("libgstreamer-1.0.so.0", s.gst);
	add("libgpiod.so.2", s.gpiod);
	add("libnl-3.so.200", s.nl);
	versioned("libnl_3");
	add("libnl-genl-3.so.200", s.nl_genl);
	versioned("libnl_3");
	add("libcurl.so.4", s.curl);
	// the empty satellites: the card's copies import from the libraries above, so they do not load
	for (const char *soname : { "libgobject-2.0.so.0", "libgstapp-1.0.so.0", "libgstvideo-1.0.so.0", "libgstbase-1.0.so.0", "libgstallocators-1.0.so.0" }) {
		spike3_hle::stand_in lib;
		lib.soname = soname;
		lib.path = std::string("/usr/lib64/") + soname;
		out.push_back(std::move(lib));
	}
	return out;
}
