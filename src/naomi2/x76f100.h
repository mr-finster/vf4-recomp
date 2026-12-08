// The X76F100 Secure SerialFlash: the NAOMI main board's and the cart's ID chips, read bit by bit by the BIOS.
// Its contents (132 bytes: response to reset, write password, read password, 112 bytes of data) come from the
// player's naomi2.zip (x76f100_eeprom.bin).
//
// Ported from MAME's src/devices/machine/x76f100.{h,cpp}:
//   license:BSD-3-Clause
//   copyright-holders:smf
// with the reference's departures, each marked "Reference:" in x76f100.cpp.
#pragma once
#include <cstdint>

namespace naomi2 {

class X76F100
{
public:
	void set_data(const uint8_t contents[132]);
	void reset();
	void write_cs(bool v);
	void write_rst(bool v);
	void write_scl(bool v);
	void write_sda(bool v);
	bool read_sda() const { return cs ? true : sda; }
	const uint8_t *protected_data() const { return data; }   // the 112 data bytes
	template <class IO> void state_io(IO &io)   // save states (state_io.h)
	{
		io.pod(response_to_reset); io.pod(write_password); io.pod(read_password); io.pod(data); io.pod(write_buffer);
		io.pod(scl); io.pod(sdaw); io.pod(sda); io.pod(rst); io.pod(cs); io.pod(scl_changed);
		io.pod(state); io.pod(command); io.pod(byte); io.pod(bit); io.pod(shift);
	}

private:
	enum State { STOP, RESPONSE_TO_RESET, LOAD_COMMAND, LOAD_PASSWORD, VERIFY_PASSWORD, READ_DATA, WRITE_DATA };
	enum : uint8_t { CMD_WRITE = 0x80, CMD_READ = 0x81, CMD_CHANGE_WRITE_PASSWORD = 0xFC,
	                 CMD_CHANGE_READ_PASSWORD = 0xFE, CMD_ACK_PASSWORD = 0x55 };
	uint8_t response_to_reset[4] = {0x19, 0x00, 0xAA, 0x55};
	uint8_t write_password[8] = {}, read_password[8] = {}, data[112] = {}, write_buffer[8] = {};
	bool scl = false, sdaw = false, sda = false, rst = false, cs = false, scl_changed = false;
	State state = STOP;
	uint8_t command = 0, byte = 0, bit = 0, shift = 0;
	int data_offset() const;
};

} // namespace naomi2
