#version 330

// Minimal depth-prepass vertex shader matching compact 28-byte water layout (0 out varyings)
layout(location = 0) in vec3 vertexPosition;
layout(location = 2) in vec4 vertexNormal;
layout(location = 3) in vec4 vertexColor;

uniform mat4 mvp;
uniform float time;

float waveHash(vec2 p) {
    vec2 p2 = fract(p * vec2(0.3183099, 0.3678794));
    p2 += dot(p2, p2.yx + 19.19);
    return fract((p2.x + p2.y) * p2.x);
}

float waveNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = waveHash(i);
    float b = waveHash(i + vec2(1.0, 0.0));
    float c = waveHash(i + vec2(0.0, 1.0));
    float d = waveHash(i + vec2(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

void main()
{
    vec3 animatedPos = vertexPosition;

    float isLava = step(0.5, vertexNormal.w);
    float waveSpeed = mix(1.0, 0.32, isLava);
    float waveAmp = mix(0.020, 0.012, isLava);
    float t = time * waveSpeed;

    vec2 wp = animatedPos.xz;
    const mat2 rot = mat2(0.80, -0.60, 0.60, 0.80);
    float n1 = waveNoise(wp * 0.16 + vec2(t * 0.18, -t * 0.14));
    float n2 = waveNoise((rot * wp) * 0.31 + vec2(-t * 0.24, t * 0.17) + vec2(11.3, 7.7));
    float wave = ((n1 + n2) - 1.0);

    float shoreMask = smoothstep(0.25, 0.48, vertexColor.a);
    float upMask = clamp(abs(vertexNormal.y), 0.0, 1.0);
    animatedPos.y += wave * waveAmp * shoreMask * upMask;

    gl_Position = mvp * vec4(animatedPos, 1.0);
}
