// The card panels in the arcade's own graphics (card_art.h)
#include "card_art.h"

#include <algorithm>
#include <cstring>

namespace card_art {

namespace {

// A file in the game image: its name at a 0x100 boundary + 0x80, its data from the next 0x100, its size at the
// header's +0x0C (the GD-ROM image's own packing, as the game's loader finds them)
bool find_file(const std::vector<uint8_t> &rom, const char *name, size_t &at, size_t &size)
{
	const size_t n = strlen(name) + 1;
	for (size_t p = 0x80; p + n + 0x80 <= rom.size(); p += 0x100)
		if (rom[p] == uint8_t(name[0]) && memcmp(&rom[p], name, n) == 0)
		{
			uint32_t sz;
			memcpy(&sz, &rom[p - 0x80 + 0x0C], 4);
			at = p + 0x80;
			size = sz;
			return at + size <= rom.size();
		}
	return false;
}

// A texel's place in a twiddled square of side m: x's bits and y's interleaved, x's in the odd places; a longer side
// in squares one after another
uint32_t twiddle(uint32_t x, uint32_t y, uint32_t m)
{
	uint32_t r = 0;
	for (uint32_t i = 0; (1u << i) < m; i++) r |= ((x >> i) & 1) << (2 * i + 1) | ((y >> i) & 1) << (2 * i);
	return r;
}

uint32_t argb4444(uint16_t v)   // (as SDL's RGBA32 bytes: R, G, B, A)
{
	const uint32_t a = (v >> 12) & 15, r = (v >> 8) & 15, g = (v >> 4) & 15, b = v & 15;
	return r * 17 | g * 17 << 8 | b * 17 << 16 | a * 17 << 24;
}

// A 4444 texture, twiddled or VQ (a 256-entry codebook of 2 x 2 texels, then a byte a 2 x 2, twiddled), to RGBA, the
// way up the sprites are laid out (rows from the texture's last: the game draws it with its v running up)
std::vector<uint32_t> decode(const uint8_t *d, uint32_t w, uint32_t h, bool vq)
{
	std::vector<uint32_t> px(size_t(w) * h);
	const uint32_t m = std::min(w, h);
	for (uint32_t y = 0; y < h; y++)
		for (uint32_t x = 0; x < w; x++)
		{
			uint16_t v;
			if (vq)
			{
				const uint32_t xx = x / 2, yy = y / 2, mm = m / 2;
				const uint32_t blk = w >= h ? (xx / mm) * mm * mm : (yy / mm) * mm * mm;
				const uint32_t code = d[2048 + blk + twiddle(xx % mm, yy % mm, mm)];
				memcpy(&v, d + (size_t(code) * 4 + (x & 1) * 2 + (y & 1)) * 2, 2);
			}
			else
			{
				const uint32_t blk = w >= h ? (x / m) * m * m : (y / m) * m * m;
				memcpy(&v, d + size_t(blk + twiddle(x % m, y % m, m)) * 2, 2);
			}
			px[size_t(h - 1 - y) * w + x] = argb4444(v);
		}
	return px;
}

// The glyph in a cell: the box of its texels (alpha over a quarter), in the cell's place
Glyph glyph_in(const std::vector<uint32_t> &px, int tex, uint32_t w, float cx, float cy, float cw, float ch)
{
	int x0 = 1 << 20, y0 = 1 << 20, x1 = -1, y1 = -1;
	// (the sheet's last row or column of cells can reach past its edge: only its own texels looked at)
	const int h = w ? int(px.size() / w) : 0, ye = std::min(int(cy + ch), h), xe = std::min(int(cx + cw), int(w));
	for (int y = std::max(0, int(cy)); y < ye; y++)
		for (int x = std::max(0, int(cx)); x < xe; x++)
			if ((px[size_t(y) * w + size_t(x)] >> 24) > 0x40)
				x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
	Glyph g;
	g.ref = ch;
	if (x1 < 0) { g.tex = tex; g.src = {cx, cy, cw * 0.4f, 0}; return g; }   // (a space)
	g.tex = tex;
	g.src = {float(x0), float(y0), float(x1 - x0 + 1), float(y1 - y0 + 1)};
	g.dy = float(y0) - cy;
	return g;
}

// Glyphs cut out one by one into an atlas of their own, each with only its own texels: the game's sheets pack them
// closer than their cells (strokes reach into the next cell), so a box on the sheet would show a neighbour's too
struct Cutter
{
	static constexpr int W = 512, H = 512;
	std::vector<uint32_t> out = std::vector<uint32_t>(size_t(W) * H);
	int x = 1, y = 1, row_h = 0;
	// pixels: each (x, y) of the source to copy; the glyph's box on the source given; ref and dy as Glyph's
	Glyph add(const std::vector<uint32_t> &src, int sw, int x0, int y0, int x1, int y1, const std::vector<uint8_t> *mask, float dy, float ref)
	{
		const int w = x1 - x0 + 1, h = y1 - y0 + 1;
		if (x + w + 1 > W) x = 1, y += row_h + 2, row_h = 0;
		Glyph g;
		g.ref = ref;
		if (w <= 0 || h <= 0 || y + h + 1 > H) { g.src = {0, 0, ref * 0.4f, 0}; return g; }
		for (int j = 0; j < h; j++)
			for (int i = 0; i < w; i++)
			{
				const size_t at = size_t(y0 + j) * size_t(sw) + size_t(x0 + i);
				if (!mask || (*mask)[at]) out[size_t(y + j) * W + size_t(x + i)] = src[at];
			}
		g.tex = 6;
		g.src = {float(x), float(y), float(w), float(h)};
		g.dy = dy;
		x += w + 2;
		row_h = std::max(row_h, h);
		return g;
	}
};

// A brush-written sheet's glyphs (cells cw x ch from the sheet's corner): its strokes (texels over a quarter alpha,
// joined 8 ways) gathered into glyphs, each glyph's own cut out
void cut_sheet(Cutter &cut, const std::vector<uint32_t> &px, int w, int h, float cw, float ch, int cells, Glyph *glyphs)
{
	std::vector<int> label(size_t(w) * h, -1);
	std::vector<uint8_t> mine(size_t(w) * h);
	struct Box { int x0 = 1 << 20, y0 = 1 << 20, x1 = -1, y1 = -1; };
	std::vector<Box> box(static_cast<size_t>(cells));
	std::vector<std::vector<size_t>> members(static_cast<size_t>(cells));
	// the strokes, each with its middle
	struct Piece { std::vector<size_t> px; double mx = 0, my = 0; };
	std::vector<Piece> pieces;
	std::vector<size_t> stack;
	const int cols = int(256 / cw + 0.5f);
	for (int sy = 0; sy < h; sy++)
		for (int sx = 0; sx < w; sx++)
		{
			const size_t s0 = size_t(sy) * w + size_t(sx);
			if (label[s0] >= 0 || (px[s0] >> 24) <= 0x40) continue;
			Piece pc;
			stack.push_back(s0);
			label[s0] = 0;
			while (!stack.empty())
			{
				const size_t a = stack.back();
				stack.pop_back();
				pc.px.push_back(a);
				const int ax = int(a % size_t(w)), ay = int(a / size_t(w));
				pc.mx += ax, pc.my += ay;
				for (int dy = -1; dy <= 1; dy++)
					for (int dx = -1; dx <= 1; dx++)
					{
						const int nx = ax + dx, ny = ay + dy;
						if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
						const size_t b = size_t(ny) * w + size_t(nx);
						if (label[b] < 0 && (px[b] >> 24) > 0x40) label[b] = 0, stack.push_back(b);
					}
			}
			if (pc.px.size() < 4) continue;   // (a speck)
			pc.mx /= double(pc.px.size()), pc.my /= double(pc.px.size());
			pieces.push_back(std::move(pc));
		}
	// each cell's largest stroke its anchor (by the cell its middle is in); every stroke then goes to the glyph whose
	// anchor's middle is nearest: a radical or a dot that reaches past its cell stays with its glyph
	auto cell_of = [&](const Piece &pc) { return std::min(int(pc.my / ch), h / int(ch) - 1) * cols + std::min(cols - 1, int(pc.mx / cw)); };
	std::vector<int> anchor(static_cast<size_t>(cells), -1);
	for (size_t i = 0; i < pieces.size(); i++)
	{
		const int c = cell_of(pieces[i]);
		if (c >= 0 && c < cells && (anchor[size_t(c)] < 0 || pieces[i].px.size() > pieces[size_t(anchor[size_t(c)])].px.size())) anchor[size_t(c)] = int(i);
	}
	for (const Piece &pc : pieces)
	{
		int c = -1;
		double best = 1e18;
		for (int j = 0; j < cells; j++)
			if (anchor[size_t(j)] >= 0)
			{
				const Piece &an = pieces[size_t(anchor[size_t(j)])];
				const double d = (pc.mx - an.mx) * (pc.mx - an.mx) + (pc.my - an.my) * (pc.my - an.my);
				if (d < best) best = d, c = j;
			}
		if (c < 0) continue;
		for (size_t a : pc.px)
		{
			members[size_t(c)].push_back(a);
			Box &bx = box[size_t(c)];
			const int ax = int(a % size_t(w)), ay = int(a / size_t(w));
			bx.x0 = std::min(bx.x0, ax), bx.y0 = std::min(bx.y0, ay), bx.x1 = std::max(bx.x1, ax), bx.y1 = std::max(bx.y1, ay);
		}
	}
	for (int c = 0; c < cells; c++)
	{
		// (its soft edge too: the texels around its strokes, under a quarter alpha, that no other glyph's)
		std::fill(mine.begin(), mine.end(), 0);
		Box &b = box[size_t(c)];
		for (size_t a : members[size_t(c)])
		{
			const int ax = int(a % size_t(w)), ay = int(a / size_t(w));
			for (int dy = -1; dy <= 1; dy++)
				for (int dx = -1; dx <= 1; dx++)
				{
					const int nx = ax + dx, ny = ay + dy;
					if (nx >= 0 && ny >= 0 && nx < w && ny < h && (label[size_t(ny) * w + size_t(nx)] < 0 || size_t(ny) * w + size_t(nx) == a)) mine[size_t(ny) * w + size_t(nx)] = 1;
				}
		}
		for (size_t a : members[size_t(c)]) mine[a] = 1;
		if (b.x1 >= 0) b.x0 = std::max(0, b.x0 - 1), b.y0 = std::max(0, b.y0 - 1), b.x1 = std::min(w - 1, b.x1 + 1), b.y1 = std::min(h - 1, b.y1 + 1);
		glyphs[c] = cut.add(px, w, b.x0, b.y0, b.x1, b.y1, &mine, b.x1 >= 0 ? float(b.y0) - float(c / cols) * ch : 0, 51.2f);   // (one scale for every sheet: the same brush)
		glyphs[c].dx = b.x1 >= 0 ? float(b.x0) - float(c % cols) * cw : 0;
	}
}

// The brush-written sheets' cells (spr_game.bin's textures 99, 100: 256 x 256, 5 x 5 cells of 48 in its top 240; 101:
// 256 x 128, 5 x 2 of 48):
// sheet 0 一二三四五 六七八九十 級段覇人神 拳名王羅初 大帝鉄闘, sheet 1's 小 (its 16th), sheet 2 武智聖将勇 者猛強赤嵐
struct K { int sheet, cell; };
constexpr K NUM[11] = {{0, 0}, {0, 0}, {0, 1}, {0, 2}, {0, 3}, {0, 4}, {0, 5}, {0, 6}, {0, 7}, {0, 8}, {0, 9}};   // (1-10)
constexpr K KYU = {0, 10}, DAN = {0, 11}, HA = {0, 12}, KEN = {0, 15}, MEI = {0, 16}, OU = {0, 17}, SHO = {0, 19}, TEI = {0, 21}, TOU = {0, 23};
constexpr K KO = {1, 15}, BU = {2, 0}, CHI = {2, 1}, SEI = {2, 2}, SHOU = {2, 3}, SHA = {2, 5}, MOU = {2, 6}, KYOU = {2, 7};

// The rank in kanji (unlocks.h's ladder): 十級 ... 一級, 初段, 二段 ... 十段, then Evolution's titles 強者 ... 覇王
std::vector<K> rank_kanji(int r)
{
	if (r < 0) return {};
	if (r < 10) return {NUM[10 - r], KYU};
	if (r == 10) return {SHO, DAN};
	if (r < 20) return {NUM[r - 9], DAN};
	static const std::vector<K> T[11] = {{KYOU, SHA}, {MOU, SHA}, {OU, SHA}, {MEI, SHOU}, {CHI, SHOU}, {TOU, SHOU}, {KEN, SEI}, {BU, SEI}, {TEI, SEI},
	                                     {KO, HA, OU}, {HA, OU}};
	return T[std::min(r - 20, 10)];
}
} // namespace

Art::~Art() { lost(); }

void Art::lost()
{
	for (SDL_Texture *&t : m_tex)
		if (t) { SDL_DestroyTexture(t); t = nullptr; }
	m_ok = m_labels = m_promo = false;
	m_ren = nullptr;
}

bool Art::load(SDL_Renderer *ren, const std::vector<uint8_t> &rom)
{
	lost();
	m_ren = ren;
	size_t name_at, name_size, game_at, game_size, card_at = 0, card_size = 0;
	if (!find_file(rom, "spr_name.bin", name_at, name_size) || !find_file(rom, "spr_game.bin", game_at, game_size)) return false;
	// (each texture where the program's sprite table has it: the same on Evolution and Final Tuned)
	struct T { size_t at; uint32_t w, h; bool vq; size_t bytes; };
	// (the three brush-written sheets, one after another in spr_game.bin: at 0x188800 on the discs' (Evolution's and
	// Final Tuned's), 0x184800 on the Evolution cart's, whose file is shorter before them. The place taken is the one
	// whose first sheet cuts into the most whole characters: read at the discs' place, the cart's ranks came out as
	// specks, on the card panels and the rank-up banner)
	size_t kan = 0;
	{
		int best = -1;
		for (const size_t at : {size_t(0x188800), size_t(0x184800)})
		{
			if (game_size < at + 0x9000 + 256 * 128 * 2) continue;
			Cutter c2;
			Glyph g2[25];
			cut_sheet(c2, decode(&rom[game_at + at], 256, 256, true), 256, 256, 48.0f, 48.0f, 25, g2);
			int whole = 0;
			for (const Glyph &q : g2) whole += q.src.w >= 28 && q.src.h >= 20;
			if (whole > best) best = whole, kan = at;
		}
		if (best < 0) return false;
	}
	std::vector<T> ts = {{name_at, 512, 128, false, 512 * 128 * 2},
	                     {0, 0, 0, false, 0},
	                     {game_at + kan, 256, 256, true, 2048 + 256 * 256 / 4},
	                     {game_at + kan + 0x4800, 256, 256, true, 2048 + 256 * 256 / 4},
	                     {game_at + kan + 0x9000, 256, 128, false, 256 * 128 * 2}};
	if (name_size < ts[0].bytes) return false;
	if (getenv("VF4PLAY_TEST_LOG")) fprintf(stderr, "(test) card art: the rank sheets at %zX\n", kan);
	size_t gem_at = 0, gem_size = 0;   // (spr_nick_comm.bin's third texture, 64 x 64 4444: the gold gem of a title's level)
	if (find_file(rom, "spr_nick_comm.bin", gem_at, gem_size) && gem_size >= 0x4000 + 64 * 64 * 2) ts.push_back({gem_at + 0x4000, 64, 64, false, 64 * 64 * 2});
	else ts.push_back({0, 0, 0, false, 0});
	if (find_file(rom, "spr_card.bin", card_at, card_size) && card_size >= 128 * 128 * 2) ts[1] = {card_at, 128, 128, false, 128 * 128 * 2};
	std::vector<uint32_t> px[6];
	for (int i = 0; i < 6; i++)
	{
		if (!ts[size_t(i)].w) continue;
		px[i] = decode(&rom[ts[size_t(i)].at], ts[size_t(i)].w, ts[size_t(i)].h, ts[size_t(i)].vq);
		m_tex[i] = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, int(ts[size_t(i)].w), int(ts[size_t(i)].h));
		if (!m_tex[i]) { lost(); return false; }
		SDL_UpdateTexture(m_tex[i], nullptr, px[i].data(), int(ts[size_t(i)].w * 4));
		SDL_SetTextureBlendMode(m_tex[i], SDL_BLENDMODE_BLEND);
		SDL_SetTextureScaleMode(m_tex[i], SDL_SCALEMODE_LINEAR);
	}
	// the letters: ASCII from the space, 16 a row of 32 x 32 cells
	for (int c = 0; c < 96; c++) m_ascii[c] = glyph_in(px[0], 0, 512, float(c % 16 * 32), float(c / 16 * 32), 32, 32);
	// the brush-written kanji, each cut out with only its own strokes. Every sheet's cells are 48 x 48, five across:
	// the two 256 x 256 sheets hold five rows in their top 240. (Till 19 Dec those two were cut as 5 x 5 of 51.2: a
	// glyph's place in its cell came out 3.2 too high for each row down, 12.8 in the fifth, and the rank-up banner,
	// the one thing that sets them by it, had 帝聖's 帝, a fifth-row glyph, a third of a character above 聖, sheet
	// 2's: a tester's picture)
	Cutter cut;
	cut_sheet(cut, px[2], 256, 256, 48.0f, 48.0f, 25, m_kanji[0]);
	cut_sheet(cut, px[3], 256, 256, 48.0f, 48.0f, 25, m_kanji[1]);
	cut_sheet(cut, px[4], 256, 128, 48.0f, 48.0f, 10, m_kanji[2]);
	// VF4PLAY_CARD_ART_DUMP=FOLDER (tests): the three sheets as the game has them and the atlas of cut glyphs, as PPMs
	// (alpha over grey), and each glyph's box: "kanji SHEET CELL: W x H, DY below its cell's top"
	if (const char *dump = getenv("VF4PLAY_CARD_ART_DUMP"))
	{
		auto ppm = [&](const std::string &name, const uint32_t *q, int w, int h) {
			if (FILE *f = fopen((std::string(dump) + "/" + name).c_str(), "wb"))
			{
				fprintf(f, "P6\n%d %d\n255\n", w, h);
				for (int i = 0; i < w * h; i++)
				{
					const uint32_t v = q[i], al = v >> 24;
					for (int c = 0; c < 3; c++) fputc(int(((v >> (8 * c)) & 0xFF) * al / 255 + 96 * (255 - al) / 255), f);
				}
				fclose(f);
			}
		};
		ppm("sheet0.ppm", px[2].data(), 256, 256), ppm("sheet1.ppm", px[3].data(), 256, 256), ppm("sheet2.ppm", px[4].data(), 256, 128);
		ppm("atlas.ppm", cut.out.data(), Cutter::W, Cutter::H);
		{   // (the rank-up banner's two textures, as load reads them below)
			size_t ma = 0, ms = 0;
			if (find_file(rom, "spr_game_mes.bin", ma, ms) && ms >= 0x4C000 + 128 * 128 * 2)
			{
				const std::vector<uint32_t> rm = decode(&rom[ma + 0x40000], 128, 64, false), ns = decode(&rom[ma + 0x4C000], 128, 128, false);
				ppm("banner0.ppm", rm.data(), 128, 64), ppm("banner1.ppm", ns.data(), 128, 128);
			}
		}
		for (int sh = 0; sh < 3; sh++)
			for (int c = 0; c < (sh == 2 ? 10 : 25); c++)
				fprintf(stderr, "kanji %d %d: %.0f x %.0f, %.1f below its cell's top, %.1f right of its left\n", sh, c, m_kanji[sh][c].src.w, m_kanji[sh][c].src.h,
				        m_kanji[sh][c].dy, m_kanji[sh][c].dx);
	}
	// Final Tuned's PERSONAL DATA labels and digits (spr_card.bin), each its own box on the atlas (measured from its
	// texels: x0, y0, x1, y1), set on one line: bottoms together
	if (m_tex[1])
	{
		// (each box tightened to its own ink, texels over half alpha and lit, so all sit on one line by their ink's
		// bottom: the boxes as measured have uneven empty rows)
		auto at = [&](int x0, int y0, int x1, int y1) {
			int ix0 = x1, iy0 = y1, ix1 = x0, iy1 = y0;
			for (int y = y0; y <= y1; y++)
				for (int x = x0; x <= x1; x++)
				{
					const uint32_t v = px[1][size_t(y) * 128 + size_t(x)];
					if ((v >> 24) > 0x80 && std::max({v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF}) > 0xA0)
						ix0 = std::min(ix0, x), iy0 = std::min(iy0, y), ix1 = std::max(ix1, x), iy1 = std::max(iy1, y);
				}
			if (ix1 >= ix0) x0 = ix0, y0 = iy0, x1 = ix1, y1 = iy1;
			return cut.add(px[1], 128, x0, y0, x1, y1, nullptr, float(14 - (y1 - y0 + 1)), 15);
		};
		m_win = at(89, 48, 103, 62);
		m_loss = at(105, 48, 118, 62);
		m_rate = at(93, 16, 123, 30);
		m_pct = at(120, 1, 127, 14);
		m_games = at(41, 32, 87, 46);   // (試合数: matches played)
		static const int D[10][4] = {{121, 49, 127, 62}, {114, 66, 117, 78}, {121, 65, 127, 78}, {49, 89, 55, 102}, {57, 89, 63, 102},
		                             {65, 89, 71, 101}, {73, 81, 79, 94}, {81, 81, 87, 94}, {89, 81, 95, 94}, {97, 81, 103, 94}};
		for (int i = 0; i < 10; i++) m_digit[i] = at(D[i][0], D[i][1], D[i][2], D[i][3]);
		m_labels = true;
	}
	m_tex[6] = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, Cutter::W, Cutter::H);
	if (!m_tex[6]) { lost(); return false; }
	SDL_UpdateTexture(m_tex[6], nullptr, cut.out.data(), Cutter::W * 4);
	SDL_SetTextureBlendMode(m_tex[6], SDL_BLENDMODE_BLEND);
	SDL_SetTextureScaleMode(m_tex[6], SDL_SCALEMODE_LINEAR);
	m_ok = true;
	// the rank-up banner's pieces (spr_game_mes.bin, 4444 twiddled: at 0x40000 one of 128 x 64, the laurels, the
	// plate's fading end and edge, RANKING and G MATCH; at 0x4C000 one of 128 x 128, に昇格 in its top 48 rows), on one
	// sheet: the first over the second. Looked at first: RANKING's and MATCH's rules across rows 24 and 40, に昇格
	// in rows 0-47 and none in 48-55 (the first VF4's file has other things there: no banner)
	size_t mes_at = 0, mes_size = 0;
	if (find_file(rom, "spr_game_mes.bin", mes_at, mes_size) && mes_size >= 0x4C000 + 128 * 128 * 2)
	{
		const std::vector<uint32_t> rm = decode(&rom[mes_at + 0x40000], 128, 64, false), ns = decode(&rom[mes_at + 0x4C000], 128, 128, false);
		auto lit = [](const std::vector<uint32_t> &px, int y0, int y1) {
			int n = 0;
			for (int y = y0; y < y1; y++)
				for (int x = 0; x < 128; x++) n += (px[size_t(y) * 128 + size_t(x)] >> 24) > 0x80;
			return n;
		};
		if (lit(rm, 24, 25) >= 100 && lit(rm, 40, 41) >= 100 && lit(ns, 0, 48) >= 200 && lit(ns, 48, 56) == 0)
		{
			// (one sheet of this program's, 392 x 192. On its left the game's two as they are, the first over the second:
			// the plate's pieces and に昇格 are taken from there. On its right, each clear of everything else by two
			// texels, RANKING MATCH in one strip (at 132, 2) and a whole laurel (at 132, 22, 96 x 32: its curl, its
			// spray and the lower half of its big leaf set as the game sets its three sprites, at 0,0, 8,8 and 72,24).
			// Smoothed, a piece taken straight from the game's sheet takes in half a texel of the piece beside it: a
			// faint line under RANKING, hairlines under the laurels, and a seam across the big leaf where its two halves
			// meet, 19 Dec)
			const int AW = 392, AH = 192;
			std::vector<uint32_t> px(size_t(AW) * AH, 0x00FFFFFFu);
			auto blit = [&](const std::vector<uint32_t> &src, int sx, int sy, int w, int h, int dx, int dy) {
				for (int j = 0; j < h; j++)
					for (int i = 0; i < w; i++) px[size_t(dy + j) * AW + size_t(dx + i)] = src[size_t(sy + j) * 128 + size_t(sx + i)];
			};
			blit(rm, 0, 0, 128, 64, 0, 0);
			blit(ns, 0, 0, 128, 128, 0, 64);
			blit(rm, 0, 24, 128, 16, 132, 2);    // RANKING
			blit(rm, 0, 40, 128, 16, 260, 2);    // G MATCH
			blit(rm, 88, 0, 8, 16, 132, 22);     // the laurel's curl
			blit(rm, 0, 0, 88, 16, 140, 30);     // its spray
			blit(rm, 96, 0, 24, 8, 204, 46);     // the lower half of its big leaf
			m_tex[7] = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, AW, AH);
			if (m_tex[7])
			{
				SDL_UpdateTexture(m_tex[7], nullptr, px.data(), AW * 4);
				SDL_SetTextureBlendMode(m_tex[7], SDL_BLENDMODE_BLEND);
				SDL_SetTextureScaleMode(m_tex[7], SDL_SCALEMODE_LINEAR);
				m_promo = true;
			}
		}
	}
	return true;
}

void Art::promotion(SDL_Renderer *ren, int rank, const SDL_FRect &game, float a)
{
	if (!m_ok || !m_promo || ren != m_ren || rank < 0 || a <= 0) return;
	a = std::min(a, 1.0f);
	const float k = game.h / 480.0f;
	const SDL_FRect g{game.x + (game.w - game.h * 4 / 3) / 2, game.y, game.h * 4 / 3, game.h};
	auto at = [&](float x, float y, float w, float h) { return SDL_FRect{g.x + x * k, g.y + y * k, w * k, h * k}; };
	SDL_Texture *t = m_tex[7];
	auto piece = [&](float sx, float sy, float sw, float sh, const SDL_FRect &d, bool flip = false) {
		const SDL_FRect src{sx, sy, sw, sh};
		SDL_RenderTextureRotated(ren, t, &src, &d, 0, nullptr, flip ? SDL_FLIP_HORIZONTAL : SDL_FLIP_NONE);
	};
	// Piece for piece the game's own banner, as its ranking matches draw it (Final Tuned, a kyu rank's: its 20 sprites
	// read off what it drew, VF4_LIST2D, 19 Dec; the game shows none for the titles above 10th dan, so those are
	// only ever this one). Till then this was laid out by eye: the kanji at 15/16 of their size, each centred in its
	// cell by its width and set by a place in its cell measured on the wrong grid (load's note), the laurels one piece
	// of the three and 4 to the side, the plate 3 short at the bottom.
	const std::vector<K> ks = rank_kanji(rank);
	// (the game's is for two kanji, 196 to 440: 小覇王's three widen the plate by a cell, half each side, the rest
	// where it is. Not from the game: it has no banner for it)
	const float wide = (float(ks.size()) - 2) * 56 / 2, x0 = 196 - wide;
	SDL_SetTextureAlphaModFloat(t, a);
	// the plate: the game's black square stretched over the middle, its two ends fading out, a rule along the top
	// and the bottom fading to the ends. As the game samples them, a texel or none: stretched this far, the next
	// piece's texels would show along their edges
	// (and a hair inside each piece's own texels: a piece's edge on half a window pixel, as at 2.25 a game pixel, took
	// its first row from the texel above, the laurel's leaf as dashes along the bottom rule)
	auto exact = [&](float sx, float sy, float sw, float sh, const SDL_FRect &d, bool flip = false) {
		piece(sx + 0.02f, sy + 0.02f, sw - 0.04f, sh - 0.04f, d, flip);
	};
	SDL_SetTextureScaleMode(t, SDL_SCALEMODE_NEAREST);
	exact(96, 8, 8, 8, at(200 - wide, 188, 240 + 2 * wide, 96));
	exact(0, 16, 64, 8, at(136 - wide, 188, 64, 96));
	exact(0, 16, 64, 8, at(440 + wide, 188, 64, 96), true);
	for (float y : {180.0f, 278.0f})
	{
		exact(64, 16, 64, 8, at(144 - wide, y, 176 + wide, 8));
		exact(64, 16, 64, 8, at(320, y, 176 + wide, 8), true);
	}
	SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
	// the rank's kanji: each sheet's cell of 48 as it is, a texel a game pixel, 56 apart from x0, its top at 192
	// (only the glyph's own strokes: its box at its place in the cell)
	SDL_SetTextureAlphaModFloat(m_tex[6], a);
	for (size_t i = 0; i < ks.size(); i++)
	{
		const Glyph &q = m_kanji[ks[i].sheet][ks[i].cell];
		if (q.src.h <= 0 || q.tex < 0 || !m_tex[q.tex]) continue;
		const SDL_FRect d = at(x0 + float(i) * 56 + q.dx, 192 + q.dy, q.src.w, q.src.h);
		SDL_RenderTexture(ren, m_tex[q.tex], &q.src, &d);
	}
	SDL_SetTextureAlphaModFloat(m_tex[6], 1);
	// に昇格 after them
	piece(0, 64, 128, 48, at(x0 + float(ks.size()) * 56 + 4, 192, 128, 48));
	// RANKING MATCH on its rule (the game's two sprites, the G across them: one strip of this sheet), and the laurels
	// under it, the right one mirrored (the game's three sprites each: the curl at the outer end from 184, 248, the
	// spray from 192, 256, the lower half of its big leaf from 256, 272; one piece of this sheet)
	piece(132, 2, 256, 16, at(192, 240, 256, 16));
	piece(132, 22, 96, 32, at(184, 248, 96, 32));
	piece(132, 22, 96, 32, at(360, 248, 96, 32), true);
	SDL_SetTextureAlphaModFloat(t, 1);
}

// Glyphs in a row at h game pixels a cell (k window pixels each), from x (or to x, right), gap game pixels apart;
// the row's width
float Art::glyphs(SDL_Renderer *ren, const std::vector<const Glyph *> &gs, float x, float y, float h, float k, const SDL_FRect &g, bool right,
                  float gap, bool measure, bool centre)
{
	float w = 0;
	for (const Glyph *q : gs) w += q->src.w * h / q->ref + gap;
	if (!gs.empty()) w -= gap;
	if (measure) return w;
	float at = right ? x - w : x;
	for (const Glyph *q : gs)
	{
		const float s = h / q->ref, gw = q->src.w * s;
		if (q->src.h > 0 && q->tex >= 0 && m_tex[q->tex])
		{
			const SDL_FRect dst{g.x + at * k, g.y + (centre ? y - q->src.h * s / 2 : y + q->dy * s) * k, gw * k, q->src.h * s * k};   // (centre: each on y's line)
			SDL_RenderTexture(ren, m_tex[q->tex], &q->src, &dst);
		}
		at += gw + gap;
	}
	return w;
}

float Art::text(SDL_Renderer *ren, const std::string &s, float x, float y, float h, float k, const SDL_FRect &g, bool right, bool measure)
{
	std::vector<const Glyph *> gs;
	for (unsigned char c : s)
	{
		if ((c & 0xC0) == 0x80) continue;   // (a UTF-8 letter past ASCII (a name's kana): one blank, not one a byte)
		if (c >= 'a' && c <= 'z') c = uint8_t(c - 32);
		gs.push_back(&m_ascii[c >= 32 && c < 128 ? c - 32 : 0]);
	}
	return glyphs(ren, gs, x, y, h, k, g, right, h * -0.04f, measure);   // (italic: a little over each other)
}

float Art::record_text(SDL_Renderer *ren, const std::string &s, float x, float y, float h, float k, const SDL_FRect &g, bool right)
{
	if (!m_labels) return 0;
	static const Glyph space{-1, {0, 0, 4, 0}, 0, 15};
	std::vector<const Glyph *> gs;
	for (char ch : s)
		gs.push_back(ch >= '0' && ch <= '9' ? &m_digit[ch - '0'] : ch == 'W' ? &m_win : ch == 'L' ? &m_loss : ch == 'R' ? &m_rate : ch == 'M' ? &m_games : ch == '%' ? &m_pct : &space);
	return glyphs(ren, gs, x, y, h, k, g, right, 0.5f);
}

void Art::draw(SDL_Renderer *ren, int screen, bool round_start, const Panel (&p)[2], const SDL_FRect &game, bool framed, bool kanji)
{
	if (!m_ok || ren != m_ren || screen < 1 || screen > 2) return;
	const float k = game.h / 480.0f;
	const SDL_FRect g{game.x + (game.w - game.h * 4 / 3) / 2, game.y, game.h * 4 / 3, game.h};
	auto shadowed = [&](auto &&f) {   // (the brush-written white with a dark edge under it, as the game's own)
		SDL_SetTextureColorMod(m_tex[6], 0, 0, 0);
		f(1.2f);
		SDL_SetTextureColorMod(m_tex[6], 255, 255, 255);
		f(0.0f);
	};
	auto rank_glyphs = [&](int r) {
		std::vector<const Glyph *> gs;
		for (const K &q : rank_kanji(r)) gs.push_back(&m_kanji[q.sheet][q.cell]);
		return gs;
	};
	// the record: 85勝 30敗 勝率74% in the game's digits and labels (Final Tuned, the rank in kanji), else 85W 30L 74%
	// in its letters
	auto record = [&](const Panel &c, float x, float y, float h, bool right) {
		if (c.edited) return text(ren, "EDITED", x, y, h, k, g, right);
		const int games = c.wins + c.losses, rate = games ? (c.wins * 100 + games / 2) / games : 0;
		if (!m_labels || !kanji)   // (in the letters: 85W 30L 74%)
			return text(ren, std::to_string(c.wins) + "W " + std::to_string(c.losses) + "L " + std::to_string(rate) + "%", x, y, h, k, g, right);
		return record_text(ren, std::to_string(c.wins) + "W " + std::to_string(c.losses) + "L R" + std::to_string(rate) + "%", x, y, h, k, g, right);
	};
	for (int i = 0; i < 2; i++)
	{
		const Panel &c = p[i];
		if (!c.on) continue;
		const bool r = i == 1;
		if (!c.card)   // (Card > Card panels off: a room's run of wins alone, where the name goes)
		{
			if (screen == 2 && c.streak > 0 && !round_start)
				text(ren, std::to_string(c.streak) + (c.streak == 1 ? " WIN" : " WINS"), r ? 632.0f : 8.0f, 81, 13, k, g, r);
			continue;
		}
		if (screen == 1)
		{
			// the select: in Final Tuned's PERSONAL DATA box (x 12-253 and 386-627, y 5-67, its line across at y 33-41,
			// its 1P and 2P tabs 14 wide at the outer ends), or Evolution's plate under its CHARACTER SELECT bar
			const float bx = framed ? (r ? 386.0f : 12.0f) : (r ? 392.0f : 6.0f), by = framed ? 5.0f : 26.0f;
			if (!framed)
			{
				SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
				SDL_SetRenderDrawColor(ren, 11, 20, 48, 200);
				const SDL_FRect plate{g.x + bx * k, g.y + by * k, 241 * k, 62 * k};
				SDL_RenderFillRect(ren, &plate);
				SDL_SetRenderDrawColor(ren, r ? 58 : 232, r ? 92 : 53, r ? 255 : 43, 255);
				const SDL_FRect edge{g.x + (r ? bx + 237 : bx) * k, g.y + by * k, 4 * k, 62 * k};
				SDL_RenderFillRect(ren, &edge);
			}
			const float in = framed ? (r ? 4.0f : 18.0f) : (r ? 6.0f : 10.0f), left = bx + in, right_edge = bx + 241 - (framed ? (r ? 18.0f : 4.0f) : (r ? 10.0f : 6.0f));
			text(ren, c.name, left, by + 6, 22, k, g, false);
			if (kanji && c.rank >= 0) shadowed([&](float o) { glyphs(ren, rank_glyphs(c.rank), right_edge + o, by + 16 + o, 32, k, g, true, 1, false, true); });
			// (in the letters the rank goes under the line, the record at its right: there's no room by the name)
			if (!kanji && c.rank >= 0) text(ren, c.rank_text, left + 2, by + 42, 13, k, g, false);
			// (Final Tuned's PERSONAL DATA: matches played first, 試合数115 85勝 30敗 勝率74%, a little smaller to fit)
			if (kanji && framed && m_labels && !c.edited)
			{
				const int games = c.wins + c.losses, rate = games ? (c.wins * 100 + games / 2) / games : 0;
				record_text(ren, "M" + std::to_string(games) + " " + std::to_string(c.wins) + "W " + std::to_string(c.losses) + "L R" + std::to_string(rate) + "%",
				            left + 2, by + 43, 14, k, g, false);
			}
			else if (kanji) record(c, left + 2, by + 41, 17, false);
			else record(c, right_edge, by + 43, 12, true);
		}
		else
		{
			// a fight: under each side's name (the game's, y 68-78), its own name in the letters, the rank beside; at
			// the first round's Ready the rank larger under, and the record
			const float x = r ? 632.0f : 8.0f;
			const float nw = text(ren, c.name, x, 81, 13, k, g, r);
			// (a room's run of wins under the name, in the game's letters and never translated, as VF1-VF3's over the bar)
			if (c.streak > 0 && !round_start)
				text(ren, std::to_string(c.streak) + (c.streak == 1 ? " WIN" : " WINS"), x, 97, 13, k, g, r);
			if (c.rank >= 0 && !round_start)
			{
				const float rx = r ? x - nw - 6 : x + nw + 6;
				if (kanji) shadowed([&](float o) { glyphs(ren, rank_glyphs(c.rank), rx + o, 88 + o, 17, k, g, r, 0.5f, false, true); });
				else text(ren, c.rank_text, rx, 82, 11, k, g, r);
			}
			if (round_start && c.rank >= 0)
			{
				// as the arcade's Round 1 (a cabinet's video): low at each side, a grey box with the record, and under it
				// the rank on a band (red to gold for 1P, blue to cyan for 2P) with the gold gem at its outer end
				const float bw = 250, bx = r ? 632 - bw : 8;
				SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
				SDL_SetRenderDrawColor(ren, 70, 74, 84, 170);
				const SDL_FRect box{g.x + bx * k, g.y + 372 * k, bw * k, 26 * k};
				SDL_RenderFillRect(ren, &box);
				record(c, r ? bx + bw - 8 : bx + 8, 377, 15, r);
				// the band: a strip of colour fading to nothing at its inner end
				const SDL_FColor c0 = r ? SDL_FColor{0.15f, 0.35f, 1.0f, 0.95f} : SDL_FColor{0.85f, 0.08f, 0.05f, 0.95f};
				const SDL_FColor c1 = r ? SDL_FColor{0.3f, 0.9f, 1.0f, 0.0f} : SDL_FColor{1.0f, 0.8f, 0.1f, 0.0f};
				const float y0 = g.y + 404 * k, y1 = g.y + 436 * k, xo = g.x + (r ? 632 : 8) * k, xi = g.x + (r ? 632 - bw : 8 + bw) * k;
				const SDL_Vertex v[4] = {{{xo, y0}, c0, {}}, {{xi, y0}, c1, {}}, {{xo, y1}, c0, {}}, {{xi, y1}, c1, {}}};
				const int idx[6] = {0, 1, 2, 1, 3, 2};
				SDL_RenderGeometry(ren, nullptr, v, 4, idx, 6);
				if (m_tex[5])
				{
					const SDL_FRect gem{xo + (r ? -40 : 0) * k, g.y + 400 * k, 40 * k, 40 * k};
					SDL_RenderTexture(ren, m_tex[5], nullptr, &gem);
				}
				// the rank a fixed gap past the gem, each kanji centred on the band (2P mirrored)
				const float tx = r ? 632 - 40 - 8 : 8 + 40 + 8;
				if (kanji) shadowed([&](float o) { glyphs(ren, rank_glyphs(c.rank), tx + o, 420 + o, 34, k, g, r, 3, false, true); });
				else text(ren, c.rank_text, tx, 408, 24, k, g, r);
			}
		}
	}
}

SDL_Texture *title_sheet(SDL_Renderer *ren, const std::vector<uint8_t> &rom)
{
	size_t at = 0, size = 0;
	if (!ren || !find_file(rom, "spr_nick_comm.bin", at, size) || size < size_t(TITLE_PICS) * 0x2000) return nullptr;
	std::vector<uint32_t> px(size_t(TITLE_PICS) * 64 * 64);
	for (int i = 0; i < TITLE_PICS; i++)
	{
		const std::vector<uint32_t> one = decode(&rom[at + size_t(i) * 0x2000], 64, 64, false);
		for (int y = 0; y < 64; y++) memcpy(&px[size_t(y) * TITLE_PICS * 64 + size_t(i) * 64], &one[size_t(y) * 64], 64 * 4);
	}
	SDL_Texture *t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, TITLE_PICS * 64, 64);
	if (!t) return nullptr;
	SDL_UpdateTexture(t, nullptr, px.data(), TITLE_PICS * 64 * 4);
	SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
	SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
	return t;
}

SDL_Texture *emblem_sheet(SDL_Renderer *ren, const std::vector<uint8_t> &rom, const uint8_t *table, int count)
{
	size_t at = 0, size = 0;
	if (!ren || !table || count <= 0 || !find_file(rom, "spr_emb.bin", at, size) || size < size_t(count) * 2048) return nullptr;
	const int rows = (count + EMBLEM_COLS - 1) / EMBLEM_COLS, W = EMBLEM_COLS * 32, H = rows * 32;
	std::vector<uint32_t> px(size_t(W) * H, 0);
	uint32_t first = 0;
	for (int i = 0; i < count; i++)
	{
		// (an entry: width, height (16-bit), format, layout (bytes), 2 unused, the texture's address)
		const uint8_t *e = table + size_t(i) * 16;
		uint16_t w, h;
		uint32_t addr;
		memcpy(&w, e, 2), memcpy(&h, e + 2, 2), memcpy(&addr, e + 8, 4);
		const int fmt = e[4];
		if (i == 0) first = addr;
		if (w != 32 || h != 32 || e[5] != 1 || fmt > 2 || addr != first + uint32_t(i) * 2048) return nullptr;   // (not the list: none shown)
		const uint8_t *d = &rom[at + size_t(i) * 2048];
		const int ox = (i % EMBLEM_COLS) * 32, oy = (i / EMBLEM_COLS) * 32;
		for (uint32_t y = 0; y < 32; y++)
			for (uint32_t x = 0; x < 32; x++)
			{
				uint16_t v;
				memcpy(&v, d + size_t(twiddle(x, y, 32)) * 2, 2);
				uint32_t c;
				if (fmt == 0)   // 1555
					c = (((v >> 10) & 31) * 255 / 31) | (((v >> 5) & 31) * 255 / 31) << 8 | ((v & 31) * 255 / 31) << 16 | (v & 0x8000 ? 0xFF000000u : 0);
				else if (fmt == 1)   // 565
					c = (((v >> 11) & 31) * 255 / 31) | (((v >> 5) & 63) * 255 / 63) << 8 | ((v & 31) * 255 / 31) << 16 | 0xFF000000u;
				else
					c = argb4444(v);
				px[size_t(oy + 31 - int(y)) * W + size_t(ox) + x] = c;   // (rows from the last, as the game draws them)
			}
	}
	SDL_Texture *t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, W, H);
	if (!t) return nullptr;
	SDL_UpdateTexture(t, nullptr, px.data(), W * 4);
	SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
	SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
	return t;
}

} // namespace card_art
