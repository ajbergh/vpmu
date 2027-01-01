// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the sound card: ALSA's PCM for the game, the samples for the host
//
// The game links ALSA's libasound and opens its default PCM: stereo signed 16-bit at 44.1 kHz through one
// stream (the host provides the library as a stand-in, as it does for GBM/EGL/GLES: spike3_hle::stand_in,
// built with the program's two symbol versions ALSA_0.9 and ALSA_0.9.0rc4). As on the board the card plays
// at its own rate: snd_pcm_writei takes the samples and the calling thread waits (in emulated time, as the
// DRM page flip does) until the card has played them, so the game's audio thread runs at the card's pace.
//
// The volume is the amplifier's: the game sets it with I2C writes to the TAS5711 at slave 0x1b, registers
// 0x07 (master), 0x08 (left), 0x09 (right): 0x30 is unity, 0xff mute, half-decibel attenuation above 0x30
// (and gain below); 0x05 bit 6 shuts the outputs down, 0x06 bits 0 and 1 soft-mute left and right, and the
// master's and channels' gains multiply (Kiki's platform notes, "Speaker volume", from the TAS5711's
// registers). The raw card samples are kept in the FIFO; gain and mute are applied when the host mixes or
// takes them, so amplifier writes also affect audio that is already queued.

#pragma once

#include "spike3_hle.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class spike3_audio
{
public:
	spike3_audio();
	~spike3_audio();
	spike3_audio(const spike3_audio &) = delete;
	spike3_audio &operator=(const spike3_audio &) = delete;

	// Registers the handlers of the game's stand-in libasound.so.2, put where its dynamic linker finds Mesa's
	void start(std::function<void (const std::string &)> log);
	std::vector<spike3_hle::stand_in> libraries();

	// The amplifier's registers (the TAS5711's 0x05, 0x06, 0x07, 0x08, 0x09): the card's gain from them
	void amplifier(const bool has[10], const uint8_t reg[10]);
	double gain() const; // larger of the two current channel gains, for the log
	// the amplifier's registers as last written, for the log (0x05 0x06 0x07 0x08 0x09, or "-" where not written)
	std::string amplifier_text() const;

	// The sound the card has played since the last call: stereo S16, 44.1 kHz, the amplifier's gain applied
	std::vector<int16_t> take();
	void mix(int16_t **channels, int frames);
	uint32_t rate() const;
	uint64_t frames_written() const;

	struct impl;
private:
	std::unique_ptr<impl> m_impl;
};
