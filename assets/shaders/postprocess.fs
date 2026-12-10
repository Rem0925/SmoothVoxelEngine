#version 330

in vec2 fragTexCoord;
in vec4 fragColor;

uniform sampler2D texture0;
uniform sampler2D depthTex;
uniform vec4 colDiffuse;
uniform vec2 resolution;
uniform float time;
uniform int fluidState;         // 0 = aire, 1 = agua, 2 = lava
uniform float dayFactor;        // 0 = noche, 1 = dia
uniform float lowHealthFactor;  // 0..1 pulso de poca vida
uniform float hurtFactor;       // 0..1 destello al recibir dano
uniform float nearPlane;
uniform float farPlane;
uniform vec2 sunUv;
uniform float sunVisibility;
uniform float rainFactor;
uniform float vignetteStrength;
uniform int pixelArtMode;       // 1 = texel splatting: reparar rendijas de 1-2 px

out vec4 finalColor;

float linearDepth(float d) {
    float zNdc = d * 2.0 - 1.0;
    float nearP = max(nearPlane, 0.01);
    float farP = max(farPlane, nearP + 1.0);
    return (2.0 * nearP * farP) / max(farP + nearP - zNdc * (farP - nearP), 1e-4);
}

vec3 reinhardJodie(vec3 v) {
    float l = dot(v, vec3(0.2126, 0.7152, 0.0722));
    vec3 tv = v / (1.0 + v);
    return mix(v / (1.0 + l), tv, tv);
}

void main() {
    vec2 res = max(resolution, vec2(1.0));
    vec2 invRes = 1.0 / res;
    vec2 uv = fragTexCoord;

    // 1. Distorsion optica sutil bajo agua o lava
    if (fluidState == 1) {
        uv.x += sin(uv.y * 22.0 + time * 3.1) * 0.0028;
        uv.y += cos(uv.x * 18.0 + time * 2.4) * 0.0020;
    } else if (fluidState == 2) {
        uv.x += sin(uv.y * 34.0 + time * 6.5) * 0.0040;
        uv.y += cos(uv.x * 26.0 + time * 5.2) * 0.0032;
    }
    uv = clamp(uv, vec2(0.001), vec2(0.999));

    vec3 col = texture(texture0, uv).rgb;
    float rawDepth = texture(depthTex, uv).r;
    const float SKY_DEPTH = 0.99999;
    bool isSky = (rawDepth >= SKY_DEPTH);

    // 1b. Reparacion estricta de rendijas de 1 px (solo util si la sonda de ojo
    // esta apagada): exige vecinos solidos en LADOS OPUESTOS para no engrosar
    // nunca las siluetas reales contra el cielo.
    if (pixelArtMode == 1 && isSky) {
        vec2 uvL = clamp(uv + vec2(-invRes.x, 0.0), vec2(0.001), vec2(0.999));
        vec2 uvR = clamp(uv + vec2( invRes.x, 0.0), vec2(0.001), vec2(0.999));
        vec2 uvT = clamp(uv + vec2(0.0,  invRes.y), vec2(0.001), vec2(0.999));
        vec2 uvB = clamp(uv + vec2(0.0, -invRes.y), vec2(0.001), vec2(0.999));
        float dL = texture(depthTex, uvL).r;
        float dR = texture(depthTex, uvR).r;
        float dT = texture(depthTex, uvT).r;
        float dB = texture(depthTex, uvB).r;

        bool pairH = (dL < SKY_DEPTH) && (dR < SKY_DEPTH);
        bool pairV = (dT < SKY_DEPTH) && (dB < SKY_DEPTH);
        if (pairH || pairV) {
            float zbest = 2.0;
            vec2 uvbest = uv;
            if (pairH && dL < zbest) { zbest = dL; uvbest = uvL; }
            if (pairH && dR < zbest) { zbest = dR; uvbest = uvR; }
            if (pairV && dT < zbest) { zbest = dT; uvbest = uvT; }
            if (pairV && dB < zbest) { zbest = dB; uvbest = uvB; }
            col = texture(texture0, uvbest).rgb;
            rawDepth = zbest;
            isSky = false;
        }
    }

    // IGN por pixel para rotar SSAO y eliminar banding final
    float ign = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));

    // 2. Micro-aberracion cromatica bajo fluidos
    if (fluidState > 0) {
        float ca = (fluidState == 2) ? 0.0022 : 0.0012;
        vec2 dir = (uv - vec2(0.5)) * ca;
        col.r = texture(texture0, clamp(uv + dir, vec2(0.001), vec2(0.999))).r;
        col.b = texture(texture0, clamp(uv - dir, vec2(0.001), vec2(0.999))).b;
    }

    const vec3 lumaW = vec3(0.2126, 0.7152, 0.0722);

    // 3. Bilateral Depth SSAO Lite de 8 taps (solo geometria cercana, sin halos oscuros)
    if (!isSky && fluidState == 0 && pixelArtMode == 0) {
        float centerZ = linearDepth(rawDepth);
        if (centerZ < 60.0) {
            float pxRad = clamp(16.0 / max(centerZ, 1.2), 2.0, 12.0);
            float baseAng = ign * 6.2831853;
            float occ = 0.0;
            for (int k = 0; k < 8; ++k) {
                float a = baseAng + float(k) * 0.78539816;
                float rFrac = 0.35 + 0.65 * (float(k % 2) * 0.5 + 0.5);
                vec2 suv = clamp(uv + vec2(cos(a), sin(a)) * pxRad * rFrac * invRes, vec2(0.001), vec2(0.999));
                float sDepth = texture(depthTex, suv).r;
                if (sDepth >= SKY_DEPTH) continue;
                float sampleZ = linearDepth(sDepth);
                float dz = centerZ - sampleZ;
                float bias = 0.045 + centerZ * 0.005;
                if (dz > bias) {
                    float rangeW = 1.0 - smoothstep(0.45, 1.45, abs(dz));
                    occ += smoothstep(bias, bias + 0.35, dz) * rangeW;
                }
            }
            float distFade = 1.0 - smoothstep(35.0, 60.0, centerZ);
            float ao = clamp(1.0 - (occ / 8.0) * 0.62 * distFade, 0.74, 1.0);
            col *= mix(vec3(0.72, 0.77, 0.86), vec3(1.0), ao);
        }
    }

    // 4. Bloom selectivo de 8 taps solo para emisivos en geometria (excluye el cielo para evitar blanco lavado)
    vec2 o1 = invRes * 2.2;
    vec2 o2 = invRes * 5.0;
    vec2 bOff[8] = vec2[8](
        vec2( o1.x,  o1.y), vec2(-o1.x,  o1.y), vec2( o1.x, -o1.y), vec2(-o1.x, -o1.y),
        vec2( o2.x,  0.0 ), vec2(-o2.x,  0.0 ), vec2( 0.0,   o2.y), vec2( 0.0,  -o2.y)
    );
    vec3 glow = vec3(0.0);
    for (int k = 0; k < 8; ++k) {
        vec2 buv = clamp(uv + bOff[k], vec2(0.001), vec2(0.999));
        float bd = texture(depthTex, buv).r;
        if (bd < SKY_DEPTH) {
            vec3 s = texture(texture0, buv).rgb;
            glow += s * smoothstep(0.84, 1.08, dot(s, lumaW));
        }
    }
    col += glow * (0.16 / 8.0);

    // 5. God Rays / Sun Shafts volumetricos de 16 pasos con jitter IGN (visibles entre hojas y copas de arboles)
    if (sunVisibility > 0.008 && fluidState == 0) {
        vec2 toSun = sunUv - uv;
        vec2 aspectDelta = toSun * vec2(res.x / max(res.y, 1.0), 1.0);
        float sunDist = length(aspectDelta);
        vec2 stepVec = toSun * (0.96 / 16.0);
        vec2 rayUv = uv + stepVec * ign;
        float shaftSum = 0.0;
        float weight = 1.0;
        float weightTotal = 0.0;
        for (int s = 0; s < 16; ++s) {
            vec2 cuv = clamp(rayUv, vec2(0.002), vec2(0.998));
            float rd = texture(depthTex, cuv).r;
            float isOpenSky = (rd >= SKY_DEPTH) ? 1.0 : 0.0;
            shaftSum += isOpenSky * weight;
            weightTotal += weight;
            weight *= 0.93;
            rayUv += stepVec;
        }
        float shaftRatio = shaftSum / max(weightTotal, 1e-4);
        float radial = exp(-sunDist * 1.15);
        float strength = isSky ? 0.10 : 0.42;
        float shaft = shaftRatio * radial * sunVisibility * strength;
        vec3 rayTint = mix(vec3(1.0, 0.68, 0.36), vec3(1.0, 0.90, 0.62), clamp(dayFactor, 0.0, 1.0));
        vec3 rayCol = clamp(rayTint * shaft, vec3(0.0), vec3(0.65));
        col = 1.0 - (1.0 - clamp(col, 0.0, 1.0)) * (1.0 - rayCol);
    }

    // 6. Preservacion de cielo azul vs tone mapping Reinhard-Jodie en geometria
    float luma = dot(col, lumaW);
    if (isSky) {
        col = mix(vec3(luma), col, 1.12);
        col = clamp(col, 0.0, 1.0);
    } else {
        vec3 dayNightTint = mix(vec3(0.95, 0.98, 1.05), vec3(1.01, 1.00, 0.98), clamp(dayFactor, 0.0, 1.0));
        col *= dayNightTint;

        float rf = clamp(rainFactor, 0.0, 1.0);
        col *= mix(vec3(1.0), vec3(0.92, 0.96, 1.04), rf * 0.55);

        float maxC = max(col.r, max(col.g, col.b));
        float minC = min(col.r, min(col.g, col.b));
        float sat = maxC - minC;
        float targetSat = mix(1.10, 0.86, rf);
        col = mix(vec3(luma), col, targetSat + (1.0 - clamp(sat, 0.0, 1.0)) * 0.05);

        vec3 boostCol = max(col, vec3(0.0)) * (1.05 + 0.05 * clamp(dayFactor, 0.0, 1.0));
        vec3 mapped = reinhardJodie(boostCol * 1.10);
        col = mix(clamp(boostCol, 0.0, 1.0), mapped, 0.42);
    }

    // 7. Color grading natural para agua y lava
    if (fluidState == 1) {
        col = mix(col, col * vec3(0.45, 0.78, 1.15) + vec3(0.02, 0.12, 0.24), 0.42);
    } else if (fluidState == 2) {
        col = mix(col, col * vec3(1.25, 0.58, 0.25) + vec3(0.30, 0.06, 0.01), 0.52);
    }

    // 8. Vineta optica muy sutil + vineta reactiva por dano o vida baja
    vec2 centered = uv - vec2(0.5);
    float distSq = dot(centered, centered);
    float optVig = mix(1.0, clamp(1.0 - distSq * 0.24, 0.90, 1.0), clamp(vignetteStrength, 0.0, 1.0));
    col *= optVig;

    float redEdge = smoothstep(0.08, 0.54, distSq) * clamp(lowHealthFactor * 0.52 + hurtFactor * 0.72, 0.0, 0.90);
    col = mix(col, vec3(0.82, 0.08, 0.08), redEdge);
    col += vec3(0.24, 0.02, 0.02) * clamp(hurtFactor * 0.45, 0.0, 0.45);

    // 9. Dithering IGN final
    col += (ign - 0.5) / 255.0;

    finalColor = vec4(clamp(col, 0.0, 1.0), 1.0) * fragColor * colDiffuse;
}
