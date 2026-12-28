// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the clips' pictures: frames store, MP4 demuxer, FFmpeg decoder found at
// run time. See spike3_hle_video.h

#include "spike3_hle_video.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>

#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#define SPIKE3_HAVE_SSE2 1
#endif

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <link.h>
#endif
#endif

namespace {

uint32_t be32(const uint8_t *p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }
uint16_t be16(const uint8_t *p) { return uint16_t((p[0] << 8) | p[1]); }
uint64_t be64(const uint8_t *p) { return (uint64_t(be32(p)) << 32) | be32(p + 4); }
constexpr uint32_t fourcc(const char *s) { return (uint32_t(uint8_t(s[0])) << 24) | (uint32_t(uint8_t(s[1])) << 16) | (uint32_t(uint8_t(s[2])) << 8) | uint8_t(s[3]); }

// One MP4 box: its type and its contents
struct box { uint32_t type = 0; const uint8_t *data = nullptr; uint64_t size = 0; };

std::vector<box> children(const uint8_t *p, uint64_t n)
{
	std::vector<box> out;
	uint64_t at = 0;
	while (at + 8 <= n) {
		uint64_t size = be32(p + at), head = 8;
		const uint32_t type = be32(p + at + 4);
		if (size == 1) { if (at + 16 > n) break; size = be64(p + at + 8); head = 16; }
		else if (size == 0) size = n - at;
		if (size < head || at + size > n) break;
		out.push_back({ type, p + at + head, size - head });
		at += size;
	}
	return out;
}

const box *find(const std::vector<box> &list, uint32_t type)
{
	for (const box &b : list) if (b.type == type) return &b;
	return nullptr;
}

// libavutil 57 / libavcodec 59 (FFmpeg 5.1): the offsets of the fields this reads and writes, from
// the headers the game was compiled against (libavutil 57.28.100, libavcodec 59.37.100)
constexpr size_t PKT_PTS = 8, PKT_DTS = 16, PKT_DATA = 24, PKT_SIZE = 32, PKT_STREAM_INDEX = 36;
constexpr size_t FRAME_DATA = 0, FRAME_LINESIZE = 64, FRAME_WIDTH = 104, FRAME_HEIGHT = 108, FRAME_FORMAT = 116, FRAME_PTS = 136;
constexpr size_t CTX_EXTRADATA = 88, CTX_EXTRADATA_SIZE = 96, CTX_WIDTH = 116, CTX_HEIGHT = 120;
constexpr int PIX_YUV420P = 0, PIX_YUVJ420P = 12, PIX_NV12 = 23;
constexpr int64_t NO_PTS = INT64_MIN;
constexpr int AVERROR_EAGAIN = -11, AVERROR_EOF = -541478725;
constexpr size_t MAX_READY_PICTURES = 8;
constexpr int OLDEST_MAJOR = 58, NEWEST_MAJOR = 66; // libavcodec 58 = FFmpeg 4.0, 63 = FFmpeg 9

template <typename T> T field(const void *base, size_t at) { T v; std::memcpy(&v, static_cast<const uint8_t *>(base) + at, sizeof(T)); return v; }
template <typename T> void set_field(void *base, size_t at, T v) { std::memcpy(static_cast<uint8_t *>(base) + at, &v, sizeof(T)); }

struct ff_system
{
	bool ok = false;
	std::string what;
	void *codec_lib = nullptr, *util_lib = nullptr;
	const void *(*find_by_name)(const char *) = nullptr;
	void *(*alloc_context3)(const void *) = nullptr;
	int (*open2)(void *, const void *, void **) = nullptr;
	void (*free_context)(void **) = nullptr;
	int (*send_packet)(void *, const void *) = nullptr;
	int (*receive_frame)(void *, void *) = nullptr;
	void (*flush_buffers)(void *) = nullptr;
	void *(*packet_alloc)() = nullptr;
	void (*packet_free)(void **) = nullptr;
	int (*new_packet)(void *, int) = nullptr;
	void (*packet_unref)(void *) = nullptr;
	void *(*frame_alloc)() = nullptr;
	void (*frame_free)(void **) = nullptr;
	void (*frame_unref)(void *) = nullptr;
	int (*opt_set)(void *, const char *, const char *, int) = nullptr;
	void *(*mallocz)(size_t) = nullptr;
	void (*av_free)(void *) = nullptr;
};

template <typename F> bool sym(void *lib, const char *name, F &out)
{
	out = nullptr;
	if (!lib) return false;
#if defined(_WIN32)
	out = reinterpret_cast<F>(reinterpret_cast<void *>(GetProcAddress(static_cast<HMODULE>(lib), name)));
#else
	out = reinterpret_cast<F>(dlsym(lib, name));
#endif
	return out != nullptr;
}

} // anonymous namespace

namespace {

#if defined(_WIN32)

std::wstring widen(const std::string &s) { return std::wstring(s.begin(), s.end()); }
std::string narrow(const std::wstring &w) { return std::string(w.begin(), w.end()); }

std::wstring module_dir(HMODULE m)
{
	wchar_t path[4096];
	const DWORD n = GetModuleFileNameW(m, path, 4096);
	if (!n || n >= 4096) return L"";
	std::wstring s(path, n);
	const size_t slash = s.find_last_of(L"\\/");
	return slash == std::wstring::npos ? L"" : s.substr(0, slash);
}

// The DLLs in `dir` whose file name begins with `prefix` ("avcodec", "avutil") and ends ".dll"
std::vector<std::wstring> dlls_in(const std::wstring &dir, const wchar_t *prefix)
{
	std::vector<std::wstring> out;
	if (dir.empty()) return out;
	WIN32_FIND_DATAW fd;
	const std::wstring pattern = dir + L"\\" + prefix + L"*.dll";
	HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
	if (h == INVALID_HANDLE_VALUE) return out;
	do { out.push_back(dir + L"\\" + fd.cFileName); } while (FindNextFileW(h, &fd));
	FindClose(h);
	std::sort(out.begin(), out.end(), [](const std::wstring &a, const std::wstring &b) { return a > b; });
	return out;
}

struct candidate { std::wstring codec, util; };

// "avcodec64-63.dll" beside its "avutil64-61.dll": VPX's build names them so (a build suffix then the
// library major); FFmpeg's own are "avcodec-63.dll" and "avutil-59.dll"
std::vector<candidate> candidates()
{
	std::vector<candidate> out;
	std::vector<std::wstring> dirs;
	if (const char *env = std::getenv("SPIKE3_FFMPEG")) dirs.push_back(widen(env));
	dirs.push_back(module_dir(GetModuleHandleW(nullptr))); // the program's folder (VPX's, where its FFmpeg is)
	dirs.push_back(module_dir(GetModuleHandleW(L"vpmu_plugin"))); // the plugin's own folder, in case
	for (const std::wstring &dir : dirs) {
		const auto codecs = dlls_in(dir, L"avcodec");
		const auto utils = dlls_in(dir, L"avutil");
		if (utils.empty()) continue;
		for (const std::wstring &c : codecs) out.push_back({ c, utils.front() });
	}
	return out;
}

HMODULE load_dll(const std::wstring &path)
{
	return LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
}

#else

// The libavcodec files to try: a directory SPIKE3_FFMPEG names, one the process has loaded already,
// beside the program, then the system's newest
std::vector<std::string> candidates()
{
	std::vector<std::string> out;
	if (const char *env = std::getenv("SPIKE3_FFMPEG")) {
		for (int major = NEWEST_MAJOR; major >= OLDEST_MAJOR; major--)
			out.push_back(std::string(env) + "/libavcodec.so." + std::to_string(major));
		out.push_back(std::string(env) + "/libavcodec.so");
	}
#if defined(__APPLE__)
	for (uint32_t i = 0, n = _dyld_image_count(); i < n; i++) {
		const char *name = _dyld_get_image_name(i);
		const char *base = name ? std::strrchr(name, '/') : nullptr;
		if (base && std::strncmp(base + 1, "libavcodec.", 11) == 0) out.push_back(name);
	}
	char exe[4096];
	uint32_t size = sizeof(exe);
	if (_NSGetExecutablePath(exe, &size) == 0) {
		if (char *slash = std::strrchr(exe, '/')) {
			*slash = 0;
			for (int major = NEWEST_MAJOR; major >= OLDEST_MAJOR; major--) out.push_back(std::string(exe) + "/../Frameworks/libavcodec." + std::to_string(major) + ".dylib");
			for (int major = NEWEST_MAJOR; major >= OLDEST_MAJOR; major--) out.push_back(std::string(exe) + "/libavcodec." + std::to_string(major) + ".dylib");
		}
	}
	for (int major = NEWEST_MAJOR; major >= OLDEST_MAJOR; major--) out.push_back("/opt/homebrew/lib/libavcodec." + std::to_string(major) + ".dylib");
	for (int major = NEWEST_MAJOR; major >= OLDEST_MAJOR; major--) out.push_back("/usr/local/lib/libavcodec." + std::to_string(major) + ".dylib");
#else
	dl_iterate_phdr([](dl_phdr_info *info, size_t, void *data) {
		const char *name = info->dlpi_name;
		const char *base = name ? std::strrchr(name, '/') : nullptr;
		if (base && std::strncmp(base + 1, "libavcodec.so", 13) == 0) static_cast<std::vector<std::string> *>(data)->push_back(name);
		return 0;
	}, &out);
	char exe[4096];
	const ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
	if (n > 0) {
		exe[n] = 0;
		if (char *slash = std::strrchr(exe, '/')) {
			*slash = 0;
			for (int major = NEWEST_MAJOR; major >= OLDEST_MAJOR; major--) out.push_back(std::string(exe) + "/libavcodec.so." + std::to_string(major));
		}
	}
	for (int major = NEWEST_MAJOR; major >= OLDEST_MAJOR; major--) out.push_back("libavcodec.so." + std::to_string(major));
	out.push_back("libavcodec.so");
#endif
	return out;
}

void *load_dll(const std::string &path) { return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL); }

#endif

template <typename F> bool sym_both(const ff_system &s, const char *name, F &out)
{
	return sym(s.codec_lib, name, out) || sym(s.util_lib, name, out);
}

bool resolve(ff_system &s)
{
	unsigned (*version)() = nullptr;
	if (!sym_both(s, "avcodec_version", version)) return false;
	const unsigned v = version();
	const int major = int(v >> 16);
	if (major < OLDEST_MAJOR || major > NEWEST_MAJOR) return false;
	if (!sym_both(s, "avcodec_find_decoder_by_name", s.find_by_name) || !sym_both(s, "avcodec_alloc_context3", s.alloc_context3) ||
		!sym_both(s, "avcodec_open2", s.open2) || !sym_both(s, "avcodec_free_context", s.free_context) ||
		!sym_both(s, "avcodec_send_packet", s.send_packet) || !sym_both(s, "avcodec_receive_frame", s.receive_frame) ||
		!sym_both(s, "avcodec_flush_buffers", s.flush_buffers) || !sym_both(s, "av_packet_alloc", s.packet_alloc) ||
		!sym_both(s, "av_packet_free", s.packet_free) || !sym_both(s, "av_new_packet", s.new_packet) ||
		!sym_both(s, "av_packet_unref", s.packet_unref) || !sym_both(s, "av_frame_alloc", s.frame_alloc) ||
		!sym_both(s, "av_frame_free", s.frame_free) || !sym_both(s, "av_frame_unref", s.frame_unref) ||
		!sym_both(s, "av_opt_set", s.opt_set) || !sym_both(s, "av_mallocz", s.mallocz) || !sym_both(s, "av_free", s.av_free))
		return false;
	s.what = "libavcodec " + std::to_string(major) + "." + std::to_string((v >> 8) & 0xff) + "." + std::to_string(v & 0xff);
	return true;
}

const ff_system &ff()
{
	static ff_system s;
	static bool tried = false;
	if (tried) return s;
	tried = true;
	if (sizeof(void *) != 8) { s.what = "FFmpeg libavcodec is used on 64-bit systems only"; return s; }
#if defined(_WIN32)
	for (const candidate &c : candidates()) {
		HMODULE codec = load_dll(c.codec);
		if (!codec) continue;
		HMODULE util = load_dll(c.util);
		ff_system t;
		t.codec_lib = codec; t.util_lib = util;
		if (resolve(t)) {
			const bool hevc = t.find_by_name("hevc") != nullptr, h264 = t.find_by_name("h264") != nullptr;
			std::string path = narrow(c.codec);
			s = t;
			s.ok = true;
			s.what = "FFmpeg's libavcodec (" + path + "), " + t.what + (h264 ? ", decoder h264" : "") + (hevc ? ", hevc" : "");
			return s;
		}
		if (util) FreeLibrary(util);
		FreeLibrary(codec);
	}
#else
	for (const std::string &name : candidates()) {
		void *lib = load_dll(name);
		if (!lib) continue;
		ff_system t;
		t.codec_lib = lib; t.util_lib = lib;
		if (resolve(t)) {
			const bool hevc = t.find_by_name("hevc") != nullptr, h264 = t.find_by_name("h264") != nullptr;
			std::string path = name;
			Dl_info info = {};
			if (dladdr(reinterpret_cast<void *>(t.open2), &info) && info.dli_fname) path = info.dli_fname;
			s = t;
			s.ok = true;
			s.what = "FFmpeg's libavcodec (" + path + "), " + t.what + (h264 ? ", decoder h264" : "") + (hevc ? ", hevc" : "");
			return s;
		}
		dlclose(lib);
	}
#endif
	s.what = "no FFmpeg libavcodec (58 to 66: FFmpeg 4 to 9) beside the program or in SPIKE3_FFMPEG's directory: clips play without pictures";
	return s;
}

} // anonymous namespace

std::string spike3_video_decoder::available() { return ff().what; }

spike3_video_decoder::spike3_video_decoder() = default;

spike3_video_decoder::~spike3_video_decoder()
{
	{
		std::lock_guard<std::mutex> lock(m_lock);
		m_stop = true;
		m_queue.clear();
		m_ready.clear();
	}
	m_cv.notify_all();
	if (m_worker.joinable()) m_worker.join();
	const ff_system &a = ff();
	if (!a.ok) return;
	if (m_frame) a.frame_free(&m_frame);
	if (m_pkt) a.packet_free(&m_pkt);
	if (m_ctx) a.free_context(&m_ctx);
}

// The codec's parameter sets out of the container's avcC or hvcC record, as Annex B
static void parse_parameter_sets(int codec_id, const uint8_t *ed, size_t n, uint32_t &nal_len, std::vector<uint8_t> &out)
{
	out.clear();
	if (!ed || n < 7) return;
	static const uint8_t start[4] = { 0, 0, 0, 1 };
	auto add = [&](const uint8_t *p, size_t len) {
		out.insert(out.end(), start, start + 4);
		out.insert(out.end(), p, p + len);
	};
	if (codec_id == 27) {
		nal_len = uint32_t(ed[4] & 3) + 1;
		size_t p = 6;
		uint32_t count = ed[5] & 0x1f;
		for (int pass = 0; pass < 2; pass++) {
			for (uint32_t k = 0; k < count && p + 2 <= n; k++) {
				const uint16_t len = uint16_t((ed[p] << 8) | ed[p + 1]);
				p += 2;
				if (p + len > n) break;
				add(ed + p, len);
				p += len;
			}
			if (p < n) { count = ed[p++]; } else break;
		}
	} else {
		if (n < 23) return;
		nal_len = uint32_t(ed[21] & 3) + 1;
		const uint32_t arrays = ed[22];
		size_t p = 23;
		for (uint32_t a = 0; a < arrays && p + 3 <= n; a++) {
			p++; // array_completeness | NAL_unit_type
			uint32_t count = uint32_t((ed[p] << 8) | ed[p + 1]);
			p += 2;
			for (uint32_t k = 0; k < count && p + 2 <= n; k++) {
				const uint16_t len = uint16_t((ed[p] << 8) | ed[p + 1]);
				p += 2;
				if (p + len > n) return;
				add(ed + p, len);
				p += len;
			}
		}
	}
}

bool spike3_video_decoder::open(int codec_id, uint32_t width, uint32_t height, const uint8_t *extradata, size_t extradata_size)
{
	(void)width;
	(void)height;
	const ff_system &a = ff();
	if (!a.ok) return false;
	const void *codec = nullptr;
	if (codec_id == 173) codec = a.find_by_name("hevc");
	else if (codec_id == 27) { codec = a.find_by_name("h264"); if (!codec) codec = a.find_by_name("libopenh264"); }
	if (!codec) return false;
	m_ctx = a.alloc_context3(codec);
	m_pkt = a.packet_alloc();
	m_frame = a.frame_alloc();
	if (!m_ctx || !m_pkt || !m_frame) return false;
	a.opt_set(m_ctx, "threads", "8", 0); // frame threads: a 1080p picture decodes in a fraction of the time
	a.opt_set(m_ctx, "thread_type", "frame", 0);
	// the decoder is given Annex B packets with the parameter sets in front (no extradata: the
	// context's layout differs between FFmpeg majors, which this touched none of)
	parse_parameter_sets(codec_id, extradata, extradata_size, m_nal_len, m_param);
	if (a.open2(m_ctx, codec, nullptr) < 0) return false;
	m_open = true;
	m_draining = false;
	m_flushed = false;
	{
		std::lock_guard<std::mutex> lock(m_lock);
		m_stop = false;
		m_reset_requested = m_reset_acked = false;
		m_eof = false;
	}
	m_worker = std::thread([this] { worker_main(); });
	return true;
}

void spike3_video_decoder::send(const uint8_t *data, size_t size, int64_t pts)
{
	if (!m_open || m_draining || !data || !size) return;
	command cmd;
	cmd.data.assign(data, data + size);
	cmd.pts = pts;
	{
		std::lock_guard<std::mutex> lock(m_lock);
		if (m_stop) return;
		m_queue.push_back(std::move(cmd));
	}
	m_cv.notify_all();
}

void spike3_video_decoder::flush()
{
	if (!m_open || m_draining) return;
	m_draining = true;
	command cmd;
	cmd.flush = true;
	{
		std::lock_guard<std::mutex> lock(m_lock);
		if (m_stop) return;
		m_queue.push_back(std::move(cmd));
	}
	m_cv.notify_all();
}

void spike3_video_decoder::reset()
{
	if (!m_open) return;
	m_draining = false;
	m_flushed = false;
	std::unique_lock<std::mutex> lock(m_lock);
	if (!m_worker.joinable()) return;
	++m_generation;
	m_reset_requested = true;
	m_reset_acked = false;
	m_queue.clear();
	m_ready.clear();
	m_eof = false;
	m_cv.notify_all();
	m_cv.wait(lock, [this] { return m_reset_acked || m_stop; });
}

void spike3_video_decoder::receive(std::vector<picture> &out)
{
	std::lock_guard<std::mutex> lock(m_lock);
	for (auto &p : m_ready) out.push_back(std::move(p));
	m_ready.clear();
	m_cv.notify_all();
}

bool spike3_video_decoder::finished() const
{
	std::lock_guard<std::mutex> lock(m_lock);
	return m_eof && m_ready.empty();
}

bool spike3_video_decoder::push_ready(picture &&p, uint64_t generation)
{
	std::unique_lock<std::mutex> lock(m_lock);
	for (;;) {
		if (m_stop || m_reset_requested || generation != m_generation) return false;
		if (m_ready.size() < MAX_READY_PICTURES) {
			m_ready.push_back(std::move(p));
			m_cv.notify_all();
			return true;
		}
		m_cv.wait(lock);
	}
}

void spike3_video_decoder::worker_main()
{
	for (;;) {
		command cmd;
		uint64_t generation = 0;
		{
			std::unique_lock<std::mutex> lock(m_lock);
			m_cv.wait(lock, [this] { return m_stop || m_reset_requested || !m_queue.empty(); });
			if (m_stop) break;
			if (m_reset_requested) {
				m_reset_requested = false;
				m_queue.clear();
				m_ready.clear();
				m_eof = false;
				lock.unlock();
				if (m_ctx) ff().flush_buffers(m_ctx);
				lock.lock();
				m_reset_acked = true;
				m_cv.notify_all();
				continue;
			}
			cmd = std::move(m_queue.front());
			m_queue.pop_front();
			generation = m_generation;
		}
		if (cmd.flush) process_flush(generation);
		else process_packet(cmd, generation);
	}
}

void spike3_video_decoder::process_packet(const command &cmd, uint64_t generation)
{
	if (!m_open) return;
	const ff_system &a = ff();
	// the container's length-prefixed NAL units to Annex B, the parameter sets in front
	m_annexb = m_param;
	static const uint8_t start[4] = { 0, 0, 0, 1 };
	const uint8_t *data = cmd.data.data();
	const size_t size = cmd.data.size();
	for (size_t at = 0; at + m_nal_len <= size;) {
		uint32_t len = 0;
		for (uint32_t k = 0; k < m_nal_len; k++) len = (len << 8) | data[at + k];
		at += m_nal_len;
		if (!len || at + len > size) break;
		m_annexb.insert(m_annexb.end(), start, start + 4);
		m_annexb.insert(m_annexb.end(), data + at, data + at + len);
		at += len;
	}
	if (a.new_packet(m_pkt, int(m_annexb.size())) < 0) return;
	void *dst = field<void *>(m_pkt, PKT_DATA);
	if (dst && !m_annexb.empty()) std::memcpy(dst, m_annexb.data(), m_annexb.size());
	set_field<int64_t>(m_pkt, PKT_PTS, cmd.pts);
	set_field<int64_t>(m_pkt, PKT_DTS, NO_PTS);
	set_field<int>(m_pkt, PKT_STREAM_INDEX, 0);
	// frame threads hold a few pictures in flight: when the decoder's queue is full the send is
	// refused (EAGAIN) and the same packet goes again once a picture has come out
	int r = a.send_packet(m_ctx, m_pkt);
	for (int tries = 0; r == AVERROR_EAGAIN && tries < 8; tries++) {
		if (!drain(false, generation)) { a.packet_unref(m_pkt); return; }
		r = a.send_packet(m_ctx, m_pkt);
	}
	a.packet_unref(m_pkt);
	drain(false, generation);
}

void spike3_video_decoder::process_flush(uint64_t generation)
{
	if (!m_open) return;
	const ff_system &a = ff();
	a.send_packet(m_ctx, nullptr);
	const bool ok = drain(true, generation);
	if (!ok) return;
	std::lock_guard<std::mutex> lock(m_lock);
	if (generation == m_generation && !m_reset_requested) {
		m_eof = true;
		m_flushed = true;
	}
	m_cv.notify_all();
}

// The pictures the decoder has ready, into m_ready
bool spike3_video_decoder::drain(bool closing, uint64_t generation)
{
	const ff_system &a = ff();
	int idle = 0;
	for (;;) {
		{
			std::lock_guard<std::mutex> lock(m_lock);
			if (m_stop || m_reset_requested || generation != m_generation) return false;
		}
		const int r = a.receive_frame(m_ctx, m_frame);
		if (r != 0) {
			if (closing && r == AVERROR_EAGAIN && idle++ < 100) {
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
				continue;
			}
			break;
		}
		picture p;
		if (m_pool) p.rgba = m_pool->recycle();
		convert(m_frame, p);
		const bool ok = p.width ? push_ready(std::move(p), generation) : true;
		a.frame_unref(m_frame);
		if (!ok) return false;
	}
	return true;
}

// One decoded AVFrame as RGBA: planar yuv420p/yuvj420p, or nv12, BT.601 studio range (the board's
// decoder's output is 8-bit 4:2:0; anything else is dropped)
void spike3_video_decoder::convert(void *frame, picture &out)
{
	const int w = field<int>(frame, FRAME_WIDTH), h = field<int>(frame, FRAME_HEIGHT), format = field<int>(frame, FRAME_FORMAT);
	const uint8_t *plane[3] = { field<const uint8_t *>(frame, FRAME_DATA), field<const uint8_t *>(frame, FRAME_DATA + 8), field<const uint8_t *>(frame, FRAME_DATA + 16) };
	const int stride[3] = { field<int>(frame, FRAME_LINESIZE), field<int>(frame, FRAME_LINESIZE + 4), field<int>(frame, FRAME_LINESIZE + 8) };
	const bool planar = format == PIX_YUV420P || format == PIX_YUVJ420P;
	const bool nv12 = format == PIX_NV12;
	if ((!planar && !nv12) || w <= 0 || h <= 0 || w > 4096 || h > 4096 || !plane[0] || !plane[1] || stride[0] < w || stride[1] <= 0) return;
	if (planar && (!plane[2] || stride[2] <= 0)) return;
	out.width = uint32_t(w);
	out.height = uint32_t(h);
	out.stride = uint32_t(w) * 4;
	out.pts = field<int64_t>(frame, FRAME_PTS);
	// A 1080p clip's picture at half size (960x540, each pixel the average of its 2x2 block): the
	// host's work per picture - the conversion, the buffer, the texture upload - is a quarter of the
	// full picture's, and the scene samples the texture scaled to the panel all the same. Both planar
	// 4:2:0 and NV12 take this path, with an SSE2 conversion like the full-size one.
	if ((planar || nv12) && w >= 1280 && h >= 720 && !(w & 1) && !(h & 1)) {
		const int ow = w / 2, oh = h / 2;
		out.width = uint32_t(ow);
		out.height = uint32_t(oh);
		out.stride = uint32_t(ow) * 4;
		out.pts = field<int64_t>(frame, FRAME_PTS);
		out.rgba.resize(size_t(ow) * oh * 4);
		uint8_t *out_row = out.rgba.data();
		for (int oy = 0; oy < oh; oy++) {
			const uint8_t *y0 = plane[0] + size_t(oy * 2) * stride[0];
			const uint8_t *y1 = y0 + stride[0];
			const uint8_t *urow = plane[1] + size_t(oy) * stride[1];
			const uint8_t *vrow = planar ? plane[2] + size_t(oy) * stride[2] : nullptr;
			int ox = 0;
#ifdef SPIKE3_HAVE_SSE2
			{
				const __m128i zero = _mm_setzero_si128();
				const __m128i sixteen = _mm_set1_epi16(16), off = _mm_set1_epi16(128);
				const __m128i k298 = _mm_set1_epi32(298), k409 = _mm_set1_epi32(409), k100 = _mm_set1_epi32(100);
				const __m128i k208 = _mm_set1_epi32(208), k516 = _mm_set1_epi32(516), ones = _mm_set1_epi16(1);
				const __m128i round = _mm_set1_epi32(128);
				const __m128i ff = _mm_set1_epi8(char(0xff));
				// Exact 32-bit products and rounding, matching the scalar path's bytes
				auto mul32lo = [](__m128i v, __m128i k) {
					return _mm_madd_epi16(_mm_unpacklo_epi16(v, _mm_srai_epi16(v, 15)), k);
				};
				auto mul32hi = [](__m128i v, __m128i k) {
					return _mm_madd_epi16(_mm_unpackhi_epi16(v, _mm_srai_epi16(v, 15)), k);
				};
				for (; ox + 8 <= ow; ox += 8, out_row += 32) {
					const __m128i a0 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(y0 + 2 * ox));
					const __m128i a1 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(y1 + 2 * ox));
					const __m128i s0lo = _mm_madd_epi16(_mm_unpacklo_epi8(a0, zero), ones);
					const __m128i s0hi = _mm_madd_epi16(_mm_unpackhi_epi8(a0, zero), ones);
					const __m128i s1lo = _mm_madd_epi16(_mm_unpacklo_epi8(a1, zero), ones);
					const __m128i s1hi = _mm_madd_epi16(_mm_unpackhi_epi8(a1, zero), ones);
					const __m128i two = _mm_set1_epi32(2);
					const __m128i sumlo = _mm_srli_epi32(_mm_add_epi32(_mm_add_epi32(s0lo, s1lo), two), 2);
					const __m128i sumhi = _mm_srli_epi32(_mm_add_epi32(_mm_add_epi32(s0hi, s1hi), two), 2);
					const __m128i y16 = _mm_packs_epi32(sumlo, sumhi);
					__m128i u16, v16;
					if (planar) {
						u16 = _mm_sub_epi16(_mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(urow + ox)), zero), off);
						v16 = _mm_sub_epi16(_mm_unpacklo_epi8(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(vrow + ox)), zero), off);
					} else {
						const __m128i uv = _mm_loadu_si128(reinterpret_cast<const __m128i *>(urow + 2 * ox));
						u16 = _mm_sub_epi16(_mm_and_si128(uv, _mm_set1_epi16(0x00ff)), off);
						v16 = _mm_sub_epi16(_mm_srli_epi16(uv, 8), off);
					}
					const __m128i c = _mm_subs_epu16(y16, sixteen);
					const __m128i c_lo = mul32lo(c, k298), c_hi = mul32hi(c, k298);
					const __m128i e409_lo = mul32lo(v16, k409), e409_hi = mul32hi(v16, k409);
					const __m128i d100_lo = mul32lo(u16, k100), d100_hi = mul32hi(u16, k100);
					const __m128i e208_lo = mul32lo(v16, k208), e208_hi = mul32hi(v16, k208);
					const __m128i d516_lo = mul32lo(u16, k516), d516_hi = mul32hi(u16, k516);
					const __m128i r_lo = _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(c_lo, e409_lo), round), 8);
					const __m128i r_hi = _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(c_hi, e409_hi), round), 8);
					const __m128i g_lo = _mm_srai_epi32(_mm_add_epi32(_mm_sub_epi32(_mm_sub_epi32(c_lo, d100_lo), e208_lo), round), 8);
					const __m128i g_hi = _mm_srai_epi32(_mm_add_epi32(_mm_sub_epi32(_mm_sub_epi32(c_hi, d100_hi), e208_hi), round), 8);
					const __m128i b_lo = _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(c_lo, d516_lo), round), 8);
					const __m128i b_hi = _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(c_hi, d516_hi), round), 8);
					const __m128i r8 = _mm_packus_epi16(_mm_packs_epi32(r_lo, r_hi), _mm_packs_epi32(r_lo, r_hi));
					const __m128i g8 = _mm_packus_epi16(_mm_packs_epi32(g_lo, g_hi), _mm_packs_epi32(g_lo, g_hi));
					const __m128i b8 = _mm_packus_epi16(_mm_packs_epi32(b_lo, b_hi), _mm_packs_epi32(b_lo, b_hi));
					const __m128i rg = _mm_unpacklo_epi8(r8, g8), ba = _mm_unpacklo_epi8(b8, ff);
					_mm_storeu_si128(reinterpret_cast<__m128i *>(out_row), _mm_unpacklo_epi16(rg, ba));
					_mm_storeu_si128(reinterpret_cast<__m128i *>(out_row + 16), _mm_unpackhi_epi16(rg, ba));
				}
			}
#endif
			for (; ox < ow; ox++, out_row += 4) {
				const int yv = (int(y0[2 * ox]) + int(y0[2 * ox + 1]) + int(y1[2 * ox]) + int(y1[2 * ox + 1]) + 2) >> 2;
				const int u = nv12 ? urow[2 * ox] : urow[ox];
				const int v = nv12 ? urow[2 * ox + 1] : vrow[ox];
				const int c = std::max(0, yv - 16), d = u - 128, e = v - 128;
				const int r = (298 * c + 409 * e + 128) >> 8;
				const int g = (298 * c - 100 * d - 208 * e + 128) >> 8;
				const int b = (298 * c + 516 * d + 128) >> 8;
				out_row[0] = uint8_t(r < 0 ? 0 : r > 255 ? 255 : r);
				out_row[1] = uint8_t(g < 0 ? 0 : g > 255 ? 255 : g);
				out_row[2] = uint8_t(b < 0 ? 0 : b > 255 ? 255 : b);
				out_row[3] = 255;
			}
		}
		return;
	}
	out.rgba.resize(size_t(w) * h * 4);
	uint8_t *row = out.rgba.data();
	for (int y = 0; y < h; y++) {
		const uint8_t *Y = plane[0] + size_t(y) * stride[0];
		const uint8_t *U = (planar ? plane[1] : plane[1]) + size_t(y / 2) * stride[1];
		const uint8_t *V = (planar ? plane[2] : plane[1]) + size_t(y / 2) * stride[planar ? 2 : 1];
		int x = 0;
#ifdef SPIKE3_HAVE_SSE2
		if (planar) {
			// eight pixels at a time: the BT.601 sums in signed 16-bit lanes (each product's low 32-bit
			// half shifted down by 8), then saturating packs to RGBA bytes
			const __m128i zero = _mm_setzero_si128();
			const __m128i sixteen = _mm_set1_epi16(16), off = _mm_set1_epi16(128);
			const __m128i k298 = _mm_set1_epi16(298), k409 = _mm_set1_epi16(409), k100 = _mm_set1_epi16(100);
			const __m128i k208 = _mm_set1_epi16(208), k516 = _mm_set1_epi16(516);
			const __m128i ff = _mm_set1_epi8(char(0xff));
			auto mul8 = [](__m128i v, __m128i k) {
				// (v * k) >> 8 as sixteen-bit lanes: the high half's low byte and the low half's high byte
				const __m128i hi = _mm_mulhi_epi16(v, k), lo = _mm_mullo_epi16(v, k);
				return _mm_or_si128(_mm_slli_epi16(hi, 8), _mm_srli_epi16(lo, 8));
			};
			for (; x + 8 <= w; x += 8, row += 32) {
				const __m128i y8 = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(Y + x));
				const __m128i y16 = _mm_unpacklo_epi8(y8, zero);
				const int cx = x / 2;
				const __m128i u4 = _mm_cvtsi32_si128(int(U[cx]) | (int(U[cx + 1]) << 8) | (int(U[cx + 2]) << 16) | (int(U[cx + 3]) << 24));
				const __m128i v4 = _mm_cvtsi32_si128(int(V[cx]) | (int(V[cx + 1]) << 8) | (int(V[cx + 2]) << 16) | (int(V[cx + 3]) << 24));
				const __m128i u16 = _mm_sub_epi16(_mm_unpacklo_epi8(_mm_unpacklo_epi8(u4, u4), zero), off);
				const __m128i v16 = _mm_sub_epi16(_mm_unpacklo_epi8(_mm_unpacklo_epi8(v4, v4), zero), off);
				const __m128i c = _mm_subs_epu16(y16, sixteen);
				const __m128i yv = mul8(c, k298);
				const __m128i r16 = _mm_add_epi16(yv, mul8(v16, k409));
				const __m128i g16 = _mm_sub_epi16(_mm_sub_epi16(yv, mul8(u16, k100)), mul8(v16, k208));
				const __m128i b16 = _mm_add_epi16(yv, mul8(u16, k516));
				const __m128i r8 = _mm_packus_epi16(r16, r16), g8 = _mm_packus_epi16(g16, g16), b8 = _mm_packus_epi16(b16, b16);
				const __m128i rg = _mm_unpacklo_epi8(r8, g8), ba = _mm_unpacklo_epi8(b8, ff);
				_mm_storeu_si128(reinterpret_cast<__m128i *>(row), _mm_unpacklo_epi16(rg, ba));
				_mm_storeu_si128(reinterpret_cast<__m128i *>(row + 16), _mm_unpackhi_epi16(rg, ba));
			}
		}
#endif
		for (; x < w; x++, row += 4) {
			const int u = nv12 ? U[(x / 2) * 2] : U[x / 2];
			const int v = nv12 ? V[(x / 2) * 2 + 1] : V[x / 2];
			const int c = std::max(0, int(Y[x]) - 16);
			const int d = u - 128, e = v - 128;
			const int r = (298 * c + 409 * e + 128) >> 8;
			const int g = (298 * c - 100 * d - 208 * e + 128) >> 8;
			const int b = (298 * c + 516 * d + 128) >> 8;
			row[0] = uint8_t(r < 0 ? 0 : r > 255 ? 255 : r);
			row[1] = uint8_t(g < 0 ? 0 : g > 255 ? 255 : g);
			row[2] = uint8_t(b < 0 ? 0 : b > 255 ? 255 : b);
			row[3] = 255;
		}
	}
}

// ---------------------------------------------------------------- the published pictures

size_t spike3_video_frames::size() const
{
	std::lock_guard<std::mutex> lock(m_lock);
	return m_frames.size();
}

void spike3_video_frames::clear()
{
	std::lock_guard<std::mutex> lock(m_lock);
	m_retired.clear();
	m_frames.clear();
	m_next_fd = FD_BASE;
}

uint32_t spike3_video_frames::publish(std::vector<uint8_t> &&pixels, uint32_t width, uint32_t height, uint32_t stride, uint32_t fourcc)
{
	std::lock_guard<std::mutex> lock(m_lock);
	const uint32_t fd = m_next_fd++;
	auto f = std::make_shared<frame>();
	f->width = width; f->height = height; f->stride = stride; f->fourcc = fourcc;
	f->pixels = std::move(pixels);
	m_frames[fd] = f;
	return fd;
}

std::shared_ptr<const spike3_video_frames::frame> spike3_video_frames::find(uint32_t fd) const
{
	std::lock_guard<std::mutex> lock(m_lock);
	auto it = m_frames.find(fd);
	return it == m_frames.end() ? nullptr : it->second;
}

void spike3_video_frames::release(uint32_t fd)
{
	std::lock_guard<std::mutex> lock(m_lock);
	auto it = m_frames.find(fd);
	if (it == m_frames.end()) return;
	// Keep up to four retired pictures. An EGL image can outlive its dma-buf
	// descriptor, so only reuse storage after the last image has let go.
	if (m_retired.size() < 4 && it->second->pixels.capacity() <= 8 * 1024 * 1024)
		m_retired.push_back(std::move(it->second));
	m_frames.erase(it);
}

std::vector<uint8_t> spike3_video_frames::recycle()
{
	std::lock_guard<std::mutex> lock(m_lock);
	for (auto it = m_retired.begin(); it != m_retired.end(); ++it) {
		if (it->use_count() != 1) continue;
		auto pixels = std::move((*it)->pixels);
		m_retired.erase(it);
		return pixels;
	}
	return {};
}

double spike3_mp4::fps() const
{
	if (samples.size() < 2 || !timescale) return 0.0;
	const int64_t span = samples.back().dts - samples.front().dts;
	return span > 0 ? double(samples.size() - 1) * double(timescale) / double(span) : 0.0;
}

bool spike3_mp4::open(const uint8_t *data, size_t size, std::string &error)
{
	file = data;
	file_size = size;
	samples.clear();
	extradata.clear();
	codec_id = 0; entry_type = 0; width = height = 0; timescale = 1; duration = 0;
	const std::vector<box> top = children(data, size);
	const box *moov = find(top, fourcc("moov"));
	if (!moov) { error = "no moov box"; return false; }
	for (const box &trak : children(moov->data, moov->size)) {
		if (trak.type != fourcc("trak")) continue;
		const auto tk = children(trak.data, trak.size);
		const box *mdia = find(tk, fourcc("mdia"));
		if (!mdia) continue;
		const auto md = children(mdia->data, mdia->size);
		const box *hdlr = find(md, fourcc("hdlr")), *mdhd = find(md, fourcc("mdhd")), *minf = find(md, fourcc("minf"));
		if (!hdlr || hdlr->size < 12 || be32(hdlr->data + 8) != fourcc("vide") || !mdhd || !minf) continue;
		const bool v1 = mdhd->data[0] == 1;
		timescale = std::max<uint32_t>(1, be32(mdhd->data + (v1 ? 20 : 12)));
		duration = v1 ? be64(mdhd->data + 24) : be32(mdhd->data + 16);
		const auto mi = children(minf->data, minf->size);
		const box *stbl = find(mi, fourcc("stbl"));
		if (!stbl) continue;
		const auto st = children(stbl->data, stbl->size);
		const box *stsd = find(st, fourcc("stsd")), *stts = find(st, fourcc("stts")), *stsz = find(st, fourcc("stsz"));
		const box *stsc = find(st, fourcc("stsc")), *stco = find(st, fourcc("stco")), *co64 = find(st, fourcc("co64"));
		const box *ctts = find(st, fourcc("ctts")), *stss = find(st, fourcc("stss"));
		if (!stsd || !stts || !stsz || !stsc || (!stco && !co64) || stsd->size < 16) { error = "incomplete sample table"; return false; }
		// the sample description: avc1 (avcC) or hvc1/hev1 (hvcC)
		const auto entries = children(stsd->data + 8, stsd->size - 8);
		if (entries.empty() || entries[0].size < 78) { error = "no video sample description"; return false; }
		const box &e = entries[0];
		const auto inner = children(e.data + 78, e.size - 78);
		const box *cfg = nullptr;
		if (e.type == fourcc("avc1") || e.type == fourcc("avc3")) {
			codec_id = 27; cfg = find(inner, fourcc("avcC"));
			if (!cfg || cfg->size < 7) { error = "no avcC"; return false; }
		} else if (e.type == fourcc("hvc1") || e.type == fourcc("hev1")) {
			codec_id = 173; cfg = find(inner, fourcc("hvcC"));
			if (!cfg || cfg->size < 23) { error = "no hvcC"; return false; }
		} else {
			error = "the video is neither H.264 nor HEVC";
			return false;
		}
		entry_type = e.type;
		width = be16(e.data + 24);
		height = be16(e.data + 26);
		extradata.assign(cfg->data, cfg->data + cfg->size);
		// sizes
		const uint32_t fixed = be32(stsz->data + 4), count = be32(stsz->data + 8);
		samples.assign(count, sample{});
		for (uint32_t i = 0; i < count; i++) samples[i].size = fixed ? fixed : be32(stsz->data + 12 + 4 * i);
		// decode times
		int64_t t = 0;
		uint32_t i = 0;
		for (uint32_t k = 0, n = be32(stts->data + 4); k < n; k++)
			for (uint32_t j = 0, cnt = be32(stts->data + 8 + 8 * k); j < cnt && i < count; j++, i++) {
				samples[i].dts = samples[i].pts = t;
				t += be32(stts->data + 12 + 8 * k);
			}
		// presentation offsets (ctts version 0: unsigned, 1: signed)
		if (ctts) {
			const bool signed_offsets = ctts->data[0] == 1;
			i = 0;
			for (uint32_t k = 0, n = be32(ctts->data + 4); k < n; k++)
				for (uint32_t j = 0, cnt = be32(ctts->data + 8 + 8 * k); j < cnt && i < count; j++, i++) {
					const uint32_t raw = be32(ctts->data + 12 + 8 * k);
					samples[i].pts = samples[i].dts + (signed_offsets ? int32_t(raw) : int64_t(raw));
				}
		}
		// the edit list: where in the track's own time the clip starts
		if (const box *edts = find(tk, fourcc("edts"))) {
			const auto ed = children(edts->data, edts->size);
			const box *elst = find(ed, fourcc("elst"));
			const bool long_times = elst && elst->size >= 8 && elst->data[0] == 1;
			const uint64_t entry = long_times ? 20 : 12;
			int64_t start = 0;
			for (uint64_t k = 0, n = elst && elst->size >= 8 ? be32(elst->data + 4) : 0; k < n && 8 + (k + 1) * entry <= elst->size; k++) {
				const uint8_t *at = elst->data + 8 + k * entry;
				start = long_times ? int64_t(be64(at + 8)) : int32_t(be32(at + 4));
				if (start >= 0) break; // -1: an empty edit
			}
			int64_t first = INT64_MAX;
			for (const auto &s : samples) first = std::min(first, s.pts);
			start = std::min(start, first); // no picture is cut
			if (start > 0) for (auto &s : samples) s.pts -= start;
		}
		// key frames (no stss: every sample is one)
		for (auto &s : samples) s.key = stss == nullptr;
		if (stss)
			for (uint32_t k = 0, n = be32(stss->data + 4); k < n; k++) {
				const uint32_t idx = be32(stss->data + 8 + 4 * k);
				if (idx >= 1 && idx <= count) samples[idx - 1].key = true;
			}
		// offsets: chunks, and the samples each holds
		const uint32_t chunks = be32((stco ? stco : co64)->data + 4);
		auto chunk_offset = [&](uint32_t ch) { return stco ? uint64_t(be32(stco->data + 8 + 4 * ch)) : be64(co64->data + 8 + 8 * ch); };
		const uint32_t runs = be32(stsc->data + 4);
		i = 0;
		for (uint32_t r = 0; r < runs; r++) {
			const uint32_t first = be32(stsc->data + 8 + 12 * r), per = be32(stsc->data + 12 + 12 * r);
			const uint32_t last = r + 1 < runs ? be32(stsc->data + 8 + 12 * (r + 1)) : chunks + 1;
			for (uint32_t ch = first; ch < last && ch <= chunks; ch++) {
				uint64_t off = chunk_offset(ch - 1);
				for (uint32_t j = 0; j < per && i < count; j++, i++) { samples[i].offset = off; off += samples[i].size; }
			}
		}
		for (const auto &s : samples)
			if (s.offset + s.size > size) { error = "a sample lies outside the file"; return false; }
		if (!width || !height || samples.empty()) { error = "an empty video track"; return false; }
		return true;
	}
	error = "no video track";
	return false;
}


