#include "rendering/CelestialRenderer.hpp"
#include "rendering/Skybox.hpp"
#include "core/Config.hpp"
#include <raylib.h>
#include <raymath.h>
#include <rlgl.h>
#include <cmath>
#include <algorithm>

void DrawCelestialScene(Camera3D camera, float day_time, float light_intensity,
                        Texture2D tex_sun, Texture2D tex_moon, Texture2D tex_clouds,
                        Texture2D sky_side, Texture2D sky_top, Texture2D sky_bottom,
                        Shader skyboxShader, int skyboxSunDirLoc, int skyboxViewRotLoc, int skyboxCamPosLoc,
                        Material mat_solid, int solidSunDirLoc,
                        Material mat_plants, int plantsSunDirLoc,
                        Material mat_water, int waterSunDirLoc,
                        float rain_intensity)
{
    float orbit_r = std::max(400.0f, Config::get_fog_end() * 1.05f);
    Vector3 sun_center = { camera.position.x + orbit_r * std::cos(day_time), camera.position.y + orbit_r * std::sin(day_time), camera.position.z };
    Vector3 sun_dir_vec = Vector3Normalize(Vector3Subtract(sun_center, camera.position));

    SetShaderValue(skyboxShader, skyboxSunDirLoc, &sun_dir_vec, SHADER_UNIFORM_VEC3);
    SetShaderValue(skyboxShader, skyboxCamPosLoc, &camera.position, SHADER_UNIFORM_VEC3);

    Vector3 cam_forward = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
    Vector3 cam_right = Vector3Normalize(Vector3CrossProduct(cam_forward, camera.up));
    Vector3 cam_up = Vector3CrossProduct(cam_right, cam_forward);
    Matrix viewRotMat = { 0 };
    viewRotMat.m0 = cam_right.x;     viewRotMat.m1 = cam_right.y;     viewRotMat.m2 = cam_right.z;
    viewRotMat.m4 = cam_up.x;        viewRotMat.m5 = cam_up.y;        viewRotMat.m6 = cam_up.z;
    viewRotMat.m8 = -cam_forward.x;  viewRotMat.m9 = -cam_forward.y;  viewRotMat.m10 = -cam_forward.z;
    viewRotMat.m15 = 1.0f;
    SetShaderValueMatrix(skyboxShader, skyboxViewRotLoc, viewRotMat);
    SetShaderValue(mat_solid.shader, solidSunDirLoc, &sun_dir_vec, SHADER_UNIFORM_VEC3);
    SetShaderValue(mat_plants.shader, plantsSunDirLoc, &sun_dir_vec, SHADER_UNIFORM_VEC3);
    SetShaderValue(mat_water.shader, waterSunDirLoc, &sun_dir_vec, SHADER_UNIFORM_VEC3);

    BeginShaderMode(skyboxShader);
    DrawSkybox(camera, sky_side, sky_top, sky_bottom, light_intensity);
    EndShaderMode();

    rlDisableDepthMask();
    rlDisableDepthTest();
    rlDisableBackfaceCulling();

    float sun_y = std::sin(day_time);
    float rf = std::clamp(rain_intensity, 0.0f, 1.0f);
    float sun_alpha = std::clamp((sun_y + 0.15f) / 0.05f, 0.0f, 1.0f) * (1.0f - rf * 0.95f);
    float moon_alpha = std::clamp((-sun_y + 0.15f) / 0.05f, 0.0f, 1.0f) * (1.0f - rf * 0.85f);

    rlEnableColorBlend();

    rlPushMatrix();
        rlTranslatef(camera.position.x, camera.position.y, camera.position.z);

        if (sun_alpha > 0) {
            rlPushMatrix();
                rlRotatef(day_time * RAD2DEG, 0, 0, 1);
                rlTranslatef(orbit_r, 0.0f, 0.0f);
                rlRotatef(-90, 0, 1, 0);

                rlSetTexture(tex_sun.id);
                rlBegin(RL_QUADS);
                    rlColor4ub(255, 255, 255, (unsigned char)(sun_alpha * 255.0f));
                    rlTexCoord2f(0, 0); rlVertex3f(-40.0f, 40.0f, 0.0f);
                    rlTexCoord2f(0, 1); rlVertex3f(-40.0f, -40.0f, 0.0f);
                    rlTexCoord2f(1, 1); rlVertex3f(40.0f, -40.0f, 0.0f);
                    rlTexCoord2f(1, 0); rlVertex3f(40.0f, 40.0f, 0.0f);
                rlEnd();
                rlSetTexture(0);
            rlPopMatrix();
        }

        if (moon_alpha > 0) {
            rlPushMatrix();
                rlRotatef(day_time * RAD2DEG + 180.0f, 0, 0, 1);
                rlTranslatef(orbit_r, 0.0f, 0.0f);
                rlRotatef(-90, 0, 1, 0);

                rlSetTexture(tex_moon.id);
                rlBegin(RL_QUADS);
                    rlColor4ub(255, 255, 255, (unsigned char)(moon_alpha * 255.0f));
                    rlTexCoord2f(0, 0); rlVertex3f(-30.0f, 30.0f, 0.0f);
                    rlTexCoord2f(0, 1); rlVertex3f(-30.0f, -30.0f, 0.0f);
                    rlTexCoord2f(1, 1); rlVertex3f(30.0f, -30.0f, 0.0f);
                    rlTexCoord2f(1, 0); rlVertex3f(30.0f, 30.0f, 0.0f);
                rlEnd();
                rlSetTexture(0);
            rlPopMatrix();
        }
    rlPopMatrix();

    float cloud_offset = GetTime() * 0.02f;
    // Mismo factor dia/noche que skybox.fs (dayFactor) para que las nubes se oscurezcan de noche
    float cloud_day = std::clamp(sun_y * 2.0f + 0.2f, 0.0f, 1.0f);
    cloud_day = cloud_day * cloud_day * (3.0f - 2.0f * cloud_day);
    float day_r = 255.0f - 125.0f * rf;
    float day_g = 255.0f - 120.0f * rf;
    float day_b = 255.0f - 106.0f * rf;
    // Azul pizarra nocturno iluminado por la luna (mantiene silueta y capas visibles sobre #0E121C)
    float night_r = 94.0f - 18.0f * rf;
    float night_g = 112.0f - 20.0f * rf;
    float night_b = 148.0f - 24.0f * rf;
    unsigned char cloud_r = (unsigned char)std::clamp((int)(night_r + (day_r - night_r) * cloud_day), 0, 255);
    unsigned char cloud_g = (unsigned char)std::clamp((int)(night_g + (day_g - night_g) * cloud_day), 0, 255);
    unsigned char cloud_b = (unsigned char)std::clamp((int)(night_b + (day_b - night_b) * cloud_day), 0, 255);
    float cloud_alpha_max = (220.0f + 32.0f * rf) * (0.85f + 0.15f * cloud_day);
    rlPushMatrix();
        rlTranslatef(camera.position.x, 250.0f, camera.position.z);
        rlRotatef(90, 1, 0, 0);
        rlSetTexture(tex_clouds.id);
        rlBegin(RL_QUADS);
            int grid = 16;
            float size = std::max(480.0f, Config::get_fog_end() * 1.30f);
            float step = size * 2.0f / grid;
            float uv_c = 4.0f;
            for (int x = 0; x < grid; x++) {
                for (int y = 0; y < grid; y++) {
                    float x1 = -size + x * step;
                    float y1 = -size + y * step;
                    float x2 = x1 + step;
                    float y2 = y1 + step;

                    float d11 = std::sqrt(x1*x1 + y1*y1);
                    float d12 = std::sqrt(x1*x1 + y2*y2);
                    float d21 = std::sqrt(x2*x2 + y1*y1);
                    float d22 = std::sqrt(x2*x2 + y2*y2);

                    float max_d = size * 0.9375f;
                    float fade_dist = size * 0.3125f;

                    float f11 = std::clamp((max_d - d11) / fade_dist, 0.0f, 1.0f);
                    float f12 = std::clamp((max_d - d12) / fade_dist, 0.0f, 1.0f);
                    float f21 = std::clamp((max_d - d21) / fade_dist, 0.0f, 1.0f);
                    float f22 = std::clamp((max_d - d22) / fade_dist, 0.0f, 1.0f);

                    float tex_u1 = ((y1 + size) / (size*2)) * uv_c;
                    float tex_u2 = ((y2 + size) / (size*2)) * uv_c;
                    float tex_v1 = cloud_offset + ((x1 + size) / (size*2)) * uv_c;
                    float tex_v2 = cloud_offset + ((x2 + size) / (size*2)) * uv_c;

                    rlColor4ub(cloud_r, cloud_g, cloud_b, (unsigned char)(f11 * cloud_alpha_max));
                    rlTexCoord2f(tex_u1, tex_v1); rlVertex3f(x1, y1, 0.0f);
                    rlColor4ub(cloud_r, cloud_g, cloud_b, (unsigned char)(f21 * cloud_alpha_max));
                    rlTexCoord2f(tex_u1, tex_v2); rlVertex3f(x2, y1, 0.0f);
                    rlColor4ub(cloud_r, cloud_g, cloud_b, (unsigned char)(f22 * cloud_alpha_max));
                    rlTexCoord2f(tex_u2, tex_v2); rlVertex3f(x2, y2, 0.0f);
                    rlColor4ub(cloud_r, cloud_g, cloud_b, (unsigned char)(f12 * cloud_alpha_max));
                    rlTexCoord2f(tex_u2, tex_v1); rlVertex3f(x1, y2, 0.0f);
                }
            }
        rlEnd();
        rlSetTexture(0);
    rlPopMatrix();

    rlDrawRenderBatchActive();
    rlEnableBackfaceCulling();
    rlEnableDepthTest();
    rlEnableDepthMask();
}
