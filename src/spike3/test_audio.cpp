// license:BSD-3-Clause
// Standalone: build the spike3_test_audio CMake target (or link like spike3boot).
// Checks that TAS5711 gain and mute changes apply to audio that was already queued by the guest.
#include "spike3_hle_audio.h"
#include "spike3_hle.h"
#include "spike3_cpu.h"
#include "spike3_memory.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

int main()
{
	spike3_memory mem;
	assert(mem.ok());
	spike3_cpu cpu(mem);
	spike3_hle hle(cpu, mem);
	spike3_audio audio;
	audio.start([](const std::string &) {});

	auto libs = audio.libraries();
	assert(libs.size() == 1);
	const auto &functions = libs[0].functions;
	auto find = [&](const char *name) -> const spike3_hle::handler * {
		for (const auto &f : functions) if (f.first == name) return &f.second;
		return nullptr;
	};
	auto call = [&](const char *name, uint64_t a0 = 0, uint64_t a1 = 0, uint64_t a2 = 0, uint64_t now_ns = 0) -> uint64_t {
		const spike3_hle::handler *fn = find(name);
		assert(fn);
		for (int i = 0; i < 8; i++) cpu.set_reg(i, 0);
		cpu.set_reg(0, a0);
		cpu.set_reg(1, a1);
		cpu.set_reg(2, a2);
		spike3_hle::call c(cpu, mem, hle, now_ns, 100);
		(*fn)(c);
		return cpu.reg(0);
	};

	const uint64_t out_slot = hle.alloc(8, 8);
	assert(out_slot);
	const uint64_t name = hle.alloc_string("default");
	assert(name);
	assert(call("snd_pcm_open", out_slot, name, 0) == 0);
	uint64_t pcm = 0;
	assert(mem.get(out_slot, pcm));
	assert(pcm);

	auto prepare = [&]() { assert(call("snd_pcm_prepare", pcm) == 0); };
	auto write_frames = [&](const std::vector<std::pair<int16_t, int16_t>> &frames) {
		std::vector<uint8_t> bytes;
		bytes.reserve(frames.size() * 4);
		for (const auto &[l, r] : frames) {
			const uint16_t lv = uint16_t(l), rv = uint16_t(r);
			bytes.push_back(uint8_t(lv & 0xff));
			bytes.push_back(uint8_t(lv >> 8));
			bytes.push_back(uint8_t(rv & 0xff));
			bytes.push_back(uint8_t(rv >> 8));
		}
		const uint64_t guest = hle.alloc(bytes.size(), 16);
		assert(guest);
		assert(mem.write(guest, bytes.data(), bytes.size()));
		assert(call("snd_pcm_writei", pcm, guest, frames.size()) == frames.size());
	};
	auto set_amp = [&](int master, int soft_mute = -1, int shutdown = -1) {
		bool has[10] = {};
		uint8_t reg[10] = {};
		if (master >= 0) { has[7] = true; reg[7] = uint8_t(master); }
		if (soft_mute >= 0) { has[6] = true; reg[6] = uint8_t(soft_mute); }
		if (shutdown >= 0) { has[5] = true; reg[5] = uint8_t(shutdown); }
		audio.amplifier(has, reg);
	};

	// Gain changed after the write: the queued audio is scaled when taken.
	prepare();
	write_frames({ { 10000, 20000 }, { -10000, -20000 } });
	set_amp(0x40); // master -8 dB
	const double gain = std::pow(10.0, -8.0 / 20.0);
	const auto scaled = [&](int16_t v) { return int16_t(double(v) * gain); };
	const std::vector<int16_t> taken = audio.take();
	assert(taken.size() == 4);
	assert(taken[0] == scaled(10000) && taken[1] == scaled(20000));
	assert(taken[2] == scaled(-10000) && taken[3] == scaled(-20000));

	// Register 0x09 is the right channel and must be retained independently of the master/left gains.
	bool channel_has[10] = {};
	uint8_t channel_reg[10] = {};
	channel_has[8] = true;
	channel_reg[8] = 0x30;
	channel_has[9] = true;
	channel_reg[9] = 0xff;
	audio.amplifier(channel_has, channel_reg);
	prepare();
	write_frames({ { 12000, 12000 } });
	const std::vector<int16_t> right_muted = audio.take();
	assert(right_muted.size() == 2);
	assert(right_muted[0] == 12000 && right_muted[1] == 0);
	assert(audio.amplifier_text().find("ff ") != std::string::npos);

	// Gain and a left-channel soft mute applied after the write: the already-queued frame is
	// mixed with the new channel gains, silencing only the left channel.
	prepare();
	write_frames({ { 12345, 23456 }, { 1000, -1000 } });
	set_amp(0x40, 0x01);
	int16_t left[2] = {}, right[2] = {};
	int16_t *channels[2] = { left, right };
	audio.mix(channels, 2);
	assert(left[0] == 0 && left[1] == 0);
	assert(right[0] == scaled(23456) && right[1] == scaled(-1000));

	// Output shutdown applied after the write: the queued audio is silenced when taken.
	prepare();
	write_frames({ { 11111, -22222 }, { 30000, -30000 } });
	set_amp(-1, -1, 0x40); // 0x05 bit 6: outputs shut down
	const std::vector<int16_t> muted = audio.take();
	assert(muted.size() == 4);
	for (int16_t v : muted) assert(v == 0);

	assert(call("snd_pcm_close", pcm) == 0);
	return 0;
}
