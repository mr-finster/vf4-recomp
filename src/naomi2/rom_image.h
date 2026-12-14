// The board's image as loaded, shared: every board of one game holds the same one (Customize's two boards each
// loaded their own 256 MB beside the game's, 13 Dec). Read as the vector it is; changed only through mine(), which
// gives this holder a copy of its own first if another holds it too.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace naomi2 {

class RomImage
{
public:
	std::shared_ptr<std::vector<uint8_t>> p;
	size_t size() const { return p ? p->size() : 0; }
	bool empty() const { return size() == 0; }
	const uint8_t *data() const { return p ? p->data() : nullptr; }
	const uint8_t &operator[](size_t i) const { return (*p)[i]; }
	operator const std::vector<uint8_t> &() const { static const std::vector<uint8_t> none; return p ? *p : none; }
	std::vector<uint8_t> &mine()
	{
		if (!p) p = std::make_shared<std::vector<uint8_t>>();
		else if (p.use_count() > 1) p = std::make_shared<std::vector<uint8_t>>(*p);
		return *p;
	}
};

} // namespace naomi2
