#version 330

// Fondo reproyectado desde la cubemap de la sonda.
// Para cada pixel se reconstruye el rayo de vision y se muestrea la cara
// correspondiente de la sonda. Esto sustituye al splat de texeles de cielo:
// los huecos entre siluetas los rellena el color que la sonda vio en esa
// direccion (cielo o continuacion del objeto), sin halos.

in vec2 vNdc;
out vec4 finalColor;

uniform mat4 invViewProj;
uniform vec3 cameraPos;
uniform int probeRes;

uniform sampler2D colorTex0;
uniform sampler2D colorTex1;
uniform sampler2D colorTex2;
uniform sampler2D colorTex3;
uniform sampler2D colorTex4;
uniform sampler2D colorTex5;

vec4 read_color(int face, ivec2 p) {
    if (face == 0) return texelFetch(colorTex0, p, 0);
    if (face == 1) return texelFetch(colorTex1, p, 0);
    if (face == 2) return texelFetch(colorTex2, p, 0);
    if (face == 3) return texelFetch(colorTex3, p, 0);
    if (face == 4) return texelFetch(colorTex4, p, 0);
    return texelFetch(colorTex5, p, 0);
}

// Misma convencion de caras que pixelart_splat.vs / la captura GL.
vec3 dir_to_face_uv(vec3 dir) {
    vec3 a = abs(dir);
    float face;
    float u;
    float v;
    if (a.x >= a.y && a.x >= a.z) {
        if (dir.x > 0.0) { face = 0.0; u = -dir.z / a.x; v = -dir.y / a.x; }
        else             { face = 1.0; u =  dir.z / a.x; v = -dir.y / a.x; }
    } else if (a.y >= a.x && a.y >= a.z) {
        if (dir.y > 0.0) { face = 2.0; u = dir.x / a.y; v =  dir.z / a.y; }
        else             { face = 3.0; u = dir.x / a.y; v = -dir.z / a.y; }
    } else {
        if (dir.z > 0.0) { face = 4.0; u =  dir.x / a.z; v = -dir.y / a.z; }
        else             { face = 5.0; u = -dir.x / a.z; v = -dir.y / a.z; }
    }
    return vec3(face, u * 0.5 + 0.5, v * 0.5 + 0.5);
}

void main() {
    // Punto del plano lejano para este pixel; el rayo va de la camara a el.
    vec4 farPoint = invViewProj * vec4(vNdc, 1.0, 1.0);
    vec3 ray = normalize(farPoint.xyz / farPoint.w - cameraPos);

    vec3 fuv = dir_to_face_uv(ray);
    int face = int(fuv.x + 0.5);
    int n = probeRes;
    int px = clamp(int(fuv.y * float(n)), 0, n - 1);
    int py = clamp(int(fuv.z * float(n)), 0, n - 1);

    vec4 c = read_color(face, ivec2(px, py));
    finalColor = vec4(c.rgb, 1.0);
}
