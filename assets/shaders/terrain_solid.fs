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

// Color de salida
out vec4 finalColor;

// 1. Hash Ajustado (Para evitar picos extraños y salvajes)
float hash(vec2 p) {
    vec2 p2 = fract(p * vec2(0.3183099, 0.3678794));
    p2 += dot(p2, p2.yx + 19.19);
    return mix(0.2, 0.8, fract((p2.x + p2.y) * p2.x));
}

// 2. Interpolación lineal estricta para formar triángulos geométricos
float geometricNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    
    float a = hash(i);
    float b = hash(i + vec2(1.0, 0.0));
    float c = hash(i + vec2(0.0, 1.0));
    float d = hash(i + vec2(1.0, 1.0));
    
    if (f.x > f.y) {
        return a + (b - a) * f.x + (d - b) * f.y;
    } else {
        return a + (d - c) * f.x + (c - a) * f.y;
    }
}

void main()
{
    if (viewDist >= fogEnd) {
        vec3 viewDir = normalize(fragPosition - cameraPos);
        float sunsetFactor = clamp(1.0 - abs(sunDir.y - 0.05) * 6.0, 0.0, 1.0);
        float sunsetDirectional = smoothstep(0.5, 1.0, dot(viewDir, sunDir)) * sunsetFactor;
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
        blendedTex = texture(texture0, fragTexCoord);
        blockColor = (outFoliageFlags.x > 0.5) ? fragColor.rgb : vec3(1.0);
    } else if (baseWeight < 0.30) {
        blendedTex = texture(texture0, fragTexCoord2);
        blockColor = (outFoliageFlags.y > 0.5) ? fragColor.rgb : vec3(1.0);
    } else {
        vec4 texPrimary = texture(texture0, fragTexCoord);
        vec4 texSecondary = texture(texture0, fragTexCoord2);

        vec3 normal = abs(surfNormal);
        vec2 projCoord;
        if (normal.x >= normal.y && normal.x >= normal.z) projCoord = fragPosition.yz;
        else if (normal.y >= normal.x && normal.y >= normal.z) projCoord = fragPosition.xz;
        else projCoord = fragPosition.xy;

        float geoScale = 3.5;
        float noise = geometricNoise(projCoord * geoScale);
        float noiseOffset = (noise - 0.5) * 0.6;

        if (baseWeight + noiseOffset > 0.5) {
            blendedTex = texPrimary;
            blockColor = (outFoliageFlags.x > 0.5) ? fragColor.rgb : vec3(1.0);
        } else {
            blendedTex = texSecondary;
            blockColor = (outFoliageFlags.y > 0.5) ? fragColor.rgb : vec3(1.0);
        }
    }

    // --- ILUMINACIÓN FLAT SHADING CON AO Y LUZ VOXEL ---
    // Luz Direccional (Sol) + Rebote Hemisférico y Contraluz Suave
    const vec3 lightDir = vec3(0.55708601, 0.74278135, -0.37139068);
    float diff = max(dot(surfNormal, lightDir), 0.0);
    float backFill = max(dot(surfNormal, -lightDir), 0.0) * 0.38;
    float hemi = surfNormal.y * 0.5 + 0.5;
    float sunFacetShade = 0.72 + 0.28 * max(diff, backFill * 0.55 + hemi * 0.35);

    // 1. Luz Solar modulada por el ciclo día/noche con respuesta perceptual suave
    float sunAltitude = clamp(sunDir.y * 1.2 + 0.3, 0.05, 1.0);
    float sunLight = (fragLightAO.y * (0.85 + 0.15 * fragLightAO.y)) * sunAltitude;

    // 2. Luz de Antorchas / Bloques (brillante y cálida)
    float blockLight = (fragLightAO.z * (0.85 + 0.15 * fragLightAO.z)) * 1.3;

    // En cuevas oscuras (sin luz solar ni de antorcha), suavizar el contraste direccional para evitar sombras en aristas
    float directLight = clamp(sunLight * 2.2 + blockLight * 1.5, 0.0, 1.0);
    float caveShade = 0.92 + 0.05 * hemi;
    float facetShade = mix(caveShade, sunFacetShade, directLight);

    // 3. Luz Total Combinada (con rebote hemisférico suave en cuevas)
    float ambientCave = 0.155 + 0.025 * hemi;
    float voxelLight = clamp(max(max(sunLight, blockLight), ambientCave), 0.0, 1.0);

    // 4. Oclusión Ambiental
    float ao = (fragLightAO.x > 0.01) ? fragLightAO.x : 1.0;

    // 5. Iluminación final modulada
    float lighting = facetShade * mix(0.65, 1.0, ao) * voxelLight;

    // Tinte cálido para antorchas y ligero rebote azulado de cielo en sombras a contraluz
    vec3 torchWarmth = vec3(1.0, 0.95, 0.85);
    vec3 shadowSkyBounce = mix(vec3(0.88, 0.94, 1.04), vec3(1.0), clamp(sunLight * 1.8 + blockLight, 0.0, 1.0));
    vec3 finalTint = mix(blockColor * shadowSkyBounce, blockColor * torchWarmth, clamp(blockLight, 0.0, 0.5));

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
        float sunsetDirectional = smoothstep(0.5, 1.0, sunDot) * sunsetFactor;
        
        vec3 sunsetColor = vec3(1.0, 0.4, 0.1) * sunsetDirectional;
        vec3 dynamicFogColor = fogColor + sunsetColor;
        
        finalColor.rgb = mix(finalColor.rgb, dynamicFogColor, fogFactor);
    }
}
