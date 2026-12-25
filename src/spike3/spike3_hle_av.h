// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the game's video libraries: libavformat.so.59, libavcodec.so.59 and
// libavutil.so.57, as the host stands in for them
//
// The game's clips (assets/lcd/.../*.asset, QuickTime/MP4: H.264 in most, HEVC in a few) are played by
// Stern's SpiVideoStreamDecoderBase through libavformat and libavcodec: it opens the file
// (avformat_open_input), asks for a hardware decoder by name (a v4l2mem2mem name), creates a DRM
// hardware device (av_hwdevice_ctx_create) and expects the decoder to hand frames back as DRM prime
// buffers (AV_PIX_FMT_DRM_PRIME: an AVDRMFrameDescriptor with a dma-buf), which it uploads to a GL
// external texture (eglCreateImageKHR on the dma-buf, then glEGLImageTargetTexture2DOES). The board
// has no V4L2 device; the host has the decoder.
//
// The stand-ins keep the card's FFmpeg 5.1 structure layouts (the offsets in spike3_hle_av.cpp were
// read from libavutil 57 / libavcodec 59 / libavformat 59's headers, what the game was compiled
// against), demux the clip with spike3_mp4, decode it with the FFmpeg found at run time
// (spike3_hle_video.h) and publish each picture as a DRM_PRIME frame whose descriptor's object fd is
// a sentinel number the EGL layer maps back to the pixels (spike3_hle_gl_image.cpp).

#pragma once

#include "spike3_hle.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

class spike3_video_frames;

class spike3_video_libs
{
public:
	spike3_video_libs();
	~spike3_video_libs();
	spike3_video_libs(const spike3_video_libs &) = delete;
	spike3_video_libs &operator=(const spike3_video_libs &) = delete;

	// `read_file` reads one of the machine's files by the path the game gives (a clip's bytes);
	// `frames` is where published pictures go (the EGL layer looks them up by their descriptor fd)
	void start(std::function<void (const std::string &)> log,
		std::function<bool (const std::string &, std::vector<uint8_t> &)> read_file,
		spike3_video_frames *frames);
	std::vector<spike3_hle::stand_in> libraries();

	struct impl;
private:
	std::unique_ptr<impl> m_impl;
};
