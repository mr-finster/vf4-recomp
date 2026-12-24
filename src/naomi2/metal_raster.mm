// The Metal rasterizer (metal_raster.h). The same passes as pvr_raster.cpp, in one render pass: the opaque list,
// the punch-through list (alpha test), the opaque modifier volumes (stencil) and their shadow, then the translucent
// list sorted back to front. Apple GPUs read the pixel being drawn over in the shader (programmable blending), so
// the PowerVR's blend instructions, alpha test, shading instructions, offset colour, fog and texture sampling
// (point or the CPU's own 8-bit bilinear, mip level from the same rule) are the CPU rasterizer's, per pixel.
//
// Depth is 1/w as on the CPU, interpolated linearly in screen space and written by the shader as 1/w / (1 + 1/w)
// (same order, full precision); attributes are interpolated perspective-correct (clip w = 1/(1/w)), as the CPU
// interpolates attr/w.
// Culling, the off-screen and bad-vertex tests and the translucent sort are done here on the CPU, exactly as there.
#import <Metal/Metal.h>
#import <Foundation/Foundation.h>

#include "metal_raster.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <chrono>
#include <cstring>
#include <thread>
#include <unordered_map>
#include <vector>

namespace naomi2::rend {

namespace {

const char *kShaders = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct Vert
{
	float x, y, z, u, v;
	float col[4], spc[4];
};

struct VUni { float sx, sy, zk, pad; };   // 2/width, 2/height, depth scale

struct VOut
{
	float4 pos [[position]];
	float2 uv;
	float4 col;
	float4 spc;
	float4 colf [[flat]];
	float4 spcf [[flat]];
	float z [[center_no_perspective]];
	float2 uvz [[center_no_perspective]];   // u/w, v/w: linear on screen, for the mip level (as the CPU)
};

vertex VOut vs_main(uint vid [[vertex_id]], const device Vert *vs [[buffer(0)]], constant VUni &u [[buffer(1)]])
{
	const device Vert &v = vs[vid];
	VOut o;
	float w = 1.0 / v.z;
	o.pos = float4((v.x * u.sx - 1.0) * w, (1.0 - v.y * u.sy) * w, 0.5 * w, w);
	o.uv = float2(v.u, v.v);
	o.col = float4(v.col[0], v.col[1], v.col[2], v.col[3]);
	o.spc = float4(v.spc[0], v.spc[1], v.spc[2], v.spc[3]);
	o.colf = o.col;
	o.spcf = o.spc;
	o.z = v.z;
	o.uvz = float2(v.u, v.v) * v.z;
	return o;
}

struct Poly
{
	uint flags;
	int shad_instr, fog_ctrl, src_instr, dst_instr, levels, pass;
	float lod_bias, tw, th;
	int cx0, cy0, cx1, cy1;   // mode 3 clip: no drawing inside
};
enum : uint
{
	F_TEX = 1, F_OFFSET = 2, F_GOURAUD = 4, F_USE_ALPHA = 8, F_IGNORE_TEX_A = 16, F_BILINEAR = 32, F_CLAMP_U = 64,
	F_CLAMP_V = 128, F_FLIP_U = 256, F_FLIP_V = 512, F_COLOR_CLAMP = 1024, F_CLIP_OUT = 2048,
};

struct FUni
{
	float tab[256];
	float4 ram, vert, clamp_min, clamp_max;
	float density, pt_ref;
	uint clamp_on, pad;
};

constant bool kBlend [[function_constant(0)]];

float fog_lookup(constant FUni &f, float invw)
{
	float z = min(255.9999f, max(1.f, f.density * invw));
	int e;
	float m = frexp(z, e);
	e -= 1;
	float mm = (2 * m) * 16.f - 16.f;
	int fi = int(mm);
	float fr = mm - float(fi);
	int idx = min(127, max(0, fi + e * 16));
	return f.tab[idx * 2] * (1 - fr) + f.tab[idx * 2 + 1] * fr;
}

int wrapc(int i, int n, bool cl, bool flip)
{
	if (cl)
		return i < 0 ? 0 : i >= n ? n - 1 : i;
	if (flip)
	{
		int p = i & (2 * n - 1);
		return p < n ? p : 2 * n - 1 - p;
	}
	return i & (n - 1);
}

float4 sample_tex(texture2d<uint> t, constant Poly &p, int level, float u, float v)
{
	int w = int(t.get_width(level)), h = int(t.get_height(level));
	bool cu = p.flags & F_CLAMP_U, cv = p.flags & F_CLAMP_V, fu = p.flags & F_FLIP_U, fv = p.flags & F_FLIP_V;
	if (!(p.flags & F_BILINEAR))
	{
		int x = wrapc(int(floor(u * w)), w, cu, fu);
		int y = wrapc(int(floor(v * h)), h, cv, fv);
		return float4(t.read(uint2(x, y), level)) * (1.f / 255.f);
	}
	float s = u * w - 0.5f, tt = v * h - 0.5f;
	float fs = floor(s), ft = floor(tt);
	int x0 = int(fs), y0 = int(ft);
	uint ax = uint((s - fs) * 256.f), ay = uint((tt - ft) * 256.f);
	int xa = wrapc(x0, w, cu, fu), xb = wrapc(x0 + 1, w, cu, fu);
	int ya = wrapc(y0, h, cv, fv), yb = wrapc(y0 + 1, h, cv, fv);
	uint4 c00 = t.read(uint2(xa, ya), level), c10 = t.read(uint2(xb, ya), level);
	uint4 c01 = t.read(uint2(xa, yb), level), c11 = t.read(uint2(xb, yb), level);
	uint4 top = (c00 * (256 - ax) + c10 * ax) >> 8, bot = (c01 * (256 - ax) + c11 * ax) >> 8;
	uint4 c = (top * (256 - ay) + bot * ay) >> 8;
	return float4(c) * (1.f / 255.f);
}

// pvr_raster.cpp's quick log2, so the mip level is picked the same way
float fast_log2(float x)
{
	uint b = as_type<uint>(x);
	float e = float(int(b >> 23) - 127);
	float m = as_type<float>((b & 0x7FFFFFu) | 0x3F800000u);
	return e + (m - 1.f) * (1.34f - 0.34f * (m - 1.f));
}

float4 factor(int instr, bool src, float4 s, float4 d)
{
	switch (instr)
	{
	case 0: return float4(0);
	case 1: return float4(1);
	case 2: return src ? d : s;
	case 3: return 1 - (src ? d : s);
	case 4: return float4(s.a);
	case 5: return float4(1 - s.a);
	case 6: return float4(d.a);
	default: return float4(1 - d.a);
	}
}

struct FOut { float4 c [[color(0)]]; float d [[depth(any)]]; };

// Depth: 1/w mapped into [0, 1] keeping its order and precision (the CPU compares 1/w itself)
float depth_of(float z) { return z / (1.0f + z); }

fragment FOut fs_main(VOut in [[stage_in]], constant Poly &p [[buffer(0)]], constant FUni &f [[buffer(1)]],
                        texture2d<uint> tex [[texture(0)]], float4 dst [[color(0), function_constant(kBlend)]])
{
	// d(u)/dx from the planes of u/w and 1/w, as pvr_raster.cpp (both are linear on screen, so exact)
	float2 gx = dfdx(in.uvz), gy = dfdy(in.uvz);
	float zx = dfdx(in.z), zy = dfdy(in.z);
	float iw = 1.0 / in.z;
	float2 tsz = float2(p.tw, p.th);
	float2 duvx = (gx - in.uv * zx) * iw * tsz, duvy = (gy - in.uv * zy) * iw * tsz;
	if (p.flags & F_CLIP_OUT)
	{
		int x = int(in.pos.x), y = int(in.pos.y);
		if (x >= p.cx0 && x < p.cx1 && y >= p.cy0 && y < p.cy1)
			discard_fragment();
	}
	float z = in.z;
	float4 col, offs;
	if (p.flags & F_GOURAUD) { col = in.col; offs = in.spc; }
	else { col = in.colf; offs = in.spcf; }
	if (!(p.flags & F_USE_ALPHA))
		col.a = 1;
	if (p.fog_ctrl == 3)
	{
		col.rgb = f.ram.rgb;
		col.a = fog_lookup(f, z);
	}
	if (p.flags & F_TEX)
	{
		int level = 0;
		if (p.levels > 1)
		{
			float r2 = max(dot(duvx, duvx), dot(duvy, duvy));
			float lod = r2 > 0 ? 0.5f * fast_log2(r2) + p.lod_bias : 0;
			if (lod > 0.5f)
				level = min(p.levels - 1, int(lod + 0.5f));
		}
		float4 tc = sample_tex(tex, p, level, in.uv.x, in.uv.y);
		if (p.flags & F_IGNORE_TEX_A)
			tc.a = 1;
		switch (p.shad_instr)
		{
		case 0: col = tc; break;
		case 1: col.rgb *= tc.rgb; col.a = tc.a; break;
		case 2: col.rgb = col.rgb + (tc.rgb - col.rgb) * tc.a; break;
		default: col *= tc; break;
		}
		if (p.flags & F_OFFSET)
			col.rgb += offs.rgb;
	}
	if ((p.flags & F_COLOR_CLAMP) && f.clamp_on)
		col = min(f.clamp_max, max(f.clamp_min, col));
	if (p.fog_ctrl == 0)
	{
		float fg = fog_lookup(f, z);
		col.rgb = col.rgb + (f.ram.rgb - col.rgb) * fg;
	}
	else if (p.fog_ctrl == 1 && (p.flags & F_OFFSET))
		col.rgb = col.rgb + (f.vert.rgb - col.rgb) * offs.a;
	if (p.pass == 1)
	{
		float a = floor(saturate(col.a) * 255.f + 0.5f) / 255.f;
		if (f.pt_ref > a)
			discard_fragment();
		col.a = 1;
	}
	col = saturate(col);
	FOut o;
	o.d = depth_of(z);
	o.c = kBlend ? col * factor(p.src_instr, true, col, dst) + dst * factor(p.dst_instr, false, col, dst) : col;
	return o;
}

struct MvOut { float4 pos [[position]]; float z [[center_no_perspective]]; };
vertex MvOut vs_mv(uint vid [[vertex_id]], const device float *m [[buffer(0)]], constant VUni &u [[buffer(1)]])
{
	MvOut o;
	float x = m[vid * 3], y = m[vid * 3 + 1], z = m[vid * 3 + 2];
	o.pos = float4(x * u.sx - 1.0, 1.0 - y * u.sy, 0.5, 1.0);
	o.z = z;
	return o;
}
struct DOut { float d [[depth(any)]]; };
fragment DOut fs_mv(MvOut in [[stage_in]]) { DOut o; o.d = depth_of(in.z); return o; }

vertex MvOut vs_full(uint vid [[vertex_id]])
{
	MvOut o;
	float2 p = float2((vid << 1) & 2, vid & 2);
	o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0);
	o.z = 0;
	return o;
}
fragment float4 fs_zero() { return float4(0); }
)MSL";

struct GPoly
{
	uint32_t flags;
	int32_t shad_instr, fog_ctrl, src_instr, dst_instr, levels, pass;
	float lod_bias, tw, th;
	int32_t cx0, cy0, cx1, cy1;
};
enum : uint32_t
{
	F_TEX = 1, F_OFFSET = 2, F_GOURAUD = 4, F_USE_ALPHA = 8, F_IGNORE_TEX_A = 16, F_BILINEAR = 32, F_CLAMP_U = 64,
	F_CLAMP_V = 128, F_FLIP_U = 256, F_FLIP_V = 512, F_COLOR_CLAMP = 1024, F_CLIP_OUT = 2048,
};
struct FUni
{
	float tab[256];
	float ram[4], vert[4], clamp_min[4], clamp_max[4];
	float density, pt_ref;
	uint32_t clamp_on, pad;
};
struct VUni { float sx, sy, zk, pad; };

// A polygon's drawing state for this frame
struct PS
{
	GPoly g;
	const Texture *tex;
	int depth_mode, cull, clip_mode, sx0, sy0, sx1, sy1;
	bool zwrite, shadow, blend_plain;
};

// What a run of triangles of one polygon needs
struct Run { u32 first, count, poly; bool solid = false; };   // (solid: solid_first's, the depth written)

enum Stencil { S_SHADOW_WRITE, S_NONE, S_MV_XOR, S_MV_OR, S_SUM_INCL, S_SUM_EXCL, S_CLEARVOL, S_SHADOW_APPLY, S_SHADOW_FOG };

class MetalRaster : public GpuRaster
{
public:
	bool init()
	{
		dev = MTLCreateSystemDefaultDevice();
		if (!dev)
			return false;
		queue = [dev newCommandQueue];
		NSError *err = nil;
		MTLCompileOptions *co = [MTLCompileOptions new];
		if (@available(macOS 15.0, *))
			co.mathMode = MTLMathModeSafe;
		else   // (macOS 11-14, the release's oldest: the same setting by its older name)
		{
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
			co.fastMathEnabled = NO;
#pragma clang diagnostic pop
		}
		id<MTLLibrary> lib = [dev newLibraryWithSource:[NSString stringWithUTF8String:kShaders] options:co error:&err];
		if (!lib)
		{
			fprintf(stderr, "metal: shaders: %s\n", err ? err.localizedDescription.UTF8String : "?");
			return false;
		}
		auto pipe = [&](NSString *vs, NSString *fs, int blend_const, int kind) -> id<MTLRenderPipelineState> {
			MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
			d.vertexFunction = [lib newFunctionWithName:vs];
			if (fs)
			{
				if (blend_const >= 0)
				{
					MTLFunctionConstantValues *cv = [MTLFunctionConstantValues new];
					bool b = blend_const != 0;
					[cv setConstantValue:&b type:MTLDataTypeBool atIndex:0];
					NSError *e2 = nil;
					d.fragmentFunction = [lib newFunctionWithName:fs constantValues:cv error:&e2];
				}
				else
					d.fragmentFunction = [lib newFunctionWithName:fs];
			}
			d.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
			d.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float_Stencil8;
			d.stencilAttachmentPixelFormat = MTLPixelFormatDepth32Float_Stencil8;
			if (kind == 1)   // volumes: depth and stencil only
				d.colorAttachments[0].writeMask = MTLColorWriteMaskNone;
			if (kind == 2)   // shadow: colour x shadow scale (blend colour), alpha kept
			{
				auto *a = d.colorAttachments[0];
				a.blendingEnabled = YES;
				a.sourceRGBBlendFactor = MTLBlendFactorZero;
				a.destinationRGBBlendFactor = MTLBlendFactorBlendColor;
				a.sourceAlphaBlendFactor = MTLBlendFactorZero;
				a.destinationAlphaBlendFactor = MTLBlendFactorOne;
			}
			NSError *e = nil;
			id<MTLRenderPipelineState> ps = [dev newRenderPipelineStateWithDescriptor:d error:&e];
			if (!ps)
				fprintf(stderr, "metal: pipeline: %s\n", e ? e.localizedDescription.UTF8String : "?");
			return ps;
		};
		p_plain = pipe(@"vs_main", @"fs_main", 0, 0);
		p_blend = pipe(@"vs_main", @"fs_main", 1, 0);
		p_mv = pipe(@"vs_mv", @"fs_mv", -1, 1);
		p_shadow = pipe(@"vs_full", @"fs_zero", -1, 2);
		if (!p_plain || !p_blend || !p_mv || !p_shadow)
			return false;
		MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Uint
		                                                                               width:1 height:1 mipmapped:NO];
		dummy = [dev newTextureWithDescriptor:td];
		return true;
	}

	void raster(const Scene &sc, const u32 *pvr, const u8 *vram, TexCache &tex, u32 *image, int width, int height,
	            const RasterOptions &opt) override
	{
		@autoreleasepool {
			draw(sc, pvr, vram, tex, image, width, height, opt);
		}
	}

private:
	id<MTLDevice> dev = nil;
	id<MTLCommandQueue> queue = nil;
	id<MTLRenderPipelineState> p_plain = nil, p_blend = nil, p_mv = nil, p_shadow = nil;
	id<MTLTexture> dummy = nil, color = nil, ds = nil;
	// the screen's and a render to a texture's targets, each kept for its size (they alternate every frame)
	struct Target { int w = 0, h = 0; id<MTLTexture> color = nil, ds = nil; u32 used = 0; };
	Target targets[2];
	u32 target_clock = 0;
	// Two of each buffer a picture uses: one picture in flight while the next is made (opt.defer)
	struct Slot
	{
		id<MTLBuffer> vbuf = nil, ibuf = nil, mvbuf = nil, readback = nil;
		id<MTLCommandBuffer> cb = nil;   // (in flight)
		u32 *image = nullptr;
		int width = 0, height = 0;
		RasterOptions opt;
		uint64_t tag = 0;
		bool busy = false;   // (in flight or being copied out: under sm)
	};
	Slot slots[3];
	std::deque<int> flight;   // (slots in flight with opt.defer, oldest first)
	std::mutex sm;            // (the slots' busy, against the GPU's thread copying out)
	std::condition_variable scv;
	int telling = 0;          // (done(tag) being called, its slot free already: drain() waits for it too. metal_raster.h)

	// A picture waited for and copied out (made opaque, its sides filled, as asked)
	void complete(Slot &sl)
	{
		[sl.cb waitUntilCompleted];
		copy_out(sl);
		{
			std::lock_guard<std::mutex> lk(sm);
			sl.busy = false;
		}
		scv.notify_all();
	}
	void copy_out(Slot &sl)
	{
		if (sl.cb.status == MTLCommandBufferStatusError)
			fprintf(stderr, "metal: %s\n", sl.cb.error.localizedDescription.UTF8String);
		gpu_ms = (sl.cb.GPUEndTime - sl.cb.GPUStartTime) * 1000.0;
		sl.cb = nil;
		const size_t n = (size_t)sl.width * sl.height;
		const u32 *src = (const u32 *)sl.readback.contents;
		if (sl.opt.opaque)
			for (size_t i = 0; i < n; i++) sl.image[i] = src[i] | 0xFF000000u;
		else
			memcpy(sl.image, src, n * 4);
		if (sl.opt.fill_sides)
		{
			const int l = std::min(sl.width, sl.opt.x_offset * sl.opt.scale), r = std::min(sl.width, (sl.opt.x_offset + 640) * sl.opt.scale);
			const u32 b = sl.opt.border | (sl.opt.opaque ? 0xFF000000u : 0);
			for (int y = 0; y < sl.height; y++)
			{
				u32 *row = sl.image + (size_t)y * sl.width;
				std::fill(row, row + l, b);
				std::fill(row + r, row + sl.width, b);
			}
		}
	}

public:
	void finish_one() override
	{
		if (flight.empty()) return;
		const int i = flight.front();
		flight.pop_front();
		complete(slots[i]);
	}
	int in_flight() const override { return (int)flight.size(); }
	void drain() override
	{
		while (!flight.empty()) finish_one();
		std::unique_lock<std::mutex> lk(sm);
		scv.wait(lk, [&] { return !slots[0].busy && !slots[1].busy && !slots[2].busy && (!telling || DONE_NOT_WAITED); });
	}
	~MetalRaster() override { drain(); }

private:
	std::unordered_map<u32, id<MTLDepthStencilState>> dss;
	struct TexEntry { id<MTLTexture> t; u32 used; };
	std::unordered_map<u64, TexEntry> texs;
	u32 frame = 0, swept = 0;
	std::vector<PS> ps;
	std::vector<u32> idx;
	std::vector<Run> runs[3];
	std::vector<Tri> sorted, sort_tmp;
	std::vector<float> mvdata;

	id<MTLBuffer> ensure(id<MTLBuffer> b, size_t bytes)
	{
		if (b && b.length >= bytes)
			return b;
		return [dev newBufferWithLength:std::max<size_t>(bytes + bytes / 2, 4096) options:MTLResourceStorageModeShared];
	}

	id<MTLDepthStencilState> state(int depth_mode, bool zwrite, Stencil s)
	{
		u32 key = (u32)depth_mode | (zwrite ? 8 : 0) | (u32)s << 4;
		auto it = dss.find(key);
		if (it != dss.end())
			return it->second;
		static const MTLCompareFunction cmp[8] = {MTLCompareFunctionNever, MTLCompareFunctionLess,
			MTLCompareFunctionEqual, MTLCompareFunctionLessEqual, MTLCompareFunctionGreater,
			MTLCompareFunctionNotEqual, MTLCompareFunctionGreaterEqual, MTLCompareFunctionAlways};
		MTLDepthStencilDescriptor *d = [MTLDepthStencilDescriptor new];
		d.depthCompareFunction = cmp[depth_mode & 7];
		d.depthWriteEnabled = zwrite;
		MTLStencilDescriptor *st = nil;
		if (s != S_NONE)
		{
			st = [MTLStencilDescriptor new];
			st.stencilFailureOperation = MTLStencilOperationKeep;
			st.depthFailureOperation = MTLStencilOperationKeep;
			st.stencilCompareFunction = MTLCompareFunctionAlways;
			st.readMask = 0xFF;
			switch (s)
			{
			case S_SHADOW_WRITE:   // bit 7: the polygon takes shadows (reference 0x80 or 0)
				st.depthStencilPassOperation = MTLStencilOperationReplace;
				st.writeMask = 0x80;
				break;
			case S_MV_XOR:
				st.depthStencilPassOperation = MTLStencilOperationInvert;
				st.writeMask = 0x02;
				break;
			case S_MV_OR:   // reference 0x02
				st.depthStencilPassOperation = MTLStencilOperationReplace;
				st.writeMask = 0x02;
				break;
			case S_SUM_INCL:   // where the volume bit is set, set the summary bit (reference 0x03)
				st.stencilCompareFunction = MTLCompareFunctionEqual;
				st.readMask = 0x02;
				st.depthStencilPassOperation = MTLStencilOperationReplace;
				st.writeMask = 0x01;
				break;
			case S_SUM_EXCL:   // where the volume bit is set, clear the summary bit (reference 0x02)
				st.stencilCompareFunction = MTLCompareFunctionEqual;
				st.readMask = 0x02;
				st.depthStencilPassOperation = MTLStencilOperationZero;
				st.writeMask = 0x01;
				break;
			case S_CLEARVOL:
				st.depthStencilPassOperation = MTLStencilOperationZero;
				st.writeMask = 0x02;
				break;
			case S_SHADOW_APPLY:   // reference 0x81: takes shadows and is in a volume
				st.stencilCompareFunction = MTLCompareFunctionEqual;
				st.readMask = 0x81;
				st.depthStencilPassOperation = MTLStencilOperationKeep;
				st.writeMask = 0;
				break;
			case S_SHADOW_FOG:   // the same pixels, each once (its summary bit cleared)
				st.stencilCompareFunction = MTLCompareFunctionEqual;
				st.readMask = 0x81;
				st.depthStencilPassOperation = MTLStencilOperationZero;
				st.writeMask = 0x01;
				break;
			default:
				break;
			}
		}
		d.frontFaceStencil = st;
		d.backFaceStencil = st;
		id<MTLDepthStencilState> r = [dev newDepthStencilStateWithDescriptor:d];
		dss[key] = r;
		return r;
	}

	id<MTLTexture> texture(const Texture *t)
	{
		auto it = texs.find(t->version);
		if (it != texs.end())
		{
			it->second.used = frame;
			return it->second.t;
		}
		MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Uint
		                                                                               width:t->w height:t->h mipmapped:NO];
		td.mipmapLevelCount = (NSUInteger)t->levels;
		td.storageMode = MTLStorageModeShared;
		td.usage = MTLTextureUsageShaderRead;
		id<MTLTexture> m = [dev newTextureWithDescriptor:td];
		for (int l = 0; l < t->levels; l++)
			[m replaceRegion:MTLRegionMake2D(0, 0, t->lw[l], t->lh[l]) mipmapLevel:(NSUInteger)l
			       withBytes:&t->texels[t->offs[l]] bytesPerRow:t->lw[l] * 4];
		texs[t->version] = {m, frame};
		return m;
	}

	void draw(const Scene &sc, const u32 *pvr, const u8 *vram, TexCache &tc, u32 *image, int width, int height,
	          const RasterOptions &opt)
	{
		frame++;
		auto P = [&](u32 off) { return pvr[off / 4]; };

		// Fog, alpha reference, shadow scale: as pvr_raster.cpp
		FUni fu{};
		{
			u32 d = P(R_FOG_DENSITY);
			fu.density = (float)((d >> 8) & 255) / 128.f * std::ldexp(1.f, (int8_t)(d & 255));
			for (int i = 0; i < 128; i++)
			{
				u32 e = P(R_FOG_TABLE + i * 4);
				fu.tab[i * 2] = ((e >> 8) & 255) / 255.f;
				fu.tab[i * 2 + 1] = (e & 255) / 255.f;
			}
			auto unp = [](float *to, u32 v, bool alpha) {
				to[0] = ((v >> 16) & 255) / 255.f; to[1] = ((v >> 8) & 255) / 255.f; to[2] = (v & 255) / 255.f;
				to[3] = alpha ? (v >> 24) / 255.f : 0;
			};
			unp(fu.ram, P(R_FOG_COL_RAM), false);
			unp(fu.vert, P(R_FOG_COL_VERT), false);
			u32 mn = P(R_FOG_CLAMP_MIN), mx = P(R_FOG_CLAMP_MAX);
			fu.clamp_on = mn != 0 || mx != 0xFFFFFFFF;
			unp(fu.clamp_min, mn, true);
			unp(fu.clamp_max, mx, true);
			fu.pt_ref = (P(R_PT_ALPHA_REF) & 255) / 255.f;
		}
		float shad_scale = (P(R_FPU_SHAD_SCALE) & 255) / 256.f;
		double cull_small = 0;   // FPU_CULL_VAL in the frame's pixels ("cull if small", as pvr_raster.cpp)
		{
			u32 cv = P(R_FPU_CULL_VAL);
			float f;
			memcpy(&f, &cv, 4);
			if (f == f)
				cull_small = std::fabs((double)f) * opt.scale * opt.scale;
		}

		// Polygon states and textures
		tc.new_frame();
		ps.resize(sc.polys.size());
		static const float lod_bias[16] = {0, -4, -2, -1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
		for (size_t i = 0; i < sc.polys.size(); i++)
		{
			const Poly &p = sc.polys[i];
			PS &s = ps[i];
			u32 tsp = p.tsp, isp = p.isp;
			GPoly &g = s.g;
			g = {};
			s.tex = p.texture ? tc.get(p.tcw, tsp, vram, pvr) : nullptr;
			g.flags = (s.tex ? F_TEX : 0) | (p.offset ? F_OFFSET : 0) | (p.gouraud ? F_GOURAUD : 0)
			        | (((tsp >> 20) & 1) ? F_USE_ALPHA : 0) | (((tsp >> 19) & 1) ? F_IGNORE_TEX_A : 0)
			        | (((tsp >> 13) & 3) ? F_BILINEAR : 0) | (((tsp >> 16) & 1) ? F_CLAMP_U : 0)
			        | (((tsp >> 15) & 1) ? F_CLAMP_V : 0) | (((tsp >> 18) & 1) ? F_FLIP_U : 0)
			        | (((tsp >> 17) & 1) ? F_FLIP_V : 0) | (((tsp >> 21) & 1) ? F_COLOR_CLAMP : 0);
			g.shad_instr = (tsp >> 6) & 3;
			g.fog_ctrl = (tsp >> 22) & 3;
			g.dst_instr = (tsp >> 26) & 7;
			g.src_instr = (tsp >> 29) & 7;
			g.lod_bias = lod_bias[(tsp >> 8) & 15];
			g.levels = s.tex && ((tsp >> 13) & 3) ? s.tex->levels : 1;   // point sampling: the full-size image (pvr_raster.cpp)
			g.tw = s.tex ? (float)s.tex->w : 1;
			g.th = s.tex ? (float)s.tex->h : 1;
			s.depth_mode = (isp >> 29) & 7;
			s.cull = (isp >> 27) & 3;
			s.zwrite = !((isp >> 26) & 1);
			s.shadow = p.shadow;
			s.blend_plain = g.src_instr == 1 && g.dst_instr == 0;
			u32 tcl = p.tileclip;
			s.clip_mode = (int)(tcl >> 28) < 2 ? 0 : (int)(tcl >> 28) & 1 ? 3 : 2;
			int cx0 = (int)(tcl & 63) * 32, cx1 = (int)(((tcl >> 6) & 63) + 1) * 32;
			int cy0 = (int)((tcl >> 12) & 31) * 32, cy1 = (int)(((tcl >> 17) & 31) + 1) * 32;
			if (s.clip_mode && cx0 == 0 && cy0 == 0 && cx1 >= width / opt.scale - 2 * opt.x_offset && cy1 >= height / opt.scale)
				s.clip_mode = 0;
			s.sx0 = (cx0 + opt.x_offset) * opt.scale;
			s.sx1 = (cx1 + opt.x_offset) * opt.scale;
			s.sy0 = cy0 * opt.scale;
			s.sy1 = cy1 * opt.scale;
			if (s.clip_mode == 3)
			{
				g.flags |= F_CLIP_OUT;
				g.cx0 = s.sx0; g.cx1 = s.sx1; g.cy0 = s.sy0; g.cy1 = s.sy1;
			}
		}

		// Triangles per pass, as the CPU bins them: on screen, every 1/w positive, x sane; culled by winding.
		// Each is sent starting from its third vertex (flat shading takes the third vertex's colours).
		sorted = sc.tris[L_TRANS];
		sort_by_zkey(sorted, sort_tmp);
		const size_t solid = solid_first(sc, sorted, sort_tmp);
		order_translucent(sc, sorted, width, height, opt.scale, cull_small, opt.threads, solid);
		const std::vector<Tri> *lists[3] = {&sc.tris[L_OPAQUE], &sc.tris[L_PUNCH], &sorted};
		idx.clear();
		float maxz = 0;
		for (int pass = 0; pass < 3; pass++)
		{
			auto &rs = runs[pass];
			rs.clear();
			for (const Tri &t : *lists[pass])
			{
				const Vert &a = sc.verts[t.v[0]], &b = sc.verts[t.v[1]], &c = sc.verts[t.v[2]];
				float ymn = std::min(a.y, std::min(b.y, c.y)), ymx = std::max(a.y, std::max(b.y, c.y));
				float xmn = std::min(a.x, std::min(b.x, c.x)), xmx = std::max(a.x, std::max(b.x, c.x));
				if (!(ymx >= 0 && ymn < height && xmx >= 0 && xmn < width))
					continue;
				if (!(a.z > 0 && b.z > 0 && c.z > 0) || !(std::fabs(a.x) < 1e25f && std::fabs(b.x) < 1e25f && std::fabs(c.x) < 1e25f))
					continue;
				const PS &s = ps[t.poly];
				double det = ((double)b.x - a.x) * ((double)c.y - a.y) - ((double)c.x - a.x) * ((double)b.y - a.y);
				if (!(det == det) || det == 0)
					continue;
				if (s.cull >= 1 && std::fabs(det) < cull_small)
					continue;
				if (s.cull >= 2 && (s.cull == 2) == (det < 0))
					continue;
				if (s.clip_mode == 2 && (s.sx0 >= std::min(s.sx1, width) || s.sy0 >= std::min(s.sy1, height)))
					continue;
				maxz = std::max(maxz, std::max(a.z, std::max(b.z, c.z)));
				const bool hides = pass == 2 && size_t(&t - lists[pass]->data()) < solid;
				if (!rs.empty() && rs.back().poly == t.poly && rs.back().solid == hides && rs.back().first + rs.back().count == idx.size())
					rs.back().count += 3;
				else
					rs.push_back({(u32)idx.size(), 3, t.poly, hides});
				idx.push_back(t.v[2]);
				idx.push_back(t.v[0]);
				idx.push_back(t.v[1]);
			}
		}
		// Modifier volume triangles (all of them, culled per volume as they are drawn)
		mvdata.resize(sc.mvtris.size() * 9);
		for (size_t i = 0; i < sc.mvtris.size(); i++)
		{
			const MvTri &m = sc.mvtris[i];
			for (int k = 0; k < 3; k++)
			{
				mvdata[i * 9 + k * 3] = m.x[k];
				mvdata[i * 9 + k * 3 + 1] = m.y[k];
				mvdata[i * 9 + k * 3 + 2] = m.z[k];
				if (m.z[k] > maxz && std::isfinite(m.z[k])) maxz = m.z[k];
			}
		}
		VUni vu{2.f / width, 2.f / height, maxz > 0 ? 1.f / (maxz * 1.0001f) : 1.f, 0};

		// Buffers (a slot not in flight: the oldest finished if both are) and targets
		int si = -1;
		for (;;)
		{
			{
				std::unique_lock<std::mutex> lk(sm);
				for (int i = 0; i < 3 && si < 0; i++)
					if (!slots[i].busy) si = i;
				if (si < 0 && flight.empty())   // (all on the GPU's thread: till one's copied out)
				{
					scv.wait(lk, [&] { return !slots[0].busy || !slots[1].busy || !slots[2].busy; });
					continue;
				}
			}
			if (si >= 0) break;
			finish_one();
		}
		Slot &sl = slots[si];
		__strong id<MTLBuffer> &vbuf = sl.vbuf, &ibuf = sl.ibuf, &mvbuf = sl.mvbuf, &readback = sl.readback;
		vbuf = ensure(vbuf, std::max<size_t>(sc.verts.size(), 1) * sizeof(Vert));
		if (!sc.verts.empty()) memcpy(vbuf.contents, sc.verts.data(), sc.verts.size() * sizeof(Vert));
		ibuf = ensure(ibuf, std::max<size_t>(idx.size(), 1) * 4);
		if (!idx.empty()) memcpy(ibuf.contents, idx.data(), idx.size() * 4);
		mvbuf = ensure(mvbuf, std::max<size_t>(mvdata.size(), 1) * 4);
		if (!mvdata.empty()) memcpy(mvbuf.contents, mvdata.data(), mvdata.size() * 4);
		{
			Target *tg = nullptr;
			for (Target &t : targets)
				if (t.color && t.w == width && t.h == height) tg = &t;
			if (!tg)
			{
				tg = targets[0].used <= targets[1].used ? &targets[0] : &targets[1];
				MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
				                                                                               width:width height:height mipmapped:NO];
				td.usage = MTLTextureUsageRenderTarget;
				td.storageMode = MTLStorageModePrivate;
				tg->color = [dev newTextureWithDescriptor:td];
				td.pixelFormat = MTLPixelFormatDepth32Float_Stencil8;
				// (memoryless only on Apple's own GPUs: an Intel or AMD Mac's refuses it, and Metal stops the program; private there)
				td.storageMode = [dev supportsFamily:MTLGPUFamilyApple2] ? MTLStorageModeMemoryless : MTLStorageModePrivate;
				tg->ds = [dev newTextureWithDescriptor:td];
				tg->w = width;
				tg->h = height;
			}
			tg->used = ++target_clock;
			color = tg->color;
			ds = tg->ds;
		}
		size_t bytes = (size_t)width * height * 4;
		readback = ensure(readback, bytes);

		id<MTLCommandBuffer> cb = [queue commandBuffer];
		MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
		u32 bc = opt.border;
		rp.colorAttachments[0].texture = color;
		rp.colorAttachments[0].loadAction = MTLLoadActionClear;
		rp.colorAttachments[0].storeAction = MTLStoreActionStore;
		rp.colorAttachments[0].clearColor = MTLClearColorMake((bc & 255) / 255.0, ((bc >> 8) & 255) / 255.0,
		                                                      ((bc >> 16) & 255) / 255.0, (bc >> 24) / 255.0);
		rp.depthAttachment.texture = ds;
		rp.depthAttachment.loadAction = MTLLoadActionClear;
		rp.depthAttachment.storeAction = MTLStoreActionDontCare;
		rp.depthAttachment.clearDepth = 0;
		rp.stencilAttachment.texture = ds;
		rp.stencilAttachment.loadAction = MTLLoadActionClear;
		rp.stencilAttachment.storeAction = MTLStoreActionDontCare;
		rp.stencilAttachment.clearStencil = 0;
		id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
		[enc setDepthClipMode:MTLDepthClipModeClamp];
		[enc setCullMode:MTLCullModeNone];
		[enc setVertexBuffer:vbuf offset:0 atIndex:0];
		[enc setVertexBytes:&vu length:sizeof vu atIndex:1];
		[enc setFragmentBytes:&fu length:sizeof fu atIndex:1];
		MTLScissorRect full = {0, 0, (NSUInteger)width, (NSUInteger)height};

		auto draw_pass = [&](int pass) {
			id<MTLRenderPipelineState> cur = nil;
			bool scissored = false;
			for (const Run &r : runs[pass])
			{
				PS &s = ps[r.poly];
				s.g.pass = pass;
				id<MTLRenderPipelineState> want = s.blend_plain || r.solid ? p_plain : p_blend;
				if (want != cur) { [enc setRenderPipelineState:want]; cur = want; }
				if (pass == 2)
					[enc setDepthStencilState:state(6, r.solid, S_NONE)];
				else
				{
					[enc setDepthStencilState:state(pass == 0 ? s.depth_mode : 6, pass == 1 || s.zwrite, S_SHADOW_WRITE)];
					[enc setStencilReferenceValue:s.shadow ? 0x80 : 0];
				}
				if (s.clip_mode == 2)
				{
					int x0 = std::max(0, s.sx0), y0 = std::max(0, s.sy0);
					int x1 = std::min(width, s.sx1), y1 = std::min(height, s.sy1);
					[enc setScissorRect:(MTLScissorRect){(NSUInteger)x0, (NSUInteger)y0, (NSUInteger)(x1 - x0), (NSUInteger)(y1 - y0)}];
					scissored = true;
				}
				else if (scissored)
				{
					[enc setScissorRect:full];
					scissored = false;
				}
				[enc setFragmentBytes:&s.g length:sizeof s.g atIndex:0];
				[enc setFragmentTexture:s.tex ? texture(s.tex) : dummy atIndex:0];
				[enc drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:r.count indexType:MTLIndexTypeUInt32
				               indexBuffer:ibuf indexBufferOffset:(NSUInteger)r.first * 4];
			}
			if (scissored)
				[enc setScissorRect:full];
		};
		draw_pass(0);
		draw_pass(1);

		// Opaque modifier volumes, as pvr_raster.cpp's draw_band
		if (opt.modvols && !sc.mvols[0].empty())
		{
			[enc setRenderPipelineState:p_mv];
			[enc setVertexBuffer:mvbuf offset:0 atIndex:0];
			std::vector<u32> tris;
			auto draw_mv = [&](u32 first, u32 count, int cull) {
				// one draw per triangle range, after culling by winding
				for (u32 k = first; k < first + count; k++)
				{
					const MvTri &t = sc.mvtris[k];
					double det = ((double)t.x[1] - t.x[0]) * ((double)t.y[2] - t.y[0]) - ((double)t.x[2] - t.x[0]) * ((double)t.y[1] - t.y[0]);
					if (!(det == det) || det == 0)
						continue;
					if (cull >= 2 && (cull == 2) == (det < 0))
						continue;
					tris.push_back(k);
				}
				// contiguous spans in one draw each
				for (size_t i = 0; i < tris.size();)
				{
					size_t j = i + 1;
					while (j < tris.size() && tris[j] == tris[j - 1] + 1) j++;
					[enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:tris[i] * 3 vertexCount:(j - i) * 3];
					i = j;
				}
				tris.clear();
			};
			int mod_base = -1;
			for (const ModVol &mv : sc.mvols[0])
			{
				int mode = (mv.isp >> 29) & 7;
				int cull = (mv.isp >> 27) & 3;
				if (mv.count == 0)
					continue;
				if (mod_base < 0)
					mod_base = (int)mv.first;
				bool or_mode = !mv.last && mode > 0;
				[enc setDepthStencilState:state(4, false, or_mode ? S_MV_OR : S_MV_XOR)];
				[enc setStencilReferenceValue:0x02];
				draw_mv(mv.first, mv.count, cull);
				if (mode == 1 || mode == 2)
				{
					u32 n = mv.first + mv.count - (u32)mod_base;
					[enc setDepthStencilState:state(7, false, mode == 1 ? S_SUM_INCL : S_SUM_EXCL)];
					[enc setStencilReferenceValue:mode == 1 ? 0x03 : 0x02];
					draw_mv((u32)mod_base, n, 0);
					[enc setDepthStencilState:state(7, false, S_CLEARVOL)];
					draw_mv((u32)mod_base, n, 0);
					mod_base = -1;
				}
			}
			[enc setRenderPipelineState:p_shadow];
			[enc setDepthStencilState:state(7, false, S_SHADOW_APPLY)];
			[enc setStencilReferenceValue:0x81];
			[enc setBlendColorRed:shad_scale green:shad_scale blue:shad_scale alpha:1];
			[enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
			[enc setVertexBuffer:vbuf offset:0 atIndex:0];
			if (fog_over_shadows(sc, pvr))
			{
				// the fog's part put back over the shadows: the polygons that take them again, as fog alone (fog_ctrl 3:
				// the fog's colour, its amount as alpha), added where a shadow fell and the polygon's the one seen
				FUni fs = fu;
				for (int k = 0; k < 3; k++) fs.ram[k] *= 1 - shad_scale;
				[enc setRenderPipelineState:p_blend];
				[enc setDepthStencilState:state(2, false, S_SHADOW_FOG)];
				[enc setFragmentBytes:&fs length:sizeof fs atIndex:1];
				[enc setFragmentTexture:dummy atIndex:0];
				for (int pass = 0; pass < 2; pass++)
					for (const Run &r : runs[pass])
					{
						const PS &s = ps[r.poly];
						if (!s.shadow || s.g.fog_ctrl != 0) continue;
						GPoly g = s.g;
						g.flags &= F_CLIP_OUT;
						g.fog_ctrl = 3, g.src_instr = 4, g.dst_instr = 1, g.pass = 0;
						[enc setFragmentBytes:&g length:sizeof g atIndex:0];
						[enc drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:r.count indexType:MTLIndexTypeUInt32
						               indexBuffer:ibuf indexBufferOffset:(NSUInteger)r.first * 4];
					}
				[enc setFragmentBytes:&fu length:sizeof fu atIndex:1];
			}
		}
		draw_pass(2);
		[enc endEncoding];

		id<MTLBlitCommandEncoder> bl = [cb blitCommandEncoder];
		[bl copyFromTexture:color sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
		         sourceSize:MTLSizeMake(width, height, 1) toBuffer:readback destinationOffset:0
		destinationBytesPerRow:(NSUInteger)width * 4 destinationBytesPerImage:bytes];
		[bl endEncoding];
		sl.cb = cb;
		sl.image = image;
		sl.width = width;
		sl.height = height;
		sl.opt = opt;
		sl.tag = tag;
		{
			std::lock_guard<std::mutex> lk(sm);
			sl.busy = true;
		}
		if (opt.async && done)
		{
			MetalRaster *self = this;
			std::function<void(uint64_t)> d = done;
			Slot *slp = &sl;
			[cb addCompletedHandler:^(id<MTLCommandBuffer>) {
				self->copy_out(*slp);
				const uint64_t t = slp->tag;
				{
					std::lock_guard<std::mutex> lk(self->sm);
					slp->busy = false;   // (its slot free for the next picture from here on)
					self->telling++;
					self->scv.notify_all();
				}
				if (LATE_DONE_MS) std::this_thread::sleep_for(std::chrono::milliseconds(LATE_DONE_MS));
				d(t);
				std::lock_guard<std::mutex> lk(self->sm);   // (told under the lock: drain() ends, and all this may be gone, only after)
				self->telling--;
				self->scv.notify_all();
			}];
			[cb commit];
		}
		else
		{
			[cb commit];
			if (opt.defer)
				flight.push_back(si);
			else
				complete(sl);
		}

		// Textures not used for a while
		// (and, every ten seconds, those not drawn for a minute, however few there are: only past 2048 were any let
		// go, and a stage's are up to 4 MB each: through an attract or a long sitting the program grew a hundred MB
		// a minute, 1.1 GB in half an hour's soak, 13 Dec)
		// (past 512 of them, those not drawn for four seconds: a scene that changes a texture every field made a new
		// one each time, 3600 in the minute, 900 MB: the soak again)
		if (texs.size() > 512 || frame - swept > 600)
		{
			const u32 old = texs.size() > 512 ? 240 : 3600;
			swept = frame;
			for (auto it = texs.begin(); it != texs.end();)
			{
				if (frame - it->second.used > old) it = texs.erase(it); else ++it;
			}
		}
	}
};

} // namespace

std::unique_ptr<GpuRaster> make_metal_raster()
{
	auto r = std::make_unique<MetalRaster>();
	if (!r->init())
		return nullptr;
	return r;
}

} // namespace naomi2::rend
