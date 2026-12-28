// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the clips' pictures: the MP4 demuxer, the decoder found at run time and
// the frames the video stand-in hands the game (spike3_hle_av.*)
//
// The game's clips are QuickTime/MP4 files (assets/lcd/.../*.asset) holding H.264 (avc1) or HEVC
// (hvc1/hev1) video. The board decodes them with its V4L2 hardware decoders and hands the pictures to
// GL as dma-bufs; the host stands in for both halves:
//
//  - spike3_mp4 parses the file's index (moov: the video track's sample table, its codec and its
//    avcC/hvcC extradata), as qtdemux does;
//  - spike3_video_decoder is FFmpeg's libavcodec found at run time (dlopen / LoadLibrary: beside the
//    program, or a directory SPIKE3_FFMPEG names), its h264 or hevc decoder, in software - the widgets
//    the game asks libavcodec for (a hardware decoder, a DRM device) do not exist here. With no
//    FFmpeg the clips play without pictures, on time, as Spike 2's do;
//  - spike3_video_frames is the published pictures' store: each picture is RGBA (DRM fourcc ABGR8888,
//    bytes r,g,b,a) under a sentinel dma-buf descriptor number the game imports through
//    eglCreateImageKHR (EGL_LINUX_DMA_BUF_EXT), which spike3_hle_gl_image.cpp maps to the pixels.
//
// The FFmpeg structures the stand-in touches are libavutil 57 / libavcodec 59 / libavformat 59's (the
// card's FFmpeg 5.1, what the game was compiled against): the offsets in spike3_hle_av.cpp were read
// from those headers.

#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// The pictures the decoder published and the EGL layer may still hold
class spike3_video_frames
{
public:
	struct frame
	{
		uint32_t width = 0, height = 0, stride = 0, fourcc = 0;
		std::vector<uint8_t> pixels; // RGBA, stride bytes a row
	};
	// A picture, with the descriptor number its dma-buf is known by (one frame reference: released by
	// release()); the first is SPIKE3_VIDEO_FD_BASE
	static constexpr uint32_t FD_BASE = 0x5000;
	uint32_t publish(std::vector<uint8_t> &&pixels, uint32_t width, uint32_t height, uint32_t stride, uint32_t fourcc);
	// The picture a descriptor number names (empty when it is not one of ours: a buffer object's or
	// something else)
	std::shared_ptr<const frame> find(uint32_t fd) const;
	// The AVFrame's reference is gone: the picture can be freed once no image holds it
	void release(uint32_t fd);
	size_t size() const;
	std::vector<uint8_t> recycle();
	void clear();
private:
	mutable std::mutex m_lock;
	std::map<uint32_t, std::shared_ptr<frame>> m_frames;
	std::vector<std::shared_ptr<frame>> m_retired;
	uint32_t m_next_fd = FD_BASE;
};

// A QuickTime/MP4 file's video track: its samples in decode order and how the decoder wants them
class spike3_mp4
{
public:
	struct sample { uint64_t offset = 0; uint32_t size = 0; int64_t dts = 0, pts = 0; bool key = false; };
	// Parses the file's boxes (the file's bytes must outlive the object)
	bool open(const uint8_t *data, size_t size, std::string &error);
	int codec_id = 0;               // 27 H.264, 173 HEVC (FFmpeg's AVCodecID)
	uint32_t entry_type = 0;        // the sample entry's fourcc ('avc1', 'hvc1', 'hev1')
	uint32_t width = 0, height = 0;
	uint32_t timescale = 1;         // the track's: pts and dts are in it
	std::vector<uint8_t> extradata; // avcC/hvcC contents
	std::vector<sample> samples;
	uint64_t duration = 0;          // in timescale units
	uint64_t duration_ns() const { return timescale ? duration * 1000000000ull / timescale : 0; }
	double fps() const;
	const uint8_t *file = nullptr;
	size_t file_size = 0;
};

// FFmpeg's decoder for one clip, found at run time (nothing of FFmpeg is linked)
class spike3_video_decoder
{
public:
	struct picture { std::vector<uint8_t> rgba; uint32_t width = 0, height = 0, stride = 0; int64_t pts = 0; };
	spike3_video_decoder();
	~spike3_video_decoder();
	spike3_video_decoder(const spike3_video_decoder &) = delete;
	spike3_video_decoder &operator=(const spike3_video_decoder &) = delete;

	// What FFmpeg (if any) was found, for the log ("FFmpeg's libavcodec (<path>), decoders h264, hevc" or why not)
	static std::string available();

	// Opens the stream's decoder: codec_id 27 (h264) or 173 (hevc), with its avcC/hvcC extradata
	bool open(int codec_id, uint32_t width, uint32_t height, const uint8_t *extradata, size_t extradata_size);
	bool is_open() const { return m_ctx != nullptr; }
	// One sample (as the container holds it: length-prefixed NAL units; the extradata says how)
	void send(const uint8_t *data, size_t size, int64_t pts);
	// The pictures the decoder has ready, in display order, RGBA (non-blocking)
	void receive(std::vector<picture> &out);
	void set_pool(spike3_video_frames *pool) { m_pool = pool; }
	// The end of the stream: the pictures it still holds come out (asynchronously)
	void flush();
	// A seek: forget everything sent; the next sample must be a key frame
	void reset();
	// True once flush() has been processed and all its pictures were handed to receive()
	bool finished() const;

private:
	struct command
	{
		bool flush = false;
		std::vector<uint8_t> data;
		int64_t pts = 0;
	};
	spike3_video_frames *m_pool = nullptr;
	void *m_ctx = nullptr, *m_pkt = nullptr, *m_frame = nullptr;
	bool m_open = false, m_draining = false, m_flushed = false;
	std::vector<picture> m_pending;
	std::vector<uint8_t> m_param;   // the avcC/hvcC parameter sets as Annex B, before each sample
	std::vector<uint8_t> m_annexb;  // the sample being sent, as Annex B
	uint32_t m_nal_len = 4;         // the container's NAL length field size

	mutable std::mutex m_lock;
	std::condition_variable m_cv;
	std::thread m_worker;
	std::deque<command> m_queue;    // packets waiting for the decoder worker
	std::vector<picture> m_ready;   // pictures decoded and waiting for receive()
	bool m_stop = false, m_reset_requested = false, m_reset_acked = false, m_eof = false;
	uint64_t m_generation = 0;

	void worker_main();
	void process_packet(const command &cmd, uint64_t generation);
	void process_flush(uint64_t generation);
	bool push_ready(picture &&p, uint64_t generation);
	bool drain(bool closing, uint64_t generation);
	void convert(void *frame, picture &out);
};
