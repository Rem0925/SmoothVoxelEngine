#version 330

// Splat de texeles de una cara de la sonda cubica (1 draw call por cara visible).
// - Esquinas compartidas con orden canonico (p00, p10, p01, p11): los 4 quads
//   continuos producen exactamente la misma posicion -> 0 rendijas, 0 solape.
// - Expansion direccional en siluetas: el fondo se expande detras del primer
//   plano para tapar desoclusiones; el primer plano se mantiene nitido.

uniform mat4 mvp;
uniform vec3 faceOrigin;
uniform int drawFace;
uniform float probeNear;
uniform float probeFar;
uniform int probeRes;
uniform float expansion;

uniform sampler2D colorTex;
uniform sampler2D depthTex;

flat out vec4 vColor;

const float DEPTH_EPS = 0.99999;
const float EDGE_REL_THRESHOLD = 0.22;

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

bool similar_depth(float a, float b) {
    if (a <= 0.0 || b <= 0.0) return false;
    return abs(a - b) / max(a, b) < EDGE_REL_THRESHOLD;
}

float linear_depth_at(ivec2 p, int n, out bool valid) {
    valid = (p.x >= 0 && p.y >= 0 && p.x < n && p.y < n);
    if (!valid) return -1.0;
    return linear_depth(texelFetch(depthTex, p, 0).r);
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

    vec2 corner;
    if (gl_VertexID == 0)      corner = vec2(-1.0, -1.0);
    else if (gl_VertexID == 1) corner = vec2( 1.0, -1.0);
    else if (gl_VertexID == 2) corner = vec2( 1.0,  1.0);
    else if (gl_VertexID == 3) corner = vec2(-1.0, -1.0);
    else if (gl_VertexID == 4) corner = vec2( 1.0,  1.0);
    else                       corner = vec2(-1.0,  1.0);

    float nf = float(n);
    int ox = (corner.x < 0.0) ? -1 : 1;
    int oy = (corner.y < 0.0) ? -1 : 1;
    int vx = px + ((corner.x > 0.0) ? 1 : 0);
    int vy = py + ((corner.y > 0.0) ? 1 : 0);

    bool shared_corner = false;
    float corner_z = zc;

    // Verificacion canonica sobre los 4 texeles que comparten el vertice (vx, vy).
    if (vx > 0 && vx < n && vy > 0 && vy < n) {
        float z00 = linear_depth(texelFetch(depthTex, ivec2(vx - 1, vy - 1), 0).r);
        float z10 = linear_depth(texelFetch(depthTex, ivec2(vx,     vy - 1), 0).r);
        float z01 = linear_depth(texelFetch(depthTex, ivec2(vx - 1, vy    ), 0).r);
        float z11 = linear_depth(texelFetch(depthTex, ivec2(vx,     vy    ), 0).r);
        float zMin = min(min(z00, z10), min(z01, z11));
        float zMax = max(max(z00, z10), max(z01, z11));
        if (zMin > 0.0 && (zMax - zMin) / zMax < EDGE_REL_THRESHOLD) {
            shared_corner = true;
            corner_z = 0.25 * ((z00 + z10) + (z01 + z11));
        }
    }

    vec2 uv;
    if (shared_corner) {
        uv = vec2(float(vx), float(vy)) / nf;
    } else {
        float half_texel = 0.5 / nf;
        float expand_fg = half_texel * 1.06;          // silueta en primer plano (nitida)
        float expand_bg = half_texel + expansion / nf; // fondo detras de silueta (tapa desoclusion)
        float expand_border = half_texel * 1.35;       // costura entre caras del cubo

        bool vX, vY;
        float zX = linear_depth_at(ivec2(px + ox, py), n, vX);
        float zY = linear_depth_at(ivec2(px, py + oy), n, vY);

        float hsX;
        if (!vX) hsX = expand_border;
        else if (similar_depth(zc, zX)) hsX = half_texel * 1.04;
        else if (zX > 0.0 && zX < zc) hsX = expand_bg;
        else hsX = expand_fg;

        float hsY;
        if (!vY) hsY = expand_border;
        else if (similar_depth(zc, zY)) hsY = half_texel * 1.04;
        else if (zY > 0.0 && zY < zc) hsY = expand_bg;
        else hsY = expand_fg;

        vec2 center_uv = (vec2(float(px), float(py)) + 0.5) / nf;
        uv = center_uv + vec2(corner.x * hsX, corner.y * hsY);
    }

    vec3 dir = face_dir(drawFace, uv);
    vec3 world_pos = faceOrigin + dir * corner_z;
    vec4 clip = mvp * vec4(world_pos, 1.0);

    // Micro-sesgo solo en vertices no compartidos para desempatar siluetas solapadas
    // sin romper la coincidencia exacta de las esquinas continuas.
    if (!shared_corner) {
        uint tid = uint(drawFace * (n * n) + py * n + px);
        uint h = (tid * 2654435761u) >> 24u;
        clip.z += (float(h) / 255.0) * 5.0e-7 * clip.w;
    }

    gl_Position = clip;
    vColor = texelFetch(colorTex, ivec2(px, py), 0);
}
