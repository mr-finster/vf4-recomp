#include "maple.h"

#include <algorithm>
#include <cstring>

namespace naomi2 {

namespace {
constexpr int MAIN_CLOCK = 200000000;
inline u32 swap32(u32 v) { return __builtin_bswap32(v); }
inline u32 xfer_cycles(u32 units, u32 per_second) { return (u32)((uint64_t)MAIN_CLOCK * units / per_second); }

// Maple commands and replies
enum : u32
{
	MDC_DeviceRequest = 0x01, MDC_AllStatusReq = 0x02, MDC_DeviceReset = 0x03, MDC_DeviceKill = 0x04,
	MDCF_GetCondition = 0x09, MDC_JVSUploadFirmware = 0x80, MDC_JVSGetId = 0x82, MDC_JVSSelfTest = 0x84,
	MDC_JVSCommand = 0x86,
	MDRS_DeviceStatus = 0x05, MDRS_DeviceStatusAll = 0x06, MDRS_DeviceReply = 0x07, MDRS_DataTransfer = 0x08,
	MDRS_JVSGetIdReply = 0x83, MDRS_JVSSelfTestReply = 0x85, MDRS_JVSReply = 0x87, MDRE_UnknownCmd = 0xFD,
};
// Holly registers Maple owns
enum : u32
{
	SB_MDSTAR = 0x005F6C04, SB_MDTSEL = 0x005F6C10, SB_MDEN = 0x005F6C14, SB_MDST = 0x005F6C18,
	SB_MSYS = 0x005F6C80, SB_MSHTCL = 0x005F6C88, SB_MDAPRO = 0x005F6C8C, SB_MMSEL = 0x005F6CE8,
};
const char JVS_ID[] = "SEGA ENTERPRISES,LTD.;I/O BD JVS;837-13551 ;Ver1.00;98/10";
} // namespace

void Maple::init()
{
	holly.ro(SB_MDST).write = [this](u32, u32 v) {
		if ((v & 1) && (holly.sbv(SB_MDEN) & 1))
		{
			holly.sbv(SB_MDST) = 1;
			dma();
		}
	};
	holly.sb[SB_MDST - 0x005F6800].writable = true;
	holly.ro(SB_MDEN).write = [this](u32, u32 v) { holly.sbv(SB_MDEN) = v & 1; };
	holly.sb[SB_MDEN - 0x005F6800].writable = true;
	holly.ro(SB_MSHTCL).write = [this](u32, u32 v) { if (v & 1) pending_reset = false; };
	holly.sb[SB_MSHTCL - 0x005F6800].writable = true;
	holly.wo(SB_MDAPRO).write = [this](u32, u32 v) { if ((v >> 16) == 0x6155) holly.sbv(SB_MDAPRO) = v & 0x7F7F; };
	sched.set_callback(S_MAPLE, [this](int, int) { return done(); });
}

void Maple::reset()
{
	pending_reset = false;
	sdckb_occupied = false;
	holly.sbv(SB_MDTSEL) = 0;
	holly.sbv(SB_MDEN) = 0;
	holly.sbv(SB_MDST) = 0;
	holly.sbv(SB_MSYS) = 0x3A980000;
	holly.sbv(SB_MSHTCL) = 0;
	holly.sbv(SB_MDAPRO) = 0x7F00;
	holly.sbv(SB_MMSEL) = 1;
	out.clear();
	crazy_mode = false;
	memset(repeat_request, 0, sizeof repeat_request);
	memset(receive_length, 0, sizeof receive_length);
	memset(coin_count, 0, sizeof coin_count);
	memset(old_coin_chute, 0, sizeof old_coin_chute);
	dig_output = 0;
	d4_seen[0] = d4_seen[1] = false;
}

void Maple::vblank_out()
{
	if (!(holly.sbv(SB_MDEN) & 1))
		return;
	if (holly.sbv(SB_MDTSEL) == 1)
	{
		// started by the vblank
		if (!pending_reset)
		{
			holly.sbv(SB_MDST) = 1;
			dma();
			if ((holly.sbv(SB_MSYS) >> 12) & 1)
				pending_reset = true;
		}
	}
	else
	{
		pending_reset = false;
		if (sdckb_occupied)
			done();
	}
	sdckb_occupied = false;
}

void Maple::wstr(const char *s, u32 n)
{
	u32 len = (u32)strlen(s);
	for (u32 i = 0; i < len; i++) w8((u8)s[i]);
	for (u32 i = len; i < n; i++) w8(' ');
}

// ---------------------------------------------------------------------------------------------------------------
// The DMA

void Maple::dma()
{
	u32 addr = holly.sbv(SB_MDSTAR);
	const bool swap = holly.sbv(SB_MMSEL) == 0;
	u32 xfer_in = 0, xfer_out = 0;
	bool last = false;
	while (!last)
	{
		u32 header1 = read32(addr);
		u32 header2 = read32(addr + 4) & 0x1FFFFFE0;
		last = (header1 >> 31) == 1;
		u32 plen = (header1 & 0xFF) + 1;            // words
		u32 op = (header1 >> 8) & 7;
		int bus = (header1 >> 16) & 3;
		switch (op)
		{
		case 0:                                     // start
		{
			if (!ram_ptr(header2, 1))
				header2 = 0;
			u8 *p = ram_ptr(addr + 8, plen * 4);
			if (!p)
			{
				holly.sbv(SB_MDST) = 0;
				out.clear();
				return;
			}
			u32 frame[256];
			memcpy(frame, p, plen * 4);
			if (swap)
				for (u32 i = 0; i < plen; i++)
					frame[i] = swap32(frame[i]);
			bool present = bus <= 2;              // MIE on bus 0, card readers on 1 and 2
			if (present)
			{
				u32 outbuf[256];
				u32 outlen = device(bus, frame, plen * 4, outbuf);
				xfer_in += plen * 4 + 3;
				xfer_out += outlen + 3;
				if (swap)
					for (u32 i = 0; i < outlen / 4; i++)
						outbuf[i] = swap32(outbuf[i]);
				out.emplace_back(header2, std::vector<u32>(outbuf, outbuf + outlen / 4));
			}
			else
				out.emplace_back(header2, std::vector<u32>(1, 0xFFFFFFFF));
			addr += (2 + plen) * 4;
			break;
		}
		case 2:                                     // SDCKB occupy: no light guns here
			if (bus <= 2)
				xfer_in++;
			addr += 4;
			break;
		case 4:
			sdckb_occupied = false;
			addr += 4;
			break;
		case 3:                                     // reset
			addr += 4;
			xfer_in++;
			break;
		default:                                    // nop and unknown
			addr += 4;
			break;
		}
	}
	if (!sdckb_occupied)
	{
		u32 cycles = xfer_cycles(xfer_in, 2000000 / 8) + xfer_cycles(xfer_out, 740000 / 8);
		sched.request(S_MAPLE, (int)std::min<u32>(cycles, MAIN_CLOCK));
	}
}

int Maple::done()
{
	if (holly.sbv(SB_MDEN) & 1)
	{
		for (auto &o : out)
		{
			if (o.first == 0)
			{
				holly.raise((HollyIrq)0x209);       // Maple overrun (error word, bit 9)
				continue;
			}
			u8 *p = ram_ptr(o.first, (u32)(o.second.size() * 4));
			if (p)
			{
				memcpy(p, o.second.data(), o.second.size() * 4);
				if (ram_written) ram_written(o.first, (u32)(o.second.size() * 4));
			}
		}
		holly.sbv(SB_MDST) = 0;
		holly.raise(H_MAPLE_DMA);
	}
	else
		holly.sbv(SB_MDST) = 0;
	out.clear();
	return 0;
}

// ---------------------------------------------------------------------------------------------------------------
// Devices (the reference's maple_base/BaseMIE framing): the reply header is code, sender, recipient, word count

u32 Maple::device(int bus, const u32 *frame, u32 len, u32 *outbuf)
{
	return bus == 0 ? mie_dma(frame, len, outbuf) : rfid_dma(bus, frame, len, outbuf);
}

// The commands every MIE-like device answers the same way
int Maple::base_dma(u32 cmd)
{
	switch (cmd)
	{
	case MDC_JVSSelfTest: w32(0); return MDRS_JVSSelfTestReply;
	case MDC_DeviceRequest: return MDRS_DeviceStatus;
	case MDC_AllStatusReq: return MDRS_DeviceStatusAll;
	case MDC_DeviceReset: case MDC_DeviceKill: return MDRS_DeviceReply;
	default: return MDRE_UnknownCmd;
	}
}

u32 Maple::mie_dma(const u32 *frame, u32 len, u32 *outbuf)
{
	u32 cmd = frame[0] & 0xFF;
	in = (const u8 *)frame + 4;
	in_len = len - 4;
	reply.clear();
	int resp = base_dma(cmd);
	if (resp != MDRE_UnknownCmd)
	{
		u32 reci = (frame[0] >> 8) & 0xFF, sender = (frame[0] >> 16) & 0xFF;
		outbuf[0] = (u32)resp | (sender << 8) | (reci << 16) | ((u32)(reply.size() / 4) << 24);
		memcpy(outbuf + 1, reply.data(), reply.size());
		return (u32)reply.size() + 4;
	}
	reply.clear();
	switch (cmd)
	{
	case MDC_JVSCommand:
		mie_86();
		break;
	case MDC_JVSUploadFirmware:
		if (in[1] == 0xFF)
		{
			// Reference: the firmware's hash picks "crazy mode" only for Crazy Taxi and House of the Dead 2
			crazy_mode = false;
			for (auto &r : repeat_request)
				r[0] = 0;
			head(MDRS_DeviceReply, 0);
			break;
		}
		else
		{
			u8 sum = 0;
			for (int i = 0; i < 0x1C; i++)
				sum += in[i];
			head(MDC_JVSUploadFirmware, 1);
			w32(sum);
			head(MDRS_DeviceReply, 0);
		}
		break;
	case MDC_JVSGetId:
	{
		static const char id[56] = "315-6149    COPYRIGHT SEGA ENTERPRISES CO,LTD.  1998";
		head(MDRS_JVSGetIdReply, 7);
		wptr(id, 28);
		head(MDRS_JVSGetIdReply, 5);
		wptr(id + 28, 20);
		break;
	}
	default:
		head(MDRE_UnknownCmd, 0);
		break;
	}
	memcpy(outbuf, reply.data(), reply.size());
	return (u32)reply.size();
}

// The 0x86 JVS sub-commands (the reference's MIEImpl::handle_86_subcommand)
void Maple::mie_86()
{
	if (in_len == 0)
	{
		head(MDRS_JVSReply, 0);
		return;
	}
	u32 sub = in[0];
	u8 node = 0, channel = 0;
	const u8 *cmd = nullptr;
	u32 len = 0;
	if (in_len >= 3)
	{
		if (sub != 0x13 && in_len >= 8)
		{
			node = in[6];
			len = in[7];
			cmd = &in[8];
			channel = in[5] & 0x1F;
		}
		else
		{
			node = in[1];
			len = in[2];
			cmd = &in[3];
		}
	}
	switch (sub)
	{
	case 0x13:                                      // store a repeated request
		if (len > 0 && node > 0 && node <= 0x1F)
		{
			repeat_request[node - 1][0] = (u8)len;
			memcpy(&repeat_request[node - 1][1], cmd, len);
		}
		head(MDRS_JVSReply, 1);
		w8(in[0] + 1); w8(0); w8((u8)(len + 1)); w8(0);
		break;
	case 0x15:                                      // receive
		receive_jvs(in[1]);
		break;
	case 0x17:                                      // transmit, no repeat
		receive_length[channel] = 0;
		send_jvs(node, channel, false, len, cmd, false);
		head(MDRS_JVSReply, 1);
		w8(0x18); w8(channel); w8(0x8E); w8(0);
		break;
	case 0x19:                                      // transmit with repeat first
		receive_length[channel] = 0;
		send_jvs(node, channel, true, len, cmd, true);
		head(MDRS_JVSReply, 1);
		w8(0x18); w8(channel); w8(sense_line(node)); w8(0);
		break;
	case 0x21:                                      // transmit with repeat after
		receive_length[channel] = 0;
		send_jvs(node, channel, true, len, cmd, false);
		head(MDRS_JVSReply, 1);
		w8(0x18); w8(channel); w8(sense_line(node)); w8(0);
		break;
	case 0x35:                                      // receive, then 0x27
		receive_jvs(channel);
		[[fallthrough]];
	case 0x27:                                      // several transmits with repeat
	{
		receive_length[channel] = 0;
		u32 count = in[6], idx = 7;
		for (u32 i = 0; i < count; i++)
		{
			node = in[idx];
			len = in[idx + 1];
			cmd = &in[idx + 2];
			idx += len + 2;
			send_jvs(node, channel, true, len, cmd, false);
		}
		head(MDRS_JVSReply, 1);
		w8(0x26); w8(channel); w8(sense_line(node)); w8(0);
		break;
	}
	case 0x33:                                      // receive, then transmit with repeat
		receive_jvs(channel);
		send_jvs(node, channel, true, len, cmd, false);
		head(MDRS_JVSReply, 1);
		w8(0x18); w8(channel); w8(sense_line(node)); w8(0);
		break;
	case 0x0B:                                      // EEPROM write
	{
		int address = in[1] % (int)sizeof eeprom;
		int size = std::min((int)sizeof eeprom - address, (int)in[2]);
		memcpy(eeprom + address, in + 4, size);
		head(MDRS_JVSReply, 1);
		wptr(eeprom, 4);
		break;
	}
	case 0x03:                                      // EEPROM read
	{
		int address = in[1] % (int)sizeof eeprom;
		head(MDRS_JVSReply, sizeof eeprom / 4);
		wptr(eeprom + address, sizeof eeprom - address);
		break;
	}
	case 0x31:                                      // DIP switches and board inputs
		head(MDRS_JVSReply, 5);
		w8(0x32); w8(0xFF); w8(0xFF); w8(0xFF);
		w8(0x00); w8(0xFF); w8(0xF9); w8(0xFF);     // in(5) bit 0: 1 VGA, 0 interlaced
		w32(0); w32(0); w32(0);
		break;
	case 0x01:
		head(MDRS_JVSReply, 1);
		w8(2); w8(0); w8(0); w8(0);
		break;
	case 0x41: case 0x47: case 0x49: case 0x4B: case 0x4F:   // RS-422 port: nothing attached, no reply
		break;
	case 0x4D:                                      // RS-422 receive: nothing
		head(MDRS_JVSReply, 1);
		w8(0); w8(0); w8(0); w8(0xFF);
		break;
	default:
		head(MDRE_UnknownCmd, 0);
		break;
	}
}

void Maple::send_jvs_one(u32 node, u32 channel, u32 len, const u8 *data)
{
	if (node != 1)
		return;                                     // one JVS board, node 1
	u8 tmp[256];
	u32 n = jvs_message(data, len, tmp);
	if (n == 0)
		return;
	u8 *p = &receive_buffer[channel][receive_length[channel]];
	if (receive_length[channel] + n + 3 <= sizeof receive_buffer[0])
	{
		if (crazy_mode)
		{
			p[0] = 0; p[1] = (u8)n;
			memcpy(&p[2], tmp, n);
			receive_length[channel] += n + 2;
		}
		else
		{
			p[0] = (u8)node; p[1] = 0; p[2] = (u8)n;
			memcpy(&p[3], tmp, n);
			receive_length[channel] += n + 3;
		}
	}
}

void Maple::send_jvs(u32 node, u32 channel, bool use_repeat, u32 len, const u8 *data, bool repeat_first)
{
	u8 tmp[256];
	if (data)
		memcpy(tmp, data, len);
	if (node == 0xFF)
	{
		send_jvs_one(1, channel, len, tmp);
		return;
	}
	if (node < 1 || node > 32)
		return;
	u32 rlen = repeat_request[node - 1][0];
	if (use_repeat && rlen > 0)
	{
		if (repeat_first)
		{
			memmove(tmp + rlen, tmp, len);
			memcpy(tmp, &repeat_request[node - 1][1], rlen);
		}
		else
			memcpy(tmp + len, &repeat_request[node - 1][1], rlen);
		len += rlen;
	}
	send_jvs_one(node, channel, len, tmp);
}

bool Maple::receive_jvs(u32 channel)
{
	constexpr u32 header = 4 * 5 + 3;
	u32 words = (receive_length[channel] + header - 1) / 4 + 1;
	if (receive_length[channel] == 0) { head(MDRS_JVSReply, 5); w8(0x32); }
	else { head(MDRS_JVSReply, (u8)words); w8(0x16); }
	w8(0xFF); w8(0xFF); w8(0xFF);
	w32(0xFFFFFF00); w32(0); w32(0);
	if (receive_length[channel] == 0)
	{
		w32(0);
		return false;
	}
	w8(0);
	w8((u8)channel);
	w8(crazy_mode ? 0x8E : sense_line(receive_buffer[channel][0]));
	wptr(receive_buffer[channel], receive_length[channel]);
	for (u32 i = receive_length[channel]; i < words * 4 - header; i++)
		w8(0);
	receive_length[channel] = 0;
	return true;
}

// ---------------------------------------------------------------------------------------------------------------
// The JVS I/O board 837-13551: 2 players, 13 switches each, 2 coin slots, 8 analog channels (all centred: VF4
// defines no analog inputs), 6 output bytes

u32 Maple::jvs_message(const u8 *bin, u32 len, u8 *bout)
{
	u8 cmd = bin[0];
	if (cmd == 0xF0)
		return 0;                                   // reset
	if (cmd == 0xF1 && (len < 2 || bin[1] != 1))
		return 0;                                   // an address for another node
	u32 n = 0;
	auto out = [&](u8 b) { bout[n++] = b; };
	out(0xE0); out(0);
	u32 len_at = n++;
	switch (cmd)
	{
	case 0xF1: out(1); out(1); out(5); break;
	case 0x10: out(1); out(1); for (const char *p = JVS_ID; *p; p++) out((u8)*p); out(0); break;
	case 0x11: out(1); out(1); out(0x11); break;
	case 0x12: out(1); out(1); out(0x20); break;
	case 0x13: out(1); out(1); out(0x10); break;
	case 0x14:
		out(1); out(1);
		out(1); out(2); out(13); out(0);            // switches
		out(2); out(2); out(0); out(0);             // coins
		out(3); out(8); out(0x10); out(0);          // analog
		out(0x12); out(6); out(0); out(0);          // outputs
		out(0);
		break;
	case 0x15: out(1); out(1); break;
	case 0x70:
		out(1); out(1);
		if (bin[2] == 3) { out(0x10); for (int i = 0; i < 16; i++) out(0x7F); }
		else { out(2); out(3); out(1); }
		break;
	default:
		if ((cmd >= 0x20 && cmd <= 0x38) || cmd == 0x74)
		{
			u32 b[4];
			for (int p = 0; p < 4; p++)
			{
				b[p] = buttons[p];
				if ((b[p] & (NAOMI_UP | NAOMI_DOWN)) == (NAOMI_UP | NAOMI_DOWN)) b[p] &= ~(NAOMI_UP | NAOMI_DOWN);
				if ((b[p] & (NAOMI_LEFT | NAOMI_RIGHT)) == (NAOMI_LEFT | NAOMI_RIGHT)) b[p] &= ~(NAOMI_LEFT | NAOMI_RIGHT);
			}
			out(1);
			for (u32 i = 0; i < len;)
			{
				switch (bin[i])
				{
				case 0x20:                          // switches
					out(1);
					out((b[0] & NAOMI_TEST) ? 0x80 : 0);
					for (int p = 0; p < bin[i + 1]; p++)
					{
						out((u8)(b[p] >> 8));
						if (bin[i + 2] == 2)
							out((u8)b[p]);
					}
					i += 3;
					break;
				case 0x21:                          // coins
					out(1);
					for (int slot = 0; slot < bin[i + 1]; slot++)
					{
						// Reference: the count is per slot, the "was pressed" memory per player
						bool chute = b[slot] & NAOMI_COIN;
						if (chute && !old_coin_chute[slot])
							coin_count[slot]++;
						old_coin_chute[slot] = chute;
						out((u8)((coin_count[slot] >> 8) & 0x3F));
						out((u8)coin_count[slot]);
					}
					i += 2;
					break;
				case 0x22:                          // analog: every channel centred
					out(1);
					for (int a = 0; a < bin[i + 1]; a++) { out(0x80); out(0x00); }
					i += 2;
					break;
				case 0x23:                          // rotary encoders: none move
					out(1);
					for (int c = 0; c < bin[i + 1]; c++) { out(0); out(0); }
					i += 2;
					break;
				case 0x25:                          // screen position: none
					out(1); out(0); out(0); out(0); out(0);
					i += 2;
					break;
				case 0x32:                          // switched outputs (lamps)
				{
					u32 count = bin[i + 1];
					for (u32 k = 0; k < count && k < 4; k++)
						dig_output = (dig_output & ~(0xFFu << (k * 8))) | ((u32)bin[i + 2 + k] << (k * 8));
					out(1);
					i += count + 2;
					break;
				}
				case 0x33:                          // analog outputs
					out(1);
					i += bin[i + 1] + 2;
					break;
				case 0x30:                          // subtract coins
					if (bin[i + 1] > 0 && bin[i + 1] - 1 < 4)
						coin_count[bin[i + 1] - 1] -= (bin[i + 2] << 8) + bin[i + 3];
					out(1);
					i += 4;
					break;
				case 0x74:                          // custom serial (printer): ready
				{
					u32 l = bin[i + 1];
					i += l + 2;
					out(1); out(0x0F);
					break;
				}
				default:
					out(2);
					i = len;
					break;
				}
			}
		}
		else
			out(2);
		break;
	}
	bout[len_at] = (u8)(n - 2);
	u8 crc = 0;
	for (u32 i = 1; i < n; i++)
		crc = (u8)(crc + bout[i]);
	out(crc);
	return n;
}

// ---------------------------------------------------------------------------------------------------------------
// The card reader/writers (bus 1 = player 1, bus 2 = player 2), a 128-byte chip card in each or not. The status
// word: bit 0 no card, bit 6 locked.
// Reference: in their 0xFE replies the sender and recipient are not swapped.

u32 Maple::rfid_dma(int bus, const u32 *frame, u32 len, u32 *outbuf)
{
	u32 cmd = frame[0] & 0xFF;
	in = (const u8 *)frame + 4;
	in_len = len - 4;
	reply.clear();
	int player = bus - 1;
	int resp;
	switch (cmd)
	{
	case MDC_DeviceRequest: case MDC_AllStatusReq:
		w32(0x00100000); w32(0); w32(0); w32(0);
		w8(0xFF); w8(0);
		wstr("MAPLE/232C CONVERT BD", 30);
		wstr("Produced By or Under License From SEGA ENTERPRISES,LTD.", 60);
		w16(0x0069); w16(0x0120);
		resp = cmd == MDC_DeviceRequest ? MDRS_DeviceStatus : MDRS_DeviceStatusAll;
		break;
	case MDCF_GetCondition:
		w32(0x00100000);
		resp = MDRS_DataTransfer;
		break;
	case 0xD0: d4_seen[player] = false; [[fallthrough]];
	case 0x90: case 0x91: case 0xA0: case 0xD4: case 0xC1:
		w32(card_status(player));
		if (cmd == 0xD4) d4_seen[player] = true;
		resp = 0xFE;
		break;
	case 0xA1:                                      // read: the serial numbers (8 bytes), or after D4 all of it
		w32(card_status(player));
		wptr(card[player].data, d4_seen[player] ? 128 : 8);
		resp = 0xFE;
		break;
	case 0xD9:                                      // lock
		card[player].locked = card[player].inserted;
		w32(card_status(player));
		resp = 0xFE;
		break;
	case 0xDA:                                      // unlock: the card comes out
		card[player].locked = card[player].inserted = false;
		w32(card_status(player));
		resp = 0xFE;
		if (card_written) card_written(player);
		break;
	case 0xB1:                                      // write: word offset, word count, 2 bytes, the data
	{
		w32(card_status(player));
		resp = 0xFE;
		if (!card[player].inserted || in_len < 4) break;
		const u32 off = in[0] * 4u, n = in[1] * 4u;
		for (u32 i = 0; i < n && off + i < 128 && 4 + i < in_len; i++) card[player].data[off + i] = in[4 + i];
		if (card_written) card_written(player);
		break;
	}
	case 0xD1:                                      // decrement one of the four counters (bytes 16-19, from the end)
	{
		resp = 0xFE;
		if (card[player].inserted && in_len >= 1)
		{
			const int k = in[0] == 0x0C ? 1 : in[0] == 0x30 ? 2 : in[0] == 0xC0 ? 3 : 0;
			card[player].data[19 - k]--;
			if (card_written) card_written(player);
		}
		w32(card_status(player));
		break;
	}
	default:
		resp = base_dma(cmd);
		break;
	}
	if (resp != MDRE_UnknownCmd)
	{
		u32 reci = (frame[0] >> 8) & 0xFF, sender = (frame[0] >> 16) & 0xFF;
		outbuf[0] = (u32)resp | (sender << 8) | (reci << 16) | ((u32)(reply.size() / 4) << 24);
		if (resp == 0xFE)
			outbuf[0] = (u32)resp | (reci << 8) | (sender << 16) | ((u32)(reply.size() / 4) << 24);
		memcpy(outbuf + 1, reply.data(), reply.size());
		return (u32)reply.size() + 4;
	}
	// The MIE's own commands, on a converter that has no JVS behind it
	reply.clear();
	switch (cmd)
	{
	case MDC_JVSCommand:
		head(MDRE_UnknownCmd, 0);
		break;
	case MDC_JVSGetId:
	{
		static const char id[56] = "315-6149    COPYRIGHT SEGA ENTERPRISES CO,LTD.  1998";
		head(MDRS_JVSGetIdReply, 7);
		wptr(id, 28);
		head(MDRS_JVSGetIdReply, 5);
		wptr(id + 28, 20);
		break;
	}
	case MDC_JVSUploadFirmware:
		if (in[1] == 0xFF)
			head(MDRS_DeviceReply, 0);
		else
		{
			u8 sum = 0;
			for (int i = 0; i < 0x1C; i++)
				sum += in[i];
			head(MDC_JVSUploadFirmware, 1);
			w32(sum);
			head(MDRS_DeviceReply, 0);
		}
		break;
	default:
		head(MDRE_UnknownCmd, 0);
		break;
	}
	memcpy(outbuf, reply.data(), reply.size());
	u32 n = (u32)reply.size();
	if (n && ((u8 *)outbuf)[0] == 0xFE)
		std::swap(((u8 *)outbuf)[1], ((u8 *)outbuf)[2]);
	return n;
}

} // namespace naomi2
