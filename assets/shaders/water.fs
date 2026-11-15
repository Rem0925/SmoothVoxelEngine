#version 330

in vec2 fragTexCoord;
in vec2 fragLight;
in vec3 fragNormal;
in vec4 fragColor;
in vec3 fragPosition;
in float viewDist;

uniform sampler2D texture0;
uniform vec4 colDiffuse;
uniform vec3 fogColor;
uniform float fogStart;
uniform float fogEnd;
uniform vec3 sunDir;
uniform vec3 cameraPos;
uniform float time;

out vec4 finalColor;

void main()
{
    // Decodificar dirección de flujo horizontal (r, g) y estado de corriente (b)
    vec2 flowDir = (fragColor.rg - vec2(0.5)) * 2.0;
    float isFlowing = fragColor.b;
    float shoreFactor = fragColor.a;
    float depth = 1.0 - shoreFactor;
    float smoothDepth = smoothstep(0.0, 1.0, depth);

    vec3 N = normalize(fragNormal);
    if (!gl_FrontFacing) N = -N;

    // Desplazamiento animado de UV confinado al tile del atlas (12x12)
    vec2 atlasGrid = vec2(12.0, 12.0);
    vec2 tileCell = floor(fragTexCoord * atlasGrid);
    vec2 localUV = fract(fragTexCoord * atlasGrid);

    bool isSideWall = (abs(N.y) < 0.45);
    float px = fragPosition.x;
    float pz = fragPosition.z;
    float py = fragPosition.y;

    // Desfase orgánico no periódico por posición para evitar patrones repetitivos
    float organicPhase = sin(px * 0.53 + pz * 0.79) * cos(px * 0.71 - pz * 0.43);

    vec4 texColor;
    if (isSideWall) {
        // Cascadas y paredes laterales 3D: caída vertical con turbulencia cruzada
        vec2 scrollA = vec2(sin(px * 1.9 + py * 1.3 + time * 1.7) * 0.06, time * 1.25);
        vec2 scrollB = vec2(cos(pz * 2.1 - py * 1.7 - time * 1.3) * 0.06, time * 0.95 + 0.37);
        vec2 uvA = (tileCell + clamp(fract(localUV + scrollA), 0.08, 0.92)) / atlasGrid;
        vec2 uvB = (tileCell + clamp(fract(localUV + scrollB), 0.08, 0.92)) / atlasGrid;
        texColor = mix(texture(texture0, uvA), texture(texture0, uvB), 0.45);
    } else if (isFlowing > 0.5) {
        // Agua en corriente sobre pendientes o canales
        vec2 dir = (length(flowDir) > 0.05) ? normalize(flowDir) : vec2(0.0, 0.0);
        vec2 swirlA = vec2(sin(time * 1.15 + pz * 1.3 + organicPhase), cos(time * 0.95 + px * 1.4 - organicPhase)) * 0.05;
        vec2 swirlB = vec2(cos(time * 0.85 - px * 1.2 + organicPhase), sin(time * 1.05 - pz * 1.5)) * 0.05;
        vec2 uvA = (tileCell + clamp(fract(localUV - dir * (time * 0.42) + swirlA), 0.08, 0.92)) / atlasGrid;
        vec2 uvB = (tileCell + clamp(fract(localUV - dir * (time * 0.28) + swirlB + vec2(0.41, 0.27)), 0.08, 0.92)) / atlasGrid;
        texColor = mix(texture(texture0, uvA), texture(texture0, uvB), 0.5);
    } else {
        // Lagos, piscinas y charcos en calma: doble muestreo en direcciones opuestas
        // para que el agua brille de forma orgánica en su sitio sin marchar hacia un lado
        vec2 driftA = vec2(
            sin(time * 0.57 + pz * 0.83 + organicPhase) * 0.055,
            cos(time * 0.49 - px * 0.77 + organicPhase) * 0.055
        );
        vec2 driftB = vec2(
            cos(time * 0.43 - pz * 0.91 - organicPhase) * 0.055,
            sin(time * 0.61 + px * 0.69 - organicPhase) * 0.055
        );
        vec2 uvA = (tileCell + clamp(fract(localUV + driftA), 0.08, 0.92)) / atlasGrid;
        vec2 uvB = (tileCell + clamp(fract(localUV + driftB + vec2(0.37, 0.53)), 0.08, 0.92)) / atlasGrid;
        texColor = mix(texture(texture0, uvA), texture(texture0, uvB), 0.5);
    }

    // Perturbación multidireccional cruzada de la normal 3D (sin bandas paralelas)
    float rX = (sin(px * 1.7 + pz * 0.9 + time * 1.15 + organicPhase)
              + cos(px * 1.3 - pz * 1.6 - time * 0.87)) * 0.032;
    float rZ = (cos(pz * 1.8 - px * 0.8 + time * 0.93 - organicPhase)
              + sin(pz * 1.2 + px * 1.5 - time * 1.27)) * 0.032;
    vec3 perturbedN = normalize(N + vec3(rX, 0.0, rZ) * clamp(abs(N.y), 0.2, 1.0));

    // Dirección de vista y sol
    vec3 toCam = normalize(cameraPos - fragPosition);
    vec3 sun = normalize(sunDir);

    // Iluminación Voxel (Luz solar + Luz cálida de antorchas/hornos)
    float sunDay = clamp(sun.y * 1.6 + 0.25, 0.06, 1.0);
    float voxelSun = clamp(fragLight.x, 0.0, 1.0);
    float voxelBlock = clamp(fragLight.y, 0.0, 1.0);
    // Si el malla de agua aún no tiene luz calculada (0,0), usar luz solar por defecto
    if (voxelSun < 0.001 && voxelBlock < 0.001) {
        voxelSun = 1.0;
    }
    vec3 envLight = max(vec3(voxelSun * sunDay), vec3(voxelBlock * 1.05, voxelBlock * 0.92, voxelBlock * 0.72));
    envLight = max(envLight, vec3(0.05));

    // Colores base del agua: azul cristalino natural en orillas y azul marino profundo en el centro
    vec3 shallowColor = vec3(0.10, 0.43, 0.72);
    vec3 deepColor    = vec3(0.03, 0.21, 0.58);
    vec3 waterBase    = mix(shallowColor, deepColor, smoothDepth);
    if (isSideWall) {
        // Las cascadas y paredes laterales 3D tienen un tono más aireado/espumoso
        waterBase = mix(shallowColor, vec3(0.52, 0.78, 0.92), 0.35);
    }

    vec3 baseRGB = mix(texColor.rgb, waterBase, 0.68);

    // Sombreado 3D según orientación de la cara (pendientes, cascadas, laderas)
    float ndotl = clamp(dot(perturbedN, sun) * 0.32 + 0.76, 0.52, 1.10);

    // Efecto Fresnel y brillo especular del sol
    float fresnel = pow(1.0 - clamp(dot(perturbedN, toCam), 0.0, 1.0), 3.2);
    vec3 halfVec = normalize(sun + toCam);
    float spec = pow(max(dot(perturbedN, halfVec), 0.0), 56.0) * clamp(sun.y * 2.0, 0.0, 1.0) * voxelSun;

    // Espuma sutil en cascadas y borde inmediato de la orilla (sin anillos ni líneas blancas)
    float foamPulse = 0.5 + 0.25 * sin(time * 1.35 + px * 1.9 - pz * 1.4 + organicPhase)
                          + 0.25 * cos(time * 0.95 - px * 1.3 + pz * 2.1);
    float shoreFoam = smoothstep(0.76, 0.98, shoreFactor) * (0.08 + 0.06 * foamPulse);
    float waterfallFoam = isSideWall ? (0.14 + 0.08 * sin(py * 4.2 + time * 4.5 + organicPhase)) : 0.0;
    float totalFoam = clamp(shoreFoam + waterfallFoam, 0.0, 0.38);

    vec3 skyReflect = mix(baseRGB, max(fogColor, vec3(0.14, 0.32, 0.52)), fresnel * 0.34);
    vec3 litWater = skyReflect * ndotl * envLight;
    litWater = mix(litWater, vec3(0.88, 0.95, 1.0) * envLight, totalFoam);
    litWater += vec3(1.0, 0.95, 0.82) * (spec * 0.42);

    float alpha = mix(0.86, 0.75, shoreFactor);
    if (isSideWall) alpha = 0.80;
    finalColor = vec4(litWater, alpha);

    // Niebla de distancia y atardecer coherente con el skybox
    float fogFactor = clamp((viewDist - fogStart) / (fogEnd - fogStart), 0.0, 1.0);
    vec3 viewDir = -toCam;
    float sunHeight = sun.y;
    float sunsetFactor = clamp(1.0 - abs(sunHeight - 0.05) * 6.0, 0.0, 1.0);
    float sunDot = dot(viewDir, sun);
    float sunsetDirectional = smoothstep(0.5, 1.0, sunDot) * sunsetFactor;
    vec3 sunsetColor = vec3(1.0, 0.4, 0.1) * sunsetDirectional;
    vec3 dynamicFogColor = fogColor + sunsetColor;

    finalColor.rgb = mix(finalColor.rgb, dynamicFogColor, fogFactor);
}