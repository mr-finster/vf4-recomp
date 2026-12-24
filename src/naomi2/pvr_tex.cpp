// PowerVR2 textures: decodes twiddled, VQ, stride and palette textures (with their mipmaps) from video RAM into
// RGBA8, and keeps them between frames while the video RAM behind them hashes the same.
#include "render_scene.h"

#include <atomic>
#include <algorithm>
#include <cmath>

namespace naomi2::rend {

namespace {

constexpr u32 VRAM_MASK = 0xFFFFFF;

// Pixel formats (TCW bits 27-29)
enum { F_1555 = 0, F_565 = 1, F_4444 = 2, F_YUV = 3, F_BUMP = 4, F_PAL4 = 5, F_PAL8 = 6 };

inline u32 rgba(u32 r, u32 g, u32 b, u32 a) { return r | g << 8 | b << 16 | a << 24; }
inline u32 c5(u32 v) { return (v << 3) | (v >> 2); }
inline u32 c6(u32 v) { return (v << 2) | (v >> 4); }

u32 conv16(u32 fmt, u32 p)
{
	switch (fmt)
	{
	case F_565: return rgba(c5(p >> 11), c6((p >> 5) & 63), c5(p & 31), 255);
	case F_4444: return rgba(((p >> 8) & 15) * 17, ((p >> 4) & 15) * 17, (p & 15) * 17, (p >> 12) * 17);
	case F_BUMP: return rgba(p & 255, p & 255, p & 255, 255);
	default: return rgba(c5((p >> 10) & 31), c5((p >> 5) & 31), c5(p & 31), (p & 0x8000) ? 255 : 0);
	}
}

// Every 16-bit value's colour in a format (1555, 565, 4444, bump), made once
const u32 *conv16_table(u32 fmt)
{
	static const std::vector<u32> tables = [] {
		std::vector<u32> v(5 * 65536);
		for (u32 f = 0; f < 5; f++)
			for (u32 p = 0; p < 65536; p++) v[f * 65536 + p] = conv16(f, p);
		return v;
	}();
	return tables.data() + (fmt < 5 ? fmt : 0) * 65536;
}

u32 conv_pal(const u32 *pvr, u32 index)
{
	u32 e = pvr[R_PALETTE / 4 + (index & 1023)];
	switch (pvr[R_PAL_RAM_CTRL / 4] & 3)
	{
	case 0: return conv16(F_1555, e & 0xFFFF);
	case 1: return conv16(F_565, e & 0xFFFF);
	case 2: return conv16(F_4444, e & 0xFFFF);
	default: return rgba((e >> 16) & 255, (e >> 8) & 255, e & 255, e >> 24);
	}
}

// Twiddled (Morton) index of texel (x, y) in a w x h texture: bits of y and x interleaved, y lowest, until the
// smaller side runs out; the larger side's remaining bits follow
u32 twiddle(u32 x, u32 y, u32 w, u32 h)
{
	u32 r = 0, sh = 0;
	w >>= 1;
	h >>= 1;
	while (w || h)
	{
		if (h) { r |= (y & 1) << sh; y >>= 1; h >>= 1; sh++; }
		if (w) { r |= (x & 1) << sh; x >>= 1; w >>= 1; sh++; }
	}
	return r;
}

u64 hash_bytes(const u8 *vram, u32 addr, u32 n, u64 h)
{
	// Video RAM wraps at 16 MB
	while (n)
	{
		u32 a = addr & VRAM_MASK;
		u32 chunk = std::min(n, VRAM_MASK + 1 - a);
		const u8 *p = vram + a;
		u32 i = 0;
		for (; i + 8 <= chunk; i += 8)
		{
			u64 w;
			memcpy(&w, p + i, 8);
			h = (h ^ w) * 0x9E3779B97F4A7C15ull;
			h ^= h >> 31;
		}
		for (; i < chunk; i++)
			h = (h ^ p[i]) * 0x100000001B3ull;
		addr += chunk;
		n -= chunk;
	}
	return h;
}

inline u16 rd16(const u8 *vram, u32 a) { u16 v; memcpy(&v, vram + (a & VRAM_MASK & ~1u), 2); return v; }

// Texel offsets of each mip level for twiddled textures (smallest first, after a 3-texel pad), and index offsets
// for VQ ones (after the 2 KB codebook)
u32 mip_texel_offset(int level)
{
	u32 o = 3;
	for (int k = 0; k < level; k++) o += 1u << (2 * k);
	return o;
}
u32 mip_vq_offset(int level)
{
	if (level == 0) return 0;
	u32 o = 1;
	for (int k = 1; k < level; k++) o += 1u << (2 * (k - 1));
	return o;
}

} // namespace

const Texture *TexCache::get(u32 tcw, u32 tsp, const u8 *vram, const u32 *pvr)
{
	if (tcw & MADE)
	{
		auto it = made.find(tcw);
		if (it != made.end()) return &it->second;
	}
	u32 fmt = (tcw >> 27) & 7;
	bool pal = fmt == F_PAL4 || fmt == F_PAL8;
	bool vq = (tcw >> 30) & 1;
	bool mip = (tcw >> 31) & 1;
	bool scan = !pal && ((tcw >> 26) & 1);   // non-twiddled
	if (scan) mip = false;
	bool stride = scan && ((tcw >> 25) & 1);
	u32 w = 8u << ((tsp >> 3) & 7), h = 8u << (tsp & 7);
	if (mip) h = w;
	u32 addr = (tcw & 0x1FFFFF) << 3;
	u64 key = (u64)tcw << 32 | (tsp & 0x3F) | (pal ? (u64)(pvr[R_PAL_RAM_CTRL / 4] & 3) << 8 : 0)
		| (stride ? (u64)(pvr[R_TEXT_CONTROL / 4] & 31) << 12 : 0);
	if (last && key == last_key) return last;
	auto it = checked.find(key);
	if (it != checked.end())
		return last_key = key, last = it->second;

	u32 stride_w = stride ? (pvr[R_TEXT_CONTROL / 4] & 31) * 32 : w;
	if (stride_w == 0) stride_w = w;
	int levels = 1;
	if (mip) { u32 s = w; while (s > 1) { s >>= 1; levels++; } }
	// Bytes the texture covers in video RAM
	u32 bytes;
	u32 bpp = fmt == F_PAL4 ? 4 : fmt == F_PAL8 ? 8 : 16;
	if (vq)
		bytes = 2048 + (mip ? mip_vq_offset(levels - 1) + (w / 2) * (h / 2) : (w / 2) * (h / 2));
	else if (mip)
		bytes = (mip_texel_offset(levels - 1) + w * h) * bpp / 8;
	else
		bytes = (scan ? stride_w * h : w * h) * bpp / 8;
	// Renders to a texture laid over video RAM: only for a texture read as one is (rows, not twiddled; 16 bits a
	// texel, no palette or codebook). The game's own textures are twiddled: one read where a render to a texture was
	// is the game's data, never the picture (a harbour reflection laid over the next stage's: Sarah ink blue)
	if (!overlays.empty() && scan && !pal && !vq)
	{
		u32 a0 = addr & VRAM_MASK;
		bool hit = false;
		for (const Overlay &o : overlays)
			if (o.addr < a0 + bytes && a0 < o.addr + o.data->size()) { hit = true; break; }
		if (hit && a0 + bytes <= VRAM_MASK + 1)
		{
			if (scratch.size() != VRAM_MASK + 1) scratch.resize(VRAM_MASK + 1);
			memcpy(scratch.data() + a0, vram + a0, bytes);
			for (const Overlay &o : overlays)
			{
				u32 lo = std::max(o.addr, a0), hi = std::min<u32>(o.addr + (u32)o.data->size(), a0 + bytes);
				if (lo < hi)
					memcpy(scratch.data() + lo, o.data->data() + (lo - o.addr), hi - lo);
			}
			vram = scratch.data();
		}
	}
	// (the bytes' hash: kept if this copy of video RAM says none of its pages changed since it was taken: set_pages)
	const bool tracked = pg_gen && vram == pg_base && (addr & VRAM_MASK) + (u64)bytes <= VRAM_MASK + 1 && bytes > 0;
	u64 content = 0;
	bool same = false;
	if (tracked)
		if (auto was = map.find(key); was != map.end() && !was->second.texels.empty() && was->second.seen_source == pg_source && was->second.seen_epoch <= pg_epoch)
		{
			same = true;
			const u32 e = was->second.seen_epoch, p1 = ((addr & VRAM_MASK) + bytes - 1) >> 12;
			for (u32 p = (addr & VRAM_MASK) >> 12; p <= p1 && same; p++) same = pg_gen[p] <= e;
			if (same) content = was->second.raw;
		}
	if (!same) content = hash_bytes(vram, addr, bytes, 0xCBF29CE484222325ull), hashed++;   // (the bytes alone: recolour.h)
	else kept++;
	static const bool hash_check = getenv("VF4_TEX_HASH_CHECK") != nullptr;   // (tests: a kept hash is the bytes' hash)
	if (same && hash_check && content != hash_bytes(vram, addr, bytes, 0xCBF29CE484222325ull))
	{
		fprintf(stderr, "pvr_tex: a kept hash isn't its bytes' (texture %08X)\n", tcw);
		abort();
	}
	const u64 raw = content;
	if (pal)
	{
		for (u32 i = 0; i < 1024; i++)
			content = (content ^ pvr[R_PALETTE / 4 + i]) * 0x9E3779B97F4A7C15ull;
	}
	u64 hsh = (content ^ key * 0x9E3779B97F4A7C15ull ^ recolour_gen * 0xC2B2AE3D27D4EB4Full) * 0x100000001B3ull;
	Texture &t = map[key];
	t.stamp = frame;
	t.raw = raw;
	t.seen_source = tracked ? pg_source : 0;   // (from the overlays' scratch, or an untracked copy: hashed next time)
	t.seen_epoch = tracked ? pg_epoch : 0;
	checked[key] = &t;
	last_key = key, last = &t;
	if (t.hash == hsh && !t.texels.empty())
	{
		if (tap) tap_one(key, tcw, tsp, t);
		return &t;
	}
	t.hash = hsh;
	t.content = content;
	t.w = w;
	t.h = h;
	t.levels = levels;
	u32 total = 0;
	for (int l = 0; l < levels; l++)
	{
		t.lw[l] = std::max(1u, w >> l);
		t.lh[l] = std::max(1u, h >> l);
		t.offs[l] = total;
		total += t.lw[l] * t.lh[l];
	}
	t.texels.resize(total);
	decoded++;
	// (one count for every cache, the game's, Customize's and the swatches', each decoding on its own thread: atomic. Till
	// 1.0 it wasn't, two decodes could be given the same, and the graphics card's copy is found by it alone: a texture
	// drawn with another's picture. tools/texversiontest.cpp)
	static std::atomic<u64> versions{0};
	t.version = versions.fetch_add(1, std::memory_order_relaxed) + 1;

	// Each texel's value by table, not worked out one by one (a new scene's textures are decoded while its first
	// frame is drawn): the 16-bit formats' colours for every value, the palette's and the VQ codebook's entries
	// converted once a texture, and a twiddled index split into its x and y parts (their bits never share a place)
	const u32 *lut = fmt == F_PAL4 || fmt == F_PAL8 || fmt == F_YUV ? nullptr : conv16_table(fmt);
	u32 pal_rgba[1024];
	if (pal)
	{
		const u32 first = fmt == F_PAL4 ? ((tcw >> 21) & 63) << 4 : (((tcw >> 21) & 63) >> 4) << 8, n = fmt == F_PAL4 ? 16 : 256;
		for (u32 i = 0; i < n; i++) pal_rgba[i] = conv_pal(pvr, first + i);
	}
	u32 book[256 * 4];
	if (vq)
		for (u32 i = 0; i < 256 * 4; i++) book[i] = lut ? lut[rd16(vram, addr + i * 2)] : conv16(fmt, rd16(vram, addr + i * 2));
	std::vector<u32> &tx = twx, &ty = twy;
	for (int l = 0; l < levels; l++)
	{
		u32 lw = t.lw[l], lh = t.lh[l];
		u32 *out = &t.texels[t.offs[l]];
		int size_log = levels - 1 - l;   // the level's VRAM position (mip levels are stored smallest first)
		if (!scan || vq)   // (VQ is twiddled whatever the scan bit says)
		{
			tx.resize(lw + 1);   // (one past: YUV's pair partner, x | 1, of a level one texel wide)
			ty.resize(lh);
			for (u32 x = 0; x <= lw; x++) tx[x] = twiddle(x, 0, lw, lh);
			for (u32 y = 0; y < lh; y++) ty[y] = twiddle(0, y, lw, lh);
		}
		if (vq)
		{
			u32 idx_base = addr + 2048 + (mip ? mip_vq_offset(size_log) : 0);
			for (u32 y = 0; y < lh; y++)
				for (u32 x = 0; x < lw; x++)
				{
					u32 tw = (lw == 1 && lh == 1) ? 3 : tx[x] | ty[y];
					u32 code = vram[(idx_base + tw / 4) & VRAM_MASK];
					out[y * lw + x] = book[code * 4 + (tw & 3)];
				}
			continue;
		}
		u32 base = addr + (mip ? mip_texel_offset(size_log) * bpp / 8 : 0);
		if (fmt == F_YUV)
		{
			for (u32 y = 0; y < lh; y++)
				for (u32 x = 0; x < lw; x++)
				{
					// YUV422: pairs of texels share U and V
					u32 pi = scan ? (y * stride_w + (x & ~1u)) : tx[x & ~1u] | ty[y];
					u32 qi = scan ? pi + 1 : tx[x | 1] | ty[y];
					u16 p0 = rd16(vram, base + pi * 2), p1 = rd16(vram, base + qi * 2);
					int Y = (x & 1) ? (p1 >> 8) : (p0 >> 8);
					int U = (p0 & 255) - 128, V = (p1 & 255) - 128;
					auto cl = [](int v) { return (u32)std::min(255, std::max(0, v)); };
					out[y * lw + x] = rgba(cl(Y + (int)(1.375f * V)), cl(Y - (int)(0.34375f * U + 0.6875f * V)), cl(Y + (int)(1.71875f * U)), 255);
				}
			continue;
		}
		for (u32 y = 0; y < lh; y++)
		{
			u32 *row = out + y * lw;
			const u32 ry = scan ? y * stride_w : ty[y];
			if (fmt == F_PAL4)
				for (u32 x = 0; x < lw; x++)
				{
					u32 i = scan ? ry + x : tx[x] | ry;
					row[x] = pal_rgba[(vram[(base + i / 2) & VRAM_MASK] >> ((i & 1) * 4)) & 15];
				}
			else if (fmt == F_PAL8)
				for (u32 x = 0; x < lw; x++)
					row[x] = pal_rgba[vram[(base + (scan ? ry + x : tx[x] | ry)) & VRAM_MASK]];
			else
				for (u32 x = 0; x < lw; x++)
					row[x] = lut[rd16(vram, base + (scan ? ry + x : tx[x] | ry) * 2)];
		}
	}
	if (tap) tap_one(key, tcw, tsp, t);
	if (recolours && !recolours->empty()) recolour(t);
	// Drop textures not used for a while
	// (and, every ten seconds, those not asked for in a minute, however few: as the rasterizers' own, 13 Dec)
	// (past 1024, those not asked for in two seconds: a texture that changes every field is a new one each time)
	if (const u32 old = map.size() > 1024 ? 120 : 3600; map.size() > 1024 || frame - swept > 600)
	{
		swept = frame;
		for (auto i = map.begin(); i != map.end();)
		{
			if (frame - i->second.stamp > old)
				i = map.erase(i);
			else
				++i;
		}
	}
	return &t;
}

void TexCache::tap_one(u64 key, u32 tcw, u32 tsp, const Texture &t)
{
	std::lock_guard<std::mutex> g(tap_m);
	TappedTex &e = tapped[key];
	if (e.content == t.content && e.texels) return;
	e.tcw = tcw, e.tsp = tsp, e.w = t.w, e.h = t.h, e.content = t.content;
	e.texels = std::make_shared<const std::vector<u32>>(t.texels.begin(), t.texels.begin() + t.lw[0] * t.lh[0]);
}

// A mask's pixels turned from their average to the colour wanted, as the game's own shift turns a texture (0x0EAA00,
// vf4_patch.cpp's solve_shift): the luma moved by the difference, the chroma (R - Y, B - Y) the colour's, each pixel's
// own tint off the average turned with it, as large as it was or smaller (to a greyer colour), never stretched: a
// dark texture's faint tints stretched up to 6 times came out mottled (Sarah's navy boots red and green in patches).
// A greyish part (too little chroma to turn: Goh's eyes) takes the colour's chroma alone, its light and shade kept. Each mip level
// takes the full-size mask's pixel at its middle.
void TexCache::recolour(Texture &t)
{
	for (const TexRecolour &r : *recolours)
	{
		const TexMask &m = *r.mask;
		if (m.content != t.content || m.w != t.w || m.h != t.h || m.bits.size() != size_t(t.w) * t.h) continue;
		auto split = [](u32 c, float &y, float &cr, float &cb) {
			const float R = float(c & 255) / 255, G = float(c >> 8 & 255) / 255, B = float(c >> 16 & 255) / 255;
			y = 0.299f * R + 0.587f * G + 0.114f * B;
			cr = R - y, cb = B - y;
		};
		double sr = 0, sg = 0, sb = 0;
		u64 n = 0;
		for (size_t i = 0; i < m.bits.size(); i++)
			if (m.bits[i] == 1)   // (the whole ones: a weighted pixel is part skin)
			{
				const u32 c = t.texels[i];
				sr += c & 255, sg += c >> 8 & 255, sb += c >> 16 & 255, n++;
			}
		if (!n) continue;
		float y0, r0, b0, y1, r1, b1;
		split(rgba(u32(sr / n), u32(sg / n), u32(sb / n), 255), y0, r0, b0);
		const u32 w = r.want;
		split(rgba(w >> 16 & 255, w >> 8 & 255, w & 255, 255), y1, r1, b1);
		const float m0 = std::hypot(r0, b0), m1 = std::hypot(r1, b1);
		const bool grey = m0 < 0.04f;
		const float kd = grey ? 0 : std::min(m1 / m0, 1.0f), a = grey ? 0 : std::atan2(r1, b1) - std::atan2(r0, b0);
		const float ca = std::cos(a), sa = std::sin(a);
		auto clamp8 = [](float v) { return u32(std::lround(std::clamp(v, 0.0f, 1.0f) * 255)); };
		for (int l = 0; l < t.levels; l++)
		{
			const u32 lw = t.lw[l], lh = t.lh[l];
			u32 *px = &t.texels[t.offs[l]];
			for (u32 y = 0; y < lh; y++)
				for (u32 x = 0; x < lw; x++)
				{
					const u32 fx = std::min(t.w - 1, (x << l) + ((1u << l) >> 1)), fy = std::min(t.h - 1, (y << l) + ((1u << l) >> 1));
					if (!m.bits[size_t(fy) * t.w + fx]) continue;
					u32 &c = px[y * lw + x];
					float Y, cr, cb;
					split(c, Y, cr, cb);
					Y += y1 - y0;
					float ncr, ncb;
					const float dr = cr - r0, db = cb - b0;   // (its own tint, off the average: turned, never stretched)
					ncr = r1 + kd * (dr * ca + db * sa), ncb = b1 + kd * (db * ca - dr * sa);
					const float R = Y + ncr, B = Y + ncb, G = (Y - 0.299f * R - 0.114f * B) / 0.587f;
					if (const u8 mb = m.bits[size_t(fy) * t.w + fx]; mb == 1) c = rgba(clamp8(R), clamp8(G), clamp8(B), c >> 24);
					else   // (a weight: that much of the colour, the rest its own)
					{
						const float k = float(mb) / 255, R0 = float(c & 255) / 255, G0 = float(c >> 8 & 255) / 255, B0 = float(c >> 16 & 255) / 255;
						c = rgba(clamp8(R0 + (R - R0) * k), clamp8(G0 + (G - G0) * k), clamp8(B0 + (B - B0) * k), c >> 24);
					}
				}
		}
	}
}

} // namespace naomi2::rend
