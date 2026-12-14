#version 440

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float gridStrength;
};

layout(binding = 1) uniform sampler2D bg;
layout(binding = 2) uniform sampler2D grid;

void main() {
    vec4 g = texture(grid, qt_TexCoord0);
    float a = clamp(g.a * gridStrength, 0.0, 1.0);
    if (a <= 0.001) {
        fragColor = vec4(0.0);
        return;
    }

    vec3 b = texture(bg, qt_TexCoord0).rgb;
    vec3 gridCol = clamp(g.rgb / max(g.a, 0.001), 0.0, 1.0);

    // Exclusion blend: b + g - 2*b*g (for white overlay, this inverts to 1 - b).
    vec3 excl = b + gridCol - 2.0 * b * gridCol;

    // Guard both RGB dead zones (mid-gray) and isoluminant complementary flips
    // (e.g. vivid magenta/green where 1 - b has almost the same luminance as b).
    float lumBg = dot(b, vec3(0.299, 0.587, 0.114));
    float lumExcl = dot(excl, vec3(0.299, 0.587, 0.114));
    float rgbContrast = length(excl - b);
    float lumContrast = abs(lumExcl - lumBg);

    float guard = min(
        smoothstep(0.08, 0.35, rgbContrast),
        smoothstep(0.10, 0.38, lumContrast)
    );
    if (guard < 1.0) {
        vec3 fallback = lumBg < 0.5 ? vec3(1.0) : vec3(0.0);
        excl = mix(fallback, excl, guard);
    }

    // Premultiplied output so source-over compositing yields mix(b, excl, a).
    fragColor = vec4(excl * a, a) * qt_Opacity;
}
