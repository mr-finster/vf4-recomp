// The SH-4 instruction forms with their timing facts, and the 65,536-entry table built from them.
//
// Patterns are written MSB first: 0 and 1 are fixed bits, any letter is an operand bit. Issue cycles and units
// follow the SH7750 manual's instruction timing table as the reference applies it; `tools/opcheck` compares every
// opcode's facts with the reference's (VF4OPS, docs/step2-core.md), and any departure from the manual made to
// match the reference is marked "Reference:".
#include "sh4.h"

#include <cstring>

namespace sh4 {

namespace {

struct Form
{
	const char *pattern;
	const char *name;
	u8 issue, unit, memop, fp;
};

// memop: the reference's "memory instruction" groups (loads and stores of every kind, pref/ocb*/movca, ldtlb,
// the GBR-indexed logic ops, tas.b, mac.w/mac.l, and the ldc.l/lds.l/stc.l/sts.l forms).
// The reference's HLE-BIOS trap opcode is left out: it runs only with Flycast's own BIOS, never with the real one.
const Form forms[] = {
	// 0000
	{"0000nnnn00000010", "stc sr,rn", 2, CO, 0, 0},
	{"0000nnnn00010010", "stc gbr,rn", 2, CO, 0, 0},
	{"0000nnnn00100010", "stc vbr,rn", 2, CO, 0, 0},
	{"0000nnnn00110010", "stc ssr,rn", 2, CO, 0, 0},
	{"0000nnnn01000010", "stc spc,rn", 2, CO, 0, 0},
	{"0000nnnn1mmm0010", "stc rm_bank,rn", 2, CO, 0, 0},
	{"0000nnnn00111010", "stc sgr,rn", 3, CO, 0, 0},
	{"0000nnnn11111010", "stc dbr,rn", 2, CO, 0, 0},
	{"0000nnnn00000011", "bsrf rn", 2, CO, 0, 0},
	{"0000nnnn00100011", "braf rn", 2, CO, 0, 0},
	{"0000nnnn10000011", "pref @rn", 1, LS, 1, 0},
	{"0000nnnn10010011", "ocbi @rn", 1, LS, 0, 0},
	{"0000nnnn10100011", "ocbp @rn", 1, LS, 0, 0},
	{"0000nnnn10110011", "ocbwb @rn", 1, LS, 0, 0},
	{"0000nnnn11000011", "movca.l r0,@rn", 1, LS, 1, 0},
	{"0000nnnnmmmm0100", "mov.b rm,@(r0,rn)", 1, LS, 1, 0},
	{"0000nnnnmmmm0101", "mov.w rm,@(r0,rn)", 1, LS, 1, 0},
	{"0000nnnnmmmm0110", "mov.l rm,@(r0,rn)", 1, LS, 1, 0},
	{"0000nnnnmmmm0111", "mul.l rm,rn", 2, CO, 0, 0},
	{"0000000000001000", "clrt", 1, MT, 0, 0},
	{"0000000000101000", "clrmac", 1, CO, 0, 0},
	{"0000000001001000", "clrs", 1, CO, 0, 0},
	{"0000000000011000", "sett", 1, MT, 0, 0},
	{"0000000001011000", "sets", 1, CO, 0, 0},
	{"0000000000111000", "ldtlb", 1, CO, 1, 0},
	{"0000000000001001", "nop", 1, MT, 0, 0},
	// Reference: opcode 0000 runs as a nop (illegal on the SH7750)
	{"0000000000000000", "nop0", 1, MT, 0, 0},
	{"0000000000011001", "div0u", 1, EX, 0, 0},
	{"0000nnnn00101001", "movt rn", 1, EX, 0, 0},
	{"0000000000001011", "rts", 2, CO, 0, 0},
	{"0000000000011011", "sleep", 4, CO, 0, 0},
	{"0000000000101011", "rte", 5, CO, 0, 0},
	{"0000nnnn00001010", "sts mach,rn", 1, CO, 0, 0},
	{"0000nnnn00011010", "sts macl,rn", 1, CO, 0, 0},
	{"0000nnnn00101010", "sts pr,rn", 2, CO, 0, 0},
	{"0000nnnn01011010", "sts fpul,rn", 1, LS, 0, 1},
	{"0000nnnn01101010", "sts fpscr,rn", 1, CO, 0, 1},
	{"0000nnnnmmmm1100", "mov.b @(r0,rm),rn", 1, LS, 1, 0},
	{"0000nnnnmmmm1101", "mov.w @(r0,rm),rn", 1, LS, 1, 0},
	{"0000nnnnmmmm1110", "mov.l @(r0,rm),rn", 1, LS, 1, 0},
	{"0000nnnnmmmm1111", "mac.l @rm+,@rn+", 2, CO, 1, 0},
	// 0001
	{"0001nnnnmmmmdddd", "mov.l rm,@(disp,rn)", 1, LS, 1, 0},
	// 0010
	{"0010nnnnmmmm0000", "mov.b rm,@rn", 1, LS, 1, 0},
	{"0010nnnnmmmm0001", "mov.w rm,@rn", 1, LS, 1, 0},
	{"0010nnnnmmmm0010", "mov.l rm,@rn", 1, LS, 1, 0},
	{"0010nnnnmmmm0100", "mov.b rm,@-rn", 1, LS, 1, 0},
	{"0010nnnnmmmm0101", "mov.w rm,@-rn", 1, LS, 1, 0},
	{"0010nnnnmmmm0110", "mov.l rm,@-rn", 1, LS, 1, 0},
	{"0010nnnnmmmm0111", "div0s rm,rn", 1, EX, 0, 0},
	{"0010nnnnmmmm1000", "tst rm,rn", 1, MT, 0, 0},
	{"0010nnnnmmmm1001", "and rm,rn", 1, EX, 0, 0},
	{"0010nnnnmmmm1010", "xor rm,rn", 1, EX, 0, 0},
	{"0010nnnnmmmm1011", "or rm,rn", 1, EX, 0, 0},
	{"0010nnnnmmmm1100", "cmp/str rm,rn", 1, MT, 0, 0},
	{"0010nnnnmmmm1101", "xtrct rm,rn", 1, EX, 0, 0},
	{"0010nnnnmmmm1110", "mulu.w rm,rn", 2, CO, 0, 0},
	{"0010nnnnmmmm1111", "muls.w rm,rn", 2, CO, 0, 0},
	// 0011
	{"0011nnnnmmmm0000", "cmp/eq rm,rn", 1, MT, 0, 0},
	{"0011nnnnmmmm0010", "cmp/hs rm,rn", 1, MT, 0, 0},
	{"0011nnnnmmmm0011", "cmp/ge rm,rn", 1, MT, 0, 0},
	{"0011nnnnmmmm0100", "div1 rm,rn", 1, EX, 0, 0},
	{"0011nnnnmmmm0101", "dmulu.l rm,rn", 2, CO, 0, 0},
	{"0011nnnnmmmm0110", "cmp/hi rm,rn", 1, MT, 0, 0},
	{"0011nnnnmmmm0111", "cmp/gt rm,rn", 1, MT, 0, 0},
	{"0011nnnnmmmm1000", "sub rm,rn", 1, EX, 0, 0},
	{"0011nnnnmmmm1010", "subc rm,rn", 1, EX, 0, 0},
	{"0011nnnnmmmm1011", "subv rm,rn", 1, EX, 0, 0},
	{"0011nnnnmmmm1100", "add rm,rn", 1, EX, 0, 0},
	{"0011nnnnmmmm1101", "dmuls.l rm,rn", 2, CO, 0, 0},
	{"0011nnnnmmmm1110", "addc rm,rn", 1, EX, 0, 0},
	{"0011nnnnmmmm1111", "addv rm,rn", 1, EX, 0, 0},
	// 0100
	{"0100nnnn00000000", "shll rn", 1, EX, 0, 0},
	{"0100nnnn00010000", "dt rn", 1, EX, 0, 0},
	{"0100nnnn00100000", "shal rn", 1, EX, 0, 0},
	{"0100nnnn00000001", "shlr rn", 1, EX, 0, 0},
	{"0100nnnn00010001", "cmp/pz rn", 1, MT, 0, 0},
	{"0100nnnn00100001", "shar rn", 1, EX, 0, 0},
	{"0100nnnn00000010", "sts.l mach,@-rn", 1, CO, 1, 0},
	{"0100nnnn00010010", "sts.l macl,@-rn", 1, CO, 1, 0},
	{"0100nnnn00100010", "sts.l pr,@-rn", 2, CO, 1, 0},
	{"0100nnnn00110010", "stc.l sgr,@-rn", 3, CO, 1, 0},
	{"0100nnnn01010010", "sts.l fpul,@-rn", 1, CO, 1, 1},
	{"0100nnnn01100010", "sts.l fpscr,@-rn", 1, CO, 1, 1},
	{"0100nnnn11110010", "stc.l dbr,@-rn", 2, CO, 1, 0},
	{"0100nnnn00000011", "stc.l sr,@-rn", 2, CO, 1, 0},
	{"0100nnnn00010011", "stc.l gbr,@-rn", 2, CO, 1, 0},
	{"0100nnnn00100011", "stc.l vbr,@-rn", 2, CO, 1, 0},
	{"0100nnnn00110011", "stc.l ssr,@-rn", 2, CO, 1, 0},
	{"0100nnnn01000011", "stc.l spc,@-rn", 2, CO, 1, 0},
	{"0100nnnn1mmm0011", "stc.l rm_bank,@-rn", 2, CO, 1, 0},
	{"0100nnnn00000100", "rotl rn", 1, EX, 0, 0},
	{"0100nnnn00100100", "rotcl rn", 1, EX, 0, 0},
	{"0100nnnn00000101", "rotr rn", 1, EX, 0, 0},
	{"0100nnnn00010101", "cmp/pl rn", 1, MT, 0, 0},
	{"0100nnnn00100101", "rotcr rn", 1, EX, 0, 0},
	{"0100nnnn00000110", "lds.l @rn+,mach", 1, CO, 1, 0},
	{"0100nnnn00010110", "lds.l @rn+,macl", 1, CO, 1, 0},
	{"0100nnnn00100110", "lds.l @rn+,pr", 2, CO, 1, 0},
	{"0100nnnn01010110", "lds.l @rn+,fpul", 1, CO, 1, 1},
	{"0100nnnn01100110", "lds.l @rn+,fpscr", 1, CO, 1, 1},
	{"0100nnnn11110110", "ldc.l @rn+,dbr", 1, CO, 1, 0},
	{"0100nnnn00000111", "ldc.l @rn+,sr", 4, CO, 1, 0},
	{"0100nnnn00010111", "ldc.l @rn+,gbr", 3, CO, 1, 0},
	{"0100nnnn00100111", "ldc.l @rn+,vbr", 1, CO, 1, 0},
	{"0100nnnn00110111", "ldc.l @rn+,ssr", 1, CO, 1, 0},
	{"0100nnnn01000111", "ldc.l @rn+,spc", 1, CO, 1, 0},
	{"0100nnnn1mmm0111", "ldc.l @rn+,rm_bank", 1, CO, 1, 0},
	{"0100nnnn00001000", "shll2 rn", 1, EX, 0, 0},
	{"0100nnnn00011000", "shll8 rn", 1, EX, 0, 0},
	{"0100nnnn00101000", "shll16 rn", 1, EX, 0, 0},
	{"0100nnnn00001001", "shlr2 rn", 1, EX, 0, 0},
	{"0100nnnn00011001", "shlr8 rn", 1, EX, 0, 0},
	{"0100nnnn00101001", "shlr16 rn", 1, EX, 0, 0},
	{"0100nnnn00001010", "lds rn,mach", 1, CO, 0, 0},
	{"0100nnnn00011010", "lds rn,macl", 1, CO, 0, 0},
	{"0100nnnn00101010", "lds rn,pr", 2, CO, 0, 0},
	{"0100nnnn01011010", "lds rn,fpul", 1, LS, 0, 1},
	{"0100nnnn01101010", "lds rn,fpscr", 1, CO, 0, 1},
	{"0100nnnn11111010", "ldc rn,dbr", 1, CO, 0, 0},
	// Reference: ldc/ldc.l to SGR are accepted (the SH7750 has no such instructions)
	{"0100nnnn00111010", "ldc rn,sgr", 3, CO, 0, 0},
	{"0100nnnn00110110", "ldc.l @rn+,sgr", 3, CO, 1, 0},
	{"0100nnnn00001011", "jsr @rn", 2, CO, 0, 0},
	{"0100nnnn00011011", "tas.b @rn", 5, CO, 1, 0},
	{"0100nnnn00101011", "jmp @rn", 2, CO, 0, 0},
	{"0100nnnnmmmm1100", "shad rm,rn", 1, EX, 0, 0},
	{"0100nnnnmmmm1101", "shld rm,rn", 1, EX, 0, 0},
	{"0100nnnn00001110", "ldc rn,sr", 4, CO, 0, 0},
	{"0100nnnn00011110", "ldc rn,gbr", 3, CO, 0, 0},
	{"0100nnnn00101110", "ldc rn,vbr", 1, CO, 0, 0},
	{"0100nnnn00111110", "ldc rn,ssr", 1, CO, 0, 0},
	{"0100nnnn01001110", "ldc rn,spc", 1, CO, 0, 0},
	{"0100nnnn1mmm1110", "ldc rn,rm_bank", 1, CO, 0, 0},
	{"0100nnnnmmmm1111", "mac.w @rm+,@rn+", 2, CO, 1, 0},
	// 0101
	{"0101nnnnmmmmdddd", "mov.l @(disp,rm),rn", 1, LS, 1, 0},
	// 0110
	{"0110nnnnmmmm0000", "mov.b @rm,rn", 1, LS, 1, 0},
	{"0110nnnnmmmm0001", "mov.w @rm,rn", 1, LS, 1, 0},
	{"0110nnnnmmmm0010", "mov.l @rm,rn", 1, LS, 1, 0},
	{"0110nnnnmmmm0011", "mov rm,rn", 1, MT, 0, 0},
	{"0110nnnnmmmm0100", "mov.b @rm+,rn", 1, LS, 1, 0},
	{"0110nnnnmmmm0101", "mov.w @rm+,rn", 1, LS, 1, 0},
	{"0110nnnnmmmm0110", "mov.l @rm+,rn", 1, LS, 1, 0},
	{"0110nnnnmmmm0111", "not rm,rn", 1, EX, 0, 0},
	{"0110nnnnmmmm1000", "swap.b rm,rn", 1, EX, 0, 0},
	{"0110nnnnmmmm1001", "swap.w rm,rn", 1, EX, 0, 0},
	{"0110nnnnmmmm1010", "negc rm,rn", 1, EX, 0, 0},
	{"0110nnnnmmmm1011", "neg rm,rn", 1, EX, 0, 0},
	{"0110nnnnmmmm1100", "extu.b rm,rn", 1, EX, 0, 0},
	{"0110nnnnmmmm1101", "extu.w rm,rn", 1, EX, 0, 0},
	{"0110nnnnmmmm1110", "exts.b rm,rn", 1, EX, 0, 0},
	{"0110nnnnmmmm1111", "exts.w rm,rn", 1, EX, 0, 0},
	// 0111
	{"0111nnnniiiiiiii", "add #imm,rn", 1, EX, 0, 0},
	// 1000
	{"10000000nnnndddd", "mov.b r0,@(disp,rn)", 1, LS, 1, 0},
	{"10000001nnnndddd", "mov.w r0,@(disp,rn)", 1, LS, 1, 0},
	{"10000100mmmmdddd", "mov.b @(disp,rm),r0", 1, LS, 1, 0},
	{"10000101mmmmdddd", "mov.w @(disp,rm),r0", 1, LS, 1, 0},
	{"10001000iiiiiiii", "cmp/eq #imm,r0", 1, MT, 0, 0},
	{"10001001dddddddd", "bt", 1, BR, 0, 0},
	{"10001011dddddddd", "bf", 1, BR, 0, 0},
	{"10001101dddddddd", "bt/s", 1, BR, 0, 0},
	{"10001111dddddddd", "bf/s", 1, BR, 0, 0},
	// 1001
	{"1001nnnndddddddd", "mov.w @(disp,pc),rn", 1, LS, 1, 0},
	// 1010, 1011
	{"1010dddddddddddd", "bra", 1, BR, 0, 0},
	{"1011dddddddddddd", "bsr", 1, BR, 0, 0},
	// 1100
	{"11000000dddddddd", "mov.b r0,@(disp,gbr)", 1, LS, 1, 0},
	{"11000001dddddddd", "mov.w r0,@(disp,gbr)", 1, LS, 1, 0},
	{"11000010dddddddd", "mov.l r0,@(disp,gbr)", 1, LS, 1, 0},
	{"11000011iiiiiiii", "trapa #imm", 7, CO, 0, 0},
	{"11000100dddddddd", "mov.b @(disp,gbr),r0", 1, LS, 1, 0},
	{"11000101dddddddd", "mov.w @(disp,gbr),r0", 1, LS, 1, 0},
	{"11000110dddddddd", "mov.l @(disp,gbr),r0", 1, LS, 1, 0},
	{"11000111dddddddd", "mova @(disp,pc),r0", 1, EX, 0, 0},
	{"11001000iiiiiiii", "tst #imm,r0", 1, MT, 0, 0},
	{"11001001iiiiiiii", "and #imm,r0", 1, EX, 0, 0},
	{"11001010iiiiiiii", "xor #imm,r0", 1, EX, 0, 0},
	{"11001011iiiiiiii", "or #imm,r0", 1, EX, 0, 0},
	{"11001100iiiiiiii", "tst.b #imm,@(r0,gbr)", 3, CO, 1, 0},
	{"11001101iiiiiiii", "and.b #imm,@(r0,gbr)", 4, CO, 1, 0},
	{"11001110iiiiiiii", "xor.b #imm,@(r0,gbr)", 4, CO, 1, 0},
	{"11001111iiiiiiii", "or.b #imm,@(r0,gbr)", 4, CO, 1, 0},
	// 1101, 1110
	{"1101nnnndddddddd", "mov.l @(disp,pc),rn", 1, LS, 1, 0},
	// Reference: mov #imm is in the EX group (the manual has MT), so it does not pair with EX instructions
	{"1110nnnniiiiiiii", "mov #imm,rn", 1, EX, 0, 0},
	// 1111: the FPU
	{"1111nnnnmmmm0000", "fadd", 1, FE, 0, 1},
	{"1111nnnnmmmm0001", "fsub", 1, FE, 0, 1},
	{"1111nnnnmmmm0010", "fmul", 1, FE, 0, 1},
	{"1111nnnnmmmm0011", "fdiv", 1, FE, 0, 1},
	{"1111nnnnmmmm0100", "fcmp/eq", 1, FE, 0, 1},
	{"1111nnnnmmmm0101", "fcmp/gt", 1, FE, 0, 1},
	{"1111nnnnmmmm0110", "fmov @(r0,rm),fn", 1, LS, 1, 1},
	{"1111nnnnmmmm0111", "fmov fm,@(r0,rn)", 1, LS, 1, 1},
	{"1111nnnnmmmm1000", "fmov @rm,fn", 1, LS, 1, 1},
	{"1111nnnnmmmm1001", "fmov @rm+,fn", 1, LS, 1, 1},
	{"1111nnnnmmmm1010", "fmov fm,@rn", 1, LS, 1, 1},
	{"1111nnnnmmmm1011", "fmov fm,@-rn", 1, LS, 1, 1},
	{"1111nnnnmmmm1100", "fmov fm,fn", 1, LS, 0, 1},
	{"1111nnnnmmmm1110", "fmac", 1, FE, 0, 1},
	{"1111nnnn00001101", "fsts fpul,fn", 1, LS, 0, 1},
	{"1111nnnn00011101", "flds fn,fpul", 1, LS, 0, 1},
	{"1111nnnn00101101", "float fpul,fn", 1, FE, 0, 1},
	{"1111nnnn00111101", "ftrc fn,fpul", 1, FE, 0, 1},
	{"1111nnnn01001101", "fneg fn", 1, LS, 0, 1},
	{"1111nnnn01011101", "fabs fn", 1, LS, 0, 1},
	{"1111nnnn01101101", "fsqrt fn", 1, FE, 0, 1},
	{"1111nnnn01111101", "fsrra fn", 1, FE, 0, 1},
	{"1111nnnn10001101", "fldi0 fn", 1, LS, 0, 1},
	{"1111nnnn10011101", "fldi1 fn", 1, LS, 0, 1},
	{"1111nnnn10101101", "fcnvsd fpul,dn", 1, FE, 0, 1},
	{"1111nnnn10111101", "fcnvds dn,fpul", 1, FE, 0, 1},
	{"1111nnmm11101101", "fipr", 1, FE, 0, 1},
	{"1111nnn011111101", "fsca", 1, FE, 0, 1},
	{"1111nn0111111101", "ftrv", 1, FE, 0, 1},
	{"1111101111111101", "frchg", 1, FE, 0, 1},
	{"1111001111111101", "fschg", 1, FE, 0, 1},
};

OpInfo table[0x10000];
} // namespace
OpTiming op_timing[0x10000];
namespace {
const OpInfo missing{1, CO, 0, 0, "missing"};

struct Builder
{
	Builder()
	{
		for (auto &e : table)
			e = missing;
		for (const Form &f : forms)
		{
			u16 mask = 0, value = 0;
			for (int i = 0; i < 16; i++)
			{
				char c = f.pattern[i];
				if (c == '0' || c == '1')
				{
					mask |= 0x8000 >> i;
					if (c == '1')
						value |= 0x8000 >> i;
				}
			}
			for (u32 op = 0; op < 0x10000; op++)
				if ((op & mask) == value)
					table[op] = {f.issue, f.unit, f.memop, f.fp, f.name};
		}
		for (u32 op = 0; op < 0x10000; op++)
			op_timing[op] = {table[op].issue, table[op].unit, table[op].memop, table[op].fp};
	}
} builder;

} // namespace

const OpInfo &info(u16 op) { return table[op]; }

} // namespace sh4
