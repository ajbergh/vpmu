// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the CPU board's SPI and I2C. See spike3_devices.h

#include "spike3_devices.h"

#include <algorithm>
#include <cstring>

namespace {
constexpr int64_t E_FAULT = 14, E_IO = 5;
}

// ---------------------------------------------------------------- SPI: the cabinet's own inputs

int64_t spike3_machine::spi_ioctl(uint32_t req, uint64_t arg, std::string &note)
{
	(void)note;
	if (req == 0x40016b01) return 0; // SPI_IOC_WR_MODE
	if (req == 0x40046b04) { // SPI_IOC_WR_MAX_SPEED_HZ: the clock the transfers run at
		uint32_t hz = 0;
		if (arg && m_mem.get(arg, hz) && hz) m_spi_hz = hz;
		return 0;
	}
	if (req != 0x40206b00) return 0; // SPI_IOC_MESSAGE(1)
	uint8_t x[32];
	if (!m_mem.read(arg, x, sizeof(x))) return -E_FAULT;
	uint64_t tx, rx;
	uint32_t length;
	std::memcpy(&tx, x, 8); std::memcpy(&rx, x + 8, 8); std::memcpy(&length, x + 16, 4);
	if (!length) return 0;
	if (!tx || !rx) return -E_FAULT;
	const uint32_t span = std::min<uint32_t>(length, 8);
	uint8_t out[8] = {};
	// the game's poll stores byte N of the channel from rx[N - 1]; byte 0 is its own
	if (span > 2) for (uint32_t i = 1; i < 8; i++) out[i - 1] = m_spi_idle[i];
	if (!m_mem.write(rx, out, span)) return -E_FAULT;
	m_spi_transfers++;
	// the transfer's wire time (its bytes at the clock the game set, 1 MHz when it set none, and a
	// little driver overhead): the calling thread waits for the result, as the real driver would
	const uint32_t hz = m_spi_hz ? m_spi_hz : 1000000u;
	m_spi_wait_ns = 20000ull + uint64_t(span) * 8ull * 1000000000ull / hz;
	return 0;
}

// how long the CPU board's SPI port's transfer just made takes the calling thread
uint64_t spike3_machine::ioctl_ns(const std::string &path, uint32_t req, uint64_t now_ns)
{
	(void)now_ns;
	if (path == "/dev/spidev4.0" && req == 0x40206b00) {
		const uint64_t wait = m_spi_wait_ns;
		m_spi_wait_ns = 0;
		return wait;
	}
	return 0;
}

// ---------------------------------------------------------------- I2C: the EEPROMs and the amplifier

spike3_machine::eeprom *spike3_machine::find_eeprom(uint16_t slave)
{
	for (auto &e : m_eeproms) if (e.slave == slave) return &e;
	return nullptr;
}

int64_t spike3_machine::i2c_write(uint16_t slave, const uint8_t *p, uint32_t n)
{
	if (!n) return 0;
	if (eeprom *e = find_eeprom(slave)) {
		if (n == 1) { e->pointer = (e->pointer & 0xff00) | p[0]; return n; }
		const uint32_t mask = uint32_t(e->data.size()) - 1;
		const uint32_t at = (uint32_t(p[0]) << 8 | p[1]) & mask;
		e->pointer = at;
		for (uint32_t i = 2; i < n; i++) e->data[(at + i - 2) & mask] = p[i];
		if (n > 2) e->pointer = (at + n - 2) & mask;
		return n;
	}
	// a chip with 8-bit registers (the amplifier): the first byte is the register, the rest follow it
	const uint8_t reg = p[0];
	m_register_pointer[slave] = reg;
	for (uint32_t i = 1; i < n; i++) {
		m_registers[slave][uint8_t(reg + i - 1)] = p[i];
		// TAS5711 OSC_TRIM: a write starts the calibration, and the driver polls bit 6 for its end
		if (slave == 0x1b && uint8_t(reg + i - 1) == 0x1b) m_registers[slave][0x1b] = 0x40;
	}
	if (n > 1) m_register_pointer[slave] = uint8_t(reg + n - 1);
	if (slave == 0x1b) {
		// the amplifier (TAS5711): its gain registers 0x05-0x09 are the card's volume (spike3_audio)
		bool has[10] = {};
		uint8_t val[10] = {};
		for (const auto &r : m_registers[slave]) if (r.first < 10) { has[r.first] = true; val[r.first] = r.second; }
		m_audio.amplifier(has, val);
	}
	return n;
}

int64_t spike3_machine::i2c_read(uint16_t slave, uint8_t *p, uint32_t n)
{
	if (eeprom *e = find_eeprom(slave)) {
		const uint32_t mask = uint32_t(e->data.size()) - 1;
		for (uint32_t i = 0; i < n; i++) p[i] = e->data[(e->pointer + i) & mask];
		e->pointer = (e->pointer + n) & mask;
		return n;
	}
	const uint8_t reg = m_register_pointer[slave];
	auto &r = m_registers[slave];
	for (uint32_t i = 0; i < n; i++) {
		auto it = r.find(uint8_t(reg + i));
		p[i] = it == r.end() ? 0 : it->second;
	}
	m_register_pointer[slave] = uint8_t(reg + n);
	return n;
}

int64_t spike3_machine::i2c_ioctl(uint32_t req, uint64_t arg, uint64_t now_ns, std::string &note)
{
	(void)now_ns;
	switch (req) {
	case 0x0703: case 0x0706: // I2C_SLAVE, I2C_SLAVE_FORCE
		m_i2c_slave = uint16_t(arg & 0x3ff);
		return 0;
	case 0x0705: // I2C_FUNCS: plain I2C and SMBus
		return m_mem.put<uint64_t>(arg, 0x0eff0009ull | 0x1) ? 0 : -E_FAULT;
	case 0x0701: case 0x0702: case 0x0704: case 0x0708: // retries, timeout, 10-bit, PEC
		return 0;
	case 0x0707: { // I2C_RDWR: { struct i2c_msg *msgs; u32 nmsgs }; i2c_msg = { u16 addr, flags, len; u8 *buf }
		uint8_t d[16];
		if (!m_mem.read(arg, d, sizeof(d))) return -E_FAULT;
		uint64_t msgs; uint32_t count;
		std::memcpy(&msgs, d, 8); std::memcpy(&count, d + 8, 4);
		for (uint32_t i = 0; i < count; i++) {
			uint8_t m[16];
			if (!m_mem.read(msgs + uint64_t(i) * 16, m, sizeof(m))) return -E_FAULT;
			uint16_t addr, flags, len; uint64_t buf;
			std::memcpy(&addr, m, 2); std::memcpy(&flags, m + 2, 2); std::memcpy(&len, m + 4, 2); std::memcpy(&buf, m + 8, 8);
			std::vector<uint8_t> data(len);
			if (flags & 1) { // a read
				i2c_read(addr, data.data(), len);
				if (len && !m_mem.write(buf, data.data(), len)) return -E_FAULT;
			} else {
				if (len && !m_mem.read(buf, data.data(), len)) return -E_FAULT;
				i2c_write(addr, data.data(), len);
			}
		}
		return int64_t(count);
	}
	case 0x0720: { // I2C_SMBUS: { u8 read_write, command; u32 size; union i2c_smbus_data *data }
		uint8_t s[16];
		if (!m_mem.read(arg, s, sizeof(s))) return -E_FAULT;
		const uint8_t rw = s[0], command = s[1];
		uint32_t size; uint64_t data;
		std::memcpy(&size, s + 4, 4); std::memcpy(&data, s + 8, 8);
		if (size == 0) return 0; // a quick command: only its direction
		if (size == 1) { // a byte
			if (rw == 1) { uint8_t v = 0; i2c_read(m_i2c_slave, &v, 1); return m_mem.put<uint8_t>(data, v) ? 0 : -E_FAULT; }
			uint8_t v = command;
			return i2c_write(m_i2c_slave, &v, 1) < 0 ? -E_IO : 0;
		}
		if (size == 2) { // a byte at a register
			if (rw == 1) {
				uint8_t reg = command, v = 0;
				i2c_write(m_i2c_slave, &reg, 1);
				i2c_read(m_i2c_slave, &v, 1);
				return m_mem.put<uint8_t>(data, v) ? 0 : -E_FAULT;
			}
			uint8_t v[2] = { command, 0 };
			if (!m_mem.read(data, &v[1], 1)) return -E_FAULT;
			i2c_write(m_i2c_slave, v, 2);
			return 0;
		}
		if (size == 3) { // a word at a register
			if (rw == 1) {
				uint8_t reg = command, v[2] = {};
				i2c_write(m_i2c_slave, &reg, 1);
				i2c_read(m_i2c_slave, v, 2);
				return m_mem.write(data, v, 2) ? 0 : -E_FAULT;
			}
			uint8_t v[3] = { command, 0, 0 };
			if (!m_mem.read(data, &v[1], 2)) return -E_FAULT;
			i2c_write(m_i2c_slave, v, 3);
			return 0;
		}
		return 0;
	}
	default:
		if (first_time("i2c ioctl " + std::to_string(req))) note = "ioctl /dev/i2c-10 " + std::to_string(req) + " is not modelled";
		return 0;
	}
}
