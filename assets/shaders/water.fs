#version 330

in vec2 fragTexCoord;
in vec4 fragLight;
in vec3 fragNormal;
in vec4 fragColor;
in vec3 fragPosition;
in float viewDist;
in float fragIsLava;

uniform sampler2D texture0;
uniform vec4 colDiffuse;
uniform vec3 fogColor;
uniform float fogStart;
uniform float fogEnd;
uniform vec3 sunDir;
uniform vec3 cameraPos;
uniform float time;
uniform float rainFactor;
uniform vec3 dynLightPos;
uniform vec3 dynLightColor;
uniform float dynLightRadius;
uniform int pixelArtMode;

out vec4 finalColor;

float hash21(vec2 p) {
    vec2 p2 = fract(p * vec2(0.3183099, 0.3678794));
    p2 += dot(p2, p2.yx + 19.19);
    return fract((p2.x + p2.y) * p2.x);
}

vec2 hash22(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.xx + p3.yz) * p3.zy);
}

float vnoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

// Distancia suave F2 - F1 para cintas celulares conectadas (estilo Wind Waker / cartoon limpio)
float voronoiRibbon(vec2 p, float t) {
    vec2 n = floor(p);
    vec2 f = fract(p);
    float f1 = 8.0;
    float f2 = 8.0;
    for (int j = -1; j <= 1; ++j) {
        for (int i = -1; i <= 1; ++i) {
            vec2 g = vec2(float(i), float(j));
            vec2 h = hash22(n + g);
            vec2 o = 0.5 + 0.38 * sin(t + 6.2831 * h);
            vec2 r = g + o - f;
            float d = dot(r, r);
            if (d < f1) {
                f2 = f1;
                f1 = d;
            } else if (d < f2) {
                f2 = d;
            }
        }
    }
    return sqrt(f2) - sqrt(f1);
}

void main()
{
    float tAnim = (pixelArtMode == 1) ? (floor(time * 4.0) / 4.0) : time;
    float rf = clamp(rainFactor, 0.0, 1.0);
    if (viewDist >= fogEnd) {
        vec3 viewDir = normalize(fragPosition - cameraPos);
        float sunsetFactor = clamp(1.0 - abs(sunDir.y - 0.05) * 6.0, 0.0, 1.0);
        float sunsetDirectional = smoothstep(0.5, 1.0, dot(viewDir, sunDir)) * sunsetFactor * (1.0 - rf * 0.90);
        finalColor = vec4(fogColor + vec3(1.0, 0.4, 0.1) * sunsetDirectional, (fragIsLava > 0.5) ? 1.0 : 0.82);
        return;
    }

    // Decodificar dirección de flujo horizontal (r, g), estado de corriente (b) y SDF de orilla (a)
    vec2 flowDir = (fragColor.rg - vec2(0.5)) * 2.0;
    float isFlowing = fragColor.b;
    float shoreDist = fragColor.a * 1.80 - 0.45;
    float waterDepth = fragLight.z * 3.50;
    float waterOpenness = fragLight.w;

    vec3 N = normalize(fragNormal);
    if (!gl_FrontFacing) N = -N;

    bool isSideWall = (abs(N.y) < 0.45);
    float px = fragPosition.x;
    float py = fragPosition.y;
    float pz = fragPosition.z;
    vec2 wp = vec2(px, pz);

    const mat2 rot = mat2(0.80, -0.60, 0.60, 0.80);

    // Muestreo sutil del tile de fluido para compatibilidad con paquetes de texturas
    vec4 texSample = texture(texture0, fragTexCoord);

    if (fragIsLava > 0.5) {
        vec2 lavaP;
        if (isSideWall) {
            lavaP = vec2((px + pz) * 0.90, py * 1.15 + tAnim * 0.65);
        } else if (isFlowing > 0.5) {
            vec2 dir = (length(flowDir) > 0.05) ? normalize(flowDir) : vec2(0.0);
            lavaP = wp - dir * (tAnim * 0.18);
        } else {
            lavaP = wp + vec2(tAnim * 0.03, -tAnim * 0.025);
        }

        vec2 lavaWarp = vec2(
            vnoise(lavaP * 0.35 + vec2(tAnim * 0.06, -tAnim * 0.05)),
            vnoise((rot * lavaP) * 0.42 + vec2(-tAnim * 0.05, tAnim * 0.07) + vec2(4.1, 9.2))
        ) - vec2(0.5);

        float cellCrack = voronoiRibbon((lavaP + lavaWarp * 0.95) * 0.55, tAnim * 0.25);
        float crustNoise = vnoise((lavaP + lavaWarp * 0.65) * 0.72 + vec2(tAnim * 0.04, 0.0));
        float crust = (pixelArtMode == 1)
            ? (step(0.62, crustNoise) * (1.0 - step(0.08, cellCrack)))
            : (smoothstep(0.52, 0.76, crustNoise) * (1.0 - smoothstep(0.02, 0.14, cellCrack)));
        float veinGlow = (pixelArtMode == 1)
            ? (1.0 - step(0.08, cellCrack))
            : (1.0 - smoothstep(0.02, 0.14, cellCrack));
        float hotCore = (pixelArtMode == 1)
            ? (1.0 - step(0.04, cellCrack))
            : (smoothstep(0.08, 0.0, cellCrack) * (0.65 + 0.35 * sin(tAnim * 2.1 + crustNoise * 6.28)));

        vec3 basaltCol = vec3(0.24, 0.04, 0.02);
        vec3 magmaCol  = vec3(0.95, 0.30, 0.03);
        vec3 yellowCol = vec3(1.00, 0.86, 0.24);

        vec3 lavaRGB = mix(magmaCol, basaltCol, crust * 0.72);
        lavaRGB = mix(lavaRGB, yellowCol, clamp(veinGlow * 0.55 + hotCore * 0.55, 0.0, 1.0));
        lavaRGB = mix(lavaRGB, texSample.rgb * vec3(1.15, 0.95, 0.75), 0.16);

        // Borde incandescente en contacto con roca
        float shoreGlow = (pixelArtMode == 1)
            ? (1.0 - step(0.14, shoreDist))
            : (1.0 - smoothstep(0.0, 0.26, shoreDist));
        lavaRGB = mix(lavaRGB, vec3(1.0, 0.68, 0.18), shoreGlow * 0.45);

        float lavaFog = clamp((viewDist - fogStart) / (fogEnd - fogStart), 0.0, 1.0);
        if (lavaFog > 0.0) {
            vec3 viewDir = normalize(fragPosition - cameraPos);
            float sunsetFactor = clamp(1.0 - abs(sunDir.y - 0.05) * 6.0, 0.0, 1.0);
            float sunsetDirectional = smoothstep(0.5, 1.0, dot(viewDir, sunDir)) * sunsetFactor * (1.0 - rf * 0.90);
            vec3 dynamicFogColor = fogColor + vec3(1.0, 0.4, 0.1) * sunsetDirectional;
            lavaRGB = mix(lavaRGB, dynamicFogColor, lavaFog);
        }
        finalColor = vec4(lavaRGB, 1.0);
        return;
    }

    // Coordenadas continuas suaves en espacio del mundo (sin parches ni ruido granulado)
    vec2 surfP;
    if (isSideWall) {
        surfP = vec2((px + pz) * 1.25, py * 1.75 + tAnim * 2.2);
    } else if (isFlowing > 0.5) {
        vec2 dir = (length(flowDir) > 0.05) ? normalize(flowDir) : vec2(0.0);
        surfP = wp - dir * (tAnim * 0.48);
    } else {
        surfP = wp;
    }

    vec2 warp = vec2(
        vnoise(surfP * 0.14 + vec2(tAnim * 0.08, -tAnim * 0.06)),
        vnoise((rot * surfP) * 0.16 + vec2(-tAnim * 0.07, tAnim * 0.09) + vec2(7.3, 3.9))
    ) - vec2(0.5);

    float detailFade = (pixelArtMode == 1)
        ? (1.0 - smoothstep(12.0, 36.0, viewDist))
        : (1.0 - smoothstep(26.0, 90.0, viewDist));
    float swell = vnoise(surfP * 0.15 + vec2(tAnim * 0.09, -tAnim * 0.07));
    float ribbonFreq = (pixelArtMode == 1) ? 0.18 : 0.32;
    float ribbonVal = voronoiRibbon((surfP + warp * 1.15) * ribbonFreq, tAnim * 0.32);
    float ribbon = (pixelArtMode == 1)
        ? smoothstep(0.115, 0.025, ribbonVal)
        : smoothstep(0.095, 0.018, ribbonVal);

    // Normal suavizada de baja frecuencia para reflejo de cielo limpio sin ruido en la distancia
    float eps = 0.65;
    float sX = vnoise((surfP + vec2(eps, 0.0)) * 0.15 + vec2(tAnim * 0.09, -tAnim * 0.07));
    float sZ = vnoise((surfP + vec2(0.0, eps)) * 0.15 + vec2(tAnim * 0.09, -tAnim * 0.07));
    float dHx = (sX - swell) / eps;
    float dHz = (sZ - swell) / eps;
    vec3 perturbedN = normalize(N + vec3(-dHx * 0.09, 0.0, -dHz * 0.09) * clamp(abs(N.y), 0.2, 1.0) * detailFade);

    vec3 toCam = normalize(cameraPos - fragPosition);
    vec3 sun = sunDir;

    // Iluminación Voxel coherente con el ciclo día/noche y luz cálida de antorchas
    float sunDay = clamp(sun.y * 1.6 + 0.25, 0.06, 1.0) * (1.0 - rf * 0.42);
    float voxelSun = clamp(fragLight.x, 0.0, 1.0);
    float voxelBlock = clamp(fragLight.y, 0.0, 1.0);
    float dynLight = 0.0;
    if (dynLightRadius > 0.1) {
        float dAtt = clamp(1.0 - length(fragPosition - dynLightPos) / dynLightRadius, 0.0, 1.0);
        dynLight = dAtt * dAtt;
    }
    // En cuevas sin luz solar ni de antorcha el agua debe quedar oscura (misma luz ambiente que el terreno)
    vec3 envLight = max(vec3(voxelSun * sunDay), vec3(voxelBlock * 1.05, voxelBlock * 0.92, voxelBlock * 0.72));
    envLight = max(envLight, dynLight * 1.05 * dynLightColor);
    envLight = max(envLight, vec3(0.155));
    // Nivel de luz real en el punto: la espuma solo es visible donde hay luz
    float litAmount = smoothstep(0.08, 0.55, max(max(voxelSun * sunDay, voxelBlock), dynLight));

    // Paleta cartoon limpia por profundidad real continua
    vec3 shallowCol = vec3(0.24, 0.78, 0.90);
    vec3 midCol     = vec3(0.12, 0.56, 0.86);
    vec3 deepCol    = vec3(0.07, 0.40, 0.75);

    float tShallow = smoothstep(0.0, 0.90, waterDepth);
    float tDeep    = smoothstep(0.70, 2.85, waterDepth);
    tShallow = (pixelArtMode == 1) ? step(0.36, tShallow) : smoothstep(0.28, 0.44, tShallow);
    tDeep    = (pixelArtMode == 1) ? step(0.45, tDeep) : smoothstep(0.36, 0.54, tDeep);
    vec3 waterRGB  = mix(shallowCol, mix(midCol, deepCol, tDeep), tShallow);
    if (isSideWall) {
        waterRGB = vec3(0.32, 0.79, 0.94);
    }

    if (pixelArtMode == 0) {
        waterRGB = mix(waterRGB, texSample.rgb * 1.05, 0.08);
    }
    if (rf > 0.001) {
        float wLuma = dot(waterRGB, vec3(0.299, 0.587, 0.114));
        waterRGB = mix(waterRGB, vec3(wLuma) * vec3(0.82, 0.92, 1.05), rf * 0.45);
    }

    // Cintas estilizadas de agua conectadas (mas anchas y limpias en pixel art, sin ruido lejano)
    if (!isSideWall) {
        float ribbonFactor = (pixelArtMode == 1)
            ? (step(0.55, ribbon) * 0.28)
            : (smoothstep(0.35, 0.55, ribbon) * 0.22);
        waterRGB = mix(waterRGB, vec3(0.68, 0.95, 1.0), ribbonFactor * detailFade * smoothstep(0.12, 0.42, shoreDist));
    }

    float ndotl = clamp(dot(perturbedN, sun) * 0.24 + 0.84, 0.65, 1.06);
    float fresnel = pow(1.0 - clamp(dot(perturbedN, toCam), 0.0, 1.0), 3.6);
    vec3 halfVec = normalize(sun + toCam);
    float sunVis = clamp(sun.y * 2.0, 0.0, 1.0) * voxelSun * litAmount * (1.0 - rf * 0.92);
    float softSpec;
    if (pixelArtMode == 1) {
        // Destello solar estilizado de baja frecuencia (evita puntos blancos "sal y pimienta" al moverse)
        float calmSpec = pow(max(dot(N, halfVec), 0.0), 22.0) * sunVis * detailFade;
        softSpec = step(0.38, calmSpec) * 0.24 * sunVis;
    } else {
        float rawSpec = pow(max(dot(perturbedN, halfVec), 0.0), 64.0) * 0.22 * sunVis;
        softSpec = smoothstep(0.05, 0.10, rawSpec) * 0.34 * sunVis;
    }

    // Espuma continua pegada a la curva real de la orilla (SDF) + segundo aro fino roto
    float nShore = vnoise(wp * 0.50 + vec2(tAnim * 0.14, -tAnim * 0.11));
    float wobbleAmp = (pixelArtMode == 1) ? 0.038 : 0.065;
    float shoreWobble = (nShore - 0.5) * wobbleAmp + sin(tAnim * 1.4 + nShore * 6.2831) * (wobbleAmp * 0.30);
    float dShore = shoreDist + shoreWobble * (1.0 - smoothstep(0.32, 0.60, shoreDist));

    float foamWidth = mix(0.045, 0.185, waterOpenness);
    float foamStrength = smoothstep(0.08, 0.55, waterOpenness);
    float primaryFoam = (1.0 - smoothstep(foamWidth * 0.65, foamWidth, dShore)) * foamStrength;

    float nArc = vnoise((rot * wp) * 0.45 - vec2(tAnim * 0.10, tAnim * 0.12));
    float secondaryFoam = (1.0 - smoothstep(0.030, 0.065, abs(dShore - (foamWidth + 0.12))))
                        * smoothstep(0.48, 0.64, nArc) * ((pixelArtMode == 1) ? 0.36 : 0.52) * detailFade * foamStrength;

    float waterfallFoam = isSideWall ? clamp(ribbon * 0.30 + 0.10, 0.0, 0.42) * litAmount : 0.0;
    float foamMask = clamp(max(primaryFoam * 0.95, secondaryFoam) + waterfallFoam, 0.0, 0.96) * litAmount;
    foamMask = (pixelArtMode == 1)
        ? (step(0.38, foamMask) * 0.92 * litAmount)
        : (smoothstep(0.24, 0.48, foamMask) * 0.94 * litAmount);

    float fresnelWeight = (pixelArtMode == 1) ? 0.14 : 0.28;
    vec3 skyReflect = mix(waterRGB, max(fogColor, vec3(0.24, 0.52, 0.78)), fresnel * fresnelWeight);
    vec3 litWater = skyReflect * ndotl * envLight;
    litWater += vec3(0.95, 0.98, 1.0) * softSpec;
    litWater = mix(litWater, vec3(0.96, 0.99, 1.0) * envLight, foamMask);

    float depthAlpha = (pixelArtMode == 1)
        ? mix(0.84, 0.96, smoothstep(0.0, 1.15, waterDepth))
        : mix(0.52, 0.84, smoothstep(0.0, 1.15, waterDepth));
    if (isSideWall) depthAlpha = (pixelArtMode == 1) ? 0.92 : 0.82;
    float alpha = mix(depthAlpha, 0.98, foamMask);
    finalColor = vec4(litWater, alpha);

    // Niebla de distancia y atardecer coherente con el skybox
    float fogFactor = clamp((viewDist - fogStart) / (fogEnd - fogStart), 0.0, 1.0);
    if (fogFactor > 0.0) {
        vec3 viewDir = -toCam;
        float sunHeight = sun.y;
        float sunsetFactor = clamp(1.0 - abs(sunHeight - 0.05) * 6.0, 0.0, 1.0);
        float sunDot = dot(viewDir, sun);
        float sunsetDirectional = smoothstep(0.5, 1.0, sunDot) * sunsetFactor * (1.0 - rf * 0.90);
        vec3 sunsetColor = vec3(1.0, 0.4, 0.1) * sunsetDirectional;
        vec3 dynamicFogColor = fogColor + sunsetColor;

        finalColor.rgb = mix(finalColor.rgb, dynamicFogColor, fogFactor);
    }
}
