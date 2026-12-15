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

// Uniforms
uniform sampler2D texture0;
uniform vec4 colDiffuse;
uniform vec3 fogColor;
uniform float fogStart;
uniform float fogEnd;
uniform vec3 sunDir;
uniform vec3 cameraPos;
uniform vec2 atlasGrid;
uniform float rainFactor;
uniform vec3 dynLightPos;
uniform vec3 dynLightColor;
uniform float dynLightRadius;
uniform int pixelArtMode;

// Color de salida
out vec4 finalColor;

// Muestreo texel-AA confinado estricto dentro de cada celda del atlas para evitar saltos en vertices agudos sin sangrado
vec4 samplePixelAA(sampler2D tex, vec2 uvRaw, vec2 grid) {
    vec2 g = (grid.x > 0.5 && grid.y > 0.5) ? grid : vec2(9.0, 10.0);
    vec2 uv = fract(uvRaw);
    vec2 texSize = vec2(textureSize(tex, 0));
    vec2 cellUV = uv * g;
    vec2 cellIdx = floor(cellUV);
    vec2 localUV = cellUV - cellIdx;
    vec2 tilePixels = max(floor(texSize / g + 0.5), vec2(1.0));
    ivec2 maxLocal = ivec2(tilePixels) - ivec2(1);
    ivec2 tileOrigin = ivec2(floor(cellIdx * tilePixels + 0.5));

    if (pixelArtMode == 1) {
        ivec2 nearest = clamp(ivec2(floor(localUV * tilePixels)), ivec2(0), maxLocal);
        vec4 crisp = texelFetch(tex, tileOrigin + nearest, 0);

        // Filtrado intra-tile adaptativo en distancia media/lejana: mantiene texturas
        // nitidas de cerca pero elimina el parpadeo/aliasing de 1 px en hojas y ladrillos lejanos.
        vec2 fw = fwidth(uvRaw * texSize);
        float fpSize = max(fw.x, fw.y);
        float boxMix = smoothstep(1.6, 4.5, fpSize);
        float farMix = smoothstep(14.0, 42.0, viewDist) * 0.65;
        float filterMix = max(boxMix, farMix);
        if (filterMix > 0.001) {
            vec2 centerP = localUV * tilePixels;
            vec2 r = clamp(vec2(fpSize * 0.25), vec2(0.75), tilePixels * 0.30);
            ivec2 b00 = clamp(ivec2(floor(centerP + vec2(-r.x, -r.y))), ivec2(0), maxLocal);
            ivec2 b10 = clamp(ivec2(floor(centerP + vec2( r.x, -r.y))), ivec2(0), maxLocal);
            ivec2 b01 = clamp(ivec2(floor(centerP + vec2(-r.x,  r.y))), ivec2(0), maxLocal);
            ivec2 b11 = clamp(ivec2(floor(centerP + vec2( r.x,  r.y))), ivec2(0), maxLocal);
            vec4 boxAvg = 0.25 * (
                texelFetch(tex, tileOrigin + b00, 0) +
                texelFetch(tex, tileOrigin + b10, 0) +
                texelFetch(tex, tileOrigin + b01, 0) +
                texelFetch(tex, tileOrigin + b11, 0)
            );
            vec4 filtered = mix(crisp, boxAvg, boxMix);
            if (farMix > 0.001) {
                ivec2 q1 = clamp(ivec2(tilePixels * 0.25), ivec2(0), maxLocal);
                ivec2 q3 = clamp(ivec2(tilePixels * 0.75), ivec2(0), maxLocal);
                vec4 tileAvg = 0.25 * (
                    texelFetch(tex, tileOrigin + ivec2(q1.x, q1.y), 0) +
                    texelFetch(tex, tileOrigin + ivec2(q3.x, q1.y), 0) +
                    texelFetch(tex, tileOrigin + ivec2(q1.x, q3.y), 0) +
                    texelFetch(tex, tileOrigin + ivec2(q3.x, q3.y), 0)
                );
                filtered = mix(filtered, tileAvg, farMix);
            }
            return filtered;
        }
        return crisp;
    }

    vec2 p = localUV * tilePixels - 0.5;
    vec2 ip = floor(p);
    vec2 fp = p - ip;
    vec2 fw = clamp(fwidth(uvRaw * texSize), vec2(1e-4), vec2(1.0));
    vec2 w = clamp((fp - 0.5) / fw + 0.5, 0.0, 1.0);

    ivec2 c00 = clamp(ivec2(ip), ivec2(0), maxLocal);
    ivec2 c10 = clamp(ivec2(ip) + ivec2(1, 0), ivec2(0), maxLocal);
    ivec2 c01 = clamp(ivec2(ip) + ivec2(0, 1), ivec2(0), maxLocal);
    ivec2 c11 = clamp(ivec2(ip) + ivec2(1, 1), ivec2(0), maxLocal);

    vec4 t00 = texelFetch(tex, tileOrigin + c00, 0);
    vec4 t10 = texelFetch(tex, tileOrigin + c10, 0);
    vec4 t01 = texelFetch(tex, tileOrigin + c01, 0);
    vec4 t11 = texelFetch(tex, tileOrigin + c11, 0);
    vec4 sharp = mix(mix(t00, t10, w.x), mix(t01, t11, w.x), w.y);

    // Promedio intra-tile a larga distancia para frenar el parpadeo lejano sin sangrado de atlas
    float farMix = smoothstep(20.0, 56.0, viewDist) * 0.72;
    if (farMix > 0.001) {
        ivec2 q1 = clamp(ivec2(tilePixels * 0.25), ivec2(0), maxLocal);
        ivec2 q3 = clamp(ivec2(tilePixels * 0.75), ivec2(0), maxLocal);
        vec4 avg = 0.25 * (
            texelFetch(tex, tileOrigin + ivec2(q1.x, q1.y), 0) +
            texelFetch(tex, tileOrigin + ivec2(q3.x, q1.y), 0) +
            texelFetch(tex, tileOrigin + ivec2(q1.x, q3.y), 0) +
            texelFetch(tex, tileOrigin + ivec2(q3.x, q3.y), 0)
        );
        return mix(sharp, avg, farMix);
    }
    return sharp;
}

// 1. Hash 3D sin ramas en espacio de mundo para eliminar saltos por ejes en pendientes a 45 grados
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
    float rf = clamp(rainFactor, 0.0, 1.0);
    if (viewDist >= fogEnd) {
        vec3 viewDir = normalize(fragPosition - cameraPos);
        float sunsetFactor = clamp(1.0 - abs(sunDir.y - 0.05) * 6.0, 0.0, 1.0);
        float sunsetDirectional = smoothstep(0.5, 1.0, dot(viewDir, sunDir)) * sunsetFactor * (1.0 - rf * 0.90);
        finalColor = vec4(fogColor + vec3(1.0, 0.4, 0.1) * sunsetDirectional, 1.0);
        return;
    }

    float baseWeight = fragColor.a;

    // Derivadas en espacio relativo a la cámara para normal de faceta estable incluso en ángulos rasantes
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
    // geometricNoise produce valores en [0.2, 0.8] -> noiseOffset en [-0.18, +0.18],
    // por lo que fuera de [0.30, 0.70] la textura ganadora es 100% determinista.
    if (baseWeight > 0.70) {
        blendedTex = samplePixelAA(texture0, fragTexCoord, atlasGrid);
        blockColor = (outFoliageFlags.x > 0.5) ? fragColor.rgb : vec3(1.0);
    } else if (baseWeight < 0.30) {
        blendedTex = samplePixelAA(texture0, fragTexCoord2, atlasGrid);
        blockColor = (outFoliageFlags.y > 0.5) ? fragColor.rgb : vec3(1.0);
    } else {
        vec4 texPrimary = samplePixelAA(texture0, fragTexCoord, atlasGrid);
        vec4 texSecondary = samplePixelAA(texture0, fragTexCoord2, atlasGrid);

        float noise = geometricNoise3D(fragPosition * 3.5);
        float noiseOffset = (noise - 0.5) * 0.6;
        float edgeVal = (baseWeight + noiseOffset) - 0.5;
        float edgeAA = clamp(fwidth(edgeVal) * 1.25, 0.004, 0.020);
        float blendFactor = (pixelArtMode == 1) ? step(0.0, edgeVal) : smoothstep(-edgeAA, edgeAA, edgeVal);

        blendedTex = mix(texSecondary, texPrimary, blendFactor);
        vec3 tintPri = (outFoliageFlags.x > 0.5) ? fragColor.rgb : vec3(1.0);
        vec3 tintSec = (outFoliageFlags.y > 0.5) ? fragColor.rgb : vec3(1.0);
        blockColor = mix(tintSec, tintPri, blendFactor);
    }

    // --- ILUMINACIÓN FLAT SHADING CON AO Y LUZ VOXEL ---
    // Luz Direccional (Sol) + Rebote Hemisférico y Contraluz Suave
    const vec3 lightDir = vec3(0.55708601, 0.74278135, -0.37139068);
    float diff = max(dot(surfNormal, lightDir), 0.0);
    float backFill = max(dot(surfNormal, -lightDir), 0.0) * 0.38;
    float hemi = surfNormal.y * 0.5 + 0.5;
    float toonDiff = (pixelArtMode == 1)
        ? (step(0.17, diff) * 0.55 + step(0.61, diff) * 0.45)
        : (smoothstep(0.12, 0.22, diff) * 0.55 + smoothstep(0.56, 0.66, diff) * 0.45);
    float toonFill = (pixelArtMode == 1)
        ? (step(0.45, hemi) * 0.28 + step(0.14, backFill) * 0.12)
        : (smoothstep(0.25, 0.65, hemi) * 0.28 + backFill * 0.35);
    float sunFacetShade = 0.64 + 0.36 * max(toonDiff, toonFill);
    sunFacetShade = mix(sunFacetShade, 0.76 + 0.16 * smoothstep(0.25, 0.75, hemi), rf * 0.75);

    // 1. Luz Solar modulada por el ciclo día/noche con respuesta perceptual suave y nubosidad
    float sunAltitude = clamp(sunDir.y * 1.2 + 0.3, 0.05, 1.0) * (1.0 - rf * 0.45);
    float sunLight = (fragLightAO.y * (0.85 + 0.15 * fragLightAO.y)) * sunAltitude;

    // 2. Luz de Antorchas / Bloques + Luz Dinámica de Mano (brillante y cálida)
    float blockLight = (fragLightAO.z * (0.85 + 0.15 * fragLightAO.z)) * 1.3;
    float dynLight = 0.0;
    if (dynLightRadius > 0.1) {
        float dAtt = clamp(1.0 - length(fragPosition - dynLightPos) / dynLightRadius, 0.0, 1.0);
        dynLight = dAtt * dAtt;
    }
    float totalBlockLight = max(blockLight, dynLight * 1.18);

    // En cuevas oscuras (sin luz solar ni de antorcha), suavizar el contraste direccional para evitar sombras en aristas
    float directLight = clamp(sunLight * 2.2 + totalBlockLight * 1.5, 0.0, 1.0);
    float caveShade = 0.92 + 0.05 * hemi;
    float facetShade = mix(caveShade, sunFacetShade, directLight);

    // 3. Luz Total Combinada (en pixelArtMode usa 6 escalones limpios con piso nocturno legible)
    float ambientCave = (pixelArtMode == 1) ? (0.18 + 0.025 * hemi) : (0.155 + 0.025 * hemi);
    float voxelLight = clamp(max(max(sunLight, totalBlockLight), ambientCave), 0.0, 1.0);
    if (pixelArtMode == 1) {
        voxelLight = clamp(floor(voxelLight * 6.0 + 0.5) / 6.0, 0.18, 1.0);
    } else {
        float vl = voxelLight * 5.0;
        voxelLight = clamp((floor(vl) + smoothstep(0.30, 0.70, fract(vl))) / 5.0, 0.16, 1.0);
    }

    // 4. Oclusión Ambiental
    float ao = (fragLightAO.x > 0.01) ? fragLightAO.x : 1.0;
    if (pixelArtMode == 1) {
        ao = floor(ao * 2.0 + 0.5) / 2.0;
    }

    // 5. Iluminación final modulada
    float lighting = facetShade * mix(0.65, 1.0, ao) * voxelLight;

    // Punto medio estetico en pixelArtMode: conserva sombra fria / sol calido sutil y saturacion viva
    // sobre texturas de 128 colores sin romper la legibilidad nocturna.
    vec3 torchWarmth = mix(vec3(1.0, 0.95, 0.85), dynLightColor, clamp(dynLight * 1.35, 0.0, 1.0));
    vec3 finalTint;
    if (pixelArtMode == 1) {
        vec3 shadowSkyBounce = mix(vec3(0.91, 0.95, 1.05), vec3(1.0), clamp(sunLight * 1.8 + totalBlockLight, 0.0, 1.0));
        vec3 rainTintPA = mix(vec3(1.0), vec3(0.88, 0.93, 1.00), rf * 0.55);
        finalTint = mix(blockColor * shadowSkyBounce * rainTintPA, blockColor * torchWarmth, clamp(totalBlockLight, 0.0, 0.50));

        float litBand = clamp(max(sunLight * (0.45 + 0.55 * diff), totalBlockLight), 0.0, 1.0);
        finalTint *= mix(vec3(0.91, 0.95, 1.05), vec3(1.04, 1.02, 0.96), smoothstep(0.22, 0.68, litBand));
        float texLuma = dot(blendedTex.rgb, vec3(0.2126, 0.7152, 0.0722));
        blendedTex.rgb = mix(vec3(texLuma), blendedTex.rgb, mix(1.08, 0.92, rf));
    } else {
        vec3 shadowSkyBounce = mix(vec3(0.88, 0.94, 1.04), vec3(1.0), clamp(sunLight * 1.8 + totalBlockLight, 0.0, 1.0));
        vec3 rainTint = mix(vec3(1.0), vec3(0.84, 0.90, 0.98), rf * 0.65);
        finalTint = mix(blockColor * shadowSkyBounce * rainTint, blockColor * torchWarmth, clamp(totalBlockLight, 0.0, 0.55));

        float litBand = clamp(max(sunLight * (0.45 + 0.55 * diff), totalBlockLight), 0.0, 1.0);
        finalTint *= mix(vec3(0.85, 0.91, 1.08), vec3(1.06, 1.03, 0.95), smoothstep(0.22, 0.68, litBand));
        float texLuma = dot(blendedTex.rgb, vec3(0.2126, 0.7152, 0.0722));
        blendedTex.rgb = mix(vec3(texLuma), blendedTex.rgb, mix(1.12, 0.92, rf));
    }

    // Apply vertex color, lighting, and diffuse
    vec4 colorNoAlpha = vec4(finalTint * lighting, 1.0);
    finalColor = blendedTex * colorNoAlpha * colDiffuse;
    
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
