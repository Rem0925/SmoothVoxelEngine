#version 330

// Fondo reproyectado desde la cubemap de la sonda.
// Para cada pixel se reconstruye el rayo de vision y se muestrea la cara
// correspondiente de la sonda. Esto sustituye al splat de texeles de cielo:
// los huecos entre siluetas los rellena el color que la sonda vio en esa
// direccion (cielo o continuacion del objeto), sin halos.

in vec2 vNdc;
out vec4 finalColor;

uniform mat4 invViewProj;
uniform vec3 cameraPos;
uniform int probeRes;

uniform sampler2D colorTex0;
uniform sampler2D colorTex1;
uniform sampler2D colorTex2;
uniform sampler2D colorTex3;
uniform sampler2D colorTex4;
uniform sampler2D colorTex5;
uniform sampler2D paletteLut;

vec4 read_color(int face, ivec2 p) {
    if (face == 0) return texelFetch(colorTex0, p, 0);
    if (face == 1) return texelFetch(colorTex1, p, 0);
    if (face == 2) return texelFetch(colorTex2, p, 0);
    if (face == 3) return texelFetch(colorTex3, p, 0);
    if (face == 4) return texelFetch(colorTex4, p, 0);
    return texelFetch(colorTex5, p, 0);
}

// Misma convencion de caras que pixelart_splat.vs / la captura GL.
vec3 dir_to_face_uv(vec3 dir) {
    vec3 a = abs(dir);
    float face;
    float u;
    float v;
    if (a.x >= a.y && a.x >= a.z) {
        if (dir.x > 0.0) { face = 0.0; u = -dir.z / a.x; v = -dir.y / a.x; }
        else             { face = 1.0; u =  dir.z / a.x; v = -dir.y / a.x; }
    } else if (a.y >= a.x && a.y >= a.z) {
        if (dir.y > 0.0) { face = 2.0; u = dir.x / a.y; v =  dir.z / a.y; }
        else             { face = 3.0; u = dir.x / a.y; v = -dir.z / a.y; }
    } else {
        if (dir.z > 0.0) { face = 4.0; u =  dir.x / a.z; v = -dir.y / a.z; }
        else             { face = 5.0; u = -dir.x / a.z; v = -dir.y / a.z; }
    }
    return vec3(face, u * 0.5 + 0.5, v * 0.5 + 0.5);
}

float bayer4(ivec2 p) {
    int x = p.x & 3;
    int y = p.y & 3;
    const float b[16] = float[16](
         0.5 / 16.0,  8.5 / 16.0,  2.5 / 16.0, 10.5 / 16.0,
        12.5 / 16.0,  4.5 / 16.0, 14.5 / 16.0,  6.5 / 16.0,
         3.5 / 16.0, 11.5 / 16.0,  1.5 / 16.0,  9.5 / 16.0,
        15.5 / 16.0,  7.5 / 16.0, 13.5 / 16.0,  5.5 / 16.0
    );
    return b[y * 4 + x];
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
    // Punto del plano lejano para este pixel; el rayo va de la camara a el.
    vec4 farPoint = invViewProj * vec4(vNdc, 1.0, 1.0);
    vec3 ray = normalize(farPoint.xyz / farPoint.w - cameraPos);

    vec3 fuv = dir_to_face_uv(ray);
    int face = int(fuv.x + 0.5);
    int n = probeRes;
    int px = clamp(int(fuv.y * float(n)), 0, n - 1);
    int py = clamp(int(fuv.z * float(n)), 0, n - 1);

    vec4 c = read_color(face, ivec2(px, py));
    // Cielo y fondo limpios con la misma paleta curada (sin dithering Bayer en el cielo)
    finalColor = vec4(sample_palette(c.rgb), 1.0);
}
