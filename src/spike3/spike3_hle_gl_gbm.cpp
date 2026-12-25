// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the game's libgbm, as the host stands in for it. See spike3_hle_gl.h
//
// GBM is bookkeeping: a device, a buffer object (a size, a stride, a format, and the KMS dumb buffer behind it
// whose handle the game gives drmModeAddFB), and its user data. The picture lives in the texture the game
// makes of the buffer object (spike3_hle_gl_egl.cpp), and on the flip the host reads it.

#include "spike3_gl_impl.h"

#include <cstdio>

using namespace spike3_glhost;

namespace {

std::string hex(uint64_t v) { char b[24]; std::snprintf(b, sizeof(b), "0x%llx", (unsigned long long)v); return b; }

} // anonymous namespace

void spike3_gl::impl::add_gbm(std::vector<std::pair<std::string, spike3_hle::handler>> &fns)
{
	auto add = [&](const char *name, spike3_hle::handler h) { fns.emplace_back(name, std::move(h)); };
	// the objects the game holds are guest memory of the host's, so each has an address of its own
	add("gbm_create_device", [this](call &c) {
		const uint64_t dev = c.hle().alloc(64, 16);
		devices[dev] = c.x(0);
		c.ret(dev);
	});
	add("gbm_device_get_fd", [this](call &c) { auto it = devices.find(c.x(0)); c.ret(it == devices.end() ? uint64_t(int64_t(-1)) : it->second); });
	add("gbm_device_destroy", [this](call &c) { devices.erase(c.x(0)); });
	add("gbm_bo_create", [this](call &c) {
		// (device, width, height, format, flags): a 32-bit buffer the KMS device shows by its handle
		const uint32_t w = uint32_t(c.x(1)), h = uint32_t(c.x(2)), format = uint32_t(c.x(3));
		const spike3_drm::dumb d = drm.create_dumb(w, h, 32);
		if (!d.handle) { note_once("gbm-bo", "gl: gbm_bo_create(" + std::to_string(w) + "x" + std::to_string(h) + ") found no room"); c.ret(0); return; }
		const uint64_t addr = c.hle().alloc(64, 16);
		buffer_object bo;
		bo.width = w; bo.height = h; bo.format = format; bo.stride = d.pitch; bo.handle = d.handle; bo.addr = d.addr; bo.device = c.x(0);
		bos[addr] = bo;
		bo_by_handle[d.handle] = addr;
		note_once("gbm-bo-first", "gl: gbm_bo_create " + std::to_string(w) + "x" + std::to_string(h) + " format " + hex(format) + " flags " + hex(c.x(4)));
		c.ret(addr);
	});
	auto field = [this, &add](const char *name, uint32_t buffer_object::*member) {
		add(name, [this, member](call &c) { auto it = bos.find(c.x(0)); c.ret(it == bos.end() ? 0 : it->second.*member); });
	};
	field("gbm_bo_get_width", &buffer_object::width);
	field("gbm_bo_get_height", &buffer_object::height);
	field("gbm_bo_get_stride", &buffer_object::stride);
	field("gbm_bo_get_format", &buffer_object::format);
	// union gbm_bo_handle is a 64-bit union: the game reads its u32 member as the KMS handle for drmModeAddFB
	field("gbm_bo_get_handle", &buffer_object::handle);
	add("gbm_bo_get_device", [this](call &c) { auto it = bos.find(c.x(0)); c.ret(it == bos.end() ? 0 : it->second.device); });
	add("gbm_bo_get_fd", [this](call &c) {
		// a dma-buf descriptor, which the game gives eglCreateImageKHR in its attributes, and closes
		if (!bos.count(c.x(0))) { c.ret(uint64_t(int64_t(-1))); return; }
		const uint32_t fd = next_fd++;
		bo_by_fd[fd] = c.x(0);
		c.ret(fd);
	});
	add("gbm_bo_set_user_data", [this](call &c) {
		auto it = bos.find(c.x(0));
		if (it == bos.end()) return;
		it->second.user_data = c.x(1);
		it->second.destroy = c.x(2);
	});
	add("gbm_bo_get_user_data", [this](call &c) { auto it = bos.find(c.x(0)); c.ret(it == bos.end() ? 0 : it->second.user_data); });
	add("gbm_bo_map", [this](call &c) {
		// (bo, x, y, width, height, flags, uint32_t *stride, void **map_data): the dumb buffer, in place
		auto it = bos.find(c.x(0));
		if (it == bos.end()) { c.ret(0); return; }
		if (c.x(6)) c.mem().put<uint32_t>(c.x(6), it->second.stride);
		if (c.x(7)) c.mem().put<uint64_t>(c.x(7), it->second.addr);
		c.ret(it->second.addr);
	});
	add("gbm_bo_unmap", [](call &c) { (void)c; });
	add("gbm_bo_destroy", [this](call &c) {
		const uint64_t addr = c.x(0);
		auto it = bos.find(addr);
		if (it == bos.end()) return;
		auto finish = [this, addr](call &) {
			auto b = bos.find(addr);
			if (b == bos.end()) return;
			bo_by_handle.erase(b->second.handle);
			drm.destroy_dumb(b->second.handle);
			bos.erase(b);
		};
		if (it->second.destroy && it->second.user_data) {
			// the game's destroy_user_data(bo, data) callback first
			const uint64_t fn = it->second.destroy, data = it->second.user_data;
			it->second.destroy = 0;
			c.call_guest(fn, { addr, data }, finish);
			return;
		}
		finish(c);
	});
}
