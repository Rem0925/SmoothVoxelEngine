#version 330

// Atributos de los vértices
in vec2 fragTexCoord;
in vec2 fragTexCoord2;
in vec4 fragColor;
in vec3 fragPosition;
in vec3 fragCamRelPos;
in float viewDist;
in vec2 outFoliageFlags;
in vec3 fragLightAO;
in float outFlameCore;
in float outFlameHalo;
in float outFlamePulse;
in float outFirefly;

// Uniforms
uniform sampler2D texture0;
uniform vec4 colDiffuse;
uniform vec3 fogColor;
uniform float fogStart;
uniform float fogEnd;
uniform vec3 sunDir;
uniform vec3 cameraPos;
uniform float rainFactor;
uniform vec3 dynLightPos;
uniform vec3 dynLightColor;
uniform float dynLightRadius;
uniform int isPlantPass;
uniform int pixelArtMode;

// Color de salida
out vec4 finalColor;

// 1. Hash 3D sin ramas en espacio de mundo
float hash3(vec3 p) {
    vec3 p3 = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yxz + 33.33);
    return mix(0.2, 0.8, fract((p3.x + p3.y) * p3.z));
}

// 2. Ruido trilineal 3D continuo en el rango [0.2, 0.8]
float geometricNoise3D(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    float n000 = hash3(i);
    float n100 = hash3(i + vec3(1.0, 0.0, 0.0));
    float n010 = hash3(i + vec3(0.0, 1.0, 0.0));
    float n110 = hash3(i + vec3(1.0, 1.0, 0.0));
    float n001 = hash3(i + vec3(0.0, 0.0, 1.0));
    float n101 = hash3(i + vec3(1.0, 0.0, 1.0));
    float n011 = hash3(i + vec3(0.0, 1.0, 1.0));
    float n111 = hash3(i + vec3(1.0, 1.0, 1.0));
    vec4 nz = mix(vec4(n000, n100, n010, n110), vec4(n001, n101, n011, n111), f.z);
    vec2 ny = mix(nz.xy, nz.zw, f.y);
    return mix(ny.x, ny.y, f.x);
}

void main()
{
    float baseWeight = fragColor.a;

    // Derivadas en espacio relativo a la cámara para normal de faceta estable
    vec3 dpdx = dFdx(fragCamRelPos);
    vec3 dpdy = dFdy(fragCamRelPos);
    vec3 surfNormal = cross(dpdx, dpdy);
    float normLenSq = dot(surfNormal, surfNormal);
    if (normLenSq > 1e-12) {
        surfNormal *= inversesqrt(normLenSq);
        if (dot(surfNormal, fragCamRelPos) > 0.0) {
            surfNormal = -surfNormal;
        }
    } else {
        surfNormal = vec3(0.0, 1.0, 0.0);
    }

    vec4 blendedTex;
    vec3 blockColor;
    if (baseWeight > 0.70) {
        blendedTex = texture(texture0, fragTexCoord);
        blockColor = (outFoliageFlags.x > 0.5) ? fragColor.rgb : vec3(1.0);
    } else if (baseWeight < 0.30) {
        blendedTex = texture(texture0, fragTexCoord2);
        blockColor = (outFoliageFlags.y > 0.5) ? fragColor.rgb : vec3(1.0);
    } else {
        vec4 texPrimary = texture(texture0, fragTexCoord);
        vec4 texSecondary = texture(texture0, fragTexCoord2);

        float noise = geometricNoise3D(fragPosition * 3.5);
        float noiseOffset = (noise - 0.5) * 0.6;

        if (baseWeight + noiseOffset > 0.5) {
            blendedTex = texPrimary;
            blockColor = (outFoliageFlags.x > 0.5) ? fragColor.rgb : vec3(1.0);
        } else {
            blendedTex = texSecondary;
            blockColor = (outFoliageFlags.y > 0.5) ? fragColor.rgb : vec3(1.0);
        }
    }

    // EARLY DISCARD: Si el texel resultante es transparente, descartar inmediatamente antes de calcular luces, AO y niebla
    if (blendedTex.a * colDiffuse.a < 0.5) discard;
    if (outFlameHalo > 0.5 && !gl_FrontFacing) discard;

    float rf = clamp(rainFactor, 0.0, 1.0);
    if (viewDist >= fogEnd) {
        vec3 viewDir = normalize(fragPosition - cameraPos);
        float sunsetFactor = clamp(1.0 - abs(sunDir.y - 0.05) * 6.0, 0.0, 1.0);
        float sunsetDirectional = smoothstep(0.5, 1.0, dot(viewDir, sunDir)) * sunsetFactor * (1.0 - rf * 0.90);
        finalColor = vec4(fogColor + vec3(1.0, 0.4, 0.1) * sunsetDirectional, 1.0);
        return;
    }

    // --- ILUMINACIÓN FLAT SHADING CON AO Y LUZ VOXEL ---
    // Luz Direccional (Sol) + Rebote Hemisférico y Contraluz Suave
    // En plantas cruzadas (pasto, pasto con luciernagas, hongos), inclinar la normal
    // hacia arriba para que hereden la luz y banda toon del suelo donde apoyan.
    vec3 shadeNormal = surfNormal;
    if (isPlantPass == 1) {
        shadeNormal = normalize(mix(surfNormal, vec3(0.0, 1.0, 0.0), 0.85));
    }

    const vec3 lightDir = vec3(0.55708601, 0.74278135, -0.37139068);
    float diff = max(dot(shadeNormal, lightDir), 0.0);
    float backFill = max(dot(shadeNormal, -lightDir), 0.0) * 0.38;
    float hemi = shadeNormal.y * 0.5 + 0.5;
    float toonDiff = (pixelArtMode == 1)
        ? (step(0.17, diff) * 0.55 + step(0.61, diff) * 0.45)
        : (smoothstep(0.12, 0.22, diff) * 0.55 + smoothstep(0.56, 0.66, diff) * 0.45);
    float toonFill = (pixelArtMode == 1)
        ? (step(0.45, hemi) * 0.28 + step(0.14, backFill) * 0.12)
        : (smoothstep(0.25, 0.65, hemi) * 0.28 + backFill * 0.35);
    float facetShade = 0.64 + 0.36 * max(toonDiff, toonFill);
    facetShade = mix(facetShade, 0.76 + 0.16 * smoothstep(0.25, 0.75, hemi), rf * 0.75);

    // 1. Luz Solar modulada por el ciclo día/noche con respuesta perceptual suave
    float sunAltitude = clamp(sunDir.y * 1.2 + 0.3, 0.05, 1.0) * (1.0 - rf * 0.45);
    float sunLight = (fragLightAO.y * (0.85 + 0.15 * fragLightAO.y)) * sunAltitude;

    // 2. Luz de Antorchas / Bloques + Luz Dinámica de Mano
    float blockLight = (fragLightAO.z * (0.85 + 0.15 * fragLightAO.z)) * 1.3;
    float dynLight = 0.0;
    if (dynLightRadius > 0.1) {
        float dAtt = clamp(1.0 - length(fragPosition - dynLightPos) / dynLightRadius, 0.0, 1.0);
        dynLight = dAtt * dAtt;
    }
    float totalBlockLight = max(blockLight, dynLight * 1.18);

    // 3. Luz Total Combinada (en pixelArtMode usa 6 escalones limpios con piso nocturno legible)
    float baseAmb = (pixelArtMode == 1) ? 0.18 : ((isPlantPass == 1) ? 0.155 : 0.13);
    float ambientCave = (isPlantPass == 1) ? (baseAmb + 0.025 * hemi) : (baseAmb + 0.05 * hemi + 0.03 * backFill);
    float voxelLight = clamp(max(max(sunLight, totalBlockLight), ambientCave), 0.0, 1.0);
    if (pixelArtMode == 1) {
        voxelLight = clamp(floor(voxelLight * 6.0 + 0.5) / 6.0, 0.18, 1.0);
    } else {
        float vl = voxelLight * 5.0;
        voxelLight = clamp((floor(vl) + smoothstep(0.30, 0.70, fract(vl))) / 5.0, 0.14, 1.0);
    }

    // 4. Oclusión Ambiental (mas suave en plantas para no oscurecer su base)
    float ao = (fragLightAO.x > 0.01) ? fragLightAO.x : 1.0;
    if (pixelArtMode == 1) {
        ao = floor(ao * 2.0 + 0.5) / 2.0;
    }
    float aoMin = (isPlantPass == 1) ? 0.80 : 0.65;

    // 5. Iluminación final modulada
    float lighting = facetShade * mix(aoMin, 1.0, ao) * voxelLight;

    vec3 torchWarmth = mix(vec3(1.0, 0.95, 0.85), dynLightColor, clamp(dynLight * 1.35, 0.0, 1.0));
    vec3 finalTint;
    if (pixelArtMode == 1) {
        vec3 shadowSkyBounce = mix(vec3(0.91, 0.95, 1.05), vec3(1.0), clamp(sunLight * 1.8 + totalBlockLight, 0.0, 1.0));
        vec3 rainTintPA = mix(vec3(1.0), vec3(0.88, 0.93, 1.00), rf * 0.55);
        finalTint = mix(blockColor * shadowSkyBounce * rainTintPA, blockColor * torchWarmth, clamp(totalBlockLight, 0.0, 0.50));
        float litBand = clamp(max(sunLight * (0.45 + 0.55 * diff), totalBlockLight), 0.0, 1.0);
        finalTint *= mix(vec3(0.91, 0.95, 1.05), vec3(1.04, 1.02, 0.96), smoothstep(0.22, 0.68, litBand));
    } else {
        vec3 shadowSkyBounce = mix(vec3(0.88, 0.94, 1.04), vec3(1.0), clamp(sunLight * 1.8 + totalBlockLight, 0.0, 1.0));
        vec3 rainTint = mix(vec3(1.0), vec3(0.84, 0.90, 0.98), rf * 0.65);
        finalTint = mix(blockColor * shadowSkyBounce * rainTint, blockColor * torchWarmth, clamp(totalBlockLight, 0.0, 0.55));
        float litBand = clamp(max(sunLight * (0.45 + 0.55 * diff), totalBlockLight), 0.0, 1.0);
        finalTint *= mix(vec3(0.85, 0.91, 1.08), vec3(1.06, 1.03, 0.95), smoothstep(0.22, 0.68, litBand));
    }

    if (outFlameHalo > 0.5 || outFlameCore > 0.5) {
        vec3 flameTint = ((outFlameHalo > 0.5) ? vec3(1.10, 0.70, 0.28) : vec3(1.16, 1.06, 0.88)) * outFlamePulse;
        finalColor = vec4(blendedTex.rgb * flameTint, blendedTex.a) * colDiffuse;
    } else if (outFirefly > 0.5) {
        float lum = dot(blendedTex.rgb, vec3(0.2126, 0.7152, 0.0722));
        float ff = smoothstep(0.55, 0.75, blendedTex.r);
        vec3 blade = finalTint * lighting * (lum / 0.86) * vec3(0.90, 1.0, 0.94);
        vec3 glow = blendedTex.rgb * (1.10 + 0.35 * outFlamePulse);
        finalColor = vec4(mix(blade, glow, ff), blendedTex.a) * colDiffuse;
    } else {
        vec3 texRgb = blendedTex.rgb;
        float texLuma = dot(texRgb, vec3(0.2126, 0.7152, 0.0722));
        float satTarget = (pixelArtMode == 1) ? mix(1.08, 0.92, rf) : mix(1.12, 0.92, rf);
        texRgb = mix(vec3(texLuma), texRgb, satTarget);
        vec4 colorNoAlpha = vec4(finalTint * lighting, 1.0);
        finalColor = vec4(texRgb, blendedTex.a) * colorNoAlpha * colDiffuse;
    }
    
    // --- NIEBLA DE PROFUNDIDAD Y ATARDECER DIRECCIONAL ---
    float fogFactor = clamp((viewDist - fogStart) / (fogEnd - fogStart), 0.0, 1.0);
    if (fogFactor > 0.0) {
        vec3 viewDir = normalize(fragPosition - cameraPos);
        vec3 sun = sunDir;
        float sunHeight = sun.y;
        
        // Matemática del atardecer idéntica al skybox
        float sunsetFactor = clamp(1.0 - abs(sunHeight - 0.05) * 6.0, 0.0, 1.0);
        float sunDot = dot(viewDir, sun);
        float sunsetDirectional = smoothstep(0.5, 1.0, sunDot) * sunsetFactor * (1.0 - rf * 0.90);
        
        vec3 sunsetColor = vec3(1.0, 0.4, 0.1) * sunsetDirectional;
        vec3 dynamicFogColor = fogColor + sunsetColor;
        
        finalColor.rgb = mix(finalColor.rgb, dynamicFogColor, fogFactor);
    }
}
