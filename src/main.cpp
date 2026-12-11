#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <iostream>
#include <cmath>
#include <vector>
#include <string>
#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <assimp/postprocess.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <unordered_map>
#include <limits>

// ==================== CAMERA STATE (ORBIT & INTERIOR FREE-LOOK) ====================
int g_scrWidth = 1280;
int g_scrHeight = 720;

float camYaw = 90.0f;           // Horizontal angle (degrees)
float camPitch = 20.0f;         // Vertical angle (degrees)
float camRadius = 5.4f;         // Distance from car center
float g_defaultCamRadius = 5.4f;
float g_defaultTargetY = 0.55f;
glm::vec3 camTarget(0.0f, 0.0f, 0.0f);

bool g_freeCam = false;
glm::vec3 freeCamPos(0.0f, 0.85f, 0.0f);
float freeYaw = -90.0f;
float freePitch = -8.0f;
glm::vec3 g_interiorLocalPos(0.0f, 0.85f, 0.25f);
glm::vec3 g_interiorLocalForward(0.0f, -0.12f, -1.0f);

bool isDragging = false;
bool isPanning = false;
double lastMouseX = 0.0, lastMouseY = 0.0;
bool autoRotate = true;
float carAngle = 0.0f;

int g_paintPreset = 0; // 0=default, 1=Guards Red, 2=Shark Blue, 3=GT Silver, 4=Acid Green
bool g_enableDetailMaps = false;

glm::vec3 computeOrbitCameraPos()
{
    float yawRad = glm::radians(camYaw);
    float pitchRad = glm::radians(camPitch);
    return glm::vec3(
        camTarget.x + camRadius * std::cos(pitchRad) * std::cos(yawRad),
        camTarget.y + camRadius * std::sin(pitchRad),
        camTarget.z + camRadius * std::cos(pitchRad) * std::sin(yawRad));
}

glm::vec3 computeFreeCamForward()
{
    float yawRad = glm::radians(freeYaw);
    float pitchRad = glm::radians(freePitch);
    return glm::normalize(glm::vec3(
        std::cos(pitchRad) * std::cos(yawRad),
        std::sin(pitchRad),
        std::cos(pitchRad) * std::sin(yawRad)));
}

void enterInteriorCamera()
{
    glm::mat3 carRot = glm::mat3(glm::rotate(glm::mat4(1.0f), carAngle, glm::vec3(0.0f, 1.0f, 0.0f)));
    freeCamPos = carRot * g_interiorLocalPos;
    glm::vec3 worldFwd = glm::normalize(carRot * g_interiorLocalForward);
    freePitch = glm::degrees(std::asin(std::clamp(worldFwd.y, -0.99f, 0.99f)));
    freeYaw = glm::degrees(std::atan2(worldFwd.z, worldFwd.x));
    g_freeCam = true;
    autoRotate = false;
}

void framebuffer_size_callback(GLFWwindow *window, int width, int height)
{
    g_scrWidth = width;
    g_scrHeight = height;
    glViewport(0, 0, width, height);
}

void mouse_button_callback(GLFWwindow *window, int button, int action, int mods)
{
    if (button == GLFW_MOUSE_BUTTON_LEFT)
    {
        isDragging = (action == GLFW_PRESS);
        if (isDragging)
            glfwGetCursorPos(window, &lastMouseX, &lastMouseY);
    }
    else if (button == GLFW_MOUSE_BUTTON_RIGHT || button == GLFW_MOUSE_BUTTON_MIDDLE)
    {
        isPanning = (action == GLFW_PRESS);
        if (isPanning)
            glfwGetCursorPos(window, &lastMouseX, &lastMouseY);
    }
}

void cursor_pos_callback(GLFWwindow *window, double xpos, double ypos)
{
    if (!isDragging && !isPanning)
        return;

    float dx = static_cast<float>(xpos - lastMouseX);
    float dy = static_cast<float>(ypos - lastMouseY);
    lastMouseX = xpos;
    lastMouseY = ypos;

    if (g_freeCam)
    {
        if (isDragging)
        {
            const float lookSensitivity = 0.22f;
            freeYaw += dx * lookSensitivity;
            freePitch = std::clamp(freePitch - dy * lookSensitivity, -85.0f, 85.0f);
        }
        else if (isPanning)
        {
            glm::vec3 fwd = computeFreeCamForward();
            glm::vec3 right = glm::normalize(glm::cross(fwd, glm::vec3(0.0f, 1.0f, 0.0f)));
            glm::vec3 up = glm::normalize(glm::cross(right, fwd));
            freeCamPos += (-right * dx + up * dy) * 0.0025f;
        }
        return;
    }

    if (isDragging)
    {
        const float sensitivity = 0.3f;
        camYaw += dx * sensitivity;
        camPitch = std::clamp(camPitch + dy * sensitivity, -60.0f, 85.0f);
    }
    else if (isPanning)
    {
        glm::vec3 camPos = computeOrbitCameraPos();
        glm::vec3 fwd = glm::normalize(camTarget - camPos);
        glm::vec3 right = glm::normalize(glm::cross(fwd, glm::vec3(0.0f, 1.0f, 0.0f)));
        glm::vec3 up = glm::normalize(glm::cross(right, fwd));
        float panScale = std::max(0.0008f, camRadius * 0.0018f);
        camTarget += (-right * dx + up * dy) * panScale;
    }
}

void scroll_callback(GLFWwindow *window, double xoffset, double yoffset)
{
    if (g_freeCam)
    {
        freeCamPos += computeFreeCamForward() * static_cast<float>(yoffset) * 0.25f;
        return;
    }

    float step = std::max(0.08f, camRadius * 0.14f);
    camRadius = std::clamp(camRadius - static_cast<float>(yoffset) * step, 0.15f, 20.0f);
}

void key_callback(GLFWwindow *window, int key, int scancode, int action, int mods)
{
    if (action != GLFW_PRESS)
        return;

    if (key == GLFW_KEY_ESCAPE)
        glfwSetWindowShouldClose(window, true);
    else if (key == GLFW_KEY_SPACE)
        autoRotate = !autoRotate;
    else if (key == GLFW_KEY_R)
    {
        g_freeCam = false;
        camYaw = 90.0f;
        camPitch = 20.0f;
        camRadius = g_defaultCamRadius;
        camTarget = glm::vec3(0.0f, g_defaultTargetY, 0.0f);
        carAngle = 0.0f;
    }
    else if (key == GLFW_KEY_C)
    {
        if (!g_freeCam)
        {
            glm::vec3 camPos = computeOrbitCameraPos();
            glm::vec3 dir = glm::normalize(camTarget - camPos);
            freeCamPos = camPos;
            freePitch = glm::degrees(std::asin(std::clamp(dir.y, -0.99f, 0.99f)));
            freeYaw = glm::degrees(std::atan2(dir.z, dir.x));
            g_freeCam = true;
        }
        else
        {
            g_freeCam = false;
        }
    }
    else if (key == GLFW_KEY_I)
    {
        enterInteriorCamera();
    }
    else if (key >= GLFW_KEY_1 && key <= GLFW_KEY_5)
    {
        g_paintPreset = key - GLFW_KEY_1;
    }
    else if (key == GLFW_KEY_M)
    {
        g_enableDetailMaps = !g_enableDetailMaps;
    }
}

// ==================== PBR SHADERS ====================
const char *vertexShaderSource = R"(#version 450 core
layout (location = 0) in vec3 aPos;
layout (location = 1) in vec3 aNormal;
layout (location = 2) in vec2 aTexCoords;

out vec3 Normal;
out vec3 WorldPos;
out vec2 TexCoords;

uniform mat4 model;
uniform mat4 view;
uniform mat4 projection;
uniform vec4 clipPlane;

void main()
{
    WorldPos = vec3(model * vec4(aPos, 1.0));
    Normal = mat3(transpose(inverse(model))) * aNormal;
    TexCoords = aTexCoords;
    gl_ClipDistance[0] = dot(vec4(WorldPos, 1.0), clipPlane);
    gl_Position = projection * view * vec4(WorldPos, 1.0);
}
)";

const char *fragmentShaderSource = R"(#version 450 core
out vec4 FragColor;

in vec3 Normal;
in vec3 WorldPos;
in vec2 TexCoords;

// Base PBR Material Parameters
uniform vec3 albedo;
uniform float metallic;
uniform float roughness;
uniform float ao;
uniform vec3 emissive;

// Material Texture Maps
uniform sampler2D albedoMap;
uniform sampler2D normalMap;
uniform sampler2D roughnessMap;
uniform int hasAlbedoMap;
uniform int hasNormalMap;
uniform int hasRoughnessMap;
uniform float normalStrength;
uniform int flipNormalY;
uniform int roughnessIsGloss;
uniform int alphaCutout;

// Automotive Extensions
uniform float clearcoat;
uniform float clearcoatRoughness;
uniform float opacity;
uniform int isGlass;

// IBL Maps
uniform samplerCube irradianceMap;
uniform samplerCube prefilterMap;
uniform sampler2D brdfLUT;
uniform float iblExposure;

// Planar Mirror
uniform sampler2D mirrorMap;
uniform int isMirror;
uniform int hasMirrorMap;
uniform vec2 screenSize;

// Showroom Multi-Light Rig and Camera
const int NUM_LIGHTS = 6;
uniform vec3 lightPositions[NUM_LIGHTS];
uniform vec3 lightColors[NUM_LIGHTS];
uniform vec3 camPos;

const float PI = 3.14159265359;

float DistributionGGX(vec3 N, vec3 H, float rough) {
    float a = rough * rough;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0);
    float denom = (NdotH * NdotH * (a2 - 1.0) + 1.0);
    return a2 / (PI * denom * denom + 0.0001);
}

float GeometrySchlickGGX(float NdotV, float rough) {
    float r = (rough + 1.0);
    float k = (r * r) / 8.0;
    return NdotV / (NdotV * (1.0 - k) + k + 0.0001);
}

float GeometrySmith(vec3 N, vec3 V, vec3 L, float rough) {
    return GeometrySchlickGGX(max(dot(N, V), 0.0), rough) *
           GeometrySchlickGGX(max(dot(N, L), 0.0), rough);
}

vec3 FresnelSchlick(float cosTheta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec3 FresnelSchlickRoughness(float cosTheta, vec3 F0, float rough) {
    return F0 + (max(vec3(1.0 - rough), F0) - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec3 ACESFilm(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

vec3 perturbNormal(vec3 N, vec3 worldPos, vec2 uv) {
    vec3 rawN = texture(normalMap, uv).xyz;
    if (rawN.z < 0.5) return N; // Reject grayscale/inverted bump maps
    vec3 mapN = rawN * 2.0 - 1.0;
    if (flipNormalY == 1) mapN.y = -mapN.y;
    mapN.xy *= normalStrength;
    mapN = normalize(mapN);

    vec3 dp1  = dFdx(worldPos);
    vec3 dp2  = dFdy(worldPos);
    vec2 duv1 = dFdx(uv);
    vec2 duv2 = dFdy(uv);

    vec3 dp2perp = cross(dp2, N);
    vec3 dp1perp = cross(N, dp1);
    vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;
    vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;

    float maxLen2 = max(dot(T, T), dot(B, B));
    if (maxLen2 < 1e-8) return N;
    float invmax = inversesqrt(maxLen2);
    mat3 TBN = mat3(T * invmax, B * invmax, N);
    return normalize(TBN * mapN);
}

void main() {
    vec3 N = normalize(Normal);
    if (!gl_FrontFacing) {
        N = -N;
    }

    vec3 V = normalize(camPos - WorldPos);
    vec3 R = reflect(-V, N);
    float NdotV = max(dot(N, V), 0.001);

    const float MAX_REFLECTION_LOD = 4.0;

    // ==================== PLANAR MIRROR SHADER PATH ====================
    if (isMirror == 1) {
        vec3 mirrorColor;
        if (hasMirrorMap == 1) {
            vec2 screenUV = gl_FragCoord.xy / screenSize;
            mirrorColor = texture(mirrorMap, screenUV).rgb;
            // Subtle silvered automotive mirror glass absorption
            mirrorColor *= vec3(0.86, 0.91, 0.89);
        } else {
            // Fallback to studio IBL reflection when planar pass is skipped
            vec3 envRefl = textureLod(prefilterMap, R, 0.0).rgb * iblExposure;
            envRefl = ACESFilm(envRefl * vec3(0.86, 0.91, 0.89));
            mirrorColor = pow(envRefl, vec3(1.0 / 2.2));
        }

        // Subtle Fresnel grazing sheen on the mirror surface
        float fresnel = pow(1.0 - NdotV, 5.0);
        mirrorColor = mix(mirrorColor, vec3(0.95), fresnel * 0.10);

        FragColor = vec4(mirrorColor, 1.0);
        return;
    }

    // ==================== GLASS SHADER PATH ====================
    if (isGlass == 1) {
        vec3 F_glass = FresnelSchlick(NdotV, vec3(0.04));

        // Sharp environment reflection + Snell refraction (IOR ~ 1.52)
        vec3 reflectColor = textureLod(prefilterMap, R, 0.0).rgb;
        vec3 T = refract(-V, N, 1.0 / 1.52);
        if (length(T) < 0.001) T = R; // Total internal reflection fallback
        vec3 refractColor = textureLod(prefilterMap, T, 0.25).rgb * albedo;

        // Sharp direct specular glint on windshield
        vec3 directSpec = vec3(0.0);
        for (int i = 0; i < NUM_LIGHTS; ++i) {
            vec3 L = normalize(lightPositions[i] - WorldPos);
            vec3 H = normalize(V + L);
            float dist = length(lightPositions[i] - WorldPos);
            vec3 radiance = lightColors[i] / (dist * dist + 1.0);
            float NdotL = max(dot(N, L), 0.0);
            float D = DistributionGGX(N, H, 0.02);
            float G = GeometrySmith(N, V, L, 0.02);
            vec3 F_dir = FresnelSchlick(max(dot(H, V), 0.0), vec3(0.04));
            directSpec += ((D * G * F_dir) / (4.0 * NdotV * NdotL + 0.0001)) * radiance * NdotL;
        }

        vec3 color = mix(refractColor, reflectColor, F_glass.r) * iblExposure + directSpec;

        // Tone mapping + gamma
        color = ACESFilm(color);
        color = pow(color, vec3(1.0 / 2.2));

        // More transparent straight-on, mirror-like at grazing angles
        float finalAlpha = clamp(opacity + F_glass.r * (1.0 - opacity), 0.0, 1.0);
        FragColor = vec4(color, finalAlpha);
        return;
    }

    // ==================== OPAQUE + CLEAR COAT PBR PATH ====================
    vec3 baseAlbedo = albedo;
    if (hasAlbedoMap == 1) {
        vec4 texSample = texture(albedoMap, TexCoords);
        if (alphaCutout == 1 && texSample.a < 0.1) discard;
        baseAlbedo *= texSample.rgb;
    }

    // Keep smooth geometric normal for outer clear coat; perturb base normal for micro-detail
    vec3 N_geo = N;
    if (hasNormalMap == 1) {
        N = perturbNormal(N_geo, WorldPos, TexCoords);
    }
    vec3 R_base = reflect(-V, N);
    vec3 R_cc   = reflect(-V, N_geo);
    float NdotV_base = max(dot(N, V), 0.001);
    float NdotV_cc   = max(dot(N_geo, V), 0.001);

    float baseRoughness = roughness;
    if (hasRoughnessMap == 1) {
        float roughSample = texture(roughnessMap, TexCoords).g;
        if (roughnessIsGloss == 1) roughSample = 1.0 - roughSample;
        baseRoughness = clamp(roughSample, 0.06, 0.96);
    }

    vec3 F0 = mix(vec3(0.04), baseAlbedo, metallic);

    // 1. Direct Showroom Lights (Perturbed Base Layer + Smooth Clear Coat Layer)
    vec3 Lo = vec3(0.0);
    for (int i = 0; i < NUM_LIGHTS; ++i) {
        vec3 L = normalize(lightPositions[i] - WorldPos);
        vec3 H = normalize(V + L);
        float dist = length(lightPositions[i] - WorldPos);
        vec3 radiance = lightColors[i] / (dist * dist + 1.0);
        float NdotL_base = max(dot(N, L), 0.0);
        float NdotL_cc   = max(dot(N_geo, L), 0.0);

        float NDF = DistributionGGX(N, H, baseRoughness);
        float G   = GeometrySmith(N, V, L, baseRoughness);
        vec3 F    = FresnelSchlick(max(dot(H, V), 0.0), F0);

        vec3 baseSpec = (NDF * G * F) / (4.0 * NdotV_base * NdotL_base + 0.0001);
        vec3 kD = (vec3(1.0) - F) * (1.0 - metallic);
        vec3 baseBRDF = kD * baseAlbedo / PI + baseSpec;

        float Dc = DistributionGGX(N_geo, H, clearcoatRoughness);
        float Gc = GeometrySmith(N_geo, V, L, clearcoatRoughness);
        float Fc = FresnelSchlick(max(dot(H, V), 0.0), vec3(0.04)).r * clearcoat;
        float ccSpec = (Dc * Gc * Fc) / (4.0 * NdotV_cc * NdotL_cc + 0.0001);

        Lo += baseBRDF * (1.0 - Fc) * radiance * NdotL_base + vec3(ccSpec) * radiance * NdotL_cc;
    }

    // 2. Image-Based Lighting (Base Layer)
    vec3 F_ibl = FresnelSchlickRoughness(NdotV_base, F0, baseRoughness);
    vec3 kD_ibl = (1.0 - F_ibl) * (1.0 - metallic);
    vec3 irradiance = texture(irradianceMap, N).rgb;
    vec3 diffuse = irradiance * baseAlbedo;

    vec3 prefilteredColor = textureLod(prefilterMap, R_base, baseRoughness * MAX_REFLECTION_LOD).rgb;
    vec2 brdf = texture(brdfLUT, vec2(NdotV_base, baseRoughness)).rg;
    vec3 baseSpecIBL = prefilteredColor * (F_ibl * brdf.x + brdf.y);
    vec3 baseAmbient = (kD_ibl * diffuse + baseSpecIBL) * ao;

    // 3. Image-Based Lighting (Clear Coat Layer uses N_geo and R_cc)
    vec3 F_cc_ibl = FresnelSchlickRoughness(NdotV_cc, vec3(0.04), clearcoatRoughness);
    vec3 ccPrefiltered = textureLod(prefilterMap, R_cc, clearcoatRoughness * MAX_REFLECTION_LOD).rgb;
    vec2 ccBrdf = texture(brdfLUT, vec2(NdotV_cc, clearcoatRoughness)).rg;
    vec3 ccSpecIBL = clearcoat * ccPrefiltered * (F_cc_ibl * ccBrdf.x + ccBrdf.y);

    vec3 ambient = (baseAmbient * (1.0 - F_cc_ibl * clearcoat) + ccSpecIBL * ao) * iblExposure;
    vec3 color = ambient + Lo + emissive;

    // 4. HDR Tone Mapping and Gamma Correction
    color = ACESFilm(color);
    color = pow(color, vec3(1.0 / 2.2));

    FragColor = vec4(color, 1.0);
}
)";

// ==================== PROCEDURAL STUDIO IBL SHADERS ====================
const char *cubemapVertSrc = R"(#version 450 core
layout (location = 0) in vec3 aPos;
out vec3 WorldPos;
uniform mat4 projection;
uniform mat4 view;
void main() {
    WorldPos = aPos;
    gl_Position = projection * view * vec4(WorldPos, 1.0);
}
)";

const char *studioCubemapFragSrc = R"(#version 450 core
out vec4 FragColor;
in vec3 WorldPos;

void main() {
    vec3 dir = normalize(WorldPos);

    // Neutral dark studio base: dark floor, soft grey walls, dim ceiling
    vec3 floorCol = vec3(0.06, 0.065, 0.075);
    vec3 wallCol  = vec3(0.22, 0.24, 0.27);
    vec3 ceilCol  = vec3(0.16, 0.17, 0.20);

    vec3 color = mix(floorCol, wallCol, smoothstep(-0.25, 0.15, dir.y));
    color = mix(color, ceilCol, smoothstep(0.25, 0.75, dir.y));

    // Overhead HDR softbox strips for crisp automotive clear-coat highlights
    if (dir.y > 0.25) {
        vec2 p = dir.xz / dir.y;
        float stripL = smoothstep(0.32, 0.18, abs(p.x + 0.55)) * smoothstep(1.35, 1.15, abs(p.y));
        float stripR = smoothstep(0.32, 0.18, abs(p.x - 0.55)) * smoothstep(1.35, 1.15, abs(p.y));
        float centerPanel = smoothstep(0.45, 0.25, abs(p.x)) * smoothstep(0.60, 0.40, abs(p.y));
        color += vec3(7.5, 7.3, 7.0) * max(stripL, stripR);
        color += vec3(3.5, 3.6, 3.8) * centerPanel;
    }

    // Soft side light bands near the horizon to define door and fender curves
    float sideBand = smoothstep(0.22, 0.05, abs(dir.y - 0.18)) * smoothstep(0.45, 0.85, abs(dir.x));
    color += vec3(1.6, 1.65, 1.75) * sideBand;

    FragColor = vec4(color, 1.0);
}
)";

const char *irradianceFragSrc = R"(#version 450 core
out vec4 FragColor;
in vec3 WorldPos;
uniform samplerCube environmentMap;
const float PI = 3.14159265359;
void main() {
    vec3 N = normalize(WorldPos);
    vec3 irradiance = vec3(0.0);
    vec3 up    = abs(N.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(0.0, 0.0, 1.0);
    vec3 right = normalize(cross(up, N));
    up         = normalize(cross(N, right));

    float sampleDelta = 0.025;
    float nrSamples = 0.0;
    for (float phi = 0.0; phi < 2.0 * PI; phi += sampleDelta) {
        for (float theta = 0.0; theta < 0.5 * PI; theta += sampleDelta) {
            vec3 tangentSample = vec3(sin(theta) * cos(phi), sin(theta) * sin(phi), cos(theta));
            vec3 sampleVec = tangentSample.x * right + tangentSample.y * up + tangentSample.z * N;
            irradiance += texture(environmentMap, sampleVec).rgb * cos(theta) * sin(theta);
            nrSamples++;
        }
    }
    irradiance = PI * irradiance * (1.0 / float(nrSamples));
    FragColor = vec4(irradiance, 1.0);
}
)";

const char *prefilterFragSrc = R"(#version 450 core
out vec4 FragColor;
in vec3 WorldPos;
uniform samplerCube environmentMap;
uniform float roughness;
const float PI = 3.14159265359;

float DistributionGGX(vec3 N, vec3 H, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0);
    float denom = (NdotH * NdotH * (a2 - 1.0) + 1.0);
    return a2 / (PI * denom * denom);
}

float RadicalInverse_VdC(uint bits) {
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return float(bits) * 2.3283064365386963e-10;
}

vec2 Hammersley(uint i, uint N) {
    return vec2(float(i)/float(N), RadicalInverse_VdC(i));
}

vec3 ImportanceSampleGGX(vec2 Xi, vec3 N, float roughness) {
    float a = roughness * roughness;
    float phi = 2.0 * PI * Xi.x;
    float cosTheta = sqrt((1.0 - Xi.y) / (1.0 + (a*a - 1.0) * Xi.y));
    float sinTheta = sqrt(1.0 - cosTheta * cosTheta);
    vec3 H = vec3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);
    vec3 up = abs(N.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    vec3 tangent = normalize(cross(up, N));
    vec3 bitangent = cross(N, tangent);
    return normalize(tangent * H.x + bitangent * H.y + N * H.z);
}

void main() {
    vec3 N = normalize(WorldPos);
    vec3 R = N;
    vec3 V = R;
    const uint SAMPLE_COUNT = 1024u;
    vec3 prefilteredColor = vec3(0.0);
    float totalWeight = 0.0;

    for (uint i = 0u; i < SAMPLE_COUNT; ++i) {
        vec2 Xi = Hammersley(i, SAMPLE_COUNT);
        vec3 H = ImportanceSampleGGX(Xi, N, roughness);
        vec3 L = normalize(2.0 * dot(V, H) * H - V);
        float NdotL = max(dot(N, L), 0.0);
        if (NdotL > 0.0) {
            float D = DistributionGGX(N, H, roughness);
            float NdotH = max(dot(N, H), 0.0);
            float HdotV = max(dot(H, V), 0.0);
            float pdf = D * NdotH / (4.0 * HdotV) + 0.0001;
            float resolution = 512.0;
            float saTexel  = 4.0 * PI / (6.0 * resolution * resolution);
            float saSample = 1.0 / (float(SAMPLE_COUNT) * pdf + 0.0001);
            float mipLevel = roughness == 0.0 ? 0.0 : 0.5 * log2(saSample / saTexel);
            prefilteredColor += textureLod(environmentMap, L, mipLevel).rgb * NdotL;
            totalWeight += NdotL;
        }
    }
    FragColor = vec4(prefilteredColor / totalWeight, 1.0);
}
)";

const char *brdfVertSrc = R"(#version 450 core
layout (location = 0) in vec3 aPos;
layout (location = 1) in vec2 aTexCoords;
out vec2 TexCoords;
void main() {
    TexCoords = aTexCoords;
    gl_Position = vec4(aPos, 1.0);
}
)";

const char *brdfFragSrc = R"(#version 450 core
out vec2 FragColor;
in vec2 TexCoords;
const float PI = 3.14159265359;

float RadicalInverse_VdC(uint bits) {
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return float(bits) * 2.3283064365386963e-10;
}
vec2 Hammersley(uint i, uint N) { return vec2(float(i)/float(N), RadicalInverse_VdC(i)); }
vec3 ImportanceSampleGGX(vec2 Xi, vec3 N, float roughness) {
    float a = roughness * roughness;
    float phi = 2.0 * PI * Xi.x;
    float cosTheta = sqrt((1.0 - Xi.y) / (1.0 + (a*a - 1.0) * Xi.y));
    float sinTheta = sqrt(1.0 - cosTheta * cosTheta);
    vec3 H = vec3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);
    vec3 up = abs(N.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    vec3 tangent = normalize(cross(up, N));
    vec3 bitangent = cross(N, tangent);
    return normalize(tangent * H.x + bitangent * H.y + N * H.z);
}
float GeometrySchlickGGX(float NdotV, float roughness) {
    float a = roughness;
    float k = (a * a) / 2.0;
    return NdotV / (NdotV * (1.0 - k) + k);
}
float GeometrySmith(vec3 N, vec3 V, vec3 L, float roughness) {
    return GeometrySchlickGGX(max(dot(N, V), 0.0), roughness) *
           GeometrySchlickGGX(max(dot(N, L), 0.0), roughness);
}

void main() {
    float NdotV = TexCoords.x;
    float roughness = TexCoords.y;
    vec3 V = vec3(sqrt(1.0 - NdotV * NdotV), 0.0, NdotV);
    float A = 0.0, B = 0.0;
    vec3 N = vec3(0.0, 0.0, 1.0);
    const uint SAMPLE_COUNT = 1024u;
    for (uint i = 0u; i < SAMPLE_COUNT; ++i) {
        vec2 Xi = Hammersley(i, SAMPLE_COUNT);
        vec3 H = ImportanceSampleGGX(Xi, N, roughness);
        vec3 L = normalize(2.0 * dot(V, H) * H - V);
        float NdotL = max(L.z, 0.0);
        float NdotH = max(H.z, 0.0);
        float VdotH = max(dot(V, H), 0.0);
        if (NdotL > 0.0) {
            float G = GeometrySmith(N, V, L, roughness);
            float G_Vis = (G * VdotH) / (NdotH * NdotV);
            float Fc = pow(1.0 - VdotH, 5.0);
            A += (1.0 - Fc) * G_Vis;
            B += Fc * G_Vis;
        }
    }
    FragColor = vec2(A, B) / float(SAMPLE_COUNT);
}
)";

// ==================== SHADOW & GROUND SHADERS ====================
const char *shadowDepthVertSrc = R"(#version 450 core
layout (location = 0) in vec3 aPos;
uniform mat4 lightSpaceMatrix;
uniform mat4 model;
void main() {
    gl_Position = lightSpaceMatrix * model * vec4(aPos, 1.0);
}
)";

const char *shadowDepthFragSrc = R"(#version 450 core
void main() {}
)";

const char *groundVertSrc = R"(#version 450 core
layout (location = 0) in vec3 aPos;
out vec3 WorldPos;
out vec4 LightSpacePos;
uniform mat4 view;
uniform mat4 projection;
uniform mat4 lightSpaceMatrix;
void main() {
    WorldPos = aPos;
    LightSpacePos = lightSpaceMatrix * vec4(aPos, 1.0);
    gl_Position = projection * view * vec4(aPos, 1.0);
}
)";

const char *groundFragSrc = R"(#version 450 core
out vec4 FragColor;
in vec3 WorldPos;
in vec4 LightSpacePos;

uniform sampler2D shadowMap;
uniform mat4 invCarModel;   // Aligns undercarriage contact AO with the spinning car
uniform vec2 carHalfExtents; // (halfWidth, halfLength)
uniform float groundRadius;

float computePCFShadow(vec4 fragPosLightSpace) {
    vec3 projCoords = fragPosLightSpace.xyz / fragPosLightSpace.w;
    projCoords = projCoords * 0.5 + 0.5;
    if (projCoords.z > 1.0 || projCoords.x < 0.0 || projCoords.x > 1.0 ||
        projCoords.y < 0.0 || projCoords.y > 1.0)
        return 0.0;

    float currentDepth = projCoords.z;
    float bias = 0.0025;
    float shadow = 0.0;
    vec2 texelSize = 1.0 / textureSize(shadowMap, 0);

    // 5x5 soft PCF kernel
    for (int x = -2; x <= 2; ++x) {
        for (int y = -2; y <= 2; ++y) {
            float pcfDepth = texture(shadowMap, projCoords.xy + vec2(x, y) * texelSize).r;
            shadow += (currentDepth - bias) > pcfDepth ? 1.0 : 0.0;
        }
    }
    return shadow / 25.0;
}

void main() {
    // 1. Real cast shadow from the Porsche silhouette
    float castShadow = computePCFShadow(LightSpacePos) * 0.58;

    // 2. Soft undercarriage contact ambient occlusion (tracks car rotation)
    vec3 localPos = (invCarModel * vec4(WorldPos, 1.0)).xyz;
    vec2 normDist = abs(localPos.xz) / (carHalfExtents * 1.08);
    float boxDist = length(max(normDist - vec2(0.55), 0.0));
    float contactAO = (1.0 - smoothstep(0.0, 0.72, boxDist)) * 0.62;

    // 3. Radial fade so the ground quad never shows a visible square border
    float radialFade = 1.0 - smoothstep(groundRadius * 0.45, groundRadius, length(WorldPos.xz));

    float totalShadow = clamp(max(castShadow, contactAO) + castShadow * 0.25, 0.0, 0.85) * radialFade;
    if (totalShadow < 0.003) discard;

    // Deep neutral-cool shadow color blended transparently onto the showroom floor
    FragColor = vec4(0.015, 0.018, 0.024, totalShadow);
}
)";

// ==================== DATA STRUCTURES ====================
struct Material
{
    std::string name;
    glm::vec3 albedo = glm::vec3(0.5f);
    glm::vec3 emissive = glm::vec3(0.0f);
    float metallic = 0.0f;
    float roughness = 0.5f;
    float ao = 1.0f;
    float clearcoat = 0.0f;
    float clearcoatRough = 0.04f;
    float opacity = 1.0f;
    bool isGlass = false;
    bool isPaint = false;
    bool isMirror = false;
    unsigned int albedoMap = 0;
    unsigned int normalMap = 0;
    unsigned int roughnessMap = 0;
    float normalStrength = 1.0f;
    bool flipNormalY = true;
    bool roughnessIsGloss = false;
    bool alphaCutout = true;
};

struct ModelBounds
{
    glm::vec3 size = glm::vec3(2.0f, 1.3f, 4.5f);
    float halfWidth = 1.0f;
    float halfLength = 2.25f;
    float height = 1.3f;
    float radius = 2.5f;
};

struct Mesh
{
    unsigned int VAO = 0;
    unsigned int VBO = 0;
    int vertexCount = 0;
    Material mat;
    int mirrorSlot = -1; // 0 = Left, 1 = Right, 2 = Center
    glm::vec3 mirrorCenter = glm::vec3(0.0f);
    glm::vec3 mirrorNormal = glm::vec3(0.0f, 0.0f, 1.0f);
};

std::unordered_map<std::string, unsigned int> g_textureCache;

glm::mat4 aiToGlm(const aiMatrix4x4 &m)
{
    return glm::mat4(
        m.a1, m.b1, m.c1, m.d1,
        m.a2, m.b2, m.c2, m.d2,
        m.a3, m.b3, m.c3, m.d3,
        m.a4, m.b4, m.c4, m.d4);
}

std::string toLower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c)
                   { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool containsAny(const std::string &str, const std::vector<std::string> &keywords)
{
    for (const auto &k : keywords)
        if (str.find(k) != std::string::npos)
            return true;
    return false;
}

// ==================== TEXTURE LOADING ====================
unsigned int loadTexture2D(const std::string &rawPath, const std::string &modelDir, bool isSRGB = true)
{
    namespace fs = std::filesystem;
    std::string filename = fs::path(rawPath).filename().string();
    std::string relPath = fs::path(rawPath).relative_path().string();
    std::string pngName = fs::path(filename).replace_extension(".png").string();

    std::vector<fs::path> candidates = {
        fs::path(modelDir) / "texture" / pngName,
        fs::path(modelDir) / "textures" / pngName,
        fs::path(modelDir) / pngName,
        fs::path(rawPath).replace_extension(".png"),
        fs::path(rawPath),
        fs::path(modelDir) / relPath,
        fs::path(modelDir) / filename,
        fs::path(modelDir) / "texture" / filename,
        fs::path(modelDir) / "textures" / filename,
        fs::path(modelDir) / ".." / "textures" / filename};

    fs::path resolved;
    for (const auto &c : candidates)
    {
        std::error_code ec;
        if (fs::exists(c, ec) && fs::is_regular_file(c, ec))
        {
            resolved = fs::weakly_canonical(c, ec);
            break;
        }
    }

    if (resolved.empty())
    {
        std::cout << "  [Texture Missing] " << rawPath << std::endl;
        return 0;
    }

    std::string key = resolved.string() + (isSRGB ? "|srgb" : "|lin");
    if (g_textureCache.count(key))
        return g_textureCache[key];

    stbi_set_flip_vertically_on_load(true);
    int w, h, ch;
    unsigned char *data = stbi_load(resolved.string().c_str(), &w, &h, &ch, 4);
    if (!data)
    {
        std::cout << "  [Texture Failed] " << resolved.string() << std::endl;
        return 0;
    }

    GLenum internalFmt = isSRGB ? GL_SRGB8_ALPHA8 : GL_RGBA8;
    GLenum dataFmt = GL_RGBA;

    unsigned int texID;
    glGenTextures(1, &texID);
    glBindTexture(GL_TEXTURE_2D, texID);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, internalFmt, w, h, 0, dataFmt, GL_UNSIGNED_BYTE, data);
    glGenerateMipmap(GL_TEXTURE_2D);

    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    if (glfwExtensionSupported("GL_EXT_texture_filter_anisotropic"))
    {
        float maxAniso = 1.0f;
        glGetFloatv(0x84FF /* GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT */, &maxAniso);
        glTexParameterf(GL_TEXTURE_2D, 0x84FE /* GL_TEXTURE_MAX_ANISOTROPY_EXT */, std::min(maxAniso, 8.0f));
    }

    stbi_image_free(data);
    g_textureCache[key] = texID;
    std::cout << "  [Texture Loaded] " << resolved.filename().string() << " (" << w << "x" << h << ")" << std::endl;
    return texID;
}

unsigned int findCompanionTexture(const std::string &diffuseRawPath,
                                  const std::string &modelDir,
                                  const std::vector<std::string> &suffixes,
                                  bool &outWasGloss)
{
    namespace fs = std::filesystem;
    std::string stem = fs::path(diffuseRawPath).stem().string();
    std::string lowerStem = toLower(stem);

    const std::vector<std::string> diffSuffixes = {
        "_basecolor", "_diffuse", "_albedo", "_color", "_diff", "_dif", "_d"};
    for (const auto &ds : diffSuffixes)
    {
        if (lowerStem.size() > ds.size() &&
            lowerStem.compare(lowerStem.size() - ds.size(), ds.size(), ds) == 0)
        {
            stem = stem.substr(0, stem.size() - ds.size());
            break;
        }
    }

    const std::vector<fs::path> searchDirs = {
        fs::path(modelDir) / "texture",
        fs::path(modelDir) / "textures",
        fs::path(modelDir)};
    const std::vector<std::string> exts = {".png", ".jpg", ".jpeg"};

    for (const auto &dir : searchDirs)
    {
        std::error_code ec;
        if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec))
            continue;

        for (const auto &entry : fs::directory_iterator(dir, ec))
        {
            if (!entry.is_regular_file(ec))
                continue;
            std::string entryExt = toLower(entry.path().extension().string());
            if (std::find(exts.begin(), exts.end(), entryExt) == exts.end())
                continue;

            std::string entryStem = toLower(entry.path().stem().string());
            for (const auto &suf : suffixes)
            {
                if (entryStem == toLower(stem + suf))
                {
                    std::string sLower = toLower(suf);
                    outWasGloss = containsAny(sLower, {"gloss", "map", "spec", "smooth"});
                    return loadTexture2D(entry.path().string(), modelDir, false);
                }
            }
        }
    }
    return 0;
}

// ==================== MATERIAL CLASSIFICATION ====================
std::unordered_map<std::string, std::string> g_materialOverrides = {
    // Keep interior leather/decals from turning into glossy car paint
    {"int_leather_paint1", "trim"},
    {"int_leather_paint2", "trim"},
    {"int_leather_paint3", "trim"},
    {"int_leather_paint4", "trim"},
    {"int_leather_paint5", "trim"},
    {"int_leather_paint6", "trim"},
    {"int_light_paint1", "emissive_white"},
    {"int_decal_paint", "default"},
    {"ext_decal_paint", "default"},

    // Taillights, third brake light, and glowing cluster needles
    {"ext_tl_third_brake", "emissive_red"},
    {"ext_tl_emissive", "emissive_red"},
    {"ext_emissive_strip", "emissive_red"},
    {"int_cluster_needle_emissive", "emissive_red"},
    {"ext_glass_red", "red_glass"},

    // Gloss black aero/trim, dark satin chrome, and matte Alcantara
    {"ext_plastic_gloss", "gloss_black"},
    {"int_plastic_gloss", "gloss_black"},
    {"int_chrome_black", "dark_chrome"},
    {"ext_rim_chrome", "chrome"},
    {"ext_rim_plastic", "trim"},
    {"int_carpet", "trim"},
    {"int_fabric", "trim"},
    {"int_speaker", "trim"},
    {"int_stitch", "trim"},
    {"int_stitching_2", "trim"},
    {"ext_defrost", "trim"},

    // Mirrors
    {"mirror_placement", "mirror"}};

Material classifyMaterial(aiMaterial *aiMat, const std::string &modelDir, unsigned int numFaces)
{
    Material mat;
    aiString rawName;
    aiMat->Get(AI_MATKEY_NAME, rawName);
    mat.name = rawName.C_Str();
    std::string lower = toLower(mat.name);

    aiColor3D kd(0.5f, 0.5f, 0.5f);
    aiMat->Get(AI_MATKEY_COLOR_DIFFUSE, kd);
    glm::vec3 mtlColor(
        std::pow(std::clamp(kd.r, 0.0f, 1.0f), 2.2f),
        std::pow(std::clamp(kd.g, 0.0f, 1.0f), 2.2f),
        std::pow(std::clamp(kd.b, 0.0f, 1.0f), 2.2f));

    float aiOpacity = 1.0f;
    aiMat->Get(AI_MATKEY_OPACITY, aiOpacity);

    std::string tag;
    if (g_materialOverrides.count(lower))
        tag = g_materialOverrides[lower];
    else if (containsAny(lower, {"taillight", "rearlight", "rear_light", "brake_light", "stoplight"}))
        tag = "emissive_red";
    else if (containsAny(lower, {"drl", "headlight_led", "light_emissive", "bulb"}))
        tag = "emissive_white";
    else if (containsAny(lower, {"glass", "window", "windshield", "lens", "headlight_glass", "transparent"}) || aiOpacity < 0.95f)
        tag = "glass";
    else if (containsAny(lower, {"tire", "tyre", "rubber", "michelin", "pirelli", "tread", "sidewall"}))
        tag = "rubber";
    else if (containsAny(lower, {"caliper", "brembo"}))
        tag = "caliper";
    else if (containsAny(lower, {"disc", "rotor", "brake"}))
        tag = "rotor";
    else if (containsAny(lower, {"rim", "wheel", "alloy", "spoke", "centerlock", "hub"}))
        tag = "rim";
    else if (containsAny(lower, {"chrome", "exhaust", "steel", "alum", "silver", "metal", "badge", "logo"}))
        tag = "chrome";
    else if (containsAny(lower, {"carbon", "diffuser", "splitter", "wing", "spoiler"}))
        tag = "carbon";
    else if (containsAny(lower, {"paint", "body", "carpaint", "chassis", "exterior", "coat", "shell", "livery", "fender", "hood", "door", "bumper"}))
        tag = "paint";
    else if (containsAny(lower, {"interior", "plastic", "trim", "grille", "grill", "seat", "matte", "black", "dash", "vent", "cage", "roll"}))
        tag = "trim";
    else
        tag = "default";

    if (tag == "emissive_red")
    {
        mat.albedo = glm::vec3(0.45f, 0.01f, 0.01f);
        mat.emissive = glm::vec3(3.2f, 0.08f, 0.05f);
        mat.metallic = 0.0f;
        mat.roughness = 0.15f;
        mat.clearcoat = 1.0f;
        mat.clearcoatRough = 0.04f;
    }
    else if (tag == "emissive_white")
    {
        mat.albedo = glm::vec3(0.95f, 0.97f, 1.0f);
        mat.emissive = glm::vec3(4.5f, 4.7f, 5.0f);
        mat.metallic = 0.0f;
        mat.roughness = 0.10f;
    }
    else if (tag == "glass")
    {
        mat.albedo = glm::vec3(0.05f, 0.07f, 0.09f);
        mat.metallic = 0.0f;
        mat.roughness = 0.02f;
        mat.opacity = 0.25f;
        mat.isGlass = true;
    }
    else if (tag == "rubber")
    {
        mat.albedo = glm::vec3(0.022f, 0.022f, 0.025f);
        mat.metallic = 0.0f;
        mat.roughness = 0.72f;
        mat.alphaCutout = false;
    }
    else if (tag == "caliper")
    {
        mat.albedo = glm::vec3(0.85f, 0.58f, 0.02f);
        mat.metallic = 0.15f;
        mat.roughness = 0.25f;
        mat.clearcoat = 0.9f;
        mat.clearcoatRough = 0.06f;
    }
    else if (tag == "rotor")
    {
        mat.albedo = glm::vec3(0.55f, 0.56f, 0.58f);
        mat.metallic = 0.92f;
        mat.roughness = 0.34f;
        mat.alphaCutout = false;
    }
    else if (tag == "rim")
    {
        mat.albedo = glm::vec3(0.34f, 0.35f, 0.38f);
        mat.metallic = 0.90f;
        mat.roughness = 0.22f;
        mat.clearcoat = 0.45f;
        mat.clearcoatRough = 0.06f;
    }
    else if (tag == "chrome")
    {
        mat.albedo = glm::vec3(0.88f, 0.89f, 0.91f);
        mat.metallic = 0.98f;
        mat.roughness = 0.08f;
    }
    else if (tag == "carbon")
    {
        mat.albedo = glm::vec3(0.045f, 0.045f, 0.05f);
        mat.metallic = 0.08f;
        mat.roughness = 0.28f;
        mat.clearcoat = 0.95f;
        mat.clearcoatRough = 0.04f;
    }
    else if (tag == "paint")
    {
        mat.albedo = glm::vec3(0.58f, 0.018f, 0.018f);
        mat.metallic = 0.52f;
        mat.roughness = 0.26f;
        mat.clearcoat = 1.0f;
        mat.clearcoatRough = 0.035f;
        mat.isPaint = true;
    }
    else if (tag == "trim")
    {
        mat.albedo = glm::vec3(0.035f, 0.035f, 0.038f);
        mat.metallic = 0.04f;
        mat.roughness = 0.58f;
        if (containsAny(lower, {"leather"}))
            mat.alphaCutout = false;
    }
    else if (tag == "gloss_black")
    {
        mat.albedo = glm::vec3(0.012f, 0.012f, 0.014f);
        mat.metallic = 0.05f;
        mat.roughness = 0.16f;
        mat.clearcoat = 1.0f;
        mat.clearcoatRough = 0.04f;
    }
    else if (tag == "dark_chrome")
    {
        mat.albedo = glm::vec3(0.08f, 0.08f, 0.09f);
        mat.metallic = 0.92f;
        mat.roughness = 0.22f;
    }
    else if (tag == "red_glass")
    {
        mat.albedo = glm::vec3(0.55f, 0.015f, 0.015f);
        mat.metallic = 0.0f;
        mat.roughness = 0.03f;
        mat.opacity = 0.55f;
        mat.isGlass = true;
    }
    else if (tag == "mirror")
    {
        mat.albedo = glm::vec3(0.95f);
        mat.metallic = 1.0f;
        mat.roughness = 0.0f;
        mat.isMirror = true;
    }
    else
    {
        mat.albedo = (glm::length(mtlColor) < 0.01f) ? glm::vec3(0.12f) : mtlColor;
        mat.metallic = 0.15f;
        mat.roughness = 0.42f;
    }

    auto isUtilityTex = [](const char *rawPath, bool skipFlatNormal = false)
    {
        std::string lowerPath = toLower(rawPath);
        if (containsAny(lowerPath, {"null.", "_ao.", "_ao_", "metal_detail"}))
            return true;
        return skipFlatNormal && containsAny(lowerPath, {"flat_nm."});
    };

    aiString texPath;
    if (!mat.isMirror)
    {
        if (aiMat->GetTexture(aiTextureType_DIFFUSE, 0, &texPath) == AI_SUCCESS ||
            aiMat->GetTexture(aiTextureType_BASE_COLOR, 0, &texPath) == AI_SUCCESS)
        {
            if (!isUtilityTex(texPath.C_Str()))
            {
                mat.albedoMap = loadTexture2D(texPath.C_Str(), modelDir, true);
                if (mat.albedoMap != 0 && !mat.isGlass && !mat.isPaint)
                {
                    if (tag == "carbon")
                        mat.albedo = glm::vec3(1.25f, 1.25f, 1.30f);
                    else if (tag == "rubber")
                        mat.albedo = glm::vec3(1.15f, 1.15f, 1.20f);
                    else if (tag == "trim" || tag == "gloss_black")
                        mat.albedo = glm::vec3(0.12f, 0.12f, 0.13f);
                    else
                        mat.albedo = glm::vec3(1.0f);
                }
            }
        }
    }

    if (tag == "carbon")
        mat.normalStrength = 0.50f;
    else if (tag == "rubber")
        mat.normalStrength = 1.00f;
    else if (tag == "rotor")
        mat.normalStrength = 0.75f;
    else if (tag == "trim")
        mat.normalStrength = 0.55f;
    else
        mat.normalStrength = 0.65f;

    if (!mat.isMirror && !mat.isGlass && !mat.isPaint)
    {
        aiString normPath;
        if (aiMat->GetTexture(aiTextureType_NORMALS, 0, &normPath) == AI_SUCCESS ||
            aiMat->GetTexture(aiTextureType_HEIGHT, 0, &normPath) == AI_SUCCESS)
        {
            if (!isUtilityTex(normPath.C_Str(), true))
                mat.normalMap = loadTexture2D(normPath.C_Str(), modelDir, false);
        }

        aiString roughPath;
        if (aiMat->GetTexture(aiTextureType_DIFFUSE_ROUGHNESS, 0, &roughPath) == AI_SUCCESS)
        {
            if (!isUtilityTex(roughPath.C_Str()))
            {
                mat.roughnessMap = loadTexture2D(roughPath.C_Str(), modelDir, false);
                mat.roughnessIsGloss = false;
            }
        }
        else if (aiMat->GetTexture(aiTextureType_SHININESS, 0, &roughPath) == AI_SUCCESS ||
                 aiMat->GetTexture(aiTextureType_SPECULAR, 0, &roughPath) == AI_SUCCESS)
        {
            // Ignore Assetto Corsa baked AO atlases mapped to map_Ks (e.g., EXT_RIM_AO, EXT_AO)
            if (!isUtilityTex(roughPath.C_Str()))
            {
                mat.roughnessMap = loadTexture2D(roughPath.C_Str(), modelDir, false);
                mat.roughnessIsGloss = true;
            }
        }

        if (texPath.length > 0)
        {
            bool dummyGloss = false;
            if (mat.normalMap == 0)
            {
                mat.normalMap = findCompanionTexture(
                    texPath.C_Str(), modelDir,
                    {"_nm", "_n", "_nrm", "_norm", "_normal", "_bump", "_ddn"},
                    dummyGloss);
            }
            if (mat.roughnessMap == 0)
            {
                mat.roughnessMap = findCompanionTexture(
                    texPath.C_Str(), modelDir,
                    {"_roughness", "_rough", "_r", "_map", "_gloss", "_spec"},
                    mat.roughnessIsGloss);
            }
        }
    }

    std::cout << "[Mat] \"" << mat.name << "\" | Tag=" << tag
              << " | Tris=" << numFaces
              << " | Tex=" << (mat.albedoMap ? "Y" : "N")
              << " Norm=" << (mat.normalMap ? "Y" : "N")
              << " Rough=" << (mat.roughnessMap ? "Y" : "N") << std::endl;
    return mat;
}

Material classifyShowroomMaterial(aiMaterial *aiMat, const std::string &modelDir, unsigned int numFaces)
{
    Material mat;
    aiString rawName;
    aiMat->Get(AI_MATKEY_NAME, rawName);
    mat.name = rawName.C_Str();
    std::string lower = toLower(mat.name);

    aiColor3D kd(0.6f, 0.6f, 0.6f);
    aiMat->Get(AI_MATKEY_COLOR_DIFFUSE, kd);
    glm::vec3 mtlColor(
        std::pow(std::clamp(kd.r, 0.0f, 1.0f), 2.2f),
        std::pow(std::clamp(kd.g, 0.0f, 1.0f), 2.2f),
        std::pow(std::clamp(kd.b, 0.0f, 1.0f), 2.2f));

    float aiOpacity = 1.0f;
    aiMat->Get(AI_MATKEY_OPACITY, aiOpacity);

    if (containsAny(lower, {"light", "lamp", "neon", "emissive", "glow", "bulb", "led"}))
    {
        mat.albedo = glm::vec3(1.0f);
        mat.emissive = glm::vec3(3.2f, 3.1f, 2.9f);
        mat.metallic = 0.0f;
        mat.roughness = 0.2f;
    }
    else if (containsAny(lower, {"glass", "window", "skylight"}) || aiOpacity < 0.95f)
    {
        mat.albedo = glm::vec3(0.08f, 0.10f, 0.12f);
        mat.metallic = 0.0f;
        mat.roughness = 0.05f;
        mat.opacity = 0.22f;
        mat.isGlass = true;
    }
    else if (containsAny(lower, {"floor", "ground", "asphalt", "concrete", "tarmac", "tile"}))
    {
        mat.albedo = mtlColor;
        mat.metallic = 0.0f;
        mat.roughness = 0.68f;
    }
    else if (containsAny(lower, {"metal", "steel", "iron", "truss", "beam", "chrome", "alum"}))
    {
        mat.albedo = mtlColor;
        mat.metallic = 0.80f;
        mat.roughness = 0.35f;
    }
    else
    {
        mat.albedo = (glm::length(mtlColor) < 0.01f) ? glm::vec3(0.35f) : mtlColor;
        mat.metallic = 0.05f;
        mat.roughness = 0.75f;
    }

    aiString texPath;
    if (aiMat->GetTexture(aiTextureType_DIFFUSE, 0, &texPath) == AI_SUCCESS ||
        aiMat->GetTexture(aiTextureType_BASE_COLOR, 0, &texPath) == AI_SUCCESS)
    {
        mat.albedoMap = loadTexture2D(texPath.C_Str(), modelDir, true);
        if (mat.albedoMap != 0 && !mat.isGlass)
            mat.albedo = glm::vec3(1.0f);
    }

    if (!mat.isGlass)
    {
        aiString normPath;
        if (aiMat->GetTexture(aiTextureType_NORMALS, 0, &normPath) == AI_SUCCESS ||
            aiMat->GetTexture(aiTextureType_HEIGHT, 0, &normPath) == AI_SUCCESS)
            mat.normalMap = loadTexture2D(normPath.C_Str(), modelDir, false);

        if (mat.normalMap == 0 && texPath.length > 0)
        {
            bool dummy = false;
            mat.normalMap = findCompanionTexture(
                texPath.C_Str(), modelDir,
                {"_nm", "_n", "_nrm", "_norm", "_normal", "_bump"}, dummy);
        }
        mat.normalStrength = 0.7f;
    }

    std::cout << "[EnvMat] \"" << mat.name << "\" | Tris=" << numFaces
              << " | Tex=" << (mat.albedoMap ? "Y" : "N")
              << " Norm=" << (mat.normalMap ? "Y" : "N") << std::endl;
    return mat;
}

// ==================== MODEL LOADING ====================
struct RawMeshData
{
    std::vector<float> vertices; // 8 floats/vertex: pos(3), norm(3), uv(2)
    Material mat;
};

void processNode(aiNode *node, const aiScene *scene, const glm::mat4 &parentTransform,
                 const std::string &modelDir, std::vector<RawMeshData> &rawMeshes,
                 glm::vec3 &minBounds, glm::vec3 &maxBounds, bool isEnvironment = false)
{
    glm::mat4 globalTransform = parentTransform * aiToGlm(node->mTransformation);
    glm::mat3 normalMat = glm::transpose(glm::inverse(glm::mat3(globalTransform)));

    for (unsigned int i = 0; i < node->mNumMeshes; i++)
    {
        aiMesh *aiM = scene->mMeshes[node->mMeshes[i]];
        RawMeshData raw;
        raw.vertices.reserve(aiM->mNumFaces * 3 * 8);

        raw.mat = isEnvironment
                      ? classifyShowroomMaterial(scene->mMaterials[aiM->mMaterialIndex], modelDir, aiM->mNumFaces)
                      : classifyMaterial(scene->mMaterials[aiM->mMaterialIndex], modelDir, aiM->mNumFaces);

        for (unsigned int f = 0; f < aiM->mNumFaces; f++)
        {
            aiFace face = aiM->mFaces[f];
            for (unsigned int j = 0; j < face.mNumIndices; j++)
            {
                unsigned int idx = face.mIndices[j];

                glm::vec4 pos = globalTransform * glm::vec4(
                                                      aiM->mVertices[idx].x, aiM->mVertices[idx].y, aiM->mVertices[idx].z, 1.0f);

                minBounds = glm::min(minBounds, glm::vec3(pos));
                maxBounds = glm::max(maxBounds, glm::vec3(pos));

                glm::vec3 norm(0.0f, 1.0f, 0.0f);
                if (aiM->HasNormals())
                {
                    norm = glm::normalize(normalMat * glm::vec3(
                                                          aiM->mNormals[idx].x, aiM->mNormals[idx].y, aiM->mNormals[idx].z));
                }

                float u = 0.0f, v = 0.0f;
                if (aiM->mTextureCoords[0])
                {
                    u = aiM->mTextureCoords[0][idx].x;
                    v = aiM->mTextureCoords[0][idx].y;
                }

                raw.vertices.insert(raw.vertices.end(), {pos.x, pos.y, pos.z, norm.x, norm.y, norm.z, u, v});
            }
        }

        if (!raw.vertices.empty())
            rawMeshes.push_back(std::move(raw));
    }

    for (unsigned int i = 0; i < node->mNumChildren; i++)
        processNode(node->mChildren[i], scene, globalTransform, modelDir, rawMeshes, minBounds, maxBounds, isEnvironment);
}

bool loadModel(const std::string &path, std::vector<Mesh> &outMeshes, ModelBounds &bounds,
               bool groundAndCenter = true, bool isEnvironment = false)
{
    Assimp::Importer importer;
    const aiScene *scene = importer.ReadFile(
        path,
        aiProcess_Triangulate | aiProcess_JoinIdenticalVertices |
            aiProcess_GenSmoothNormals | aiProcess_GlobalScale);

    if (!scene || scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE || !scene->mRootNode)
    {
        std::cout << "Assimp Error: " << importer.GetErrorString() << std::endl;
        return false;
    }

    std::string modelDir = std::filesystem::path(path).parent_path().string();
    std::vector<RawMeshData> rawMeshes;
    glm::vec3 minBounds(std::numeric_limits<float>::max());
    glm::vec3 maxBounds(std::numeric_limits<float>::lowest());

    processNode(scene->mRootNode, scene, glm::mat4(1.0f), modelDir, rawMeshes, minBounds, maxBounds, isEnvironment);

    if (!rawMeshes.empty())
    {
        bounds.size = maxBounds - minBounds;
        bounds.halfWidth = bounds.size.x * 0.5f;
        bounds.height = bounds.size.y;
        bounds.halfLength = bounds.size.z * 0.5f;
        bounds.radius = glm::length(bounds.size) * 0.5f;
    }

    glm::vec3 offset(0.0f);
    if (groundAndCenter && !rawMeshes.empty())
    {
        offset.x = -(minBounds.x + maxBounds.x) * 0.5f;
        offset.y = -minBounds.y;
        offset.z = -(minBounds.z + maxBounds.z) * 0.5f;
    }

    auto uploadMesh = [&](const std::vector<float> &verts, const Material &mat,
                          int mirrorSlot = -1,
                          const glm::vec3 &mCenter = glm::vec3(0.0f),
                          const glm::vec3 &mNormal = glm::vec3(0.0f, 0.0f, 1.0f))
    {
        Mesh mesh;
        mesh.vertexCount = static_cast<int>(verts.size() / 8);
        mesh.mat = mat;
        mesh.mirrorSlot = mirrorSlot;
        mesh.mirrorCenter = mCenter;
        mesh.mirrorNormal = mNormal;

        glGenVertexArrays(1, &mesh.VAO);
        glGenBuffers(1, &mesh.VBO);
        glBindVertexArray(mesh.VAO);
        glBindBuffer(GL_ARRAY_BUFFER, mesh.VBO);
        glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(float), verts.data(), GL_STATIC_DRAW);

        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void *)0);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void *)(3 * sizeof(float)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void *)(6 * sizeof(float)));
        glEnableVertexAttribArray(2);

        outMeshes.push_back(mesh);
    };

    // Buckets for Left (0), Right (1), and Center/Interior (2) mirrors
    std::vector<float> mirrorVerts[3];
    glm::vec3 mirrorPosSum[3] = {glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f)};
    glm::vec3 mirrorNormSum[3] = {glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f)};
    int mirrorVertCount[3] = {0, 0, 0};
    Material mirrorMat;

    for (auto &raw : rawMeshes)
    {
        if (groundAndCenter)
        {
            for (size_t k = 0; k < raw.vertices.size(); k += 8)
            {
                raw.vertices[k + 0] += offset.x;
                raw.vertices[k + 1] += offset.y;
                raw.vertices[k + 2] += offset.z;
            }
        }

        if (!raw.mat.isMirror)
        {
            uploadMesh(raw.vertices, raw.mat);
            continue;
        }

        mirrorMat = raw.mat;
        for (size_t k = 0; k + 23 < raw.vertices.size(); k += 24)
        {
            float cx = (raw.vertices[k + 0] + raw.vertices[k + 8] + raw.vertices[k + 16]) / 3.0f;
            int slot = (cx < -0.35f) ? 0 : (cx > 0.35f ? 1 : 2);

            for (int v = 0; v < 3; ++v)
            {
                size_t b = k + v * 8;
                mirrorVerts[slot].insert(mirrorVerts[slot].end(),
                                         raw.vertices.begin() + b, raw.vertices.begin() + b + 8);
                mirrorPosSum[slot] += glm::vec3(raw.vertices[b + 0], raw.vertices[b + 1], raw.vertices[b + 2]);
                mirrorNormSum[slot] += glm::vec3(raw.vertices[b + 3], raw.vertices[b + 4], raw.vertices[b + 5]);
                mirrorVertCount[slot]++;
            }
        }
    }

    const char *slotNames[3] = {"Left", "Right", "Center"};
    for (int slot = 0; slot < 3; ++slot)
    {
        if (mirrorVertCount[slot] == 0)
            continue;

        glm::vec3 center = mirrorPosSum[slot] / static_cast<float>(mirrorVertCount[slot]);
        glm::vec3 normal = glm::normalize(mirrorNormSum[slot]);
        uploadMesh(mirrorVerts[slot], mirrorMat, slot, center, normal);

        std::cout << "[Mirror] " << slotNames[slot]
                  << " | Tris=" << (mirrorVertCount[slot] / 3)
                  << " | Center=(" << center.x << ", " << center.y << ", " << center.z << ")"
                  << " | Normal=(" << normal.x << ", " << normal.y << ", " << normal.z << ")" << std::endl;
    }

    glBindVertexArray(0);
    std::cout << "Loaded " << outMeshes.size() << " meshes | Size: "
              << bounds.size.x << " x " << bounds.size.y << " x " << bounds.size.z << std::endl;
    return !outMeshes.empty();
}

// ==================== SHADER & GEOMETRY HELPERS ====================
unsigned int createShaderProgram(const char *vertSrc, const char *fragSrc)
{
    auto compile = [](GLenum type, const char *src)
    {
        unsigned int shader = glCreateShader(type);
        glShaderSource(shader, 1, &src, NULL);
        glCompileShader(shader);
        int success;
        char infoLog[1024];
        glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
        if (!success)
        {
            glGetShaderInfoLog(shader, 1024, NULL, infoLog);
            std::cout << "Shader Compile Error:\n"
                      << infoLog << std::endl;
        }
        return shader;
    };

    unsigned int vert = compile(GL_VERTEX_SHADER, vertSrc);
    unsigned int frag = compile(GL_FRAGMENT_SHADER, fragSrc);
    unsigned int prog = glCreateProgram();
    glAttachShader(prog, vert);
    glAttachShader(prog, frag);
    glLinkProgram(prog);

    int success;
    char infoLog[1024];
    glGetProgramiv(prog, GL_LINK_STATUS, &success);
    if (!success)
    {
        glGetProgramInfoLog(prog, 1024, NULL, infoLog);
        std::cout << "Shader Link Error:\n"
                  << infoLog << std::endl;
    }

    glDeleteShader(vert);
    glDeleteShader(frag);
    return prog;
}

unsigned int cubeVAO = 0, cubeVBO = 0;
void renderCube()
{
    if (cubeVAO == 0)
    {
        float vertices[] = {
            -1.0f, -1.0f, -1.0f,  1.0f,  1.0f, -1.0f,  1.0f, -1.0f, -1.0f,
             1.0f,  1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f,  1.0f, -1.0f,
            -1.0f, -1.0f,  1.0f,  1.0f, -1.0f,  1.0f,  1.0f,  1.0f,  1.0f,
             1.0f,  1.0f,  1.0f, -1.0f,  1.0f,  1.0f, -1.0f, -1.0f,  1.0f,
            -1.0f,  1.0f,  1.0f, -1.0f,  1.0f, -1.0f, -1.0f, -1.0f, -1.0f,
            -1.0f, -1.0f, -1.0f, -1.0f, -1.0f,  1.0f, -1.0f,  1.0f,  1.0f,
             1.0f,  1.0f,  1.0f,  1.0f, -1.0f, -1.0f,  1.0f,  1.0f, -1.0f,
             1.0f, -1.0f, -1.0f,  1.0f,  1.0f,  1.0f,  1.0f, -1.0f,  1.0f,
            -1.0f, -1.0f, -1.0f,  1.0f, -1.0f, -1.0f,  1.0f, -1.0f,  1.0f,
             1.0f, -1.0f,  1.0f, -1.0f, -1.0f,  1.0f, -1.0f, -1.0f, -1.0f,
            -1.0f,  1.0f, -1.0f,  1.0f,  1.0f,  1.0f,  1.0f,  1.0f, -1.0f,
             1.0f,  1.0f,  1.0f, -1.0f,  1.0f, -1.0f, -1.0f,  1.0f,  1.0f};
        glGenVertexArrays(1, &cubeVAO);
        glGenBuffers(1, &cubeVBO);
        glBindVertexArray(cubeVAO);
        glBindBuffer(GL_ARRAY_BUFFER, cubeVBO);
        glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void *)0);
    }
    glBindVertexArray(cubeVAO);
    glDrawArrays(GL_TRIANGLES, 0, 36);
    glBindVertexArray(0);
}

unsigned int quadVAO = 0, quadVBO = 0;
void renderQuad()
{
    if (quadVAO == 0)
    {
        float quadVertices[] = {
            -1.0f,  1.0f, 0.0f, 0.0f, 1.0f,
            -1.0f, -1.0f, 0.0f, 0.0f, 0.0f,
             1.0f,  1.0f, 0.0f, 1.0f, 1.0f,
             1.0f, -1.0f, 0.0f, 1.0f, 0.0f,
        };
        glGenVertexArrays(1, &quadVAO);
        glGenBuffers(1, &quadVBO);
        glBindVertexArray(quadVAO);
        glBindBuffer(GL_ARRAY_BUFFER, quadVBO);
        glBufferData(GL_ARRAY_BUFFER, sizeof(quadVertices), quadVertices, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)(3 * sizeof(float)));
    }
    glBindVertexArray(quadVAO);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);
}

glm::mat4 makeReflectionMatrix(const glm::vec3 &P, const glm::vec3 &N)
{
    glm::vec3 n = glm::normalize(N);
    float d = -glm::dot(n, P);
    glm::mat4 m(1.0f);

    m[0][0] = 1.0f - 2.0f * n.x * n.x; m[1][0] =       -2.0f * n.y * n.x; m[2][0] =       -2.0f * n.z * n.x; m[3][0] = -2.0f * n.x * d;
    m[0][1] =       -2.0f * n.x * n.y; m[1][1] = 1.0f - 2.0f * n.y * n.y; m[2][1] =       -2.0f * n.z * n.y; m[3][1] = -2.0f * n.y * d;
    m[0][2] =       -2.0f * n.x * n.z; m[1][2] =       -2.0f * n.y * n.z; m[2][2] = 1.0f - 2.0f * n.z * n.z; m[3][2] = -2.0f * n.z * d;
    m[0][3] = 0.0f;                    m[1][3] = 0.0f;                    m[2][3] = 0.0f;                    m[3][3] = 1.0f;
    return m;
}

std::string resolveAssetPath(const std::string &relPath, const char *argv0)
{
    namespace fs = std::filesystem;
    std::error_code ec;

    std::vector<fs::path> roots;
    auto addAncestors = [&](fs::path p)
    {
        for (int i = 0; i < 4 && !p.empty(); ++i)
        {
            roots.push_back(p);
            if (!p.has_parent_path() || p == p.parent_path())
                break;
            p = p.parent_path();
        }
    };

    addAncestors(fs::current_path(ec));
    if (argv0 && argv0[0] != '\0')
    {
        fs::path exePath = fs::weakly_canonical(fs::path(argv0), ec);
        if (exePath.empty())
            exePath = fs::path(argv0);
        if (exePath.has_parent_path())
            addAncestors(exePath.parent_path());
    }

    for (const auto &root : roots)
    {
        fs::path candidate = root / relPath;
        if (fs::exists(candidate, ec) && fs::is_regular_file(candidate, ec))
            return fs::weakly_canonical(candidate, ec).string();
    }
    return relPath;
}

// ==================== MAIN ====================
int main(int argc, char **argv)
{
    glfwInit();
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_SAMPLES, 4);

    GLFWwindow *window = glfwCreateWindow(1280, 720, "Photorealistic Automotive Renderer", NULL, NULL);
    if (window == NULL)
    {
        std::cout << "Failed to create GLFW window" << std::endl;
        glfwTerminate();
        return -1;
    }
    glfwMakeContextCurrent(window);
    glfwSetFramebufferSizeCallback(window, framebuffer_size_callback);
    glfwSetMouseButtonCallback(window, mouse_button_callback);
    glfwSetCursorPosCallback(window, cursor_pos_callback);
    glfwSetScrollCallback(window, scroll_callback);
    glfwSetKeyCallback(window, key_callback);

    if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress))
    {
        std::cout << "Failed to initialize GLAD" << std::endl;
        return -1;
    }

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
    glEnable(GL_MULTISAMPLE);

    // Load 3D Car Model
    std::vector<Mesh> carMeshes;
    ModelBounds carBounds;
    const char *exeArg = (argc > 0) ? argv[0] : nullptr;
    std::string carModelPath = resolveAssetPath("assets/models/nohesi_porsche_gt3rs_vlct/template.obj", exeArg);
    if (!loadModel(carModelPath, carMeshes, carBounds))
    {
        std::cout << "Failed to load 3D model!" << std::endl;
        return -1;
    }
    g_defaultTargetY = carBounds.height * 0.42f;
    camTarget = glm::vec3(0.0f, g_defaultTargetY, 0.0f);
    camRadius = std::max(carBounds.radius * 2.2f, 3.5f);
    g_defaultCamRadius = camRadius;

    // Anchor interior cabin preset behind the center rearview mirror (or fallback to cabin center)
    g_interiorLocalPos = glm::vec3(0.0f, carBounds.height * 0.68f, 0.0f);
    g_interiorLocalForward = glm::normalize(glm::vec3(0.0f, -0.12f, 1.0f));
    for (const auto &m : carMeshes)
    {
        if (m.mat.isMirror && (m.mirrorSlot == 2 || m.mirrorSlot == 0))
        {
            glm::vec3 hNorm(m.mirrorNormal.x, 0.0f, m.mirrorNormal.z);
            if (glm::length(hNorm) > 0.1f)
            {
                hNorm = glm::normalize(hNorm);
                if (m.mirrorSlot == 2)
                {
                    g_interiorLocalPos = m.mirrorCenter + hNorm * 0.48f + glm::vec3(0.0f, -0.22f, 0.0f);
                    g_interiorLocalForward = glm::normalize(-hNorm + glm::vec3(0.0f, -0.15f, 0.0f));
                    break;
                }
                g_interiorLocalForward = glm::normalize(-hNorm + glm::vec3(0.0f, -0.12f, 0.0f));
            }
        }
    }

    // Load 3D Showroom Environment
    std::vector<Mesh> showroomMeshes;
    ModelBounds showroomBounds;
    std::string showroomModelPath = resolveAssetPath("assets/Showroom/showroom.fbx", exeArg);
    bool hasShowroom = loadModel(
        showroomModelPath,
        showroomMeshes, showroomBounds, false, true);

    std::cout << "[Showroom] Loaded=" << (hasShowroom ? "YES" : "NO")
              << " | Meshes=" << showroomMeshes.size()
              << " | Size=(" << showroomBounds.size.x << ", "
              << showroomBounds.size.y << ", " << showroomBounds.size.z << ")" << std::endl;

    // Compile all shaders once
    unsigned int shaderProgram     = createShaderProgram(vertexShaderSource, fragmentShaderSource);
    unsigned int studioEnvShader   = createShaderProgram(cubemapVertSrc, studioCubemapFragSrc);
    unsigned int irradianceShader  = createShaderProgram(cubemapVertSrc, irradianceFragSrc);
    unsigned int prefilterShader   = createShaderProgram(cubemapVertSrc, prefilterFragSrc);
    unsigned int brdfShader        = createShaderProgram(brdfVertSrc, brdfFragSrc);
    unsigned int shadowDepthShader = createShaderProgram(shadowDepthVertSrc, shadowDepthFragSrc);
    unsigned int groundShader      = createShaderProgram(groundVertSrc, groundFragSrc);

    const int ENV_RES = 512;
    const int PREFILTER_RES = 256;

    // Offscreen capture framebuffer for procedural studio IBL precomputation
    unsigned int captureFBO, captureRBO;
    glGenFramebuffers(1, &captureFBO);
    glGenRenderbuffers(1, &captureRBO);
    glBindFramebuffer(GL_FRAMEBUFFER, captureFBO);
    glBindRenderbuffer(GL_RENDERBUFFER, captureRBO);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, ENV_RES, ENV_RES);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, captureRBO);

    glm::mat4 captureProjection = glm::perspective(glm::radians(90.0f), 1.0f, 0.1f, 10.0f);
    glm::mat4 captureViews[] = {
        glm::lookAt(glm::vec3(0), glm::vec3( 1,  0,  0), glm::vec3(0, -1,  0)),
        glm::lookAt(glm::vec3(0), glm::vec3(-1,  0,  0), glm::vec3(0, -1,  0)),
        glm::lookAt(glm::vec3(0), glm::vec3( 0,  1,  0), glm::vec3(0,  0,  1)),
        glm::lookAt(glm::vec3(0), glm::vec3( 0, -1,  0), glm::vec3(0,  0, -1)),
        glm::lookAt(glm::vec3(0), glm::vec3( 0,  0,  1), glm::vec3(0, -1,  0)),
        glm::lookAt(glm::vec3(0), glm::vec3( 0,  0, -1), glm::vec3(0, -1,  0))};

    // 1. Render Procedural Studio Softboxes -> Environment Cubemap
    unsigned int envCubemap;
    glGenTextures(1, &envCubemap);
    glBindTexture(GL_TEXTURE_CUBE_MAP, envCubemap);
    for (unsigned int i = 0; i < 6; ++i)
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGB16F, ENV_RES, ENV_RES, 0, GL_RGB, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glUseProgram(studioEnvShader);
    glUniformMatrix4fv(glGetUniformLocation(studioEnvShader, "projection"), 1, GL_FALSE, glm::value_ptr(captureProjection));

    glViewport(0, 0, ENV_RES, ENV_RES);
    glBindFramebuffer(GL_FRAMEBUFFER, captureFBO);
    for (unsigned int i = 0; i < 6; ++i)
    {
        glUniformMatrix4fv(glGetUniformLocation(studioEnvShader, "view"), 1, GL_FALSE, glm::value_ptr(captureViews[i]));
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, envCubemap, 0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        renderCube();
    }
    glBindTexture(GL_TEXTURE_CUBE_MAP, envCubemap);
    glGenerateMipmap(GL_TEXTURE_CUBE_MAP);

    // 2. Convolve Environment Cubemap -> 32x32 Diffuse Irradiance Map
    unsigned int irradianceMap;
    glGenTextures(1, &irradianceMap);
    glBindTexture(GL_TEXTURE_CUBE_MAP, irradianceMap);
    for (unsigned int i = 0; i < 6; ++i)
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGB16F, 32, 32, 0, GL_RGB, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glBindRenderbuffer(GL_RENDERBUFFER, captureRBO);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, 32, 32);

    glUseProgram(irradianceShader);
    glUniform1i(glGetUniformLocation(irradianceShader, "environmentMap"), 0);
    glUniformMatrix4fv(glGetUniformLocation(irradianceShader, "projection"), 1, GL_FALSE, glm::value_ptr(captureProjection));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, envCubemap);

    glViewport(0, 0, 32, 32);
    for (unsigned int i = 0; i < 6; ++i)
    {
        glUniformMatrix4fv(glGetUniformLocation(irradianceShader, "view"), 1, GL_FALSE, glm::value_ptr(captureViews[i]));
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, irradianceMap, 0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        renderCube();
    }

    // 3. Prefilter Environment Cubemap (5 Roughness Mip Levels)
    unsigned int prefilterMap;
    glGenTextures(1, &prefilterMap);
    glBindTexture(GL_TEXTURE_CUBE_MAP, prefilterMap);
    for (unsigned int i = 0; i < 6; ++i)
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, 0, GL_RGB16F, PREFILTER_RES, PREFILTER_RES, 0, GL_RGB, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenerateMipmap(GL_TEXTURE_CUBE_MAP);

    glUseProgram(prefilterShader);
    glUniform1i(glGetUniformLocation(prefilterShader, "environmentMap"), 0);
    glUniformMatrix4fv(glGetUniformLocation(prefilterShader, "projection"), 1, GL_FALSE, glm::value_ptr(captureProjection));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, envCubemap);

    unsigned int maxMipLevels = 5;
    for (unsigned int mip = 0; mip < maxMipLevels; ++mip)
    {
        unsigned int mipW = static_cast<unsigned int>(PREFILTER_RES * std::pow(0.5, mip));
        unsigned int mipH = static_cast<unsigned int>(PREFILTER_RES * std::pow(0.5, mip));
        glBindRenderbuffer(GL_RENDERBUFFER, captureRBO);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, mipW, mipH);
        glViewport(0, 0, mipW, mipH);

        float roughness = (float)mip / (float)(maxMipLevels - 1);
        glUniform1f(glGetUniformLocation(prefilterShader, "roughness"), roughness);
        for (unsigned int i = 0; i < 6; ++i)
        {
            glUniformMatrix4fv(glGetUniformLocation(prefilterShader, "view"), 1, GL_FALSE, glm::value_ptr(captureViews[i]));
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + i, prefilterMap, mip);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            renderCube();
        }
    }

    // 4. Generate 512x512 2D BRDF Integration LUT
    unsigned int brdfLUTTexture;
    glGenTextures(1, &brdfLUTTexture);
    glBindTexture(GL_TEXTURE_2D, brdfLUTTexture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG16F, 512, 512, 0, GL_RG, GL_FLOAT, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    glBindRenderbuffer(GL_RENDERBUFFER, captureRBO);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, 512, 512);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, brdfLUTTexture, 0);
    glViewport(0, 0, 512, 512);
    glUseProgram(brdfShader);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    renderQuad();

    // Restore default framebuffer and sync viewport dimensions
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glfwGetFramebufferSize(window, &g_scrWidth, &g_scrHeight);
    glViewport(0, 0, g_scrWidth, g_scrHeight);

    // Bind static texture unit slots once
    glUseProgram(shaderProgram);
    glUniform1i(glGetUniformLocation(shaderProgram, "irradianceMap"), 0);
    glUniform1i(glGetUniformLocation(shaderProgram, "prefilterMap"), 1);
    glUniform1i(glGetUniformLocation(shaderProgram, "brdfLUT"), 2);
    glUniform1i(glGetUniformLocation(shaderProgram, "albedoMap"), 3);
    glUniform1i(glGetUniformLocation(shaderProgram, "mirrorMap"), 4);
    glUniform1i(glGetUniformLocation(shaderProgram, "normalMap"), 5);
    glUniform1i(glGetUniformLocation(shaderProgram, "roughnessMap"), 6);
    glUniform1f(glGetUniformLocation(shaderProgram, "iblExposure"), 0.50f);

    glUseProgram(groundShader);
    glUniform1i(glGetUniformLocation(groundShader, "shadowMap"), 0);

    // Shadow Map Framebuffer (2048x2048)
    const unsigned int SHADOW_RES = 2048;
    unsigned int shadowFBO, shadowMap;
    glGenFramebuffers(1, &shadowFBO);
    glGenTextures(1, &shadowMap);
    glBindTexture(GL_TEXTURE_2D, shadowMap);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, SHADOW_RES, SHADOW_RES, 0, GL_DEPTH_COMPONENT, GL_FLOAT, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
    float borderColor[] = {1.0f, 1.0f, 1.0f, 1.0f};
    glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, borderColor);

    glBindFramebuffer(GL_FRAMEBUFFER, shadowFBO);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shadowMap, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    // Ground Shadow-Catcher Quad slightly above y = 0.0 to avoid showroom floor Z-fighting
    float gSize = std::max(carBounds.radius * 3.5f, 8.0f);
    float groundVerts[] = {
        -gSize, 0.004f, -gSize, -gSize, 0.004f,  gSize,  gSize, 0.004f,  gSize,
        -gSize, 0.004f, -gSize,  gSize, 0.004f,  gSize,  gSize, 0.004f, -gSize};
    unsigned int groundVAO, groundVBO;
    glGenVertexArrays(1, &groundVAO);
    glGenBuffers(1, &groundVBO);
    glBindVertexArray(groundVAO);
    glBindBuffer(GL_ARRAY_BUFFER, groundVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(groundVerts), groundVerts, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void *)0);
    glEnableVertexAttribArray(0);
    glBindVertexArray(0);

    // Planar Mirror Framebuffers (Left, Right, Center)
    const unsigned int MIRROR_W = 1280, MIRROR_H = 720;
    unsigned int mirrorFBO[3], mirrorTex[3], mirrorDepthRBO[3];
    glGenFramebuffers(3, mirrorFBO);
    glGenTextures(3, mirrorTex);
    glGenRenderbuffers(3, mirrorDepthRBO);

    for (int i = 0; i < 3; ++i)
    {
        glBindFramebuffer(GL_FRAMEBUFFER, mirrorFBO[i]);

        glBindTexture(GL_TEXTURE_2D, mirrorTex[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, MIRROR_W, MIRROR_H, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, mirrorTex[i], 0);

        glBindRenderbuffer(GL_RENDERBUFFER, mirrorDepthRBO[i]);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, MIRROR_W, MIRROR_H);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, mirrorDepthRBO[i]);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    std::cout << "[Controls] LMB Drag: Orbit/Look | RMB Drag: Pan | Scroll: Zoom/Step | "
              << "WASD+Q/E (+Shift): Move | I: Interior View | C: Toggle Free-Cam | "
              << "Space: Auto-Rotate | R: Reset | 1-5: Paint | M: Detail Maps" << std::endl;

    float lastFrameTime = static_cast<float>(glfwGetTime());

    // ==================== RENDER LOOP ====================
    while (!glfwWindowShouldClose(window))
    {
        float currentTime = static_cast<float>(glfwGetTime());
        float deltaTime = std::min(currentTime - lastFrameTime, 0.1f);
        lastFrameTime = currentTime;

        if (autoRotate)
            carAngle += deltaTime * 0.4f;

        bool fastMove = (glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
                         glfwGetKey(window, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS);
        float moveStep = (fastMove ? 3.2f : 1.1f) * deltaTime;

        glm::vec3 cameraPos;
        glm::mat4 view;
        if (g_freeCam)
        {
            glm::vec3 fwd = computeFreeCamForward();
            glm::vec3 right = glm::normalize(glm::cross(fwd, glm::vec3(0.0f, 1.0f, 0.0f)));
            if (glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS) freeCamPos += fwd * moveStep;
            if (glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS) freeCamPos -= fwd * moveStep;
            if (glfwGetKey(window, GLFW_KEY_D) == GLFW_PRESS) freeCamPos += right * moveStep;
            if (glfwGetKey(window, GLFW_KEY_A) == GLFW_PRESS) freeCamPos -= right * moveStep;
            if (glfwGetKey(window, GLFW_KEY_E) == GLFW_PRESS) freeCamPos.y += moveStep;
            if (glfwGetKey(window, GLFW_KEY_Q) == GLFW_PRESS) freeCamPos.y -= moveStep;

            cameraPos = freeCamPos;
            view = glm::lookAt(freeCamPos, freeCamPos + fwd, glm::vec3(0.0f, 1.0f, 0.0f));
        }
        else
        {
            glm::vec3 prePos = computeOrbitCameraPos();
            glm::vec3 fwd = glm::normalize(camTarget - prePos);
            glm::vec3 horizFwd(fwd.x, 0.0f, fwd.z);
            if (glm::length(horizFwd) > 0.001f)
                horizFwd = glm::normalize(horizFwd);
            glm::vec3 right = glm::normalize(glm::cross(fwd, glm::vec3(0.0f, 1.0f, 0.0f)));

            if (glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS) camTarget += horizFwd * moveStep;
            if (glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS) camTarget -= horizFwd * moveStep;
            if (glfwGetKey(window, GLFW_KEY_D) == GLFW_PRESS) camTarget += right * moveStep;
            if (glfwGetKey(window, GLFW_KEY_A) == GLFW_PRESS) camTarget -= right * moveStep;
            if (glfwGetKey(window, GLFW_KEY_E) == GLFW_PRESS) camTarget.y += moveStep;
            if (glfwGetKey(window, GLFW_KEY_Q) == GLFW_PRESS) camTarget.y -= moveStep;

            cameraPos = computeOrbitCameraPos();
            view = glm::lookAt(cameraPos, camTarget, glm::vec3(0.0f, 1.0f, 0.0f));
        }

        float aspect = (g_scrHeight > 0) ? static_cast<float>(g_scrWidth) / static_cast<float>(g_scrHeight) : 16.0f / 9.0f;
        glm::mat4 projection = glm::perspective(glm::radians(45.0f), aspect, 0.03f, 300.0f);
        glm::mat4 model = glm::rotate(glm::mat4(1.0f), carAngle, glm::vec3(0.0f, 1.0f, 0.0f));

        float showroomYOffset = 0.0f;
        glm::mat4 showroomModel = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, showroomYOffset, 0.0f));

        bool mirrorRendered[3] = {false, false, false};

        // Helper lambda to bind a mesh's material uniforms and draw it
        auto drawMesh = [&](const Mesh &mesh)
        {
            glm::vec3 drawAlbedo = mesh.mat.albedo;
            float drawMetallic = mesh.mat.metallic;
            float drawRoughness = mesh.mat.roughness;
            bool useTex = (mesh.mat.albedoMap != 0);
            bool useNorm = g_enableDetailMaps && (mesh.mat.normalMap != 0);
            bool useRough = g_enableDetailMaps && (mesh.mat.roughnessMap != 0);

            if (mesh.mat.isPaint && g_paintPreset > 0)
            {
                useTex = false;
                if (g_paintPreset == 1)
                {
                    drawAlbedo = glm::vec3(0.58f, 0.018f, 0.018f);
                    drawMetallic = 0.52f;
                    drawRoughness = 0.26f;
                }
                else if (g_paintPreset == 2)
                {
                    drawAlbedo = glm::vec3(0.015f, 0.16f, 0.48f);
                    drawMetallic = 0.55f;
                    drawRoughness = 0.24f;
                }
                else if (g_paintPreset == 3)
                {
                    drawAlbedo = glm::vec3(0.62f, 0.64f, 0.67f);
                    drawMetallic = 0.85f;
                    drawRoughness = 0.22f;
                }
                else if (g_paintPreset == 4)
                {
                    drawAlbedo = glm::vec3(0.18f, 0.55f, 0.03f);
                    drawMetallic = 0.45f;
                    drawRoughness = 0.25f;
                }
            }

            glUniform3fv(glGetUniformLocation(shaderProgram, "albedo"), 1, glm::value_ptr(drawAlbedo));
            glUniform1f(glGetUniformLocation(shaderProgram, "metallic"), drawMetallic);
            glUniform1f(glGetUniformLocation(shaderProgram, "roughness"), drawRoughness);
            glUniform1f(glGetUniformLocation(shaderProgram, "ao"), mesh.mat.ao);
            glUniform1f(glGetUniformLocation(shaderProgram, "clearcoat"), mesh.mat.clearcoat);
            glUniform1f(glGetUniformLocation(shaderProgram, "clearcoatRoughness"), mesh.mat.clearcoatRough);
            glUniform1f(glGetUniformLocation(shaderProgram, "opacity"), mesh.mat.opacity);
            glUniform1i(glGetUniformLocation(shaderProgram, "isGlass"), mesh.mat.isGlass ? 1 : 0);
            glUniform1i(glGetUniformLocation(shaderProgram, "hasAlbedoMap"), useTex ? 1 : 0);
            glUniform3fv(glGetUniformLocation(shaderProgram, "emissive"), 1, glm::value_ptr(mesh.mat.emissive));
            glUniform1i(glGetUniformLocation(shaderProgram, "isMirror"), mesh.mat.isMirror ? 1 : 0);
            glUniform1i(glGetUniformLocation(shaderProgram, "hasNormalMap"), useNorm ? 1 : 0);
            glUniform1i(glGetUniformLocation(shaderProgram, "hasRoughnessMap"), useRough ? 1 : 0);
            glUniform1f(glGetUniformLocation(shaderProgram, "normalStrength"), mesh.mat.normalStrength);
            glUniform1i(glGetUniformLocation(shaderProgram, "flipNormalY"), mesh.mat.flipNormalY ? 1 : 0);
            glUniform1i(glGetUniformLocation(shaderProgram, "roughnessIsGloss"), mesh.mat.roughnessIsGloss ? 1 : 0);
            glUniform1i(glGetUniformLocation(shaderProgram, "alphaCutout"), mesh.mat.alphaCutout ? 1 : 0);

            bool bindMirror = mesh.mat.isMirror && mesh.mirrorSlot >= 0 && mirrorRendered[mesh.mirrorSlot];
            glUniform1i(glGetUniformLocation(shaderProgram, "hasMirrorMap"), bindMirror ? 1 : 0);
            if (bindMirror)
            {
                glActiveTexture(GL_TEXTURE4);
                glBindTexture(GL_TEXTURE_2D, mirrorTex[mesh.mirrorSlot]);
            }

            if (useTex)
            {
                glActiveTexture(GL_TEXTURE3);
                glBindTexture(GL_TEXTURE_2D, mesh.mat.albedoMap);
            }
            if (useNorm)
            {
                glActiveTexture(GL_TEXTURE5);
                glBindTexture(GL_TEXTURE_2D, mesh.mat.normalMap);
            }
            if (useRough)
            {
                glActiveTexture(GL_TEXTURE6);
                glBindTexture(GL_TEXTURE_2D, mesh.mat.roughnessMap);
            }

            glBindVertexArray(mesh.VAO);
            glDrawArrays(GL_TRIANGLES, 0, mesh.vertexCount);
        };

        // 4 overhead ceiling lights + front/rear showroom fill lights
        glm::vec3 lightPositions[6] = {
            glm::vec3(-2.6f, 4.2f, -2.6f),
            glm::vec3( 2.6f, 4.2f, -2.6f),
            glm::vec3(-2.6f, 4.2f,  2.6f),
            glm::vec3( 2.6f, 4.2f,  2.6f),
            glm::vec3( 0.0f, 2.2f,  5.5f),
            glm::vec3( 0.0f, 2.2f, -5.5f)};
        glm::vec3 lightColors[6] = {
            glm::vec3(34.0f, 33.0f, 32.0f),
            glm::vec3(34.0f, 33.0f, 32.0f),
            glm::vec3(34.0f, 33.0f, 32.0f),
            glm::vec3(34.0f, 33.0f, 32.0f),
            glm::vec3(20.0f, 21.0f, 23.0f),
            glm::vec3(20.0f, 19.0f, 18.0f)};

        glm::vec3 shadowLightPos(1.5f, 5.5f, 2.0f);
        float orthoExtent = std::max(carBounds.radius * 1.5f, 3.0f);
        glm::mat4 lightProj = glm::ortho(-orthoExtent, orthoExtent, -orthoExtent, orthoExtent, 0.5f, 25.0f);
        glm::mat4 lightView = glm::lookAt(shadowLightPos, glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
        glm::mat4 lightSpaceMatrix = lightProj * lightView;

        // PASS 0: Render car silhouette into 2048x2048 Shadow Map
        glViewport(0, 0, SHADOW_RES, SHADOW_RES);
        glBindFramebuffer(GL_FRAMEBUFFER, shadowFBO);
        glClear(GL_DEPTH_BUFFER_BIT);
        glUseProgram(shadowDepthShader);
        glUniformMatrix4fv(glGetUniformLocation(shadowDepthShader, "lightSpaceMatrix"), 1, GL_FALSE, glm::value_ptr(lightSpaceMatrix));
        glUniformMatrix4fv(glGetUniformLocation(shadowDepthShader, "model"), 1, GL_FALSE, glm::value_ptr(model));
        for (const auto &mesh : carMeshes)
        {
            if (!mesh.mat.isGlass)
            {
                glBindVertexArray(mesh.VAO);
                glDrawArrays(GL_TRIANGLES, 0, mesh.vertexCount);
            }
        }

        // PASS 0.5: Planar Reflections for Visible Mirrors
        glActiveTexture(GL_TEXTURE4);
        glBindTexture(GL_TEXTURE_2D, 0); // Prevent FBO feedback loop

        for (const auto &mMesh : carMeshes)
        {
            if (!mMesh.mat.isMirror || mMesh.mirrorSlot < 0)
                continue;

            glm::vec3 P_world = glm::vec3(model * glm::vec4(mMesh.mirrorCenter, 1.0f));
            glm::vec3 N_world = glm::normalize(glm::mat3(model) * mMesh.mirrorNormal);

            // Skip FBO work if the camera is behind this mirror
            if (glm::dot(N_world, cameraPos - P_world) <= 0.0f)
                continue;

            glm::mat4 reflMat = makeReflectionMatrix(P_world, N_world);
            glm::mat4 viewRefl = view * reflMat;
            glm::vec3 camRefl = glm::vec3(reflMat * glm::vec4(cameraPos, 1.0f));
            // Offset clip plane 5 mm in front of glass to exclude mirror housing behind it
            glm::vec4 clipPlane = glm::vec4(N_world, -glm::dot(N_world, P_world + N_world * 0.005f));

            glBindFramebuffer(GL_FRAMEBUFFER, mirrorFBO[mMesh.mirrorSlot]);
            glViewport(0, 0, MIRROR_W, MIRROR_H);
            glClearColor(0.04f, 0.045f, 0.055f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

            glEnable(GL_CLIP_DISTANCE0);
            glDisable(GL_BLEND);
            glDepthMask(GL_TRUE);
            glUseProgram(shaderProgram);
            glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "model"), 1, GL_FALSE, glm::value_ptr(model));
            glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "view"), 1, GL_FALSE, glm::value_ptr(viewRefl));
            glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "projection"), 1, GL_FALSE, glm::value_ptr(projection));
            glUniform3fv(glGetUniformLocation(shaderProgram, "camPos"), 1, glm::value_ptr(camRefl));
            glUniform3fv(glGetUniformLocation(shaderProgram, "lightPositions"), 6, glm::value_ptr(lightPositions[0]));
            glUniform3fv(glGetUniformLocation(shaderProgram, "lightColors"), 6, glm::value_ptr(lightColors[0]));
            glUniform4fv(glGetUniformLocation(shaderProgram, "clipPlane"), 1, glm::value_ptr(clipPlane));

            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_CUBE_MAP, irradianceMap);
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_CUBE_MAP, prefilterMap);
            glActiveTexture(GL_TEXTURE2);
            glBindTexture(GL_TEXTURE_2D, brdfLUTTexture);

            for (const auto &other : carMeshes)
            {
                if (!other.mat.isGlass && !other.mat.isMirror)
                    drawMesh(other);
            }

            if (hasShowroom)
            {
                glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "model"), 1, GL_FALSE, glm::value_ptr(showroomModel));
                for (const auto &sMesh : showroomMeshes)
                    if (!sMesh.mat.isGlass)
                        drawMesh(sMesh);
            }

            glDisable(GL_CLIP_DISTANCE0);
            mirrorRendered[mMesh.mirrorSlot] = true;
        }

        // CRITICAL: Restore main window framebuffer and viewport before Pass 1
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, g_scrWidth, g_scrHeight);
        glClearColor(0.04f, 0.045f, 0.055f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        // PASS 1: Render opaque car and showroom meshes
        glUseProgram(shaderProgram);
        glDisable(GL_CLIP_DISTANCE0);
        glUniform4f(glGetUniformLocation(shaderProgram, "clipPlane"), 0.0f, 0.0f, 0.0f, 1.0f);
        glUniform2f(glGetUniformLocation(shaderProgram, "screenSize"),
                    static_cast<float>(g_scrWidth), static_cast<float>(g_scrHeight));
        glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "model"), 1, GL_FALSE, glm::value_ptr(model));
        glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "view"), 1, GL_FALSE, glm::value_ptr(view));
        glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "projection"), 1, GL_FALSE, glm::value_ptr(projection));
        glUniform3fv(glGetUniformLocation(shaderProgram, "camPos"), 1, glm::value_ptr(cameraPos));
        glUniform3fv(glGetUniformLocation(shaderProgram, "lightPositions"), 6, glm::value_ptr(lightPositions[0]));
        glUniform3fv(glGetUniformLocation(shaderProgram, "lightColors"), 6, glm::value_ptr(lightColors[0]));

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_CUBE_MAP, irradianceMap);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_CUBE_MAP, prefilterMap);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, brdfLUTTexture);

        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
        for (const auto &mesh : carMeshes)
        {
            if (!mesh.mat.isGlass)
                drawMesh(mesh);
        }

        if (hasShowroom)
        {
            glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "model"), 1, GL_FALSE, glm::value_ptr(showroomModel));
            for (const auto &sMesh : showroomMeshes)
                if (!sMesh.mat.isGlass)
                    drawMesh(sMesh);
        }

        // PASS 2: Shadow-Catcher Ground Plane (blended onto showroom floor, occluded by car)
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        glUseProgram(groundShader);
        glUniformMatrix4fv(glGetUniformLocation(groundShader, "view"), 1, GL_FALSE, glm::value_ptr(view));
        glUniformMatrix4fv(glGetUniformLocation(groundShader, "projection"), 1, GL_FALSE, glm::value_ptr(projection));
        glUniformMatrix4fv(glGetUniformLocation(groundShader, "lightSpaceMatrix"), 1, GL_FALSE, glm::value_ptr(lightSpaceMatrix));
        glm::mat4 invModel = glm::inverse(model);
        glUniformMatrix4fv(glGetUniformLocation(groundShader, "invCarModel"), 1, GL_FALSE, glm::value_ptr(invModel));
        glUniform2f(glGetUniformLocation(groundShader, "carHalfExtents"), carBounds.halfWidth, carBounds.halfLength);
        glUniform1f(glGetUniformLocation(groundShader, "groundRadius"), gSize);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, shadowMap);
        glBindVertexArray(groundVAO);
        glDrawArrays(GL_TRIANGLES, 0, 6);

        // PASS 3: Transparent glass meshes (showroom first, then car)
        glUseProgram(shaderProgram);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_CUBE_MAP, irradianceMap);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_CUBE_MAP, prefilterMap);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, brdfLUTTexture);

        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

        if (hasShowroom)
        {
            glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "model"), 1, GL_FALSE, glm::value_ptr(showroomModel));
            for (const auto &sMesh : showroomMeshes)
                if (sMesh.mat.isGlass)
                    drawMesh(sMesh);
        }

        glUniformMatrix4fv(glGetUniformLocation(shaderProgram, "model"), 1, GL_FALSE, glm::value_ptr(model));
        for (const auto &mesh : carMeshes)
            if (mesh.mat.isGlass)
                drawMesh(mesh);

        // Restore depth writes before next frame
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);

        glfwSwapBuffers(window);
        glfwPollEvents();
    }

    glfwTerminate();
    return 0;
}
