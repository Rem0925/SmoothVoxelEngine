#version 330

flat in vec4 vColor;
flat in float vEdgeShift;
flat in ivec2 vTexelCoord;
out vec4 finalColor;

uniform int probeKind;   // 0 = sonda anterior, 1 = sonda actual, 2 = ojo (cubemap desoclusion)
uniform float fadeT;     // 0 = solo anterior, 1 = solo actual
uniform int bayerScale;  // tamano de bloque en pixeles de pantalla (evita mixels)
uniform sampler2D paletteLut;

// Crossfade espacial 4x4 solo para la transicion rapida entre sondas al caminar.
float bayer4(ivec2 p) {
    int x = p.x & 3;
    int y = p.y & 3;
    int idx = y * 4 + x;
    const float b[16] = float[16](
         0.5 / 16.0,  8.5 / 16.0,  2.5 / 16.0, 10.5 / 16.0,
        12.5 / 16.0,  4.5 / 16.0, 14.5 / 16.0,  6.5 / 16.0,
         3.5 / 16.0, 11.5 / 16.0,  1.5 / 16.0,  9.5 / 16.0,
        15.5 / 16.0,  7.5 / 16.0, 13.5 / 16.0,  5.5 / 16.0
    );
    return b[idx];
}

vec3 srgb_to_linear(vec3 c) {
    c = clamp(c, 0.0, 1.0);
    vec3 lo = c / 12.92;
    vec3 hi = pow((c + 0.055) / 1.055, vec3(2.4));
    return mix(hi, lo, vec3(lessThanEqual(c, vec3(0.04045))));
}

vec3 linear_to_srgb(vec3 c) {
    c = max(c, vec3(0.0));
    vec3 lo = c * 12.92;
    vec3 hi = 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055;
    return clamp(mix(hi, lo, vec3(lessThanEqual(c, vec3(0.0031308)))), 0.0, 1.0);
}

vec3 linear_to_oklab(vec3 c) {
    float l = 0.4122214708 * c.r + 0.5363325363 * c.g + 0.0514459929 * c.b;
    float m = 0.2119034982 * c.r + 0.6806995451 * c.g + 0.1073969566 * c.b;
    float s = 0.0883024619 * c.r + 0.2817188376 * c.g + 0.6299787005 * c.b;
    vec3 lms = vec3(l, m, s);
    vec3 cbrt = sign(lms) * pow(max(abs(lms), vec3(1e-7)), vec3(1.0 / 3.0));
    return vec3(
        0.2104542553 * cbrt.x + 0.7936177850 * cbrt.y - 0.0040720468 * cbrt.z,
        1.9779984951 * cbrt.x - 2.4285922050 * cbrt.y + 0.4505937099 * cbrt.z,
        0.0259040371 * cbrt.x + 0.7827717662 * cbrt.y - 0.8086757660 * cbrt.z
    );
}

vec3 oklab_to_linear(vec3 lab) {
    float l_ = lab.x + 0.3963377774 * lab.y + 0.2158037573 * lab.z;
    float m_ = lab.x - 0.1055613458 * lab.y - 0.0638541728 * lab.z;
    float s_ = lab.x - 0.0894841775 * lab.y - 1.2914855480 * lab.z;
    float l = l_ * l_ * l_;
    float m = m_ * m_ * m_;
    float s = s_ * s_ * s_;
    return vec3(
        +4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
        -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
        -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s
    );
}

vec3 sample_palette(vec3 rgb) {
    vec3 c = clamp(rgb, 0.0, 1.0) * 63.0;
    int r = clamp(int(c.r + 0.5), 0, 63);
    int g = clamp(int(c.g + 0.5), 0, 63);
    int b = clamp(int(c.b + 0.5), 0, 63);
    int tileX = b & 7;
    int tileY = b >> 3;
    return texelFetch(paletteLut, ivec2(tileX * 64 + r, tileY * 64 + g), 0).rgb;
}

void main() {
    if (probeKind == 0) {
        if (fadeT >= 0.9999) discard;
        ivec2 cell = ivec2(gl_FragCoord.xy) / max(bayerScale, 1);
        if (bayer4(cell) < fadeT) discard;
    } else if (probeKind == 1 && fadeT < 0.9999) {
        ivec2 cell = ivec2(gl_FragCoord.xy) / max(bayerScale, 1);
        if (bayer4(cell) >= fadeT) discard;
    }

    vec3 lab = linear_to_oklab(srgb_to_linear(vColor.rgb));

    // Siluetas tenyidas proporcionales: sombra fria sutil en bordes sin destruir contraste
    if (vEdgeShift < 0.0) {
        float k = clamp(-vEdgeShift / 0.115, 0.0, 1.0);
        lab.x = max(0.11, lab.x * mix(1.0, 0.66, k));
        lab.z -= 0.008 * k;
    } else if (vEdgeShift > 0.0) {
        float k = clamp(vEdgeShift / 0.045, 0.0, 1.0);
        lab.x = min(0.98, lab.x + 0.036 * k);
    }

    vec3 shadedRgb = linear_to_srgb(oklab_to_linear(lab));
    vec3 palRgb = sample_palette(shadedRgb);
    float qLuma = dot(shadedRgb, vec3(0.2126, 0.7152, 0.0722));
    // Punto medio: armoniza tonos iluminados hacia la paleta de 128 colores (40%)
    // y reduce el snap en oscuridad/noche para mantener detalles nocturnos nitidos.
    float snapW = 0.40 * smoothstep(0.10, 0.42, qLuma);
    finalColor = vec4(mix(shadedRgb, palRgb, snapW), 1.0);
}
