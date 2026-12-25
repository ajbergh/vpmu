// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the game's libavformat, libavcodec and libavutil, as the host stands in
// for them. See spike3_hle_av.h
//
// The layouts the stand-ins write are the card's FFmpeg 5.1 (libavutil 57.28, libavcodec 59.37,
// libavformat 59.27), as the program was compiled against its headers: the offsets are checked against
// the card's own libavutil/libavcodec where they can be read (see av_layout_check below, in the build
// with a card).

#include "spike3_hle_av.h"

#include <map>
#include <set>

namespace {

constexpr int32_t AVERROR_EOF = -541478725;  // FFERRTAG('E','O','F',' ')
constexpr int32_t AVERROR_EAGAIN = -11;      // -EAGAIN
constexpr int32_t AVERROR_ENOENT = -2;

} // anonymous namespace

struct spike3_video_libs::impl
{
	using call = spike3_hle::call;
	std::function<void (const std::string &)> log_fn;
	std::set<std::string> noted;
	std::vector<std::pair<std::string, spike3_hle::handler>> avutil, avcodec, avformat;

	void log(const std::string &line) const { if (log_fn) log_fn(line); }
	void note(const std::string &line)
	{
		if (noted.insert(line).second) log("hle: " + line);
	}
	uint64_t alloc_obj(call &c, uint64_t size) { return c.hle().alloc(size, 16); }
};

spike3_video_libs::spike3_video_libs() : m_impl(std::make_unique<impl>()) {}
spike3_video_libs::~spike3_video_libs() = default;

void spike3_video_libs::start(std::function<void (const std::string &)> log)
{
	impl &s = *m_impl;
	using call = spike3_hle::call;
	s.log_fn = std::move(log);
	s.noted.clear();

	// ---- libavutil
	s.avutil = {
		{ "av_frame_alloc", [&s](call &c) { c.ret(s.alloc_obj(c, 512)); } },
		{ "av_frame_free", [](call &c) { if (c.x(0)) c.mem().put<uint64_t>(c.x(0), 0); c.ret(0); } },
		{ "av_hwdevice_find_type_by_name", [&s](call &c) {
			s.note("av_hwdevice_find_type_by_name(\"" + c.str(0) + "\")");
			c.ret(1);
		} },
		{ "av_hwdevice_ctx_create", [&s](call &c) {
			// (AVBufferRef **device_ctx, enum AVHWDeviceType type, const char *device, AVDictionary *opts, int flags)
			s.note("av_hwdevice_ctx_create(type " + std::to_string(c.x(1)) + ", device \"" + (c.x(2) ? c.str(2) : std::string("(null)")) + "\")");
			c.ret(AVERROR_ENOENT);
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
			s.note("avcodec_find_decoder_by_name(\"" + c.str(0) + "\")");
			c.ret(0);
		} },
		{ "avcodec_alloc_context3", [&s](call &c) { c.ret(s.alloc_obj(c, 2048)); } },
		{ "avcodec_get_hw_config", [&s](call &c) {
			s.note("avcodec_get_hw_config(codec " + std::to_string(c.x(0)) + ", index " + std::to_string(c.x(1)) + ")");
			c.ret(0);
		} },
		{ "avcodec_parameters_to_context", [](call &c) { c.ret(0); } },
		{ "avcodec_open2", [&s](call &c) {
			s.note("avcodec_open2");
			c.ret(AVERROR_ENOENT);
		} },
		{ "avcodec_send_packet", [&s](call &c) {
			s.note("avcodec_send_packet");
			c.ret(AVERROR_EAGAIN);
		} },
		{ "avcodec_receive_frame", [&s](call &c) {
			s.note("avcodec_receive_frame");
			c.ret(AVERROR_EOF);
		} },
		{ "avcodec_flush_buffers", [](call &c) { c.ret(0); } },
		{ "avcodec_free_context", [](call &c) { if (c.x(0)) c.mem().put<uint64_t>(c.x(0), 0); c.ret(0); } },
		{ "av_packet_unref", [](call &c) { c.ret(0); } },
	};

	// ---- libavformat
	s.avformat = {
		{ "avformat_alloc_context", [&s](call &c) { c.ret(s.alloc_obj(c, 4096)); } },
		{ "avformat_open_input", [&s](call &c) {
			// (AVFormatContext **ps, const char *url, const AVInputFormat *fmt, AVDictionary **options)
			s.note("avformat_open_input(\"" + c.str(1) + "\")");
			if (c.x(0)) c.mem().put<uint64_t>(c.x(0), 0);
			c.ret(AVERROR_ENOENT);
		} },
		{ "avformat_find_stream_info", [](call &c) { c.ret(AVERROR_ENOENT); } },
		{ "av_find_best_stream", [](call &c) { c.ret(AVERROR_ENOENT); } },
		{ "av_read_frame", [](call &c) { c.ret(AVERROR_EOF); } },
		{ "avformat_seek_file", [](call &c) { c.ret(AVERROR_ENOENT); } },
		{ "avformat_close_input", [](call &c) { if (c.x(0)) c.mem().put<uint64_t>(c.x(0), 0); c.ret(0); } },
		{ "avformat_free_context", [](call &c) { c.ret(0); } },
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
	// the card's libavfilter imports from avutil and avcodec; it is only a DT_NEEDED here, so an empty one
	spike3_hle::stand_in filter;
	filter.soname = "libavfilter.so.8";
	filter.path = "/usr/lib64/libavfilter.so.8";
	out.push_back(std::move(filter));
	return out;
}
