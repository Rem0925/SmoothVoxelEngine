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

out vec2 fragTexCoord;
out vec2 fragTexCoord2;
out vec4 fragColor;
out vec3 fragPosition;
out vec3 fragCamRelPos;
out float viewDist;
out vec2 outFoliageFlags;
out vec3 fragLightAO;

void main()
{
    uint flags = uint(vertexNormal.w * 255.0 + 0.5);
    bool waves_pri   = (flags & 1u) != 0u;
    bool waves_sec   = (flags & 2u) != 0u;
    bool foliage_pri = (flags & 4u) != 0u;
    bool foliage_sec = (flags & 8u) != 0u;

    fragTexCoord = vertexTexCoord;
    fragTexCoord2 = vertexTexCoord2;
    fragColor = vertexColor;
    outFoliageFlags = vec2(foliage_pri ? 1.0 : 0.0, foliage_sec ? 1.0 : 0.0);
    fragLightAO = vertexNormal.xyz;

    vec3 animatedPos = vertexPosition;
    if (waves_pri || waves_sec) {
        animatedPos.x += sin(time * 0.8 + vertexPosition.y + vertexPosition.z) * 0.15;
        animatedPos.z += cos(time * 0.6 + vertexPosition.x) * 0.15;
    }

    fragPosition = animatedPos;
    fragCamRelPos = animatedPos - cameraPos;
    viewDist = length(fragCamRelPos);
    gl_Position = mvp * vec4(animatedPos, 1.0);
}
