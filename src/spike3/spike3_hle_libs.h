// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the machine's small libraries, provided by the host
//
// The game links a handful of libraries for things the emulated machine does not have, and the host
// stands in for them (spike3_hle::stand_in, as for GBM/EGL/GLES and ALSA):
//
//   libgpiod.so.2              the amplifier's enable lines on gpiochip1 (lines 3 and 7): accepted, the
//                              outputs set as asked (nothing is wired to them here)
//   libglib-2.0.so.0           g_thread_new/join/exit through the program's own pthread_create, and the
//                              g_main_loop_* calls: the loop waits for its quit in emulated time
//   libgstreamer-1.0.so.0      gst_init_check and gst_deinit: success
//   libnl-3.so.200, libnl-genl-3.so.200   netlink to the Wi-Fi: the socket fails cleanly (no network)
//   libcurl.so.4               Insider Connected: every transfer fails at once with CURLE_COULDNT_CONNECT
//
// The card's own gobject and gst-* libraries import from glib and gstreamer; since those are the host's,
// empty stand-ins under their names keep the card's copies from loading at all. (The libav* libraries
// are the card's own for now: see spike3_hle_av.cpp.)
//
// The netlink and curl stand-ins answer as a machine with no network does: the sockets the card's own
// libraries open already fail with EAFNOSUPPORT, and the game carries on; these make the same failures
// without the card's curl or libnl retrying.

#pragma once

#include "spike3_hle.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

class spike3_small_libs
{
public:
	spike3_small_libs();
	~spike3_small_libs();
	spike3_small_libs(const spike3_small_libs &) = delete;
	spike3_small_libs &operator=(const spike3_small_libs &) = delete;

	// Registers the handlers, put at /usr/lib64 under the sonames the dynamic linker finds them by
	void start(std::function<void (const std::string &)> log);
	std::vector<spike3_hle::stand_in> libraries();

	struct impl;
private:
	std::unique_ptr<impl> m_impl;
};
