// The player's sound level for each version (naomi2::Aica::out_gain, of 256): what brings 30 s of a fight to about
// -15 LUFS (BS.1770), where VF1-VF3 Recomp sit at Volume 100 (-13.6, -15.1, -16.9), made from the mix before the
// chip's 16-bit clamp. As the chip makes it a fight is -5.4 LUFS on Final Tuned (1.4% of its samples cut off), -7.2 on
// Evolution, -8.9 on the first VF4. Checked by tools/mac/budgets.sh.
#pragma once
#include <string>

inline int vf4_out_level(const std::string &set)
{
	return set == "vf4tuned" ? 86 : set == "vf4evo" || set == "vf4evoct" ? 104 : 128;
}
