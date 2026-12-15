#version 330

// Sonda de ojo con profundidad sesgada:
// Se dibuja DESPUES de los splats de la sonda de rejilla con GL_LESS.
// - En cielo/desoclusiones (buffer = 1.0) siempre pasa y escribe depth real.
// - Sobre la misma superficie que un splat, el sesgo hace que gane el splat
//   anclado al mundo (cero natacion).
// - En objetos cercanos que la sonda de rejilla no vio delante de un fondo
//   lejano, el ojo pasa el test y corrige la oclusion.

out vec4 finalColor;

uniform sampler2D eyeTex;
uniform sampler2D eyeDepthTex;
uniform vec2 eyeRes;
uniform vec2 screenRes;
uniform float probeNear;
uniform float probeFar;

void main() {
    vec2 fc = gl_FragCoord.xy;
    int x = clamp(int(fc.x * eyeRes.x / max(screenRes.x, 1.0)), 0, int(eyeRes.x) - 1);
    int y = clamp(int(fc.y * eyeRes.y / max(screenRes.y, 1.0)), 0, int(eyeRes.y) - 1);
    ivec2 p = ivec2(x, y);

    vec3 col = texelFetch(eyeTex, p, 0).rgb;
    float rawD = texelFetch(eyeDepthTex, p, 0).r;

    if (rawD <= 0.00001 || rawD >= 0.99999) {
        // Cielo: pasa solo donde depth == 1.0 y mantiene rawDepth >= 0.99999 para postprocess.fs.
        gl_FragDepth = 0.999995;
    } else {
        float zNdc = rawD * 2.0 - 1.0;
        float linZ = (2.0 * probeNear * probeFar) /
                     max(probeFar + probeNear - zNdc * (probeFar - probeNear), 1e-4);
        float biasedZ = min(probeFar * 0.998, linZ + max(0.35, linZ * 0.06));
        float biasedNdc = ((probeFar + probeNear) - (2.0 * probeNear * probeFar) / biasedZ) /
                          max(probeFar - probeNear, 1e-4);
        gl_FragDepth = clamp(biasedNdc * 0.5 + 0.5, 0.0, 0.99998);
    }

    finalColor = vec4(col, 1.0);
}
