// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the sound card: the game's libasound, as the host stands in for it. See spike3_hle_audio.h

#include "spike3_hle_audio.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>

namespace {

constexpr uint32_t RATE = 44100, CHANNELS = 2, S16_LE = 2;
constexpr uint32_t HOST_FRAME = RATE / 60; // 735 frames: one 60 Hz host update
// Keep the guest at most two host frames ahead of the card instead of letting its 80 ms ALSA buffer
// turn into end-to-end latency. The FIFO itself only needs enough buffering to cover host stalls.
constexpr uint32_t MAX_PACING_BACKLOG = 2 * HOST_FRAME;
constexpr size_t KEEP_FRAMES = RATE / 4; // what is kept while the host has not taken it: 250 ms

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
	bool has[10] = {};
	uint8_t reg[10] = {};

	void log(const std::string &line) const { if (log_fn) log_fn(line); }
	uint64_t frame_bytes(const pcm_state &p) const { return uint64_t(p.channels) * (p.format == S16_LE ? 2 : 4); }
	uint64_t frames_ns(const pcm_state &p, uint64_t frames) const { return frames * 1000000000ull / std::max<uint32_t>(p.rate, 1); }
	void gains(double &left, double &right) const;
	double gain() const;
};

namespace {

struct tas_level { double db = 0.0; bool mute = false; };

// A TAS5711 volume register's dB: 0x30 unity, each step below it +0.5 dB, each above -0.5 dB; 0xff mute
tas_level tas_db(uint8_t v)
{
	if (v == 0xff) return { 0.0, true };
	const double db = (int(0x30) - int(v)) * 0.5;
	return { std::max(-64.0, std::min(24.0, db)), false };
}

} // anonymous namespace

spike3_audio::spike3_audio() : m_impl(std::make_unique<impl>()) {}
spike3_audio::~spike3_audio() = default;
uint32_t spike3_audio::rate() const { return RATE; }

void spike3_audio::amplifier(const bool has[10], const uint8_t reg[10])
{
	for (int i = 0; i < 10; i++) { m_impl->has[i] = has[i]; m_impl->reg[i] = reg[i]; }
}

void spike3_audio::impl::gains(double &gl, double &gr) const
{
	gl = gr = 0.0;
	// nothing written yet: the chip's reset state is 0x30 on the three volume registers, outputs on
	if (has[5] && (reg[5] & 0x40)) return;         // 0x05 bit 6: outputs shut down
	const tas_level master = tas_db(has[7] ? reg[7] : 0x30);
	if (master.mute) return;                       // master mute silences both channels
	const tas_level left = tas_db(has[8] ? reg[8] : 0x30);
	const tas_level right = tas_db(has[9] ? reg[9] : 0x30);
	// 0x06 bits 0 and 1: soft mute left and right
	const bool mute_l = left.mute || (has[6] && (reg[6] & 0x01));
	const bool mute_r = right.mute || (has[6] && (reg[6] & 0x02));
	const double dl = master.db + left.db, dr = master.db + right.db;
	gl = mute_l || dl < -64.0 ? 0.0 : std::pow(10.0, dl / 20.0);
	gr = mute_r || dr < -64.0 ? 0.0 : std::pow(10.0, dr / 20.0);
}

double spike3_audio::impl::gain() const
{
	double left, right;
	gains(left, right);
	return std::max(left, right); // one representative gain for the log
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
	double gl, gr;
	m_impl->gains(gl, gr);
	std::vector<int16_t> out;
	for (auto &p : m_impl->pcms) {
		auto &fifo = p.second.fifo;
		out.reserve(out.size() + fifo.size());
		for (size_t i = 0; i + 1 < fifo.size(); i += 2) {
			out.push_back(clamp16(double(fifo[i]) * gl));
			out.push_back(clamp16(double(fifo[i + 1]) * gr));
		}
		fifo.clear();
	}
	return out;
}

// Leave excess PCM queued when a guest period spans multiple mixer reads. Gain and mute are applied
// here (and in take()), so amplifier writes affect audio already queued for the host.
void spike3_audio::mix(int16_t **channels, int frames)
{
	for (auto &item : m_impl->pcms) {
		auto &fifo = item.second.fifo;
		double gl, gr;
		m_impl->gains(gl, gr);
		for (int i = 0; i < frames && fifo.size() >= 2; ++i) {
			const int16_t l = fifo.front(); fifo.pop_front();
			const int16_t r = fifo.front(); fifo.pop_front();
			channels[0][i] = clamp16(double(channels[0][i]) + double(l) * gl);
			channels[1][i] = clamp16(double(channels[1][i]) + double(r) * gr);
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
			const uint32_t pacing = std::min(p.buffer, MAX_PACING_BACKLOG);
			const uint64_t buffer_ns = s.frames_ns(p, pacing > frames ? pacing - frames : 0);
			if (p.played_until_ns > now + buffer_ns) { c.wait_until(p.played_until_ns - buffer_ns, true); return; }
			p.played_until_ns = std::max(p.played_until_ns, now) + s.frames_ns(p, frames);
			p.frames_written += frames;
			const uint64_t bytes = frames * s.frame_bytes(p);
			if (p.format == S16_LE && bytes && c.x(1)) {
				if (const uint8_t *data = c.mem().host(c.x(1), bytes, false)) {
					const uint32_t ch = std::max<uint32_t>(p.channels, 1);
					for (uint64_t f = 0; f < frames; f++) {
						const uint8_t *b = data + size_t(f) * ch * 2;
						const int16_t l = int16_t(b[0] | (b[1] << 8)), r = ch > 1 ? int16_t(b[2] | (b[3] << 8)) : l;
						p.fifo.push_back(l);
						p.fifo.push_back(r);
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
