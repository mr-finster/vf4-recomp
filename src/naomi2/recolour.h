// Textures recoloured as they're decoded, a pixel at a time: the player's own hair and eye colours (Vf4Look::hair_rgb,
// eye_rgb). The game changes hair and eye colours by changing the texture (each value its own copy, in the same place
// in video RAM), and its one shift recolours a texture whole, by its VQ codebook: Sarah's scalp hair shares her face's
// texture, Lion's eyes the whites around them. So the pixels a colour may change are found by drawing each of the
// game's own values (the textures that differ between them, and where: swatches.cpp), and an own colour turns only
// those, in the value-1 texture the game's then told to use, as the decoder makes it (pvr_tex.cpp).
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

namespace naomi2 {

// Where a texture's pixels change between a part's values: the value-1 texture's content (its video RAM's hash,
// wherever it is), its size, and a byte a pixel at full size, 1 where it changes; 17 to 255, a pixel that takes that
// much of the colour, of 255, and keeps the rest its own (a hair's roots, fading into the skin)
struct TexMask
{
	uint64_t content = 0;
	uint32_t w = 0, h = 0;
	std::vector<uint8_t> bits;
	bool operator==(const TexMask &) const = default;
};

// One texture to recolour: a mask's pixels turned from their own colour (their average) to `want` (0xRRGGBB)
struct TexRecolour
{
	std::shared_ptr<const TexMask> mask;
	uint32_t want = 0;
};
using TexRecolours = std::shared_ptr<const std::vector<TexRecolour>>;

// A texture as a frame used it (Renderer::tap): its texture words, size, content hash and full-size pixels (RGBA,
// R the low byte; shared, so a copy of what's tapped costs nothing)
struct TappedTex
{
	uint32_t tcw = 0, tsp = 0, w = 0, h = 0;
	uint64_t content = 0;
	std::shared_ptr<const std::vector<uint32_t>> texels;
};

} // namespace naomi2
