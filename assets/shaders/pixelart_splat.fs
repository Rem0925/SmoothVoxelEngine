#version 330

flat in vec4 vColor;
out vec4 finalColor;

uniform int probeKind;   // 0 = sonda anterior, 1 = sonda actual
uniform float fadeT;     // 0 = solo anterior, 1 = solo actual
uniform int bayerScale;  // tamano de bloque en pixeles de pantalla (evita mixels)

// Crossfade espacial 4x4 estilo Bayer alineado al tamano aproximado del texel.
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

void main() {
    if (fadeT < 0.9999) {
        ivec2 cell = ivec2(gl_FragCoord.xy) / max(bayerScale, 1);
        float thresh = bayer4(cell);
        if (probeKind == 1) {
            if (thresh >= fadeT) discard;
        } else {
            if (thresh < fadeT) discard;
        }
    } else if (probeKind == 0) {
        discard;
    }

    finalColor = vec4(vColor.rgb, 1.0);
}
