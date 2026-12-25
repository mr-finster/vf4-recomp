#include "ta.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace naomi2 {

namespace {

enum : u32
{
	SOFTRESET = 0x08, STARTRENDER = 0x14, REGION_BASE = 0x2C, FB_W_SOF1 = 0x60, FPU_PARAM_CFG = 0x7C,
	TA_OL_BASE = 0x124, TA_ISP_BASE = 0x128, TA_NEXT_OPB = 0x134, TA_ITP_CURRENT = 0x138, TA_GLOB_TILE_CLIP = 0x13C,
	TA_ALLOC_CTRL = 0x140, TA_LIST_INIT = 0x144, TA_LIST_CONT = 0x160, TA_NEXT_OPB_INIT = 0x164,
};

// Parameter types (PCW bits 29-31) and list types (bits 24-26)
enum { P_END_OF_LIST = 0, P_USER_TILE_CLIP = 1, P_OBJECT_LIST_SET = 2, P_POLYGON = 4, P_SPRITE = 5, P_VERTEX = 7 };
u32 para_type(u32 pcw) { return pcw >> 29; }
u32 list_type(u32 pcw) { return (pcw >> 24) & 7; }
bool end_of_strip(u32 pcw) { return (pcw >> 28) & 1; }
bool is_modvol_list(int list) { return list & 1; }

// The TA's state machine states (ta.cpp)
enum { TAS_NS, TAS_PLV32, TAS_PLV64, TAS_MLV64, TAS_PLHV32, TAS_PLHV64, TAS_PLV64_H, TAS_MLV64_H };

// What a polygon's object-control byte (PCW bits 0-7) means: the vertex type (0-14), the header size (32 or 64
// bytes), and whether it is valid. From the PowerVR2's documented table, as the reference builds it.
constexpr u32 INVALID = 0xFFFFFFFF;
u32 vertex_type(u32 oc)
{
	bool uv16 = oc & 1, tex = oc & 8, vol = oc & 0x40;
	u32 col = (oc >> 4) & 3;
	if (tex)
	{
		if (!vol)
			return col == 0 ? (uv16 ? 4 : 3) : col == 1 ? (uv16 ? 6 : 5) : (uv16 ? 8 : 7);
		return col == 0 ? (uv16 ? 12 : 11) : col == 1 ? INVALID : (uv16 ? 14 : 13);
	}
	if (!vol)
		return col == 0 ? 0 : col == 1 ? 1 : 2;
	return col == 0 ? 9 : col == 1 ? INVALID : 10;
}
bool header64(u32 oc)   // PolyParam types 2 and 4 are 64 bytes
{
	bool tex = oc & 8, offs = oc & 4, vol = oc & 0x40;
	u32 col = (oc >> 4) & 3;
	if (!vol)
		return col == 2 && tex && offs;
	return col == 2;
}
// The reference's lookup word: vertex type, header size in bits 30-31 (1 = 32 bytes, 2 = 64), all ones if invalid
u32 type_word(u32 oc)
{
	u32 vt = vertex_type(oc);
	if (vt == INVALID)
		return INVALID;
	return vt | (header64(oc) ? 2u : 1u) << 30;
}
bool vertex64(u32 vt) { return vt == 5 || vt == 6 || (vt >= 11 && vt <= 14); }

const HollyIrq list_end_irq[5] = {H_OPAQUE, H_OPAQUE_MOD, H_TRANS, H_TRANS_MOD, H_PUNCHTHRU};

struct ParseError {};

u32 rd32(const u8 *p) { u32 v; memcpy(&v, p, 4); return v; }

} // namespace

void Ta::init()
{
	fill_fsm();
	// The Elan's texture DMA: done after a fixed time
	sched.set_callback(S_ELAN, [this](int, int) { reg74 |= 1; return 0; });
	// Rendering: the reference does it at once and signals done after a fixed time
	sched.set_callback(S_RENDER_END, [this](int, int) {
		holly.raise(H_RENDER_DONE, true);
		holly.raise(H_RENDER_DONE_ISP, true);
		holly.raise(H_RENDER_DONE_VD, true);
		return 0;
	});
}

void Ta::reset()
{
	contexts.clear();
	current = -1;
	frame_count = 1;
	render_pass = 0;
	fsm_state() = TAS_NS;
	fsm_cl = 7;
	parse_reset();
	reg74 = 0;
	memset(cmd, 0, sizeof cmd);
	blocks = blocks_ignored = elan_cmds = elan_errors = renders = 0;
}

// Video RAM through the 32-bit path (the two 4 MB banks interleaved every 32 bits)
static u32 map32(u32 off)
{
	u32 bank = (off >> 22) & 1;
	return (off & 0x800003) | ((off & 0x3FFFFC) * 2) | (bank * 4);
}
u32 Ta::vram_read32(u32 addr)
{
	u32 v;
	memcpy(&v, &(*vram)[map32(addr & ~3u)], 4);
	return v;
}
void Ta::vram_write32(u32 addr, u32 v)
{
	const u32 o = map32(addr & ~3u);
	memcpy(&(*vram)[o], &v, 4);
	if (vpages) vpages->touch(o);
}

// ---------------------------------------------------------------------------------------------------------------
// Registers

bool Ta::pvr_write(u32 off, u32 v)
{
	switch (off)
	{
	case STARTRENDER:
		start_render();
		return true;
	case TA_LIST_INIT:
		if (v >> 31)
		{
			list_init(false);
			P(TA_NEXT_OPB) = P(TA_NEXT_OPB_INIT);
			P(TA_ITP_CURRENT) = P(TA_ISP_BASE);
		}
		return true;
	case SOFTRESET:
		if (v & 1)
			fsm_state() = TAS_NS;
		return true;
	case TA_LIST_CONT:
		list_init(true);
		return false;   // stored as well
	}
	return false;
}

// ---------------------------------------------------------------------------------------------------------------
// Contexts and the object lists

void Ta::list_init(bool continuation)
{
	render_pass = continuation ? render_pass + 1 : 0;
	// Make the context at TA_OL_BASE current: an old one is reused, else one not used for 60 frames, else a new one
	u32 addr = P(TA_OL_BASE);
	int found = -1, old = -1;
	for (size_t i = 0; i < contexts.size(); i++)
	{
		if (contexts[i].addr == addr) { found = (int)i; break; }
		if (frame_count - contexts[i].last_frame > 60) old = (int)i;
	}
	if (found < 0)
	{
		if (old >= 0)
			found = old;
		else
		{
			contexts.push_back({});
			found = (int)contexts.size() - 1;
			for (std::vector<u8> *v : {&contexts[found].ta, &contexts[found].elan})
				if (!spare.empty()) { v->swap(spare.back()); spare.pop_back(); }
		}
		contexts[found].addr = addr;
		contexts[found].lost = false;
	}
	contexts[found].last_frame = frame_count;
	if (!continuation)
	{
		contexts[found].ta.clear();
		contexts[found].elan.clear();
		contexts[found].lost = false;
	}
	current = found;
	mark_object_list_blocks(render_pass);
	fsm_state() = TAS_NS;
	fsm_cl = 7;
	parse_reset();
}

void Ta::region_tile(u32 &addr, u32 &size)
{
	addr = P(REGION_BASE);
	bool type1 = ((P(FPU_PARAM_CFG) >> 21) & 1) == 0;
	size = (type1 ? 5 : 6) * 4;
	bool empty_first = true;
	for (int i = type1 ? 4 : 5; i > 0; i--)
		if ((vram_read32(addr + i * 4) & 0x80000000) == 0)
		{
			empty_first = false;
			break;
		}
	if (empty_first)
		addr += size;
	if ((vram_read32(addr) >> 29) & 1)   // pre-sort
		size = 6 * 4;
}

static u32 opb_size(u32 n) { return n == 0 ? 0 : 16u << n; }

// Reference: the first object-pointer block of each tile is pointed at the object list base
void Ta::mark_object_list_blocks(int pass)
{
	u32 addr, tile_size;
	region_tile(addr, tile_size);
	addr += tile_size * pass;
	bool empty_opaque = (vram_read32(addr + 4) & 0x80000000) != 0;
	u32 ctrl = P(TA_ALLOC_CTRL), clip = P(TA_GLOB_TILE_CLIP);
	u32 xs = clip & 63, ys = (clip >> 16) & 15;
	u32 tiles = (ys + 1) * (xs + 1);
	addr = P(TA_OL_BASE);
	u32 block = opb_size(ctrl & 3);
	if (empty_opaque)
		addr += block * tiles;
	if (block == 0 || empty_opaque)
	{
		addr += opb_size((ctrl >> 4) & 3) * tiles;
		block = opb_size((ctrl >> 8) & 3);
		if (block == 0)
		{
			addr += opb_size((ctrl >> 12) & 3) * tiles;
			block = opb_size((ctrl >> 16) & 3);
			if (block == 0)
				return;
		}
	}
	for (u32 y = 0; y <= ys; y++)
		for (u32 x = 0; x <= xs; x++)
		{
			vram_write32(addr, P(TA_OL_BASE));
			addr += block;
		}
}

int Ta::context_addresses(u32 *addrs)
{
	u32 addr, tile_size;
	region_tile(addr, tile_size);
	u32 first = vram_read32(addr);
	u32 x = (first >> 2) & 63, y = (first >> 8) & 63;
	int count = 0;
	u32 tile;
	do
	{
		tile = vram_read32(addr);
		if (((tile >> 2) & 63) != x || ((tile >> 8) & 63) != y)
			break;
		u32 opb = vram_read32(addr + 4);
		if (opb & 0x80000000)
		{
			opb = vram_read32(addr + 12);
			if (opb & 0x80000000)
			{
				if (tile_size >= 24)
					opb = vram_read32(addr + 20);
				if (opb & 0x80000000)
					break;
			}
		}
		addrs[count++] = vram_read32(opb);
		addr += tile_size;
	} while (!(tile >> 31) && count < 10);
	return count;
}

// STARTRENDER: the contexts named by the region array are taken off the list. Reference: the render-done
// interrupts come 1,500,000 cycles later when there was a context (NAOMI 2), else 4,096.
//
// Ours: a drawing into a texture takes that time by its area, a 640 x 480 screen's being the whole of it. The credits
// draw the player's clips as two 512 x 256 textures and then the screen: at 1,500,000 each that's more than a field
// (3.3 million), and the game went at 30 pictures a second while a clip played, where the arcade's stays at 60 (issue
// 6.5). VF4_FLAT_RENDER_TIME=1: the reference's, as before. (Part of the machine's timing: two players' must agree.)
static int render_cycles(const u32 *pvr)
{
	constexpr int SCREEN = 1500000;
	static const bool flat = getenv("VF4_FLAT_RENDER_TIME") != nullptr;
	if (flat || !(pvr[0x60 / 4] & 0x1000000)) return SCREEN;   // (FB_W_SOF1 outside the screens' half: a texture)
	const u32 xc = pvr[0x68 / 4], yc = pvr[0x6C / 4];
	const int w = int(xc >> 16 & 0x7FF) - int(xc & 0x7FF) + 1, h = int(yc >> 16 & 0x3FF) - int(yc & 0x3FF) + 1;
	if (w <= 0 || h <= 0 || w * h >= 640 * 480) return SCREEN;
	return std::max(4096, int(int64_t(SCREEN) * w * h / (640 * 480)));
}

void Ta::start_render()
{
	u32 addrs[10];
	int count = context_addresses(addrs);
	bool found = false, lost = false;
	frame.ta.clear();
	frame.elan.clear();
	auto pop = [this, &lost](u32 a) {
		for (size_t i = 0; i < contexts.size(); i++)
			if (contexts[i].addr == a)
			{
				lost = lost || contexts[i].lost;
				// the streams that built this context are what the renderer draws: the first context's handed over
				// whole (the frame's emptied buffers go back for a new context), the others added on
				for (auto [dst, src] : {std::pair{&frame.ta, &contexts[i].ta}, std::pair{&frame.elan, &contexts[i].elan}})
				{
					if (dst->empty()) dst->swap(*src);
					else dst->insert(dst->end(), src->begin(), src->end());
					src->clear();
					if (spare.size() < 8) spare.push_back(std::move(*src));
				}
				if (current == (int)i)
					current = -1;
				else if (current > (int)i)
					current--;
				contexts.erase(contexts.begin() + i);
				return true;
			}
		return false;
	};
	if (count > 0 && pop(addrs[0]))
	{
		found = true;
		for (int i = 1; i < count; i++)
			pop(addrs[i]);
	}
	sched.request(S_RENDER_END, found ? render_cycles(holly.pvr) : 4096);
	if (found && capture && on_render && !lost)   // (built before a state was loaded: the picture before stays, not one of bare background)
	{
		memcpy(frame.pvr, holly.pvr, sizeof frame.pvr);
		on_render(frame);
	}
	if (found)
	{
		renders++;
		// Reference: a frame that reaches the renderer moves the frame count on (used to age contexts)
		frame_count++;
	}
}

// ---------------------------------------------------------------------------------------------------------------
// The store-queue path: the list state machine (ta.cpp)

void Ta::fill_fsm(int st, int pt, int obj, int next, u32 proc)
{
	for (int i = 0; i < 8; i++)
	{
		if (pt != -1) i = pt;
		for (int j = 0; j < 32; j++)
		{
			if (obj != -1) j = obj;
			fsm[(st << 8) + (i << 5) + j] = (u8)(next | proc * 16);
			if (obj != -1) break;
		}
		if (pt != -1) break;
	}
}

void Ta::fill_fsm()
{
	for (int i = 0; i < 2048; i++)
		fsm[i] = (u8)((i >> 8) | 0x80);
	for (int i = 0; i < 8; i++)
	{
		switch (i)
		{
		case P_END_OF_LIST:
			for (int st : {TAS_NS, TAS_PLV32, TAS_PLV64, TAS_MLV64})
				fill_fsm(st, i, -1, TAS_NS, 1);
			break;
		case P_USER_TILE_CLIP: case P_OBJECT_LIST_SET:
			for (int st : {TAS_NS, TAS_PLV32, TAS_PLV64, TAS_MLV64})
				fill_fsm(st, i, -1, st, 0);
			break;
		case P_POLYGON:
			for (int k = 0; k < 32; k++)
			{
				u32 uid = type_word(k * 4);
				u32 vt = uid & 0x7F;
				bool v64 = vt == 5 || vt == 6 || vt == 11 || vt == 12 || vt == 13 || vt == 14;
				bool p64 = uid >> 31;
				int nxt = p64 ? (v64 ? TAS_PLHV64 : TAS_PLHV32) : (v64 ? TAS_PLV64 : TAS_PLV32);
				fill_fsm(TAS_PLV32, i, k, nxt, 0);
				fill_fsm(TAS_PLV64, i, k, nxt, 0);
			}
			fill_fsm(TAS_MLV64, i, -1, TAS_MLV64, 0);
			fill_fsm(TAS_NS, i, -1, TAS_NS, 1);
			break;
		case P_SPRITE:
			fill_fsm(TAS_PLV32, i, -1, TAS_PLV64, 0);
			fill_fsm(TAS_PLV64, i, -1, TAS_PLV64, 0);
			fill_fsm(TAS_NS, i, -1, TAS_NS, 1);
			break;
		case P_VERTEX:
			fill_fsm(TAS_PLV32, i, -1, TAS_PLV32, 0);
			fill_fsm(TAS_PLV64, i, -1, TAS_PLV64_H, 0);
			fill_fsm(TAS_MLV64, i, -1, TAS_MLV64_H, 0);
			break;
		}
	}
	fill_fsm(TAS_PLHV32, -1, -1, TAS_PLV32, 0);
	fill_fsm(TAS_PLHV64, -1, -1, TAS_PLV64, 0);
	fill_fsm(TAS_PLV64_H, -1, -1, TAS_PLV64, 0);
	fill_fsm(TAS_MLV64_H, -1, -1, TAS_MLV64, 0);
}

void Ta::handle_cmd(u32 trans, u32 pcw)
{
	u32 c = trans >> 4;
	trans &= 7;
	if (c != 8)
	{
		u32 pt = para_type(pcw);
		if (pt == P_END_OF_LIST)
		{
			if (fsm_cl == 7)
				fsm_cl = list_type(pcw);
			if (fsm_cl < 5)
				holly.raise(list_end_irq[fsm_cl], true);
			fsm_cl = 7;
			trans = TAS_NS;
		}
		else if (pt == P_POLYGON)
		{
			if (fsm_cl == 7)
				fsm_cl = list_type(pcw);
			trans = is_modvol_list(fsm_cl) ? TAS_MLV64 : TAS_PLV32;
		}
		else if (pt == P_SPRITE)
		{
			if (fsm_cl == 7)
				fsm_cl = list_type(pcw);
			trans = TAS_PLV32;
		}
	}
	u32 in = (trans << 8) | (para_type(pcw) << 5) | ((pcw & 0xFF) >> 2) % 32;
	fsm_state() = fsm[in] & 0xF;
}

void Ta::sq_block(const u32 data[8])
{
	if (current < 0)
	{
		blocks_ignored++;                   // Reference: data before a list init is dropped
		return;
	}
	blocks++;
	if (capture)
	{
		auto &t = cap_ta();
		t.insert(t.end(), (const u8 *)data, (const u8 *)data + 32);
	}
	u32 pcw = data[0];
	u32 in = (fsm_state() << 8) | (para_type(pcw) << 5) | ((pcw & 0xFF) >> 2 & 31);
	u8 trans = fsm[in];
	fsm_state() = trans;
	if (trans & 0xF0)
		handle_cmd(trans, pcw);
}

// ---------------------------------------------------------------------------------------------------------------
// The polygon parser the Elan uses (ta_vtx.cpp), reduced to how many bytes each step takes

void Ta::parse_reset()
{
	ta_cmd = CMD_MAIN;
	cur_list = -1;
	vtx_fn = VTX_NULL;
}

bool Ta::start_list(u32 list)
{
	if (cur_list != -1)
		return true;
	if (list > 4)
		return false;
	cur_list = (int)list;
	return true;
}

void Ta::end_list()
{
	if (cur_list == -1)
		return;
	cur_list = -1;
	vtx_fn = VTX_NULL;
}

// Takes bytes from data[0..size) the way one call of the reference's TaCmd does. The size may run past the end
// (a 64-byte vertex with 32 bytes left), as in the reference.
int Ta::parse(const u8 *data, int size)
{
	const int end = size;
	int i = 0;
	if (ta_cmd == CMD_SECOND_HALF)
	{
		ta_cmd = CMD_MAIN;
		return 32;
	}
	while (i < end)
	{
		u32 pcw = rd32(data + i);
		if (pcw & 0x08000000)
			break;                          // a NAOMI 2 command
		switch (para_type(pcw))
		{
		case P_END_OF_LIST:
			end_list();
			i += 32;
			break;
		case P_USER_TILE_CLIP: case P_OBJECT_LIST_SET:
			i += 32;
			break;
		case P_POLYGON:
			if (cur_list == -1 && !start_list(list_type(pcw)))
				i += 32;
			else if (is_modvol_list(cur_list))
			{
				vtx_fn = VTX_MODVOL;
				i += 32;
			}
			else
			{
				u32 uid = type_word(pcw & 0xFF);
				if (uid == INVALID)
					i += 32;
				else
				{
					int psz = (int)(uid >> 30) * 32;
					vtx_fn = vertex64(uid & 0xFF) ? VTX_POLY64 : VTX_POLY32;
					if (i <= end - psz)
						i += psz;
					else
					{
						ta_cmd = CMD_SECOND_HALF;
						i += 32;
					}
				}
			}
			break;
		case P_SPRITE:
			if (cur_list != -1 || start_list(list_type(pcw)))
				vtx_fn = VTX_SPRITE;
			i += 32;
			break;
		case P_VERTEX:
			switch (vtx_fn)
			{
			case VTX_NULL:
				i += 32;
				break;
			case VTX_MODVOL: case VTX_SPRITE:
				if (i == end - 32)
				{
					ta_cmd = CMD_SECOND_HALF;
					i += 32;
				}
				else
					i += 64;
				break;
			case VTX_POLY32: case VTX_POLY64:
			{
				int vs = vtx_fn == VTX_POLY64 ? 64 : 32;
				bool first_half = vs == 64 && i == end - 32;
				if (!first_half)
				{
					bool strip_end = false;
					do
					{
						if (end_of_strip(rd32(data + i)))
						{
							strip_end = true;
							break;
						}
						i += vs;
					} while (i <= end - vs);
					if (strip_end)
					{
						i += vs;
						break;
					}
					first_half = vs == 64 && i == end - 32;
				}
				if (first_half)
				{
					ta_cmd = CMD_SECOND_HALF;
					i += 32;
				}
				break;
			}
			}
			break;
		default:                            // types 3 and 6
			throw ParseError();
		}
		if (ta_cmd != CMD_MAIN)
			return i;
	}
	return i;
}

// ---------------------------------------------------------------------------------------------------------------
// The Elan's command processor (elan.cpp executeCommand), without the drawing

void Ta::execute(const u8 *data, int size)
{
	while (size >= 32)
	{
		const int old = size;
		u32 pcw = rd32(data);
		if (pcw & 0x08000000)
		{
			elan_cmds++;
			switch ((pcw >> 8) & 0xF)
			{
			case 0:                         // null
			case 3:                         // projection matrix
				size -= 32;
				break;
			case 4:                         // instance matrix (160 bytes) or a light (32)
				size -= (rd32(data + 4) == 0xF && rd32(data + 8) == 0x7F) ? 160 : 32;
				break;
			case 5:                         // global material parameters
				size -= 64;
				break;
			case 7:                         // ICH polygon list: header and vertices
			{
				u32 flags = rd32(data + 24), n = rd32(data + 28);
				u32 vs = flags == 0x02 ? 16 : flags == 0x0A ? 24 : flags == 0x0E ? 40 : flags == 0x42 ? 24
					: flags == 0x4A ? 32 : flags == 0x10A ? 40 : 0;
				size -= (int)(32 + vs * n);
				break;
			}
			case 8:                         // model: run the commands it points at
			{
				u32 off = rd32(data + 16) & 0x1FFFFF8, n = rd32(data + 24);
				n = std::min<u32>(n, (u32)eram->size() - off);
				log(E_MODEL_BEGIN, data, 32);
				execute(&(*eram)[off], (int)n);
				log(E_MODEL_END, data, 0);
				size -= 32;
				break;
			}
			case 0xE:                       // register wait: raise a list-end interrupt
			{
				u32 off = rd32(data + 4), mask = rd32(data + 12);
				if (off != 0xFFFFFFFF && mask != 0)
				{
					HollyIrq irq;
					switch (mask)
					{
					case 0x80: irq = H_OPAQUE; break;
					case 0x100: irq = H_OPAQUE_MOD; break;
					case 0x200: irq = H_TRANS; break;
					case 0x400: irq = H_TRANS_MOD; break;
					case 0x200000: irq = H_PUNCHTHRU; break;
					default: throw ParseError();
					}
					holly.raise(irq, true);
					P(TA_ITP_CURRENT) += 32;
				}
				size -= 32;
				break;
			}
			case 0xF:                       // link: a texture DMA, or run commands elsewhere in Elan RAM
			{
				u32 off = rd32(data + 4), vaddr = rd32(data + 8) & 0xFFFFFF, n = rd32(data + 12);
				if (off & 0xA0000000)
				{
					if (n > 16u << 20)
						throw ParseError();
					const std::vector<u8> &src = (off & 0x80000000) ? *ram : *eram;
					u32 from = (off & 0x80000000) ? (dmac_sar2() & 0x1FFFFFF) : (off & 0x1FFFFFF);
					u32 len = std::min({n, (u32)vram->size() - vaddr, (u32)src.size() - from});
					memcpy(&(*vram)[vaddr], &src[from], len);
					if (vpages && len) vpages->touch(vaddr, len);
					sched.request(S_ELAN, 512);
				}
				else
				{
					u32 o = off & 0x1FFFFFF;
					n = std::min<u32>(n, (u32)eram->size() - o);
					execute(&(*eram)[o], (int)n);
				}
				size -= 32;
				break;
			}
			default:
				throw ParseError();
			}
			u32 op = (pcw >> 8) & 0xF;
			if (op != 8 && op != 0xF)
				log(E_COMMAND, data, (u32)std::min(old - size, old));
		}
		else
		{
			size -= parse(data, size);
			log(E_TA, data, (u32)std::min(old - size, old));
		}
		data += old - size;
	}
}

void Ta::log(u8 kind, const u8 *p, u32 n)
{
	if (!capture)
		return;
	// Bytes that are not in Elan RAM came through the command port (the renderer needs to know: the reference
	// keeps no state for matrices, lights and materials sent that way)
	if (!eram || p < eram->data() || p >= eram->data() + eram->size())
		kind |= E_FROM_PORT;
	auto &e = cap_elan();
	e.push_back(kind);
	for (int i = 0; i < 4; i++)
		e.push_back((u8)(n >> (8 * i)));
	e.insert(e.end(), p, p + n);
}

void Ta::cmd_write(u32 word, u32 v)
{
	cmd[word & 7] = v;
	if ((word & 7) != 7)
		return;
	u8 buf[32];
	memcpy(buf, cmd, 32);
	try
	{
		execute(buf, 32);
		if (!sched.scheduled(S_ELAN))
			reg74 |= 2;
	}
	catch (const ParseError &)
	{
		elan_errors++;
		reg74 |= 0x12;
	}
}

} // namespace naomi2
