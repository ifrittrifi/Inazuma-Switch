#version 450
// Salinan EFB ke tekstur: hasilnya sama dengan yang dibaca TEV dari format tujuan.
layout(push_constant) uniform P { vec4 asal; uint fmt; };   // bit 0-3 format, 4 intensitas, 5 dari kedalaman
layout(set = 0, binding = 0) uniform sampler2D efb;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 hasil;
void main() {
    vec4 c = texture(efb, uv);
    const uint f = fmt & 15u;
    if ((fmt & 32u) != 0u) {
        const uint z = uint(clamp(c.r, 0.0, 1.0) * 16777215.0);
        const vec3 b = vec3((z >> 16) & 255u, (z >> 8) & 255u, z & 255u) / 255.0;    // atas, tengah, bawah
        if (f == 0u) hasil = vec4(floor(b.x * 15.0) / 15.0);
        else if (f == 1u || f == 8u) hasil = vec4(b.x);
        else if (f == 9u) hasil = vec4(b.y);
        else if (f == 10u) hasil = vec4(b.z);
        else if (f == 3u || f == 11u) hasil = vec4(b.yyy, b.x);
        else if (f == 12u) hasil = vec4(b.zzz, b.y);
        else hasil = vec4(b, 1.0);
        return;
    }
    if ((fmt & 16u) != 0u) {
        const float y = dot(c.rgb, vec3(0.257, 0.504, 0.098)) + 16.0 / 255.0;
        if (f == 0u || f == 1u || f == 8u) hasil = vec4(y);
        else hasil = vec4(y, y, y, c.a);
        return;
    }
    if (f == 0u || f == 1u || f == 8u) hasil = c.rrrr;
    else if (f == 2u || f == 3u) hasil = c.rrra;
    else if (f == 4u) hasil = vec4(c.rgb, 1.0);
    else if (f == 7u) hasil = c.aaaa;
    else if (f == 9u) hasil = c.gggg;
    else if (f == 10u) hasil = c.bbbb;
    else if (f == 11u) hasil = c.rrrg;
    else if (f == 12u) hasil = c.gggb;
    else hasil = c;
}
