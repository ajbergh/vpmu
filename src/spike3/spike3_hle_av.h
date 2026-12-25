// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the game's video libraries: libavformat.so.59, libavcodec.so.59 and
// libavutil.so.57, as the host stands in for them
//
// The game's clips (assets/lcd/.../*.asset, QuickTime/MP4: H.264 in most, HEVC in a few) are played by
// Stern's SpiVideoStreamDecoderBase through libavformat and libavcodec: it opens the file
// (avformat_open_input), asks for a hardware decoder by name (avcodec_find_decoder_by_name with a
// v4l2mem2mem name), creates a DRM hardware device (av_hwdevice_ctx_create) and expects the decoder
// to hand frames back as DRM prime buffers (AV_PIX_FMT_DRM_PRIME: an AVDRMFrameDescriptor with a
// dma-buf), which it uploads to a GL external texture (eglCreateImageKHR on the dma-buf, then
// glEGLImageTargetTexture2DOES). The board has no V4L2 device; the host has the decoder.
//
// The stand-ins keep the card's FFmpeg structs' layouts (the program was compiled against libavutil
// 57 / libavcodec 59 / libavformat 59: see the offsets in spike3_hle_av.cpp) and map the v4l2mem2mem
// names to a software decoder, with the pictures handed back the way the game consumes them.

#pragma once

#include "spike3_hle.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

class spike3_video_libs
{
public:
	spike3_video_libs();
	~spike3_video_libs();
	spike3_video_libs(const spike3_video_libs &) = delete;
	spike3_video_libs &operator=(const spike3_video_libs &) = delete;

	void start(std::function<void (const std::string &)> log);
	std::vector<spike3_hle::stand_in> libraries();

	struct impl;
private:
	std::unique_ptr<impl> m_impl;
};
