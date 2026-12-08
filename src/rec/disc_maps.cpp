// The recompiler's maps for the GD-ROM versions and the VF4 cart (vf4cart) (made by tools/recomp/mkmap.py from vf4run --map runs of each, with
// --net-patch: attract, versus, character select and one-player runs; addresses only, no ROM bytes). A version
// without one runs on the interpreter.
#include "sh4_rec.h"

namespace sh4rec {


const Map *disc_map(const std::string &set)
{
	if (set == "vf4tuned") return &vf4tuned_map;
	if (set == "vf4evo") return &vf4evo_map;
	if (set == "vf4") return &vf4disc_map;
	if (set == "vf4cart") return &vf4cart_map;
	return nullptr;
}

} // namespace sh4rec
