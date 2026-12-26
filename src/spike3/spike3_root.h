// license:BSD-3-Clause

#pragma once

#include "spike3_titles.h"
#include "spike3_linux.h"

class spike3_set;

namespace spike3_root {
std::vector<uint8_t> read_host_file(const std::string &path);
void configure(spike3_machine::config &mcfg, spike3_linux::config &cfg, const std::string &root,
	const std::string &title, const std::string &game, const std::string &hostname,
	const std::string &version = "", const spike3_set *set = nullptr);
}
