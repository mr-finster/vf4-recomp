#version 450
// Modifier volume triangles (metal_raster.mm's vs_mv): screen x, y and 1/w; only their depth is drawn
layout(location = 0) in vec3 in_pos;
layout(set = 1, binding = 0) uniform VUni { vec4 u; };
layout(location = 0) noperspective out float z;
void main()
{
	gl_Position = vec4(in_pos.x * u.x - 1.0, 1.0 - in_pos.y * u.y, 0.5, 1.0);
	z = in_pos.z;
}
