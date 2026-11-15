#version 330

in vec3 vertexPosition;
in vec2 vertexTexCoord;
in vec2 vertexTexCoord2;
in vec3 vertexNormal;
in vec4 vertexColor;

uniform mat4 mvp;
uniform mat4 matModel;
uniform vec3 cameraPos;
uniform float time;

out vec2 fragTexCoord;
out vec2 fragLight;
out vec3 fragNormal;
out vec4 fragColor;
out vec3 fragPosition;
out float viewDist;

void main()
{
    fragTexCoord = vertexTexCoord;
    fragLight = vertexTexCoord2;
    fragNormal = normalize(vertexNormal);
    fragColor = vertexColor;

    vec3 animatedPos = vertexPosition;
    vec3 baseWorldPos = vec3(matModel * vec4(animatedPos, 1.0));

    // Desfase espacial orgánico para romper cualquier ritmo uniforme o líneas paralelas
    float px = baseWorldPos.x;
    float pz = baseWorldPos.z;
    float spatialPhase = sin(px * 0.41 + pz * 0.67) * cos(px * 0.59 - pz * 0.31) * 2.4;

    // Interferencia de 4 ondas cruzadas en direcciones opuestas y velocidades inconmensurables
    // (crea un vaivén estacionario natural en lugar de olas marchando hacia un mismo lado)
    float w1 = sin(time * 1.13 + px * 1.35 + pz * 0.85 + spatialPhase);
    float w2 = sin(time * 0.83 - px * 1.15 + pz * 1.25 - spatialPhase * 0.7);
    float w3 = cos(time * 1.41 + px * 0.75 - pz * 1.55 + spatialPhase * 0.5);
    float w4 = cos(time * 0.67 - px * 1.45 - pz * 0.65);
    float wave = (w1 + w2 + w3 + w4) * 0.25;

    // En orillas/charcos (vertexColor.a alto) y cascadas verticales (normal.y -> 0.0)
    // mantenemos la superficie completamente estable y plana
    float shoreMask = smoothstep(0.88, 0.20, vertexColor.a);
    float upMask = clamp(abs(vertexNormal.y), 0.0, 1.0);

    animatedPos.y += wave * 0.012 * shoreMask * upMask;

    fragPosition = vec3(matModel * vec4(animatedPos, 1.0));
    viewDist = length(fragPosition - cameraPos);
    gl_Position = mvp * vec4(animatedPos, 1.0);
}