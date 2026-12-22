#version 450
layout(set = 0, binding = 0) uniform sampler2D source_tex;
layout(push_constant) uniform CopyParams {
  ivec2 offset;
  ivec2 source_size;
  float scale;
  float padding[3];
} p;
layout(location = 0) out vec4 out_color;
void main() {
  // v140: clamp to the source extent so texelFetch can never go out of bounds at a viewport edge.
  ivec2 coord = ivec2(gl_FragCoord.xy) + p.offset;
  coord = clamp(coord, ivec2(0), p.source_size - ivec2(1));
  out_color = texelFetch(source_tex, coord, 0) * p.scale;
}
