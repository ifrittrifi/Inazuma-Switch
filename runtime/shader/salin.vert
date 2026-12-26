#version 450
// Segitiga penutup layar; uv = bagian EFB yang disalin.
layout(push_constant) uniform P { vec4 asal; uint fmt; };
layout(location = 0) out vec2 uv;
void main() {
    const vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    uv = asal.xy + p * asal.zw;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
