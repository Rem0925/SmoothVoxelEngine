#version 330

// Compact 28-byte interleaved vertex layout
layout(location = 0) in vec3 vertexPosition;
layout(location = 1) in vec2 vertexTexCoord;
layout(location = 2) in vec4 vertexNormal; // x=AO, y=sunLight, z=blockLight, w=bitflags/255
layout(location = 3) in vec4 vertexColor;
layout(location = 5) in vec2 vertexTexCoord2;

uniform mat4 mvp;
uniform float time;
uniform vec3 cameraPos;
uniform int pixelArtMode; // 1 = pixel art 3D activo: sin ondeo de hojas/pasto/bloques

out vec2 fragTexCoord;
out vec2 fragTexCoord2;
out vec4 fragColor;
out vec3 fragPosition;
out vec3 fragCamRelPos;
out float viewDist;
out vec2 outFoliageFlags;
out vec3 fragLightAO;
out float outFlameCore;
out float outFlameHalo;
out float outFlamePulse;
out float outFirefly;

void main()
{
    uint flags = uint(vertexNormal.w * 255.0 + 0.5);
    bool waves_pri   = (flags & 1u) != 0u;
    bool waves_sec   = (flags & 2u) != 0u;
    bool foliage_pri = (flags & 4u) != 0u;
    bool foliage_sec = (flags & 8u) != 0u;
    bool flame_sway  = (flags & 16u) != 0u;
    bool flame_halo  = (flags & 32u) != 0u;
    bool firefly     = (flags & 64u) != 0u;

    fragTexCoord = vertexTexCoord;
    fragTexCoord2 = vertexTexCoord2;
    fragColor = vertexColor;
    outFoliageFlags = vec2(foliage_pri ? 1.0 : 0.0, foliage_sec ? 1.0 : 0.0);
    fragLightAO = vertexNormal.xyz;
    outFirefly = firefly ? 1.0 : 0.0;
    outFlameCore = flame_sway ? 1.0 : 0.0;
    outFlameHalo = flame_halo ? 1.0 : 0.0;

    float fseed = floor(vertexPosition.x) * 1.7 + floor(vertexPosition.z) * 2.3;
    outFlamePulse = 0.95 + 0.07 * sin(time * 4.2 + fseed) + 0.04 * sin(time * 7.3 + fseed * 1.6);

    vec3 animatedPos = vertexPosition;
    float windScale = (pixelArtMode == 1) ? 0.0 : 1.0;
    if (waves_pri || waves_sec) {
        animatedPos.x += sin(time * 0.8 + vertexPosition.y + vertexPosition.z) * 0.15 * windScale;
        animatedPos.z += cos(time * 0.6 + vertexPosition.x) * 0.15 * windScale;
    }
    if (flame_sway && flame_halo) {
        animatedPos.x += sin(time * 2.6 + fseed) * 0.005;
        animatedPos.z += cos(time * 2.2 + fseed * 1.3) * 0.005;
        animatedPos.y += sin(time * 3.8 + fseed * 2.1) * 0.008;
    }

    fragPosition = animatedPos;
    fragCamRelPos = animatedPos - cameraPos;
    viewDist = length(fragCamRelPos);
    gl_Position = mvp * vec4(animatedPos, 1.0);
}
