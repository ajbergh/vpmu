// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the game's libavformat, libavcodec and libavutil, as the host stands in
// for them. See spike3_hle_av.h
//
// The layouts are the card's FFmpeg 5.1 (libavutil 57.28.100, libavcodec 59.37.100, libavformat
// 59.27.100), what the game was compiled against, read from FFmpeg n5.1's headers (offsets below).

#include "spike3_hle_av.h"
#include "spike3_hle_video.h"

#include <cstring>
#include <map>
#include <set>

namespace {

// AVFormatContext / AVStream / AVCodecParameters
constexpr size_t FC_NB_STREAMS = 44, FC_STREAMS = 48, FC_START_TIME = 64, FC_DURATION = 72, FC_BIT_RATE = 80;
constexpr size_t ST_INDEX = 0, ST_TIME_BASE = 16, ST_START_TIME = 24, ST_DURATION = 32, ST_NB_FRAMES = 40;
constexpr size_t ST_AVG_FRAME_RATE = 72, ST_R_FRAME_RATE = 200, ST_CODECPAR = 208, ST_PTS_WRAP_BITS = 216;
constexpr size_t PAR_TYPE = 0, PAR_ID = 4, PAR_TAG = 8, PAR_EXTRADATA = 16, PAR_EXTRADATA_SIZE = 24;
constexpr size_t PAR_FORMAT = 28, PAR_BITRATE = 32, PAR_WIDTH = 56, PAR_HEIGHT = 60;
// AVPacket
constexpr size_t PKT_BUF = 0, PKT_PTS = 8, PKT_DTS = 16, PKT_DATA = 24, PKT_SIZE = 32, PKT_STREAM_INDEX = 36;
constexpr size_t PKT_FLAGS = 40, PKT_SIDE_DATA = 48, PKT_SIDE_ELEMS = 56, PKT_DURATION = 64, PKT_POS = 72;
// AVFrame
constexpr size_t FR_DATA = 0, FR_LINESIZE = 64, FR_WIDTH = 104, FR_HEIGHT = 108, FR_FORMAT = 116;
constexpr size_t FR_PTS = 136, FR_PKT_DTS = 144, FR_BUF = 224;
// AVCodecContext / AVCodec / AVCodecHWConfig / AVBufferRef
constexpr size_t CTX_CODEC_TYPE = 12, CTX_CODEC = 16, CTX_CODEC_ID = 24, CTX_CODEC_TAG = 28, CTX_BIT_RATE = 56;
constexpr size_t CTX_EXTRADATA = 88, CTX_EXTRADATA_SIZE = 96, CTX_TIME_BASE = 100, CTX_WIDTH = 116, CTX_HEIGHT = 120, CTX_PIX_FMT = 136;
constexpr size_t CODEC_NAME = 0, CODEC_LONG_NAME = 8, CODEC_TYPE = 16, CODEC_ID = 20;
constexpr size_t HW_PIX_FMT = 0, HW_METHODS = 4, HW_DEVICE_TYPE = 8;
constexpr size_t BR_DATA = 8, BR_SIZE = 16;
// AVDRMFrameDescriptor (n5.1): nb_objects, nb_layers (at 104), objects[4] at 8, layers[4] at 112
constexpr size_t DRM_OBJ_FD = 0, DRM_OBJ_SIZE = 8, DRM_OBJ_MODIFIER = 16;
constexpr size_t DRM_LAYER_FORMAT = 0, DRM_LAYER_NB_PLANES = 4, DRM_LAYER_PLANES = 8;
constexpr size_t DRM_NB_LAYERS = 104, DRM_OBJECTS = 8, DRM_LAYERS = 112;
constexpr size_t DRM_PLANE_OBJECT = 0, DRM_PLANE_OFFSET = 8, DRM_PLANE_PITCH = 16;
constexpr size_t DRM_DESC_BYTES = 528;
constexpr int32_t PIX_DRM_PRIME = 179, PIX_YUV420P = 0, HW_TYPE_DRM = 8, HW_METHOD_DEVICE_CTX = 1;
constexpr int32_t AVERROR_EOF = -541478725, AVERROR_EAGAIN = -11, AVERROR_ENOENT = -2;
constexpr uint32_t FOURCC_ABGR8888 = 0x34324241; // DRM_FORMAT_ABGR8888: bytes r,g,b,a
constexpr int64_t NO_PTS = INT64_MIN;
constexpr int CODEC_ID_H264 = 27, CODEC_ID_HEVC = 173;
constexpr size_t CLIP_CACHE_MAX_BYTES = 320u << 20;

uint64_t content_hash(const std::vector<uint8_t> &bytes)
{
	uint64_t h = 1469598103934665603ull;
	for (uint8_t b : bytes) { h ^= b; h *= 1099511628211ull; }
	return h ^ (uint64_t(bytes.size()) * 0x9e3779b97f4a7c15ull);
}

} // anonymous namespace

struct spike3_video_libs::impl
{
	using call = spike3_hle::call;
	std::function<void (const std::string &)> log_fn;
	std::function<bool (const std::string &, std::vector<uint8_t> &)> read_file;
	spike3_video_frames *frames = nullptr;
	std::set<std::string> noted;
	std::vector<std::pair<std::string, spike3_hle::handler>> avutil, avcodec, avformat;

	std::map<uint64_t, std::string> codec_names; // AVCodec guest object -> "h264"/"hevc"
	uint64_t codec_h264 = 0, codec_hevc = 0, hw_config = 0;

	// A clip decoded once to its half-size RGBA pictures, so its next loop replays them without
	// decoding or converting again
	struct clip_cache
	{
		uint64_t key = 0;
		size_t samples = 0, bytes = 0;
		bool complete = false, recording_disabled = false;
		std::vector<spike3_video_decoder::picture> frames;
	};
	std::map<uint64_t, std::shared_ptr<clip_cache>> clip_caches;
	std::map<uint64_t, uint64_t> par_clip; // AVCodecParameters guest pointer -> clip key
	std::map<uint64_t, uint64_t> ctx_clip; // AVCodecContext guest pointer -> clip key
	size_t clip_cache_bytes = 0;

	struct format_state
	{
		std::vector<uint8_t> file;
		spike3_mp4 mp4;
		size_t next = 0;
		bool drained = false;
		uint64_t clip_key = 0, par_guest = 0;
	};
	// Custom AVIOContext supplied by the game. libavformat 59 keeps pb at
	// AVFormatContext+32. Read on the calling guest thread via its read_packet
	// callback until EOF, then use the same MP4 sample tables as file input.
	struct io_state {
		uint64_t buffer, capacity, opaque, read;
		std::vector<uint8_t> data;
	};
	std::map<uint64_t, io_state> streams;
	std::map<uint64_t, uint64_t> allocations;

	void read_more(call &c, uint64_t pp, uint64_t pb)
	{
		auto &io = streams.at(pb);
		c.call_guest(io.read, {io.opaque, io.buffer, io.capacity}, [this, pp, pb](call &c) {
			auto it = streams.find(pb);
			if (it == streams.end()) { c.ret(int64_t(AVERROR_ENOENT)); return; }
			auto &io = it->second;
			const int count = int32_t(c.x(0));
			if (count <= 0) {
				open_media(c, pp, "guest stream", std::move(io.data));
				return;
			}
			const size_t offset = io.data.size();
			if (uint64_t(count) > io.capacity || offset + count > (512u << 20)) { c.ret(int64_t(-22)); return; }
			io.data.resize(offset + count);
			if (!c.mem().read(io.buffer, io.data.data() + offset, count)) { c.ret(int64_t(-14)); return; }
			read_more(c, pp, pb);
		});
	}

	void open_media(call &c, uint64_t pp, const std::string &url, std::vector<uint8_t> bytes)
	{
		auto &s = *this;
		uint64_t fmt_guest = s.get<uint64_t>(c, pp, 0);
		if (!fmt_guest) { fmt_guest = c.hle().alloc(512, 16); s.put<uint64_t>(c, pp, 0, fmt_guest); }
		impl::format_state st;
		st.file = std::move(bytes);
		std::string error;
		if (!st.mp4.open(st.file.data(), st.file.size(), error)) {
			s.note("video: " + url + ": " + error);
			s.put<uint64_t>(c, pp, 0, 0);
			c.ret(int64_t(AVERROR_ENOENT));
			return;
		}
		const spike3_mp4 &m = st.mp4;
		st.clip_key = content_hash(st.file);
		// the one video stream and its codec parameters, in guest memory
		const uint64_t stream = c.hle().alloc(256, 16), par = c.hle().alloc(192, 16), array = c.hle().alloc(16, 16);
		s.put<uint64_t>(c, array, 0, stream);
		int64_t first_pts = INT64_MAX;
		for (const auto &sm : m.samples) first_pts = std::min(first_pts, sm.pts);
		if (first_pts == INT64_MAX) first_pts = 0;
		s.put<int32_t>(c, stream, ST_INDEX, 0);
		s.put<int32_t>(c, stream, ST_TIME_BASE, 1);
		s.put<int32_t>(c, stream, ST_TIME_BASE + 4, int32_t(m.timescale));
		s.put<int64_t>(c, stream, ST_START_TIME, first_pts);
		s.put<int64_t>(c, stream, ST_DURATION, int64_t(m.duration));
		s.put<int64_t>(c, stream, ST_NB_FRAMES, int64_t(m.samples.size()));
		// the frame rate as a rational (the first sample's duration, else 30)
		int32_t fnum = 30, fden = 1;
		if (m.samples.size() >= 2) {
			const int64_t delta = m.samples[1].dts - m.samples[0].dts;
			if (delta > 0) { fnum = int32_t(m.timescale); fden = int32_t(delta); }
		}
		for (size_t at : { ST_AVG_FRAME_RATE, ST_R_FRAME_RATE }) {
			s.put<int32_t>(c, stream, at, fnum);
			s.put<int32_t>(c, stream, at + 4, fden);
		}
		s.put<uint64_t>(c, stream, ST_CODECPAR, par);
		st.par_guest = par;
		s.par_clip[par] = st.clip_key;
		auto &cache = s.clip_caches[st.clip_key];
		if (!cache) {
			cache = std::make_shared<impl::clip_cache>();
			cache->key = st.clip_key;
			cache->samples = m.samples.size();
		}
		s.put<int32_t>(c, stream, ST_PTS_WRAP_BITS, 33);
		s.put<int32_t>(c, par, PAR_TYPE, 0); // AVMEDIA_TYPE_VIDEO
		s.put<int32_t>(c, par, PAR_ID, m.codec_id);
		s.put<uint32_t>(c, par, PAR_TAG, m.entry_type);
		s.put<int32_t>(c, par, PAR_FORMAT, -1);
		s.put<int32_t>(c, par, PAR_WIDTH, int32_t(m.width));
		s.put<int32_t>(c, par, PAR_HEIGHT, int32_t(m.height));
		if (!m.extradata.empty()) {
			const uint64_t ed = c.hle().alloc(m.extradata.size() + 64, 16);
			c.mem().write(ed, m.extradata.data(), m.extradata.size());
			s.put<uint64_t>(c, par, PAR_EXTRADATA, ed);
			s.put<int32_t>(c, par, PAR_EXTRADATA_SIZE, int32_t(m.extradata.size()));
		}
		s.put<int32_t>(c, fmt_guest, FC_NB_STREAMS, 1);
		s.put<uint64_t>(c, fmt_guest, FC_STREAMS, array);
		s.put<int64_t>(c, fmt_guest, FC_START_TIME, 0);
		s.put<int64_t>(c, fmt_guest, FC_DURATION, m.timescale ? int64_t(m.duration * 1000000ull / m.timescale) : 0);
		s.put<int64_t>(c, fmt_guest, FC_BIT_RATE, 0);
		s.note("video: opened " + url + ": " + std::to_string(m.width) + "x" + std::to_string(m.height) + ", " +
			(m.codec_id == CODEC_ID_HEVC ? "HEVC" : "H.264") + ", " + std::to_string(m.samples.size()) + " samples");
		s.formats[fmt_guest] = std::move(st);
		c.ret(0);
	}

	std::map<uint64_t, format_state> formats; // by AVFormatContext guest pointer
	struct decoder_state
	{
		std::unique_ptr<spike3_video_decoder> dec;
		std::vector<spike3_video_decoder::picture> pending;
		bool opened = false, draining = false;
		uint64_t clip_key = 0;
		std::shared_ptr<clip_cache> replay; // complete cache this decoder serves
		size_t replay_next = 0;
		bool replay_started = false;
		std::shared_ptr<clip_cache> record; // cache being filled by this decoder
	};

	void clear_record(decoder_state &d)
	{
		if (!d.record || d.record->complete) return;
		clip_cache_bytes -= d.record->bytes;
		d.record->bytes = 0;
		d.record->frames.clear();
	}
	std::map<uint64_t, decoder_state> decoders; // by AVCodecContext guest pointer
	std::vector<uint64_t> frame_pool;           // freed AVFrame guest objects
	std::vector<std::pair<uint64_t, uint64_t>> desc_pool; // freed (descriptor, AVBufferRef) guest objects
	std::map<uint64_t, size_t> packet_caps;     // guest packet data address -> its capacity
	std::vector<std::pair<uint64_t, size_t>> packet_pool;

	template <typename T> static T get(call &c, uint64_t base, size_t off)
	{
		T v{};
		c.mem().read(base + off, &v, sizeof(T));
		return v;
	}
	template <typename T> static void put(call &c, uint64_t base, size_t off, T v)
	{
		c.mem().write(base + off, &v, sizeof(T));
	}
	void log(const std::string &line) const { if (log_fn) log_fn(line); }
	void note(const std::string &line) { if (noted.insert(line).second) log("hle: " + line); }

	// The guest AVCodec object for a decoder ("h264"/"hevc"; FFmpeg's AVCodec: its name at 0, type, id)
	uint64_t codec_object(call &c, const char *name, int codec_id)
	{
		uint64_t &slot = codec_id == CODEC_ID_HEVC ? codec_hevc : codec_h264;
		if (!slot) {
			slot = c.hle().alloc(112, 16);
			const uint64_t str = c.hle().alloc_string(name);
			put<uint64_t>(c, slot, CODEC_NAME, str);
			put<uint64_t>(c, slot, CODEC_LONG_NAME, str);
			put<int32_t>(c, slot, CODEC_TYPE, 0);
			put<int32_t>(c, slot, CODEC_ID, codec_id);
			codec_names[slot] = name;
		}
		return slot;
	}

	// The AVFrame's reference to a published picture is released (receive_frame re-using the frame, or
	// av_frame_free)
	void unref_frame(call &c, uint64_t frame)
	{
		if (!frame) return;
		const uint64_t desc = get<uint64_t>(c, frame, FR_DATA);
		if (desc) {
			const uint32_t fd = get<uint32_t>(c, desc, DRM_OBJECTS + DRM_OBJ_FD);
			if (frames) frames->release(fd);
			desc_pool.push_back({ desc, get<uint64_t>(c, frame, FR_BUF) });
			put<uint64_t>(c, frame, FR_DATA, 0);
		}
		put<uint64_t>(c, frame, FR_BUF, 0);
		put<int32_t>(c, frame, FR_FORMAT, -1);
		put<int64_t>(c, frame, FR_PTS, NO_PTS);
		put<int64_t>(c, frame, FR_PKT_DTS, NO_PTS);
	}
};

spike3_video_libs::spike3_video_libs() : m_impl(std::make_unique<impl>()) {}
spike3_video_libs::~spike3_video_libs() = default;

void spike3_video_libs::start(std::function<void (const std::string &)> log,
	std::function<bool (const std::string &, std::vector<uint8_t> &)> read_file, spike3_video_frames *frames)
{
	impl &s = *m_impl;
	using call = spike3_hle::call;
	s.log_fn = std::move(log);
	s.read_file = std::move(read_file);
	s.frames = frames;
	s.noted.clear();
	s.codec_names.clear();
	s.codec_h264 = s.codec_hevc = s.hw_config = 0;
	s.formats.clear();
	s.decoders.clear();
	s.clip_caches.clear();
	s.par_clip.clear();
	s.ctx_clip.clear();
	s.clip_cache_bytes = 0;
	s.frame_pool.clear();
	s.desc_pool.clear();
	s.streams.clear();
	s.allocations.clear();
	s.packet_caps.clear();
	s.packet_pool.clear();

	// ---- libavutil
	s.avutil = {
		{ "av_free", [&s](call &c) {
			auto it = s.allocations.find(c.x(0));
			if (it != s.allocations.end()) {
				c.mem().unmap(it->first, it->second);
				s.allocations.erase(it);
			}
		} },
		{ "av_malloc", [&s](call &c) {
			const auto size = c.x(0);
			if (!size || size > (512u << 20)) { c.ret(0); return; }
			const auto addr = c.mem().map(0, size, spike3_memory::PROT_READ | spike3_memory::PROT_WRITE);
			if (addr) s.allocations[addr] = size;
			c.ret(addr);
		} },
		{ "av_frame_alloc", [&s](call &c) {
			uint64_t frame = 0;
			if (!s.frame_pool.empty()) {
				frame = s.frame_pool.back();
				s.frame_pool.pop_back();
				const uint8_t zero[512] = {};
				c.mem().write(frame, zero, sizeof(zero));
			} else {
				frame = c.hle().alloc(512, 16);
			}
			c.ret(frame);
		} },
		{ "av_frame_free", [&s](call &c) {
			// (AVFrame **frame)
			if (c.x(0)) {
				const uint64_t f = s.get<uint64_t>(c, c.x(0), 0);
				if (f) {
					s.unref_frame(c, f);
					s.frame_pool.push_back(f);
				}
				s.put<uint64_t>(c, c.x(0), 0, 0);
			}
			c.ret(0);
		} },
		{ "av_hwdevice_find_type_by_name", [&s](call &c) {
			const std::string name = c.str(0);
			s.note("av_hwdevice_find_type_by_name(\"" + name + "\")");
			c.ret(name == "drm" ? uint64_t(HW_TYPE_DRM) : 0);
		} },
		{ "av_hwdevice_ctx_create", [&s](call &c) {
			// (AVBufferRef **device_ctx, enum AVHWDeviceType type, const char *device, AVDictionary *opts, int flags)
			s.note("av_hwdevice_ctx_create(type " + std::to_string(int32_t(c.x(1))) + ", device \"" + (c.x(2) ? c.str(2) : std::string("(null)")) + "\")");
			if (!c.x(0)) { c.ret(int64_t(AVERROR_ENOENT)); return; }
			const uint64_t ref = c.hle().alloc(32, 8), devctx = c.hle().alloc(64, 8);
			s.put<int32_t>(c, devctx, 16, HW_TYPE_DRM); // AVHWDeviceContext.type
			s.put<uint64_t>(c, ref, BR_DATA, devctx);
			s.put<uint64_t>(c, ref, BR_SIZE, 48);
			s.put<uint64_t>(c, c.x(0), 0, ref);
			c.ret(0);
		} },
		{ "av_log_set_level", [](call &c) { c.ret(0); } },
		{ "av_strerror", [&s](call &c) {
			// (int errnum, char *errbuf, size_t errbuf_size)
			const std::string text = "av error " + std::to_string(int32_t(c.x(0)));
			if (c.x(1) && c.x(2) > text.size()) c.mem().write(c.x(1), text.c_str(), text.size() + 1);
			c.ret(0);
		} },
	};

	// ---- libavcodec
	s.avcodec = {
		{ "avcodec_find_decoder_by_name", [&s](call &c) {
			// (const char *name) -> const AVCodec *: the board's hardware decoders (a v4l2mem2mem name) are
			// answered with the software ones of the same codec
			const std::string name = c.str(0);
			s.note("avcodec_find_decoder_by_name(\"" + name + "\")");
			if (name.find("hevc") != std::string::npos || name.find("h265") != std::string::npos)
				c.ret(s.codec_object(c, "hevc", CODEC_ID_HEVC));
			else if (name.find("h264") != std::string::npos || name.find("avc") != std::string::npos || name == "libopenh264")
				c.ret(s.codec_object(c, "h264", CODEC_ID_H264));
			else c.ret(0);
		} },
		{ "avcodec_alloc_context3", [&s](call &c) {
			// (const AVCodec *codec) -> AVCodecContext *
			const uint64_t ctx = c.hle().alloc(976, 16);
			const uint64_t codec = c.x(0);
			s.put<uint64_t>(c, ctx, CTX_CODEC, codec);
			if (codec) {
				s.put<int32_t>(c, ctx, CTX_CODEC_ID, s.get<int32_t>(c, codec, CODEC_ID));
				s.put<int32_t>(c, ctx, CTX_CODEC_TYPE, s.get<int32_t>(c, codec, CODEC_TYPE));
			}
			c.ret(ctx);
		} },
		{ "avcodec_get_hw_config", [&s](call &c) {
			// (const AVCodec *codec, int index) -> const AVCodecHWConfig *: one DRM prime config
			if (c.x(1) != 0) { c.ret(0); return; }
			if (!s.hw_config) {
				s.hw_config = c.hle().alloc(32, 8);
				s.put<int32_t>(c, s.hw_config, HW_PIX_FMT, PIX_DRM_PRIME);
				s.put<int32_t>(c, s.hw_config, HW_METHODS, HW_METHOD_DEVICE_CTX);
				s.put<int32_t>(c, s.hw_config, HW_DEVICE_TYPE, HW_TYPE_DRM);
			}
			c.ret(s.hw_config);
		} },
		{ "avcodec_parameters_to_context", [&s](call &c) {
			// (AVCodecContext *ctx, const AVCodecParameters *par)
			const uint64_t ctx = c.x(0), par = c.x(1);
			if (!ctx || !par) { c.ret(int64_t(AVERROR_ENOENT)); return; }
			auto pc = s.par_clip.find(par);
			if (pc != s.par_clip.end()) s.ctx_clip[ctx] = pc->second;
			s.put<int32_t>(c, ctx, CTX_CODEC_TYPE, s.get<int32_t>(c, par, PAR_TYPE));
			s.put<int32_t>(c, ctx, CTX_CODEC_ID, s.get<int32_t>(c, par, PAR_ID));
			s.put<uint32_t>(c, ctx, CTX_CODEC_TAG, s.get<uint32_t>(c, par, PAR_TAG));
			s.put<int64_t>(c, ctx, CTX_BIT_RATE, s.get<int64_t>(c, par, PAR_BITRATE));
			s.put<int32_t>(c, ctx, CTX_WIDTH, s.get<int32_t>(c, par, PAR_WIDTH));
			s.put<int32_t>(c, ctx, CTX_HEIGHT, s.get<int32_t>(c, par, PAR_HEIGHT));
			s.put<int32_t>(c, ctx, CTX_PIX_FMT, PIX_YUV420P);
			const uint64_t ed = s.get<uint64_t>(c, par, PAR_EXTRADATA);
			const int32_t eds = s.get<int32_t>(c, par, PAR_EXTRADATA_SIZE);
			if (ed && eds > 0 && eds < (1 << 22)) {
				std::vector<uint8_t> tmp(static_cast<size_t>(eds));
				c.mem().read(ed, tmp.data(), tmp.size());
				const uint64_t dst = c.hle().alloc(uint64_t(eds) + 64, 16);
				c.mem().write(dst, tmp.data(), tmp.size());
				s.put<uint64_t>(c, ctx, CTX_EXTRADATA, dst);
				s.put<int32_t>(c, ctx, CTX_EXTRADATA_SIZE, eds);
			}
			c.ret(0);
		} },
		{ "avcodec_open2", [&s](call &c) {
			// (AVCodecContext *ctx, const AVCodec *codec, AVDictionary **options)
			const uint64_t ctx = c.x(0), codec = c.x(1);
			if (!ctx) { c.ret(int64_t(AVERROR_ENOENT)); return; }
			impl::decoder_state &d = s.decoders[ctx];
			int32_t codec_id = s.get<int32_t>(c, ctx, CTX_CODEC_ID);
			if (codec_id != CODEC_ID_H264 && codec_id != CODEC_ID_HEVC) {
				auto it = s.codec_names.find(codec);
				if (it != s.codec_names.end()) codec_id = it->second == "hevc" ? CODEC_ID_HEVC : CODEC_ID_H264;
			}
			const uint64_t ed = s.get<uint64_t>(c, ctx, CTX_EXTRADATA);
			const int32_t eds = s.get<int32_t>(c, ctx, CTX_EXTRADATA_SIZE);
			std::vector<uint8_t> extra;
			if (ed && eds > 0 && eds < (1 << 22)) {
				extra.resize(size_t(eds));
				c.mem().read(ed, extra.data(), extra.size());
			}
			const uint32_t w = uint32_t(s.get<int32_t>(c, ctx, CTX_WIDTH)), h = uint32_t(s.get<int32_t>(c, ctx, CTX_HEIGHT));
			auto cc = s.ctx_clip.find(ctx);
			if (cc != s.ctx_clip.end()) d.clip_key = cc->second;
			if (!d.clip_key) {
				// No parameters_to_context match: the stream whose codec record this context copies
				uint64_t match = 0;
				int matches = 0;
				for (const auto &entry : s.formats) {
					const spike3_mp4 &m = entry.second.mp4;
					if (m.codec_id == codec_id && m.width == w && m.height == h && m.extradata == extra) {
						match = entry.second.clip_key;
						if (++matches > 1) break;
					}
				}
				if (matches == 1) d.clip_key = match;
			}
			auto ci = s.clip_caches.find(d.clip_key);
			std::shared_ptr<impl::clip_cache> cache = ci != s.clip_caches.end() ? ci->second : nullptr;
			if (cache && cache->complete && !cache->frames.empty()) {
				d.replay = cache;
				d.replay_next = 0;
				d.replay_started = false;
				d.pending.clear();
				d.draining = false;
				d.record.reset();
				d.dec.reset();
				s.note("video: cached clip replayed (" + std::to_string(cache->frames.size()) + " pictures)");
				s.put<uint64_t>(c, ctx, CTX_CODEC, codec);
				s.put<int32_t>(c, ctx, CTX_PIX_FMT, PIX_DRM_PRIME);
				if (codec_id) s.put<int32_t>(c, ctx, CTX_CODEC_ID, codec_id);
				c.ret(0);
				return;
			}
			d.replay.reset();
			d.replay_next = 0;
			d.replay_started = false;
			d.dec = std::make_unique<spike3_video_decoder>();
			if (!d.opened) { s.note("video: " + spike3_video_decoder::available()); d.opened = true; }
			d.dec->set_pool(s.frames);
			if (!d.dec->open(codec_id, w, h, extra.empty() ? nullptr : extra.data(), extra.size())) {
				// Keep the context usable but pictureless: the game still receives and drains packets,
				// then receives EOF instead of polling EAGAIN forever on a missing host decoder.
				d.dec.reset();
			}
			d.pending.clear();
			d.draining = false;
			if (cache && !cache->recording_disabled && s.clip_cache_bytes < CLIP_CACHE_MAX_BYTES) {
				if (!cache->complete && !cache->frames.empty()) {
					s.clip_cache_bytes -= cache->bytes;
					cache->bytes = 0;
					cache->frames.clear();
				}
				d.record = cache;
			}
			s.put<uint64_t>(c, ctx, CTX_CODEC, codec);
			s.put<int32_t>(c, ctx, CTX_PIX_FMT, PIX_DRM_PRIME);
			if (codec_id) s.put<int32_t>(c, ctx, CTX_CODEC_ID, codec_id);
			c.ret(0);
		} },
		{ "avcodec_send_packet", [&s](call &c) {
			// (AVCodecContext *ctx, const AVPacket *pkt): NULL (or an empty packet) ends the stream
			auto it = s.decoders.find(c.x(0));
			if (it == s.decoders.end()) { c.ret(int64_t(AVERROR_ENOENT)); return; }
			impl::decoder_state &d = it->second;
			const uint64_t data = c.x(1) ? s.get<uint64_t>(c, c.x(1), PKT_DATA) : 0;
			const int32_t size = c.x(1) ? s.get<int32_t>(c, c.x(1), PKT_SIZE) : 0;
			if (!c.x(1) || !data || size <= 0) {
				// FFmpeg's drain: a NULL packet or one with no data enters it too (the game sends an
				// emptied packet at the end of a clip, and waits on receive_frame for AVERROR_EOF)
				if (!d.draining) {
					d.draining = true;
					if (d.replay) {
						while (d.replay_next < d.replay->frames.size()) d.pending.push_back(d.replay->frames[d.replay_next++]);
					} else if (d.dec) {
						d.dec->flush();
						d.dec->receive(d.pending);
					}
				}
				c.ret(0);
				return;
			}
			const int64_t pts = s.get<int64_t>(c, c.x(1), PKT_PTS);
			if (d.replay) {
				if (!d.replay_started) {
					d.replay_started = true;
					const auto &frames = d.replay->frames;
					if (!frames.empty() && pts > frames.front().pts) {
						size_t at = 0;
						while (at < frames.size() && frames[at].pts < pts) ++at;
						d.replay_next = at;
					}
				}
				if (d.replay_next < d.replay->frames.size()) d.pending.push_back(d.replay->frames[d.replay_next++]);
				c.ret(0);
				return;
			}
			const uint8_t *bytes = static_cast<const uint8_t *>(c.mem().host(data, uint64_t(size), false));
			if (bytes && d.dec) d.dec->send(bytes, size_t(size), pts);
			if (d.dec) d.dec->receive(d.pending);
			c.ret(0);
		} },
		{ "avcodec_receive_frame", [&s](call &c) {
			// (AVCodecContext *ctx, AVFrame *frame): a decoded picture as a DRM prime frame (a descriptor
			// with the sentinel dma-buf number the EGL layer maps to the pixels)
			auto it = s.decoders.find(c.x(0));
			if (it == s.decoders.end()) { c.ret(int64_t(AVERROR_ENOENT)); return; }
			impl::decoder_state &d = it->second;
			const uint64_t frame = c.x(1);
			if (!frame) { c.ret(int64_t(AVERROR_ENOENT)); return; }
			s.unref_frame(c, frame);
			if (d.dec) d.dec->receive(d.pending);
			if (d.pending.empty()) {
				if (d.draining && (d.replay || !d.dec || d.dec->finished())) {
					if (d.record && !d.record->complete && d.record->samples && d.record->frames.size() == d.record->samples) {
						d.record->complete = true;
						s.note("video: clip cached (" + std::to_string(d.record->frames.size()) + " pictures)");
					}
					c.ret(int64_t(AVERROR_EOF));
				} else {
					c.ret(int64_t(AVERROR_EAGAIN));
				}
				return;
			}
			spike3_video_decoder::picture pic = std::move(d.pending.front());
			d.pending.erase(d.pending.begin());
			if (d.record && !d.record->complete && !pic.rgba.empty()) {
				const size_t bytes = pic.rgba.size();
				if (d.record->samples && d.record->frames.size() < d.record->samples && s.clip_cache_bytes + bytes <= CLIP_CACHE_MAX_BYTES) {
					d.record->frames.push_back(pic);
					d.record->bytes += bytes;
					s.clip_cache_bytes += bytes;
				} else {
					d.record->recording_disabled = true;
					s.clip_cache_bytes -= d.record->bytes;
					d.record->bytes = 0;
					d.record->frames.clear();
					d.record.reset();
				}
			}
			const uint32_t fd = s.frames ? s.frames->publish(std::move(pic.rgba), pic.width, pic.height, pic.stride, FOURCC_ABGR8888) : 0;
			uint64_t desc = 0, ref = 0;
			if (!s.desc_pool.empty()) {
				desc = s.desc_pool.back().first; ref = s.desc_pool.back().second;
				s.desc_pool.pop_back();
			} else {
				desc = c.hle().alloc(DRM_DESC_BYTES, 8);
				ref = c.hle().alloc(32, 8);
			}
			s.put<int32_t>(c, desc, 0, 1); // nb_objects
			s.put<int32_t>(c, desc, DRM_NB_LAYERS, 1);
			s.put<int32_t>(c, desc, DRM_OBJECTS + DRM_OBJ_FD, int32_t(fd));
			s.put<uint64_t>(c, desc, DRM_OBJECTS + DRM_OBJ_SIZE, uint64_t(pic.stride) * pic.height);
			s.put<uint64_t>(c, desc, DRM_OBJECTS + DRM_OBJ_MODIFIER, 0);
			s.put<uint32_t>(c, desc, DRM_LAYERS + DRM_LAYER_FORMAT, FOURCC_ABGR8888);
			s.put<int32_t>(c, desc, DRM_LAYERS + DRM_LAYER_NB_PLANES, 1);
			s.put<int32_t>(c, desc, DRM_LAYERS + DRM_LAYER_PLANES + DRM_PLANE_OBJECT, 0);
			s.put<int64_t>(c, desc, DRM_LAYERS + DRM_LAYER_PLANES + DRM_PLANE_OFFSET, 0);
			s.put<int64_t>(c, desc, DRM_LAYERS + DRM_LAYER_PLANES + DRM_PLANE_PITCH, int64_t(pic.stride));
			s.put<uint64_t>(c, ref, 0, 0);
			s.put<uint64_t>(c, ref, BR_DATA, desc);
			s.put<uint64_t>(c, ref, BR_SIZE, DRM_DESC_BYTES);
			s.put<uint64_t>(c, frame, FR_DATA, desc);
			s.put<int32_t>(c, frame, FR_LINESIZE, int32_t(pic.stride));
			s.put<int32_t>(c, frame, FR_WIDTH, int32_t(pic.width));
			s.put<int32_t>(c, frame, FR_HEIGHT, int32_t(pic.height));
			s.put<int32_t>(c, frame, FR_FORMAT, PIX_DRM_PRIME);
			s.put<int64_t>(c, frame, FR_PTS, pic.pts);
			s.put<int64_t>(c, frame, FR_PKT_DTS, pic.pts);
			s.put<uint64_t>(c, frame, FR_BUF, ref);
			c.ret(0);
		} },
		{ "avcodec_flush_buffers", [&s](call &c) {
			auto it = s.decoders.find(c.x(0));
			if (it != s.decoders.end()) {
				impl::decoder_state &d = it->second;
				if (d.dec) d.dec->reset();
				if (d.replay) { d.replay_next = 0; d.replay_started = false; }
				d.pending.clear();
				d.draining = false;
				if (d.record) {
					s.clear_record(d);
					d.record.reset();
				}
			}
			c.ret(0);
		} },
		{ "avcodec_free_context", [&s](call &c) {
			// (AVCodecContext **ctx)
			if (c.x(0)) {
				const uint64_t ctx = s.get<uint64_t>(c, c.x(0), 0);
				if (ctx) {
					auto it = s.decoders.find(ctx);
					if (it != s.decoders.end()) {
						if (it->second.record && !it->second.record->complete) s.clear_record(it->second);
						s.decoders.erase(it);
					}
					s.ctx_clip.erase(ctx);
				}
				s.put<uint64_t>(c, c.x(0), 0, 0);
			}
			c.ret(0);
		} },
		{ "av_packet_unref", [&s](call &c) {
			// (AVPacket *pkt): the packet's buffer goes back to the pool, its fields to their defaults
			const uint64_t pkt = c.x(0);
			if (!pkt) { c.ret(0); return; }
			const uint64_t data = s.get<uint64_t>(c, pkt, PKT_DATA);
			if (data) {
				auto it = s.packet_caps.find(data);
				if (it != s.packet_caps.end()) { s.packet_pool.push_back({ data, it->second }); s.packet_caps.erase(it); }
			}
			s.put<uint64_t>(c, pkt, PKT_BUF, 0);
			s.put<int64_t>(c, pkt, PKT_PTS, NO_PTS);
			s.put<int64_t>(c, pkt, PKT_DTS, NO_PTS);
			s.put<uint64_t>(c, pkt, PKT_DATA, 0);
			s.put<int32_t>(c, pkt, PKT_SIZE, 0);
			s.put<int32_t>(c, pkt, PKT_STREAM_INDEX, 0);
			s.put<int32_t>(c, pkt, PKT_FLAGS, 0);
			s.put<uint64_t>(c, pkt, PKT_SIDE_DATA, 0);
			s.put<int32_t>(c, pkt, PKT_SIDE_ELEMS, 0);
			s.put<int64_t>(c, pkt, PKT_DURATION, 0);
			s.put<int64_t>(c, pkt, PKT_POS, -1);
			c.ret(0);
		} },
	};

	// ---- libavformat
	s.avformat = {
		{ "avio_alloc_context", [&s](call &c) {
			if (!c.x(0) || !c.x(1) || c.x(1) > (512u << 20) || !c.x(4)) { c.ret(0); return; }
			const auto pb = c.hle().alloc(256, 16);
			if (pb) {
				s.streams[pb] = { c.x(0), c.x(1), c.x(3), c.x(4), {} };
				s.put<uint64_t>(c, pb, 8, c.x(0));
				s.put<int32_t>(c, pb, 16, int32_t(c.x(1)));
			}
			c.ret(pb);
		} },
		{ "avio_context_free", [&s](call &c) {
			if (!c.x(0)) return;
			auto it = s.streams.find(s.get<uint64_t>(c, c.x(0), 0));
			if (it != s.streams.end()) {
				// The caller releases its buffer separately with av_free.
				s.streams.erase(it);
			}
			s.put<uint64_t>(c, c.x(0), 0, 0);
		} },
		{ "avformat_alloc_context", [](call &c) { c.ret(c.hle().alloc(512, 16)); } },
		{ "avformat_open_input", [&s](call &c) {
			// (AVFormatContext **ps, const char *url, const AVInputFormat *fmt, AVDictionary **options)
			const std::string url = c.x(1) ? c.str(1) : std::string();
			s.note("avformat_open_input(\"" + url + "\")");
			const uint64_t pp = c.x(0);
			if (!pp) { c.ret(int64_t(AVERROR_ENOENT)); return; }
			const auto fmt = s.get<uint64_t>(c, pp, 0);
			const auto pb = fmt ? s.get<uint64_t>(c, fmt, 32) : 0;
			if (s.streams.count(pb)) { s.read_more(c, pp, pb); return; }
			std::vector<uint8_t> bytes;
			if (url.empty() || !s.read_file || !s.read_file(url, bytes) || bytes.empty()) {
				s.put<uint64_t>(c, pp, 0, 0);
				c.ret(int64_t(AVERROR_ENOENT));
				return;
			}
			s.open_media(c, pp, url, std::move(bytes));
		} },
		{ "avformat_find_stream_info", [&s](call &c) { c.ret(s.formats.count(c.x(0)) ? 0 : int64_t(AVERROR_ENOENT)); } },
		{ "av_find_best_stream", [&s](call &c) {
			// (AVFormatContext *ic, enum AVMediaType type, int wanted_stream_nb, int related_stream,
			//  AVCodec **decoder_ret, int flags): the one video stream, 0
			auto it = s.formats.find(c.x(0));
			if (it == s.formats.end() || int32_t(c.x(1)) != 0) { c.ret(int64_t(AVERROR_ENOENT)); return; }
			if (c.x(4)) {
				// decoder_ret: the stream's decoder (its software one)
				const int cid = it->second.mp4.codec_id;
				const bool hevc = cid == CODEC_ID_HEVC;
				s.put<uint64_t>(c, c.x(4), 0, s.codec_object(c, hevc ? "hevc" : "h264", hevc ? CODEC_ID_HEVC : CODEC_ID_H264));
			}
			c.ret(0);
		} },
		{ "av_read_frame", [&s](call &c) {
			// (AVFormatContext *s, AVPacket *pkt): the next sample, its bytes in a guest buffer
			auto it = s.formats.find(c.x(0));
			const uint64_t pkt = c.x(1);
			if (it == s.formats.end() || !pkt) { c.ret(int64_t(AVERROR_ENOENT)); return; }
			impl::format_state &st = it->second;
			if (st.next >= st.mp4.samples.size()) {
				st.drained = true;
				c.ret(int64_t(AVERROR_EOF));
				return;
			}
			const spike3_mp4::sample &sm = st.mp4.samples[st.next];
			const int64_t next_dts = st.next + 1 < st.mp4.samples.size() ? st.mp4.samples[st.next + 1].dts : sm.dts;
			st.next++;
			// a buffer for the packet's bytes: one of the pool that is big enough, else a new one
			uint64_t buf = 0;
			size_t cap = 0;
			for (size_t i = 0; i < s.packet_pool.size(); i++) {
				if (s.packet_pool[i].second >= sm.size) {
					buf = s.packet_pool[i].first; cap = s.packet_pool[i].second;
					s.packet_pool.erase(s.packet_pool.begin() + std::ptrdiff_t(i));
					break;
				}
			}
			if (!buf) {
				cap = size_t(sm.size) + 64;
				buf = c.hle().alloc(cap, 16);
				if (!buf) { c.ret(int64_t(AVERROR_ENOENT)); return; }
			}
			c.mem().write(buf, st.mp4.file + sm.offset, sm.size);
			const uint8_t zero[64] = {};
			c.mem().write(buf + sm.size, zero, 64); // AV_INPUT_BUFFER_PADDING_SIZE
			s.packet_caps[buf] = cap;
			s.put<uint64_t>(c, pkt, PKT_BUF, 0);
			s.put<int64_t>(c, pkt, PKT_PTS, sm.pts);
			s.put<int64_t>(c, pkt, PKT_DTS, sm.dts);
			s.put<uint64_t>(c, pkt, PKT_DATA, buf);
			s.put<int32_t>(c, pkt, PKT_SIZE, int32_t(sm.size));
			s.put<int32_t>(c, pkt, PKT_STREAM_INDEX, 0);
			s.put<int32_t>(c, pkt, PKT_FLAGS, sm.key ? 1 : 0); // AV_PKT_FLAG_KEY
			s.put<uint64_t>(c, pkt, PKT_SIDE_DATA, 0);
			s.put<int32_t>(c, pkt, PKT_SIDE_ELEMS, 0);
			s.put<int64_t>(c, pkt, PKT_DURATION, next_dts - sm.dts);
			s.put<int64_t>(c, pkt, PKT_POS, int64_t(sm.offset));
			c.ret(0);
		} },
		{ "avformat_seek_file", [&s](call &c) {
			// (AVFormatContext *s, int stream_index, int64_t min_ts, int64_t ts, int64_t max_ts, int flags):
			// the key frame at or before ts (ts in stream time_base units, or AV_TIME_BASE when -1)
			auto it = s.formats.find(c.x(0));
			if (it == s.formats.end()) { c.ret(int64_t(AVERROR_ENOENT)); return; }
			const spike3_mp4 &m = it->second.mp4;
			int64_t target = int64_t(c.x(3));
			if (int32_t(c.x(1)) < 0 && target != INT64_MIN) target = target * int64_t(m.timescale) / 1000000;
			size_t key = 0;
			for (size_t i = 0; i < m.samples.size(); i++)
				if (m.samples[i].key && m.samples[i].pts <= target) key = i;
			it->second.next = key;
			it->second.drained = false;
			c.ret(0);
		} },
		{ "avformat_close_input", [&s](call &c) {
			// (AVFormatContext **s)
			if (c.x(0)) {
				const uint64_t fmt = s.get<uint64_t>(c, c.x(0), 0);
				if (fmt) {
					auto it = s.formats.find(fmt);
					if (it != s.formats.end()) {
						if (it->second.par_guest) s.par_clip.erase(it->second.par_guest);
						s.formats.erase(it);
					}
				}
				s.put<uint64_t>(c, c.x(0), 0, 0);
			}
			c.ret(0);
		} },
		{ "avformat_free_context", [&s](call &c) {
			auto it = s.formats.find(c.x(0));
			if (it != s.formats.end()) {
				if (it->second.par_guest) s.par_clip.erase(it->second.par_guest);
				s.formats.erase(it);
			}
			c.ret(0);
		} },
		{ "avio_seek", [](call &c) { c.ret(int64_t(-1)); } },
	};
}

std::vector<spike3_hle::stand_in> spike3_video_libs::libraries()
{
	impl &s = *m_impl;
	std::vector<spike3_hle::stand_in> out;
	auto add = [&out](const char *soname, std::vector<std::pair<std::string, spike3_hle::handler>> &fns, const char *version) {
		spike3_hle::stand_in lib;
		lib.soname = soname;
		lib.path = std::string("/usr/lib64/") + soname;
		for (auto &f : fns) {
			lib.functions.push_back({ f.first, f.second });
			lib.versions[f.first] = version;
		}
		out.push_back(std::move(lib));
	};
	add("libavutil.so.57", s.avutil, "LIBAVUTIL_57");
	add("libavcodec.so.59", s.avcodec, "LIBAVCODEC_59");
	add("libavformat.so.59", s.avformat, "LIBAVFORMAT_59");
	// the card's libavfilter imports from avutil and avcodec; the game only has it as DT_NEEDED, so an empty one
	spike3_hle::stand_in filter;
	filter.soname = "libavfilter.so.8";
	filter.path = "/usr/lib64/libavfilter.so.8";
	out.push_back(std::move(filter));
	return out;
}
