// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the sound card: the game's libasound, as the host stands in for it. See spike3_hle_audio.h

#include "spike3_hle_audio.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>

namespace {

constexpr uint32_t RATE = 44100, CHANNELS = 2, S16_LE = 2;
constexpr size_t KEEP_FRAMES = 2 * RATE; // what is kept while the host has not taken it: 2 s

struct pcm_state
{
	uint32_t rate = RATE, channels = CHANNELS, format = S16_LE;
	uint32_t period = 1764, buffer = 3528;   // frames (40 ms, 80 ms: Kiki's guest's numbers)
	uint64_t played_until_ns = 0;            // when the card has played everything written
	uint64_t frames_written = 0;
	std::deque<int16_t> fifo;                // stereo S16, for the host
};

} // anonymous namespace

inline int16_t clamp16(double v) { return int16_t(v < -32768.0 ? -32768.0 : v > 32767.0 ? 32767.0 : v); }

struct spike3_audio::impl
{
	using call = spike3_hle::call;
	std::map<uint64_t, pcm_state> pcms;      // guest handle -> its stream
	const pcm_state *last = nullptr;         // the stream the params getters answer for
	std::vector<std::pair<std::string, spike3_hle::handler>> handlers;
	std::function<void (const std::string &)> log_fn;
	// the amplifier's registers, TAS5711 at 0x1b: 0x05 (shutdown), 0x06 (soft mute), 0x07/0x08/0x09 (volume)
	bool has[9] = {};
	uint8_t reg[9] = {};

	void log(const std::string &line) const { if (log_fn) log_fn(line); }
	uint64_t frame_bytes(const pcm_state &p) const { return uint64_t(p.channels) * (p.format == S16_LE ? 2 : 4); }
	uint64_t frames_ns(const pcm_state &p, uint64_t frames) const { return frames * 1000000000ull / std::max<uint32_t>(p.rate, 1); }
	double gain() const;
};

namespace {

// A TAS5711 volume register's dB: 0x30 unity, each step below it +0.5 dB, each above -0.5 dB; 0xff mute
double tas_db(uint8_t v, bool &mute)
{
	if (v == 0xff) { mute = true; return -1000.0; }
	const double db = (int(0x30) - int(v)) * 0.5;
	return std::max(-64.0, std::min(24.0, db));
}

} // anonymous namespace

spike3_audio::spike3_audio() : m_impl(std::make_unique<impl>()) {}
spike3_audio::~spike3_audio() = default;
uint32_t spike3_audio::rate() const { return RATE; }

void spike3_audio::amplifier(const bool has[9], const uint8_t reg[9])
{
	for (int i = 0; i < 9; i++) { m_impl->has[i] = has[i]; m_impl->reg[i] = reg[i]; }
}

double spike3_audio::impl::gain() const
{
	// nothing written yet: the chip's reset state is 0x30 on the three volume registers, outputs on
	if (has[5] && (reg[5] & 0x40)) return 0.0;         // 0x05 bit 6: outputs shut down
	bool mute = false;
	const double master = tas_db(has[7] ? reg[7] : 0x30, mute);
	const double left = tas_db(has[8] ? reg[8] : 0x30, mute);
	const double right = tas_db(has[9] ? reg[9] : 0x30, mute);
	if (mute) return 0.0;
	// 0x06 bits 0 and 1: soft mute left and right (one channel silent, the other at its level)
	const bool mute_l = has[6] && (reg[6] & 0x01), mute_r = has[6] && (reg[6] & 0x02);
	const double gl = mute_l ? -1000.0 : master + left, gr = mute_r ? -1000.0 : master + right;
	const double l = gl < -64.0 ? 0.0 : std::pow(10.0, gl / 20.0), r = gr < -64.0 ? 0.0 : std::pow(10.0, gr / 20.0);
	return std::max(l, r); // one gain for the stereo stream, the louder channel's
}

double spike3_audio::gain() const { return m_impl->gain(); }

std::string spike3_audio::amplifier_text() const
{
	const impl &s = *m_impl;
	std::string out;
	char b[8];
	for (int i = 5; i <= 9; i++) {
		if (s.has[i]) std::snprintf(b, sizeof(b), "%02x ", unsigned(s.reg[i])); else std::snprintf(b, sizeof(b), "- ");
		out += b;
	}
	std::snprintf(b, sizeof(b), "%.3f", s.gain());
	return out + " gain " + b;
}

std::vector<int16_t> spike3_audio::take()
{
	std::vector<int16_t> out;
	for (auto &p : m_impl->pcms) {
		out.insert(out.end(), p.second.fifo.begin(), p.second.fifo.end());
		p.second.fifo.clear();
	}
	return out;
}

// Leave excess PCM queued when a guest period spans multiple mixer reads.
void spike3_audio::mix(int16_t **channels, int frames)
{
	for (auto &item : m_impl->pcms) {
		auto &fifo = item.second.fifo;
		for (int i = 0; i < frames && fifo.size() >= 2; ++i)
			for (int c = 0; c < 2; ++c) {
				channels[c][i] = clamp16(double(channels[c][i]) + fifo.front());
				fifo.pop_front();
			}
	}
}

uint64_t spike3_audio::frames_written() const
{
	uint64_t n = 0;
	for (const auto &p : m_impl->pcms) n += p.second.frames_written;
	return n;
}

void spike3_audio::start(std::function<void (const std::string &)> log)
{
	impl &s = *m_impl;
	s.log_fn = std::move(log);
	s.pcms.clear();
	s.last = nullptr;
	for (int i = 0; i < 9; i++) s.has[i] = false;
	using call = spike3_hle::call;
	s.handlers = {
		{ "snd_pcm_open", [&s](call &c) {
			// (snd_pcm_t **pcm, const char *name, int stream, int mode)
			if (!c.x(0)) { c.ret(int64_t(-22)); return; }
			const uint64_t handle = c.hle().alloc(64, 16);
			s.pcms[handle] = pcm_state();
			s.last = &s.pcms[handle];
			c.mem().put<uint64_t>(c.x(0), handle);
			s.log("hle: snd_pcm_open(\"" + c.str(1) + "\", stream " + std::to_string(c.x(2)) + ") - stereo S16 at 44100 Hz");
			c.ret(0);
		} },
		{ "snd_pcm_close", [&s](call &c) { s.pcms.erase(c.x(0)); s.last = nullptr; c.ret(0); } },
		{ "snd_pcm_prepare", [&s](call &c) { auto it = s.pcms.find(c.x(0)); if (it != s.pcms.end()) { it->second.played_until_ns = 0; it->second.fifo.clear(); } c.ret(0); } },
		{ "snd_pcm_drain", [](call &c) { c.ret(0); } },
		{ "snd_pcm_nonblock", [](call &c) { c.ret(0); } },
		{ "snd_pcm_hw_params_sizeof", [](call &c) { c.ret(1024); } },
		{ "snd_pcm_hw_params_any", [](call &c) { c.ret(0); } },
		{ "snd_pcm_hw_params", [](call &c) { c.ret(0); } },
		{ "snd_pcm_hw_params_set_access", [](call &c) { c.ret(0); } },
		{ "snd_pcm_hw_params_set_format", [&s](call &c) {
			auto it = s.pcms.find(c.x(0));
			if (it != s.pcms.end()) it->second.format = uint32_t(c.x(2));
			c.ret(0);
		} },
		{ "snd_pcm_hw_params_set_channels", [&s](call &c) {
			auto it = s.pcms.find(c.x(0));
			if (it != s.pcms.end()) it->second.channels = uint32_t(c.x(2));
			c.ret(0);
		} },
		{ "snd_pcm_hw_params_set_rate", [&s](call &c) {
			auto it = s.pcms.find(c.x(0));
			if (it != s.pcms.end()) it->second.rate = uint32_t(c.x(2));
			c.ret(0);
		} },
		{ "snd_pcm_hw_params_set_rate_near", [&s](call &c) {
			// an explicit value in the card's range, else 44.1 kHz
			uint32_t r = RATE;
			if (c.x(2)) c.mem().get(c.x(2), r);
			if (r < 8000 || r > 192000) r = RATE;
			auto it = s.pcms.find(c.x(0));
			if (it != s.pcms.end()) it->second.rate = r;
			if (c.x(2)) c.mem().put<uint32_t>(c.x(2), r);
			if (c.x(3)) c.mem().put<int32_t>(c.x(3), 0);
			c.ret(0);
		} },
		{ "snd_pcm_hw_params_set_period_size", [&s](call &c) {
			auto it = s.pcms.find(c.x(0));
			if (it != s.pcms.end()) it->second.period = uint32_t(c.x(2));
			c.ret(0);
		} },
		{ "snd_pcm_hw_params_set_buffer_size", [&s](call &c) {
			auto it = s.pcms.find(c.x(0));
			if (it != s.pcms.end()) it->second.buffer = uint32_t(c.x(2));
			c.ret(0);
		} },
		{ "snd_pcm_hw_params_get_channels", [&s](call &c) {
			if (c.x(1)) c.mem().put<uint32_t>(c.x(1), s.last ? s.last->channels : CHANNELS);
			c.ret(0);
		} },
		{ "snd_pcm_hw_params_get_rate", [&s](call &c) {
			if (c.x(1)) c.mem().put<uint32_t>(c.x(1), s.last ? s.last->rate : RATE);
			if (c.x(2)) c.mem().put<int32_t>(c.x(2), 0);
			c.ret(0);
		} },
		{ "snd_pcm_writei", [&s](call &c) {
			// (pcm, const void *buffer, unsigned long frames): the card plays at its rate, so a write waits while
			// more than its buffer is still to play (the thread sleeps in emulated time, as for a DRM page flip)
			auto it = s.pcms.find(c.x(0));
			if (it == s.pcms.end()) { c.ret(int64_t(-22)); return; }
			pcm_state &p = it->second;
			const uint64_t frames = c.x(2);
			// Reserve room for this write too. Accepting a full extra period
			// when the queue is already full adds 40 ms of input-to-sound delay.
			const uint64_t now = c.now_ns();
			const uint64_t buffer_ns = s.frames_ns(p, p.buffer > frames ? p.buffer - frames : 0);
			if (p.played_until_ns > now + buffer_ns) { c.wait_until(p.played_until_ns - buffer_ns, true); return; }
			p.played_until_ns = std::max(p.played_until_ns, now) + s.frames_ns(p, frames);
			p.frames_written += frames;
			const uint64_t bytes = frames * s.frame_bytes(p);
			if (p.format == S16_LE && bytes && c.x(1)) {
				if (const uint8_t *data = c.mem().host(c.x(1), bytes, false)) {
					const double g = s.gain();
					const uint32_t ch = std::max<uint32_t>(p.channels, 1);
					for (uint64_t f = 0; f < frames; f++) {
						const uint8_t *b = data + size_t(f) * ch * 2;
						const int16_t l = int16_t(b[0] | (b[1] << 8)), r = ch > 1 ? int16_t(b[2] | (b[3] << 8)) : l;
						p.fifo.push_back(clamp16(double(l) * g));
						p.fifo.push_back(clamp16(double(r) * g));
					}
					while (p.fifo.size() > 2 * KEEP_FRAMES) { p.fifo.pop_front(); p.fifo.pop_front(); }
				}
			}
			c.ret(int64_t(frames));
		} },
	};
}

std::vector<spike3_hle::stand_in> spike3_audio::libraries()
{
	impl &s = *m_impl;
	spike3_hle::stand_in lib;
	lib.soname = "libasound.so.2";
	lib.path = "/usr/lib64/libasound.so.2";
	for (auto &h : s.handlers) lib.functions.push_back({ h.first, h.second });
	// the versions the game asks for (its .gnu.version_r): ALSA_0.9, and ALSA_0.9.0rc4 for the three getters
	for (const auto &h : s.handlers) {
		const bool rc4 = h.first == "snd_pcm_hw_params_get_channels" || h.first == "snd_pcm_hw_params_set_rate_near" || h.first == "snd_pcm_hw_params_get_rate";
		lib.versions[h.first] = rc4 ? "ALSA_0.9.0rc4" : "ALSA_0.9";
	}
	return { lib };
}
