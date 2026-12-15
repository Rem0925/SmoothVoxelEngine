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
const float PLANAR_TWIST_MAX = 0.045;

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
    float maxJump = min(0.40 + zMin * 0.055, 1.65);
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

float eval_sil_neighbor(float zc, float z_nb, float z_opp, bool nb_ok, bool opp_ok,
                        float silThresh, float effSilThresh, float silStrength,
                        float groundSilScale, float skySilScale) {
    if (!nb_ok) return 0.0;
    if (z_nb < 0.0) return silStrength * skySilScale;
    float z_pred = zc;
    if (opp_ok && z_opp > 0.0) {
        float w_pred = (2.0 / zc) - (1.0 / z_opp);
        z_pred = (w_pred > 1e-4) ? (1.0 / w_pred) : 1e6;
    }
    if ((z_nb - zc) > effSilThresh && (z_nb - max(zc, z_pred)) > silThresh) {
        return silStrength * groundSilScale;
    }
    return 0.0;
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
    float ndotv = abs(dot(surfN, viewDir));

    vec2 uv;
    if (this_shared) {
        int vx = px + ((corner.x > 0.0) ? 1 : 0);
        int vy = py + ((corner.y > 0.0) ? 1 : 0);
        uv = vec2(float(vx), float(vy)) / nf;
    } else {
        float half_texel = 0.5 / nf;
        float grazing = 1.0 + (1.0 - smoothstep(0.15, 0.70, ndotv)) * 0.36;
        bool face_border = (px == 0 || py == 0 || px == n - 1 || py == n - 1);
        float seam_pad = mix(1.38, 1.12, clamp(zc / 48.0, 0.0, 1.0));
        float pad = half_texel * (face_border ? seam_pad : (1.15 * grazing));
        uv = center_uv + corner * pad;
    }

    // Desempate fisico determinista en profundidad lineal para quads no compartidos
    // y bordes de cara de cubemap: evita z-fighting a cualquier distancia sin romper oclusion.
    float eff_z = corner_z;
    if (!all_shared) {
        uint tid = uint(drawFace * (n * n) + py * n + px);
        uint h = (tid * 2654435761u) >> 24u;
        eff_z += (float(h) / 255.0) * (0.0025 + corner_z * 0.0008);
    }

    vec3 rel_pos = faceOrigin + face_dir(drawFace, uv) * eff_z;
    vec4 clip = mvp * vec4(rel_pos, 1.0);

    if (probeKind == 2) {
        float eye_bias = max(0.24, eff_z * 0.045);
        vec3 biased_pos = faceOrigin + face_dir(drawFace, uv) * (eff_z + eye_bias);
        vec4 biased_clip = mvp * vec4(biased_pos, 1.0);
        clip.z = min(biased_clip.z, 0.99994 * clip.w);
    }

    float silThresh = min(0.42 + zc * 0.052, 1.65);
    float silStrength = mix(-0.105, -0.035, clamp((zc - 14.0) / 48.0, 0.0, 1.0));
    float slopeStep = (zc * (2.0 / nf)) / max(ndotv, 0.12);
    float effSilThresh = max(silThresh, slopeStep * 2.6);

    // Atenuacion en terreno horizontal/suave a angulo rasante: evita que en colinas
    // de pasto el contorno se desplace por el suelo como una sombra falsa al caminar,
    // manteniendo siluetas nitidas en paredes, arboles, pasto alto, bloques y cielo.
    float horizGround = smoothstep(0.48, 0.78, abs(surfN.y));
    float grazingFloor = horizGround * (1.0 - smoothstep(0.14, 0.44, ndotv));
    float groundSilScale = 1.0 - grazingFloor;
    float skySilScale = 1.0 - grazingFloor * 0.55;

    float edgeShift = 0.0;
    edgeShift = min(edgeShift, eval_sil_neighbor(zc, z01, z21, px > 0,     px < n - 1, silThresh, effSilThresh, silStrength, groundSilScale, skySilScale));
    edgeShift = min(edgeShift, eval_sil_neighbor(zc, z21, z01, px < n - 1, px > 0,     silThresh, effSilThresh, silStrength, groundSilScale, skySilScale));
    edgeShift = min(edgeShift, eval_sil_neighbor(zc, z10, z12, py > 0,     py < n - 1, silThresh, effSilThresh, silStrength, groundSilScale, skySilScale));
    edgeShift = min(edgeShift, eval_sil_neighbor(zc, z12, z10, py < n - 1, py > 0,     silThresh, effSilThresh, silStrength, groundSilScale, skySilScale));

    // Pliegues concavos / resaltado convexo de aristas segun curvatura proyectiva 1/z
    // (atenuado en suelo horizontal para no pintar bandas falsas en colinas suaves).
    if (zc < 32.0) {
        float wC = 1.0 / zc;
        float distAtt = (1.0 - smoothstep(12.0, 32.0, zc)) * (1.0 - horizGround * 0.90);
        if (distAtt > 0.02) {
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
            if (maxCurv > 0.032) {
                edgeShift = min(edgeShift, -0.055 * distAtt);
            } else if (edgeShift == 0.0 && minCurv < -0.032) {
                float sunLight = smoothstep(0.05, 0.70, dot(surfN, normalize(sunDirWorld)));
                edgeShift = 0.045 * distAtt * mix(0.35, 1.0, sunLight);
            }
        }
    }

    gl_Position = clip;
    vColor = texelFetch(colorTex, ivec2(px, py), 0);
    vEdgeShift = edgeShift;
    vTexelCoord = ivec2(drawFace * n + px, py);
}
