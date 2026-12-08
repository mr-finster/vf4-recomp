// Ported from MAME's src/devices/machine/x76f100.cpp:
//   license:BSD-3-Clause
//   copyright-holders:smf
#include "x76f100.h"

#include <cstring>

namespace naomi2 {

void X76F100::set_data(const uint8_t c[132])
{
	memcpy(response_to_reset, c, 4);
	memcpy(write_password, c + 4, 8);
	memcpy(read_password, c + 12, 8);
	memcpy(data, c + 20, 112);
}

void X76F100::reset()
{
	scl = scl_changed = sdaw = sda = rst = cs = false;
	state = STOP;
	bit = byte = command = shift = 0;
	memset(write_buffer, 0, sizeof write_buffer);
}

void X76F100::write_cs(bool v)
{
	if (cs && !v)
		state = STOP;                 // selected
	else if (!cs && v)
	{
		state = STOP;                 // deselected
		sda = false;
	}
	cs = v;
}

void X76F100::write_rst(bool v)
{
	if (v && !rst && !cs)
	{
		state = RESPONSE_TO_RESET;
		bit = 0;
		byte = 0;
	}
	rst = v;
}

int X76F100::data_offset() const
{
	int offset = ((command >> 1) & 0x0F) * 8 + byte;
	return offset >= (int)sizeof data ? -1 : offset;
}

void X76F100::write_scl(bool v)
{
	if (!cs)
	{
		switch (state)
		{
		case STOP:
			break;
		case RESPONSE_TO_RESET:
			if (scl && !v)
			{
				if (bit == 0)
					shift = response_to_reset[byte];
				sda = shift & 1;
				shift >>= 1;
				if (++bit == 8)
				{
					bit = 0;
					if (++byte == sizeof response_to_reset)
						byte = 0;
				}
			}
			break;
		case LOAD_COMMAND: case LOAD_PASSWORD: case VERIFY_PASSWORD: case WRITE_DATA:
			if (!scl && v)
			{
				if (bit < 8)
				{
					shift = (uint8_t)(shift << 1) | (sdaw ? 1 : 0);
					bit++;
					break;
				}
				sda = false;
				switch (state)
				{
				case LOAD_COMMAND:
					command = shift;
					state = LOAD_PASSWORD;
					break;
				case LOAD_PASSWORD:
					write_buffer[byte++] = shift;
					if (byte == sizeof write_buffer)
						state = VERIFY_PASSWORD;   // Reference: no retry counter, nothing is erased
					break;
				case VERIFY_PASSWORD:
					// Reference: every password is accepted
					if (shift == CMD_ACK_PASSWORD)
					{
						if ((command & 0x81) == CMD_READ)
							state = READ_DATA;
						else if ((command & 0x81) == CMD_WRITE)
							state = WRITE_DATA;
					}
					break;
				case WRITE_DATA:
					write_buffer[byte++] = shift;
					if (byte == sizeof write_buffer)
					{
						// Reference: the change-password commands copy the old password into the buffer (the
						// reverse of MAME), so passwords never change
						if (command == CMD_CHANGE_WRITE_PASSWORD)
							memcpy(write_buffer, write_password, sizeof write_password);
						else if (command == CMD_CHANGE_READ_PASSWORD)
							memcpy(write_buffer, read_password, sizeof read_password);
						else
							for (byte = 0; byte < sizeof write_buffer; byte++)
							{
								int off = data_offset();
								if (off == -1)
									break;
								data[off] = write_buffer[byte];
							}
						byte = 0;
					}
					break;
				default:
					break;
				}
				bit = 0;
				shift = 0;
			}
			break;
		case READ_DATA:
			if (!scl && v)
			{
				if (bit < 8)
				{
					if (bit == 0)
					{
						int off = data_offset();
						shift = off != -1 ? data[off] : 0;
					}
					sda = (shift >> 7) & 1;
					shift <<= 1;
					bit++;
				}
				else
				{
					bit = 0;
					sda = false;
					if (!sdaw)
						byte++;                // ack
				}
			}
			break;
		}
	}
	scl_changed = scl != v;
	scl = v;
}

void X76F100::write_sda(bool v)
{
	// Reference: a change of SDA in the same register write as a change of SCL is not a start or a stop
	if (scl && !scl_changed && !cs)
	{
		if (!sdaw && v)
		{
			state = STOP;
			sda = false;
		}
		if (sdaw && !v)
		{
			if (state == STOP)
				state = LOAD_COMMAND;
			bit = 0;
			byte = 0;
			shift = 0;
			sda = false;
		}
	}
	sdaw = v;
}

} // namespace naomi2
