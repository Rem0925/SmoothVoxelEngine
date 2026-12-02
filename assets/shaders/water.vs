#version 330

// Compact 28-byte interleaved water vertex layout
layout(location = 0) in vec3 vertexPosition;
layout(location = 1) in vec2 vertexTexCoord;
layout(location = 2) in vec4 vertexNormal;    // GL_BYTE normalized xyz
layout(location = 3) in vec4 vertexColor;     // r,g=flow, b=isFlowing, a=shoreDist encoded [-0.45..+1.35]
layout(location = 5) in vec4 vertexTexCoord2; // GL_UNSIGNED_BYTE normalized: x=sun, y=block, z=waterDepth [0..3.5m], w=openness

uniform mat4 mvp;
uniform vec3 cameraPos;
uniform float time;

out vec2 fragTexCoord;
out vec4 fragLight;
out vec3 fragNormal;
out vec4 fragColor;
out vec3 fragPosition;
out float viewDist;
out float fragIsLava;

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
    fragTexCoord = vertexTexCoord;
    fragLight = vertexTexCoord2;
    fragNormal = normalize(vertexNormal.xyz);
    fragColor = vertexColor;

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

    // a=0.25 -> shoreDist=0.0m, a=0.48 -> ~0.41m: mantener la orilla 100% pegada a la tierra
    float shoreMask = smoothstep(0.25, 0.48, vertexColor.a);
    float upMask = clamp(abs(vertexNormal.y), 0.0, 1.0);
    animatedPos.y += wave * waveAmp * shoreMask * upMask;

    fragIsLava = isLava;
    fragPosition = animatedPos;
    viewDist = length(fragPosition - cameraPos);
    gl_Position = mvp * vec4(animatedPos, 1.0);
}
