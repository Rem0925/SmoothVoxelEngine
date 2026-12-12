#version 330

uniform mat4 mvp;         // view_rel * proj (camara centrada en el origen)
uniform vec3 faceOrigin;  // probeOrigin - cameraPos (espacio relativo a camara)
uniform int drawFace;
uniform float probeNear;
uniform float probeFar;
uniform int probeRes;

uniform sampler2D colorTex;
uniform sampler2D depthTex;

flat out vec4 vColor;

const float DEPTH_EPS = 0.99999;
const float EDGE_REL_THRESHOLD = 0.32;
const float PLANAR_TWIST_MAX = 0.06;

vec3 face_dir(int face, vec2 uv) {
    float x = uv.x * 2.0 - 1.0;
    float y = uv.y * 2.0 - 1.0;
    if (face == 0) return vec3( 1.0, -y, -x);   // +X
    if (face == 1) return vec3(-1.0, -y,  x);   // -X
    if (face == 2) return vec3(   x, 1.0,  y);  // +Y
    if (face == 3) return vec3(   x,-1.0, -y);  // -Y
    if (face == 4) return vec3(   x, -y, 1.0);  // +Z
    return vec3(-x, -y, -1.0);                  // -Z
}

float linear_depth(float d) {
    if (d >= DEPTH_EPS) return -1.0;
    float ndc = d * 2.0 - 1.0;
    return (2.0 * probeNear * probeFar) /
           max(probeFar + probeNear - ndc * (probeFar - probeNear), 1e-4);
}

float fetch_lin(ivec2 p, int n) {
    if (p.x < 0 || p.y < 0 || p.x >= n || p.y >= n) return -1.0;
    return linear_depth(texelFetch(depthTex, p, 0).r);
}

// Continuidad proyectiva para una esquina compartida por 4 texeles (a=BL, b=BR, c=TL, d=TR).
// En cualquier superficie plana (incluso suelos lejanos rasantes), 1/z es lineal y la
// media armonica situa la esquina exactamente sobre el plano sin rendijas.
bool quad_continuous(float a, float b, float c, float d, out float corner_z) {
    float zMin = min(min(a, b), min(c, d));
    float zMax = max(max(a, b), max(c, d));
    if (zMin <= 0.0 || (zMax - zMin) >= zMax * EDGE_REL_THRESHOLD) {
        corner_z = -1.0;
        return false;
    }
    float wa = 1.0 / a;
    float wb = 1.0 / b;
    float wc = 1.0 / c;
    float wd = 1.0 / d;
    float wMax = max(max(wa, wb), max(wc, wd));
    if (abs((wa + wd) - (wb + wc)) > wMax * PLANAR_TWIST_MAX) {
        corner_z = -1.0;
        return false;
    }
    corner_z = 4.0 / ((wa + wb) + (wc + wd));
    return true;
}

void main() {
    int n = probeRes;
    int px = gl_InstanceID % n;
    int py = gl_InstanceID / n;

    float zc = linear_depth(texelFetch(depthTex, ivec2(px, py), 0).r);
    if (zc < 0.0) {
        vColor = vec4(0.0);
        gl_Position = vec4(0.0, 0.0, 2.0, 1.0);
        return;
    }

    float nf = float(n);
    vec2 center_uv = (vec2(float(px), float(py)) + 0.5) / nf;

    // Descarte temprano por frustum (evita leer 8 vecinos y color fuera de vista)
    vec3 center_pos = faceOrigin + face_dir(drawFace, center_uv) * zc;
    vec4 center_clip = mvp * vec4(center_pos, 1.0);
    if (center_clip.w <= 0.0 ||
        abs(center_clip.x) > center_clip.w * 1.25 ||
        abs(center_clip.y) > center_clip.w * 1.25) {
        vColor = vec4(0.0);
        gl_Position = vec4(0.0, 0.0, 2.0, 1.0);
        return;
    }

    vec2 corner;
    if (gl_VertexID == 0)      corner = vec2(-1.0, -1.0);
    else if (gl_VertexID == 1) corner = vec2( 1.0, -1.0);
    else if (gl_VertexID == 2) corner = vec2( 1.0,  1.0);
    else if (gl_VertexID == 3) corner = vec2(-1.0, -1.0);
    else if (gl_VertexID == 4) corner = vec2( 1.0,  1.0);
    else                       corner = vec2(-1.0,  1.0);

    float z00 = fetch_lin(ivec2(px - 1, py - 1), n);
    float z10 = fetch_lin(ivec2(px,     py - 1), n);
    float z20 = fetch_lin(ivec2(px + 1, py - 1), n);
    float z01 = fetch_lin(ivec2(px - 1, py    ), n);
    float z21 = fetch_lin(ivec2(px + 1, py    ), n);
    float z02 = fetch_lin(ivec2(px - 1, py + 1), n);
    float z12 = fetch_lin(ivec2(px,     py + 1), n);
    float z22 = fetch_lin(ivec2(px + 1, py + 1), n);

    float zA, zB, zC, zD;
    bool all_shared =
        quad_continuous(z00, z10, z01, zc,  zA) &&
        quad_continuous(z10, z20, zc,  z21, zB) &&
        quad_continuous(z01, zc,  z02, z12, zC) &&
        quad_continuous(zc,  z21, z12, z22, zD);

    vec2 uv;
    float corner_z = zc;
    if (all_shared) {
        int vx = px + ((corner.x > 0.0) ? 1 : 0);
        int vy = py + ((corner.y > 0.0) ? 1 : 0);
        uv = vec2(float(vx), float(vy)) / nf;
        if (corner.x < 0.0) corner_z = (corner.y < 0.0) ? zA : zC;
        else                corner_z = (corner.y < 0.0) ? zB : zD;
    } else {
        float half_texel = 0.5 / nf;
        // En el borde de una cara del cubemap no hay vecinos fuera: se usa un
        // solape mayor cerca de la camara para no dejar lineas de 1 pixel en la costura.
        bool face_border = (px == 0 || py == 0 || px == n - 1 || py == n - 1);
        float seam_pad = mix(1.35, 1.06, clamp(zc / 48.0, 0.0, 1.0));
        float pad = half_texel * (face_border ? seam_pad : 1.06);
        uv = center_uv + corner * pad;
    }

    vec3 rel_pos = faceOrigin + face_dir(drawFace, uv) * corner_z;
    vec4 clip = mvp * vec4(rel_pos, 1.0);

    if (!all_shared) {
        uint tid = uint(drawFace * (n * n) + py * n + px);
        uint h = (tid * 2654435761u) >> 24u;
        clip.z += (float(h) / 255.0) * 3.0e-7 * clip.w;
    }

    gl_Position = clip;
    vColor = texelFetch(colorTex, ivec2(px, py), 0);
}
