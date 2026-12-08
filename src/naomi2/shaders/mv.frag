#version 450
layout(location = 0) noperspective in float z;
layout(location = 0) out vec4 out_col;   // (not written: the pipeline's colour mask is empty)
void main()
{
	out_col = vec4(0.0);
	gl_FragDepth = z / (1.0 + z);
}
