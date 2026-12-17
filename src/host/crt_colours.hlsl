// The CRT colours', brightness's and gamma's fragment shader (crt_colours.h), VF3 Recomp's FS_COLOUR. Its inputs are named as SDL's GPU
// renderer's own vertex shader names its outputs (TEXCOORD0 the colour, TEXCOORD1 the texture's coordinate): Direct3D 12
// matches the two by name, and by COLOR0 and TEXCOORD0, as they were, made no pipeline, the game's picture black under
// the menu (GitHub issue 25, a tester's logs, 17 Dec). Vulkan and Metal go by place, so only the DXIL changed.
//   dxc -T ps_6_0 -E main -O3 -Fo out.dxil src/host/crt_colours.hlsl   (tools/shaders/build.sh has where dxc is from)
// A CRT's colours on today's screen (as Supermodel's CRT colours, from Dan Mons' colour_matrix_adaptations): the
// picture back to linear light by the monitor's gamma (or sRGB's curve), through the matrix from its phosphors and
// white to sRGB's, and out by sRGB's curve.
Texture2D<float4> pic : register(t0, space2);
SamplerState pic_s : register(s0, space2);
cbuffer Colour : register(b0, space3)
{
	float4 m0, m1, m2;   // the matrix's rows (xyz); m0.w the monitor's gamma, 0 for sRGB's curve
};
struct ColourIn
{
	float4 colour : TEXCOORD0;
	float2 uv : TEXCOORD1;
};
float3 from_srgb(float3 c) { return select(c <= 0.04045, c / 12.92, pow((c + 0.055) / 1.055, 2.4)); }
float3 to_srgb(float3 c) { return select(c <= 0.0031308, c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055); }
float4 main(ColourIn i) : SV_Target
{
	float4 p = pic.Sample(pic_s, i.uv);
	float3 c = saturate(p.rgb);
	c = m0.w > 0 ? pow(c, m0.w) : from_srgb(c);
	c = saturate(float3(dot(m0.xyz, c), dot(m1.xyz, c), dot(m2.xyz, c)));
	return float4(to_srgb(c), p.a) * i.colour;
}
