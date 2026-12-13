#version 330

uniform mat4 mvp;         // view_rel * proj (camara centrada en el origen)
uniform vec3 faceOrigin;  // probeOrigin - cameraPos (espacio relativo a camara)
uniform int drawFace;
uniform float probeNear;
uniform float probeFar;
uniform int probeRes;
uniform int probeKind;    // 0 = sonda anterior, 1 = sonda actual, 2 = ojo (cubemap desoclusion)
uniform vec3 sunDirWorld;

uniform sampler2D colorTex;
uniform sampler2D depthTex;

flat out vec4 vColor;
flat out float vEdgeShift;
flat out ivec2 vTexelCoord;

const float DEPTH_EPS = 0.99999;
const float PLANAR_TWIST_MAX = 0.022;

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
    float maxJump = min(0.32 + zMin * 0.042, 1.35);
    if (zMin <= 0.0 || (zMax - zMin) > maxJump) {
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
        vEdgeShift = 0.0;
        vTexelCoord = ivec2(0);
        gl_Position = vec4(0.0, 0.0, 2.0, 1.0);
        return;
    }

    float nf = float(n);
    vec2 center_uv = (vec2(float(px), float(py)) + 0.5) / nf;

    // Descarte temprano por frustum (evita leer 8 vecinos y color fuera de vista)
    vec3 dir_c = face_dir(drawFace, center_uv);
    vec3 center_pos = faceOrigin + dir_c * zc;
    vec4 center_clip = mvp * vec4(center_pos, 1.0);
    if (center_clip.w <= 0.0 ||
        abs(center_clip.x) > center_clip.w * 1.25 ||
        abs(center_clip.y) > center_clip.w * 1.25) {
        vColor = vec4(0.0);
        vEdgeShift = 0.0;
        vTexelCoord = ivec2(0);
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
    bool okA = quad_continuous(z00, z10, z01, zc,  zA);
    bool okB = quad_continuous(z10, z20, zc,  z21, zB);
    bool okC = quad_continuous(z01, zc,  z02, z12, zC);
    bool okD = quad_continuous(zc,  z21, z12, z22, zD);
    bool all_shared = okA && okB && okC && okD;

    bool this_shared = false;
    float corner_z = zc;
    if (corner.x < 0.0) {
        if (corner.y < 0.0) { this_shared = okA; if (okA) corner_z = zA; }
        else                { this_shared = okC; if (okC) corner_z = zC; }
    } else {
        if (corner.y < 0.0) { this_shared = okB; if (okB) corner_z = zB; }
        else                { this_shared = okD; if (okD) corner_z = zD; }
    }

    // Estimacion de normal local y deteccion de silueta/pliegue en el espacio de la cubemap
    vec3 dx_v = vec3(0.0);
    float bestDx = 1e9;
    if (px < n - 1 && z21 > 0.0) {
        float d = abs(z21 - zc);
        bestDx = d;
        dx_v = face_dir(drawFace, (vec2(float(px + 1), float(py)) + 0.5) / nf) * z21 - dir_c * zc;
    }
    if (px > 0 && z01 > 0.0 && abs(zc - z01) < bestDx) {
        dx_v = dir_c * zc - face_dir(drawFace, (vec2(float(px - 1), float(py)) + 0.5) / nf) * z01;
    }

    vec3 dy_v = vec3(0.0);
    float bestDy = 1e9;
    if (py < n - 1 && z12 > 0.0) {
        float d = abs(z12 - zc);
        bestDy = d;
        dy_v = face_dir(drawFace, (vec2(float(px), float(py + 1)) + 0.5) / nf) * z12 - dir_c * zc;
    }
    if (py > 0 && z10 > 0.0 && abs(zc - z10) < bestDy) {
        dy_v = dir_c * zc - face_dir(drawFace, (vec2(float(px), float(py - 1)) + 0.5) / nf) * z10;
    }

    vec3 viewDir = normalize(center_pos);
    vec3 surfN = -viewDir;
    vec3 cr = cross(dx_v, dy_v);
    float crLen = length(cr);
    if (crLen > 1e-6) {
        surfN = cr / crLen;
        if (dot(surfN, center_pos) > 0.0) surfN = -surfN;
    }

    vec2 uv;
    if (this_shared) {
        int vx = px + ((corner.x > 0.0) ? 1 : 0);
        int vy = py + ((corner.y > 0.0) ? 1 : 0);
        uv = vec2(float(vx), float(vy)) / nf;
    } else {
        float half_texel = 0.5 / nf;
        float ndotv = abs(dot(surfN, viewDir));
        float grazing = 1.0 + (1.0 - smoothstep(0.15, 0.70, ndotv)) * 0.34;
        bool face_border = (px == 0 || py == 0 || px == n - 1 || py == n - 1);
        float seam_pad = mix(1.36, 1.08, clamp(zc / 48.0, 0.0, 1.0));
        float pad = half_texel * (face_border ? seam_pad : (1.08 * grazing));
        uv = center_uv + corner * pad;
    }

    vec3 rel_pos = faceOrigin + face_dir(drawFace, uv) * corner_z;
    vec4 clip = mvp * vec4(rel_pos, 1.0);

    if (probeKind == 2) {
        float eye_bias = max(0.24, corner_z * 0.045);
        vec3 biased_pos = faceOrigin + face_dir(drawFace, uv) * (corner_z + eye_bias);
        vec4 biased_clip = mvp * vec4(biased_pos, 1.0);
        clip.z = min(biased_clip.z, 0.99994 * clip.w);
    }

    if (!all_shared) {
        uint tid = uint(drawFace * (n * n) + py * n + px);
        uint h = (tid * 2654435761u) >> 24u;
        clip.z += (float(h) / 255.0) * 3.0e-7 * clip.w;
    }

    float silThresh = min(0.32 + zc * 0.042, 1.35);
    float silStrength = mix(-0.115, -0.04, clamp((zc - 16.0) / 52.0, 0.0, 1.0));
    float edgeShift = 0.0;

    if (px > 0 && (z01 < 0.0 || (z01 - zc) > silThresh)) edgeShift = min(edgeShift, silStrength);
    if (px < n - 1 && (z21 < 0.0 || (z21 - zc) > silThresh)) edgeShift = min(edgeShift, silStrength);
    if (py > 0 && (z10 < 0.0 || (z10 - zc) > silThresh)) edgeShift = min(edgeShift, silStrength);
    if (py < n - 1 && (z12 < 0.0 || (z12 - zc) > silThresh)) edgeShift = min(edgeShift, silStrength);

    // Pliegues concavos / resaltado convexo de aristas segun curvatura proyectiva 1/z
    if (zc < 36.0) {
        float wC = 1.0 / zc;
        float distAtt = 1.0 - smoothstep(14.0, 36.0, zc);
        float maxCurv = 0.0;
        float minCurv = 0.0;
        if (px > 0 && px < n - 1 && z01 > 0.0 && z21 > 0.0 &&
            abs(z01 - zc) <= silThresh && abs(z21 - zc) <= silThresh) {
            float rel = ((0.5 / z01 + 0.5 / z21) - wC) / wC;
            maxCurv = max(maxCurv, rel);
            minCurv = min(minCurv, rel);
        }
        if (py > 0 && py < n - 1 && z10 > 0.0 && z12 > 0.0 &&
            abs(z10 - zc) <= silThresh && abs(z12 - zc) <= silThresh) {
            float rel = ((0.5 / z10 + 0.5 / z12) - wC) / wC;
            maxCurv = max(maxCurv, rel);
            minCurv = min(minCurv, rel);
        }
        if (maxCurv > 0.009) {
            edgeShift = min(edgeShift, -0.055 * distAtt);
        } else if (edgeShift == 0.0 && minCurv < -0.009) {
            float sunLight = smoothstep(0.05, 0.70, dot(surfN, normalize(sunDirWorld)));
            edgeShift = 0.045 * distAtt * mix(0.35, 1.0, sunLight);
        }
    }

    gl_Position = clip;
    vColor = texelFetch(colorTex, ivec2(px, py), 0);
    vEdgeShift = edgeShift;
    vTexelCoord = ivec2(drawFace * n + px, py);
}
